#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Install the build and check what its share/lincupl holds.

Every entry of the installed share/lincupl must be one that LinCUPL makes
or bundles (ALLOWED), and no file may come from WinCUPL (tools/vendor_data.py),
even when wincupl-extract-data has filled share/lincupl of the source tree.
In a build without debug information, no installed program may hold the
path of the source tree (tools/source_paths.py), except, where the compiler
cannot map __FILE__ (MSVC), the programs that link espresso.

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

# The top level of the installed share/lincupl, and where each entry comes from.
ALLOWED = {
    "lincupl.dl": "compiled from devices/ (tools/devcompile.py)",
    "lincupl.cat": "device groups worked out from lincupl.dl",
    "verilog": "cell libraries of the fitters' Verilog netlists",
    "help": "the help pages (doc/help)",
    "iverilog": "bundled Icarus Verilog (LINCUPL_ICARUS_PREFIX)",
    "yosys": "bundled Yosys (LINCUPL_YOSYS_PREFIX)",
    "ghdl": "bundled GHDL (LINCUPL_GHDL_PREFIX)",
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
    with tempfile.TemporaryDirectory(prefix="lincupl install ") as temporary:
        prefix = Path(temporary)
        command = ["cmake", "--install", str(build), "--prefix", str(prefix)]
        if config:
            command += ["--config", config]
        subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
        share = prefix / "share/lincupl"
        assert (share / "lincupl.dl").is_file(), "the installation has no lincupl.dl"
        unexpected = sorted(entry.name for entry in share.iterdir() if entry.name not in ALLOWED)
        assert not unexpected, f"unexpected entries in share/lincupl: {unexpected}"
        digests = vendor_data.local_digests()
        found = vendor_data.find(prefix, digests)
        assert not found, f"WinCUPL files in the installation: {found}"
        # Debug information records the source files.  Otherwise no program
        # may hold the source tree's path: LinCUPL and LinSim look there only
        # run from the build tree (src/gui/common/source_tree.cmake), and
        # __FILE__ is mapped to "." where the compiler can do it
        # (LINCUPL_FILE_PREFIX_MAP); with MSVC, espresso's fail() prints it.
        build_type = config or cache_value(build, "CMAKE_BUILD_TYPE")
        source = cache_value(build, "CMAKE_HOME_DIRECTORY")
        if build_type in ("Release", "MinSizeRel") and source:
            mapped = cache_value(build, "LINCUPL_FILE_PREFIX_MAP") == "ON"
            skip = () if mapped else source_paths.ESPRESSO_PROGRAMS
            roots = source_paths.spellings(source)
            held = source_paths.find(prefix / "bin", roots, skip)
            assert not held, f"installed programs that hold the source path: {held}"
            if skip:
                print("NOTE: __FILE__ is not mapped; programs that hold the source path:",
                      ", ".join(source_paths.find(prefix / "bin", roots)) or "none")
        present = sorted(entry.name for entry in share.iterdir())
        checked = "names, places and contents" if digests else "names and places"
        print(f"PASS: share/lincupl holds {', '.join(present)}; no WinCUPL files ({checked} checked)")


if __name__ == "__main__":
    main()
