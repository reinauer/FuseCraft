#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Install the build and check what its share/lincupl holds.

Every entry of the installed share/lincupl must be one that LinCUPL makes
or bundles (ALLOWED), and no file may come from WinCUPL (tools/vendor_data.py),
even when wincupl-extract-data has filled share/lincupl of the source tree.

usage: package_contents.py BUILD_DIR [CONFIG]
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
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
        present = sorted(entry.name for entry in share.iterdir())
        checked = "names, places and contents" if digests else "names and places"
        print(f"PASS: share/lincupl holds {', '.join(present)}; no WinCUPL files ({checked} checked)")


if __name__ == "__main__":
    main()
