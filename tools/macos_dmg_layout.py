# SPDX-License-Identifier: BSD-2-Clause
"""Read live Finder layout records and validate the drag-install window."""
from pathlib import Path
import plistlib
import re
import struct
from xml.parsers.expat import ExpatError

MAX_SIZE = 16 * 1024 * 1024


class Reader:
    def __init__(self, data):
        self.data = data
        self.position = 0

    def take(self, size):
        end = self.position + size
        if size < 0 or end > len(self.data):
            raise ValueError("Truncated Finder layout record")
        result = self.data[self.position:end]
        self.position = end
        return result

    def integer(self, size=4):
        return int.from_bytes(self.take(size), "big")

    def text(self, size, encoding):
        try:
            return self.take(size).decode(encoding)
        except UnicodeError as error:
            raise ValueError("Invalid Finder layout string") from error


def read_records(path):
    """Read allocated B-tree records, ignoring stale bytes in free blocks."""
    try:
        with Path(path).open("rb") as source:
            data = source.read(MAX_SIZE + 1)
    except OSError as error:
        raise ValueError(f"Cannot read Finder layout: {error}") from error
    if len(data) > MAX_SIZE:
        raise ValueError("Finder layout exceeds the size limit")
    header = Reader(data)
    if header.integer() != 1 or header.take(4) != b"Bud1":
        raise ValueError("Invalid Finder layout header")
    offset, size, repeated_offset = (header.integer() for _ in range(3))
    if offset != repeated_offset or size < 8 or offset + 4 + size > len(data):
        raise ValueError("Invalid Finder layout allocator")
    allocator = Reader(data[offset + 4:offset + 4 + size])
    count = allocator.integer()
    allocator.take(4)
    if count > (size - 8) // 4:
        raise ValueError("Invalid Finder layout block count")
    addresses = [allocator.integer() for _ in range(count)]
    allocator.take((-count % 256) * 4)
    directory_count = allocator.integer()
    if directory_count > len(allocator.data) // 5:
        raise ValueError("Invalid Finder layout directory count")
    directory = {}
    for _ in range(directory_count):
        name = allocator.text(allocator.integer(1), "ascii")
        if name in directory:
            raise ValueError("Duplicate Finder layout directory entry")
        directory[name] = allocator.integer()

    def block(index):
        if index >= len(addresses) or not addresses[index]:
            raise ValueError("Invalid Finder layout block reference")
        address = addresses[index]
        start, length = (address & ~31) + 4, 1 << (address & 31)
        if length > MAX_SIZE or start + length > len(data):
            raise ValueError("Finder layout block lies outside the file")
        return Reader(data[start:start + length])

    if "DSDB" not in directory:
        raise ValueError("Finder layout has no record tree")
    tree = block(directory["DSDB"])
    root, levels, record_count, node_count = (tree.integer() for _ in range(4))
    tree.integer()  # Page size; allocated nodes can be smaller.
    if levels > 32 or node_count > len(addresses) or record_count > MAX_SIZE // 12:
        raise ValueError("Invalid Finder layout tree size")
    records, visited = {}, set()

    def visit(index, depth):
        if index in visited or depth > levels:
            raise ValueError("Cyclic or invalid Finder layout tree")
        visited.add(index)
        node = block(index)
        right_child, entries = node.integer(), node.integer()
        if entries > len(node.data) // 12:
            raise ValueError("Invalid Finder layout node size")
        if bool(right_child) != (depth < levels):
            raise ValueError("Invalid Finder layout tree depth")
        for _ in range(entries):
            if right_child:
                visit(node.integer(), depth + 1)
            name = node.text(node.integer() * 2, "utf-16be")
            code = node.text(4, "ascii")
            kind = node.take(4)
            if kind == b"blob":
                value = node.take(node.integer())
            elif kind == b"ustr":
                value = node.text(node.integer() * 2, "utf-16be")
            elif kind == b"bool":
                raw = node.integer(1)
                if raw > 1:
                    raise ValueError("Invalid Finder layout boolean")
                value = bool(raw)
            elif kind in (b"long", b"shor"):
                value = node.integer()
            elif kind in (b"comp", b"dutc"):
                value = node.integer(8)
            elif kind == b"type":
                value = node.take(4)
            else:
                raise ValueError("Unknown Finder layout record type")
            key = (name, code)
            if key in records:
                raise ValueError("Duplicate Finder layout record")
            records[key] = value
        if right_child:
            visit(right_child, depth + 1)

    visit(root, 0)
    if len(records) != record_count or len(visited) != node_count:
        raise ValueError("Finder layout tree counts do not match its records")
    return records


def verify_layout(mount):
    """Require the saved window settings and icon positions, not just a file."""
    records = read_records(Path(mount) / ".DS_Store")

    def settings(code):
        value = records.get((".", code))
        if not isinstance(value, bytes):
            raise ValueError(f"Finder layout is missing the {code} window record")
        try:
            result = plistlib.loads(value)
        except (ValueError, TypeError, OverflowError, ExpatError,
                plistlib.InvalidFileException) as error:
            raise ValueError(f"Invalid Finder {code} settings") from error
        if not isinstance(result, dict):
            raise ValueError(f"Invalid Finder {code} settings")
        return result

    window, icons = settings("bwsp"), settings("icvp")
    raw_bounds = window.get("WindowBounds")
    bounds = re.fullmatch(
        r"\{\{\s*(-?\d+),\s*(-?\d+)\},\s*\{\s*(\d+),\s*(\d+)\}\}",
        raw_bounds if isinstance(raw_bounds, str) else "")
    # Finder saves the origin in screen coordinates, which depend on the
    # builder's display geometry. The content dimensions must still match.
    if not bounds or tuple(map(int, bounds.groups()[2:])) != (720, 508):
        raise ValueError(f"Unexpected Finder window bounds: {raw_bounds!r}")
    for key in ("ShowToolbar", "ShowStatusBar", "ShowSidebar"):
        if window.get(key) is not False:
            raise ValueError(f"Finder window must hide {key}")
    for key, expected in (("iconSize", 96), ("textSize", 13), ("backgroundType", 2)):
        if isinstance(icons.get(key), bool) or icons.get(key) != expected:
            raise ValueError(f"Unexpected Finder {key}: {icons.get(key)!r}")
    alias = icons.get("backgroundImageAlias")
    if not isinstance(alias, bytes) or not alias:
        raise ValueError("Finder layout is missing its background image alias")
    if icons.get("arrangeBy") != "none":
        raise ValueError("Finder must preserve the explicit icon positions")
    positions = {}
    for name, expected in (("FuseCraft.app", (190, 232)), ("Applications", (530, 232))):
        value = records.get((name, "Iloc"))
        if not isinstance(value, bytes) or len(value) != 16:
            raise ValueError(f"Finder layout is missing the position of {name}")
        positions[name] = struct.unpack(">II", value[:8])
        if positions[name] != expected:
            raise ValueError(f"Unexpected Finder position for {name}: {positions[name]}")
    return {"window": window, "icons": icons, "positions": positions,
            "bounds": tuple(map(int, bounds.groups()))}
