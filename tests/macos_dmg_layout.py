#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject incomplete or stale Finder layout metadata in disk images."""
from copy import deepcopy
import importlib.util
from pathlib import Path
import plistlib
import struct
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("macos_dmg_layout", ROOT / "tools/macos_dmg_layout.py")
layout = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(layout)


def integer(value):
    return struct.pack(">I", value)


def entry(name, code, value):
    encoded = name.encode("utf-16be")
    return (integer(len(encoded) // 2) + encoded + code.encode("ascii") +
            b"blob" + integer(len(value)) + value)


def settings():
    window = {"WindowBounds": "{{100, 348}, {720, 508}}", "ShowToolbar": False,
              "ShowStatusBar": False, "ShowSidebar": False}
    icons = {"iconSize": 96.0, "textSize": 13.0, "backgroundType": 2,
             "backgroundImageAlias": b"fixture-alias", "arrangeBy": "none"}
    return window, icons


def records(window=None, icons=None):
    default_window, default_icons = settings()
    return [
        entry(".", "bwsp", plistlib.dumps(default_window if window is None else window,
                                         fmt=plistlib.FMT_BINARY)),
        entry(".", "icvp", plistlib.dumps(default_icons if icons is None else icons,
                                         fmt=plistlib.FMT_BINARY)),
        entry("Applications", "Iloc", struct.pack(">IIII", 530, 232, 0xffffffff, 0xffff0000)),
        entry("FuseCraft.app", "Iloc", struct.pack(">IIII", 190, 232, 0xffffffff, 0xffff0000)),
    ]


def store(entries, internal=False):
    """Build a small Buddy allocator and leaf or three-node record tree."""
    allocator_offset = 0x4000 if internal else 0x2000
    data = bytearray(allocator_offset + 4 + 2048)
    data[:20] = integer(1) + b"Bud1" + struct.pack(">III", allocator_offset, 2048,
                                                 allocator_offset)
    addresses = [allocator_offset | 11, 0x40 | 5, 0x1000 | 12]
    if internal:
        addresses.extend([0x2000 | 12, 0x3000 | 12])
        nodes = [integer(4) + integer(1) + integer(3) + entries[1],
                 integer(0) + integer(1) + entries[0],
                 integer(0) + integer(len(entries) - 2) + b"".join(entries[2:])]
    else:
        nodes = [integer(0) + integer(len(entries)) + b"".join(entries)]
    for index, node in enumerate(nodes, 2):
        start = (addresses[index] & ~31) + 4
        data[start:start + len(node)] = node
    data[0x44:0x58] = struct.pack(">IIIII", 2, int(internal), len(entries), len(nodes), 4096)
    allocator = (integer(len(addresses)) + integer(0) +
                 b"".join(integer(address) for address in addresses))
    allocator += bytes((256 - len(addresses)) * 4)
    allocator += integer(1) + b"\x04DSDB" + integer(1)
    data[allocator_offset + 4:allocator_offset + 4 + len(allocator)] = allocator
    return data


class LayoutTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.mount = Path(self.temporary.name)
        self.path = self.mount / ".DS_Store"

    def verify(self, data):
        self.path.write_bytes(data)
        return layout.verify_layout(self.mount)

    def test_valid_leaf_and_internal_tree(self):
        for internal in (False, True):
            with self.subTest(internal=internal):
                result = self.verify(store(records(), internal))
                self.assertEqual(result["positions"]["FuseCraft.app"], (190, 232))
                self.assertEqual(result["bounds"], (100, 348, 720, 508))

    def test_icon_only_store_is_not_a_saved_window(self):
        # The broken image contained exactly these two live icon records.
        data = store(records()[2:])
        # Stale copies in unused space must not satisfy the window checks.
        stale = b"".join(records()[:2])
        data[0x100:0x100 + len(stale)] = stale
        with self.assertRaisesRegex(ValueError, "missing the bwsp"):
            self.verify(data)

    def test_rejects_wrong_window_or_icon_settings(self):
        window, icons = settings()
        changes = [("window", "WindowBounds", "{{100, 100}, {600, 400}}"),
                   ("window", "WindowBounds", "invalid"),
                   ("window", "ShowToolbar", True),
                   ("window", "ShowStatusBar", True),
                   ("window", "ShowSidebar", True),
                   ("icons", "iconSize", 64), ("icons", "textSize", 12),
                   ("icons", "backgroundType", 0),
                   ("icons", "backgroundImageAlias", b""),
                   ("icons", "arrangeBy", "name")]
        for group, key, value in changes:
            with self.subTest(group=group, key=key):
                w, i = deepcopy(window), deepcopy(icons)
                (w if group == "window" else i)[key] = value
                with self.assertRaises(ValueError):
                    self.verify(store(records(w, i)))

    def test_rejects_missing_records_and_wrong_positions(self):
        for index in range(4):
            with self.subTest(missing=index):
                values = records()
                del values[index]
                with self.assertRaises(ValueError):
                    self.verify(store(values))
        values = records()
        values[-1] = entry("FuseCraft.app", "Iloc", struct.pack(">IIII", 100, 232, 0, 0))
        with self.assertRaisesRegex(ValueError, "Unexpected Finder position"):
            self.verify(store(values))

    def test_rejects_malformed_header_allocator_and_record_lengths(self):
        cases = []
        for offset, value in ((0, b"\0\0\0\2"), (4, b"Bad1"),
                              (16, integer(0)), (0x2004, integer(0xffffffff)),
                              (0x2014, integer(0xfffff00c)),
                              (0x100c, integer(0xffffffff))):
            data = store(records())
            data[offset:offset + len(value)] = value
            cases.append(data)
        data = store([entry(".", "bwsp", b"bad-plist")])
        cases.append(data)
        cases.append(store([entry(".", "bwsp", b'<?xml version="1.0"?><plist><dict>')]))
        cases.extend((b"", store(records())[:100], store(records())[:-1]))
        for index, data in enumerate(cases):
            with self.subTest(index=index), self.assertRaises(ValueError):
                self.verify(data)

    def test_rejects_tree_cycles_and_inconsistent_counts(self):
        data = store(records(), internal=True)
        data[0x1004:0x1008] = integer(2)
        with self.assertRaisesRegex(ValueError, "Cyclic"):
            self.verify(data)
        data = store(records())
        data[0x4c:0x50] = integer(99)
        with self.assertRaisesRegex(ValueError, "counts"):
            self.verify(data)

    def test_rejects_duplicate_records_and_missing_file(self):
        values = records()
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            self.verify(store(values + [values[-1]]))
        self.path.unlink()
        with self.assertRaisesRegex(ValueError, "Cannot read"):
            layout.verify_layout(self.mount)


if __name__ == "__main__":
    unittest.main()
