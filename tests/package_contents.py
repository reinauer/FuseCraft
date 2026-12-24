#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Install the build and check what its share/fusecraft holds.

Every entry of the installed share/fusecraft must be one that FuseCraft makes
or bundles (ALLOWED), and no file may come from WinCUPL (tools/vendor_data.py),
even when wincupl-extract-data has filled share/fusecraft of the source tree.
In a build without debug information, no installed program may hold the
path of the source tree (tools/source_paths.py).

usage: package_contents.py BUILD_DIR [CONFIG]
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import source_paths  # noqa: E402
import vendor_data  # noqa: E402

# The top level of the installed share/fusecraft, and where each entry comes from.
ALLOWED = {
    "fusecraft.dl": "compiled from devices/ (tools/devcompile.py)",
    "fusecraft.cat": "device groups worked out from fusecraft.dl",
    "verilog": "cell libraries of the fitters' Verilog netlists",
    "help": "the help pages (doc/help)",
    "licenses": "notices of the third-party code and data compiled into the programs",
    "iverilog": "bundled Icarus Verilog (FUSECRAFT_ICARUS_PREFIX)",
    "yosys": "bundled Yosys (FUSECRAFT_YOSYS_PREFIX)",
    "ghdl": "bundled GHDL (FUSECRAFT_GHDL_PREFIX)",
}


def cache_value(build, name):
    """A value of the build's CMakeCache.txt, "" if it has none."""
    for line in (build / "CMakeCache.txt").read_text(errors="replace").splitlines():
        if line.startswith(name + ":"):
            return line.split("=", 1)[1]
    return ""


def main():
    build = Path(sys.argv[1]).resolve()
    config = sys.argv[2] if len(sys.argv) > 2 else ""
    with tempfile.TemporaryDirectory(prefix="fusecraft install ") as temporary:
        prefix = Path(temporary)
        command = ["cmake", "--install", str(build), "--prefix", str(prefix)]
        if config:
            command += ["--config", config]
        subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
        share = prefix / "share/fusecraft"
        assert (share / "fusecraft.dl").is_file(), "the installation has no fusecraft.dl"
        unexpected = sorted(entry.name for entry in share.iterdir() if entry.name not in ALLOWED)
        assert not unexpected, f"unexpected entries in share/fusecraft: {unexpected}"
        notices = {"espresso-COPYRIGHT.txt", "prjcombine-LICENSE.txt", "re4k-LICENSE.txt"}
        if cache_value(build, "FUSECRAFT_BUILD_MACHFITR") in ("ON", "TRUE", "1", "YES"):
            notices.add("openmachxl-LICENSE.txt")
        missing = sorted(name for name in notices if not (share / "licenses" / name).is_file())
        assert not missing, f"third-party notices missing from share/fusecraft/licenses: {missing}"
        digests = vendor_data.local_digests()
        found = vendor_data.find(prefix, digests)
        assert not found, f"WinCUPL files in the installation: {found}"
        # Debug information records the source files.  Otherwise no program
        # may hold the source tree's path: FuseCraft looks there only when
        # run from the build tree (src/gui/common/source_tree.cmake), and no
        # program prints __FILE__ (tools/source_paths.py).
        build_type = config or cache_value(build, "CMAKE_BUILD_TYPE")
        source = cache_value(build, "CMAKE_HOME_DIRECTORY")
        if build_type in ("Release", "MinSizeRel") and source:
            held = source_paths.find(prefix / "bin", source_paths.spellings(source))
            assert not held, f"installed programs that hold the source path: {held}"
        present = sorted(entry.name for entry in share.iterdir())
        checked = "names, places and contents" if digests else "names and places"
        print(f"PASS: share/fusecraft holds {', '.join(present)}; no WinCUPL files ({checked} checked)")


if __name__ == "__main__":
    main()
