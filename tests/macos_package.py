#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise a relocated app without development libraries or tools on PATH."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import shutil

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import source_paths  # noqa: E402
import vendor_data  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--architecture", choices=["arm64", "x86_64"])
    args = parser.parse_args()
    vendor = vendor_data.find(args.app)
    assert not vendor, f"WinCUPL files in the application: {vendor}"
    # Only FuseCraft run from the build tree looks in the source tree,
    # and no program prints __FILE__ (tools/source_paths.py).
    source = source_paths.find(args.app / "Contents/MacOS", source_paths.spellings())
    assert not source, f"programs that hold the source tree's path: {source}"
    with tempfile.TemporaryDirectory(prefix="FuseCraft packaged app ") as temporary:
        root = Path(temporary)
        app = root / "Renamed FuseCraft.app"
        subprocess.run(["ditto", str(args.app.resolve()), str(app)], check=True)
        bindir = app / "Contents/MacOS"
        env = dict(os.environ)
        for key in tuple(env):
            if key.startswith(("QT_", "DYLD_", "FUSECRAFT_", "LINCUPL_", "GHDL_")) or key in ("LIBCUPL", "FITTERDIR", "QTDIR"):
                env.pop(key)
        env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"
        env["QT_QPA_PLATFORM"] = "offscreen"
        env["XDG_CONFIG_HOME"] = str(root / "settings")
        env["CFFIXED_USER_HOME"] = str(root / "settings")
        project = root / "Project with spaces"
        project.mkdir()
        prefix = ["/usr/bin/arch", "-" + args.architecture] if args.architecture else []

        def run(tool, *arguments):
            result = subprocess.run(prefix + [str(bindir / tool), *arguments], cwd=project,
                                    env=env, text=True, capture_output=True, timeout=90)
            if result.returncode:
                raise AssertionError(f"{tool}: {result.returncode}\n{result.stdout}\n{result.stderr}")
            return result.stdout

        run("fusecraft", "--quit-after", "100")
        for tool in ("jedinspect", "jedcompare"):
            run(tool, "--help")
        (project / "test.pld").write_text(
            "Name test;\nDevice g16v8;\nPIN 2=A;\nPIN 19=Y;\nY=!A;\n")
        (project / "test.si").write_text("ORDER: A,Y;\nVECTORS:\n0 H\n1 L\n")
        run("cupl", "-jaxm1", "test.pld")
        run("csim", "-l", "test")
        run("csim", "-fl", "test")
        # The waveform file opens in the application's waveform editor.
        run("fusecraft", "--quit-after", "500", "test.wo")
        assert '"fuses"' in run("jedinspect", "--json", "test.jed")
        for part, pins in (("1502", 44), ("1504", 44), ("1508", 84)):
            (project / "test.pld").write_text(
                f"Name test;\nDevice f{part}plcc{pins};\nPIN 2=A;\nPIN 4=Y;\nY=A;\n")
            (project / "test.jed").unlink()
            assert "Design fits successfully" in run("cupl", "-jx", "test.pld")
            assert (project / "test.jed").stat().st_size > 0
        # PATH contains no developer toolchain: Verilog must use the signed
        # app's own synthesis executable and executable-relative data files.
        (project / "rtl.v").write_text(
            "module counter(input clk, input reset, output reg [3:0] count);\n"
            "always @(posedge clk) if (reset) count <= 0; else count <= count + 1;\n"
            "endmodule\n")
        (project / "rtl.pins").write_text(
            "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n")
        (project / "rtl.si").write_text(
            "ORDER: P1,P2,P20,P21,P22,P23;\nVECTORS:\nC1LLLL\nC0LLLH\nC0LLHL\nC0LLHH\n")
        run("cupl", "-ja", "--top", "counter", "g22v10", "rtl.v")
        assert (project / "rtl.jed").stat().st_size > 0
        assert (project / "rtl.rtlmap").is_file()
        run("csim", "-fl", "g22v10", "rtl")
        examples = Path(__file__).resolve().parents[1] / "doc/help/examples"
        for suffix in ("vhd", "pins", "si"):
            shutil.copy2(examples / f"vhdl_counter.{suffix}", project)
        run("cupl", "-ja", "--top", "vhdl_counter", "--architecture", "rtl",
            "g22v10", "vhdl_counter.vhd")
        assert (project / "vhdl_counter.jed").stat().st_size > 0
        run("csim", "-l", "vhdl_counter")
        run("csim", "-fl", "g22v10", "vhdl_counter")
        print(f"Packaged applications, library, simulator, fitters and synthesis pass ({args.architecture or 'host'})")


if __name__ == "__main__":
    main()
