"""Exercise the extracted Windows ZIP without build tools on PATH."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import source_paths  # noqa: E402
import vendor_data  # noqa: E402

archive = Path(sys.argv[1]).resolve()
vendor = vendor_data.find(archive)
assert not vendor, f"WinCUPL files in the archive: {vendor}"
with tempfile.TemporaryDirectory(prefix="FuseCraft package ") as tmp:
    root = Path(tmp)
    with zipfile.ZipFile(archive) as z:
        z.extractall(root)
    package, = root.iterdir()
    bindir = package / "bin"
    # The notices the About dialogs link to (src/gui/common/about_dialog.cpp).
    notices = package / "share/fusecraft/licenses"
    missing = [name for name in ("espresso-COPYRIGHT.txt", "openmachxl-LICENSE.txt",
                                 "prjcombine-LICENSE.txt", "re4k-LICENSE.txt")
               if not (notices / name).is_file()]
    assert not missing, f"third-party notices missing from share/fusecraft/licenses: {missing}"
    top = [name for name in ("espresso-COPYRIGHT.txt", "openmachxl-LICENSE.txt",
                             "prjcombine-LICENSE.txt", "re4k-LICENSE.txt")
           if not (package / "licenses" / name).is_file()]
    assert not top, f"third-party notices missing from licenses: {top}"
    assert any("qtbase" in path.parts for path in
               (package / "licenses/Qt").rglob("LGPL-3.0-only.txt")), "no Qt license text"
    icarus_sources = package / "share/fusecraft/iverilog/share/fusecraft/icarus-sources"
    assert (icarus_sources / "licenses/COPYING").is_file(), "no Icarus license"
    assert (icarus_sources / "source-manifest.json").is_file(), "no Icarus source manifest"
    assert (package / "share/fusecraft/yosys/sources/LICENSES.txt").is_file(), "no Yosys notices"
    # No program may hold the source tree's path (tools/source_paths.py).
    held = source_paths.find(bindir, source_paths.spellings())
    assert not held, f"programs that hold the source tree's path: {held}"
    env = dict(os.environ)
    for key in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QTDIR",
                "QT_ROOT", "LIBCUPL", "FUSECRAFT_SHARE", "FITTERDIR",
                "FUSECRAFT_YOSYS", "FUSECRAFT_IVERILOG", "FUSECRAFT_IVLPP",
                "FUSECRAFT_GHDL", "GHDL_PREFIX"):
        env.pop(key, None)
    env["PATH"] = str(Path(env["SYSTEMROOT"]) / "System32")
    env["QT_QPA_PLATFORM"] = "windows"

    def run(tool, *args, code=0):
        p = subprocess.run([str(bindir / (tool + ".exe")), *args],
                           cwd=root, env=env, capture_output=True, timeout=90)
        assert p.returncode == code, (tool, p.returncode, p.stdout, p.stderr)
        return p

    run("fusecraft", "--quit-after", "100")
    run("jedinspect", "--help")
    run("jedcompare", "--help")
    run("fusecraft-web", "--version")

    # Compile and simulate with the library shipped in the archive.
    assert (package / "share/fusecraft/fusecraft.dl").is_file()
    (root / "test.pld").write_text(
        "Name test;\nDevice g16v8;\nPIN 2 = A;\nPIN 19 = Y;\nY = !A;\n")
    (root / "test.si").write_text("ORDER: A, Y;\nVECTORS:\n0 H\n1 L\n")
    run("cupl", "-jaxm1", str(root / "test.pld"))
    run("csim", "-l", "test")
    run("csim", "-fl", "test")
    # The waveform file opens in the application's waveform editor.
    run("fusecraft", "--quit-after", "500", str(root / "test.wo"))
    report = run("jedinspect", "--json", "test.jed")
    assert b'"fuses"' in report.stdout
    # The installed synthesis and preprocessing tools must be found without
    # development tools on PATH, including from a directory with spaces.
    (root / "rtl.v").write_text(
        "module counter(input clk, input reset, output reg [3:0] count);\n"
        "always @(posedge clk) if (reset) count <= 0; else count <= count + 1;\n"
        "endmodule\n")
    (root / "rtl.pins").write_text(
        "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\n"
        "count[2] : 21\ncount[3] : 20\n")
    (root / "rtl.si").write_text(
        "ORDER: P1,P2,P20,P21,P22,P23;\nVECTORS:\n"
        "C1LLLL\nC0LLLH\nC0LLHL\nC0LLHH\nC0LHLL\n")
    run("cupl", "-ja", "--top", "counter", "g22v10", "rtl.v")
    assert (root / "rtl.jed").is_file() and (root / "rtl.rtlmap").is_file()
    run("csim", "-fl", "g22v10", "rtl")
    # VHDL synthesis must likewise use the installed compiler and portable
    # standard libraries rather than a developer's GHDL installation.
    ghdl = package / "share/fusecraft/ghdl"
    assert (ghdl / "sources/ghdl-6.1.0-sources.tar.gz").is_file()
    assert (ghdl / "sources/LICENSES.txt").is_file()
    (root / "vhdl.vhd").write_text(
        "library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;\n"
        "entity counter is port(clk,reset:in std_logic; count:out unsigned(3 downto 0)); end;\n"
        "architecture rtl of counter is signal q:unsigned(3 downto 0); begin\n"
        "count<=q; process(clk) begin if rising_edge(clk) then\n"
        "if reset='1' then q<=(others=>'0'); else q<=q+1; end if;\n"
        "end if; end process; end;\n")
    (root / "vhdl.pins").write_text((root / "rtl.pins").read_text())
    (root / "vhdl.si").write_text((root / "rtl.si").read_text())
    run("cupl", "-ja", "--top", "counter", "g22v10", "vhdl.vhd")
    assert (root / "vhdl.jed").is_file() and (root / "vhdl.rtlmap").is_file()
    run("csim", "-l", "vhdl")
    run("csim", "-fl", "g22v10", "vhdl")
    # Exercise the compiler's launch of a sibling ATF150x fitter too.
    for part, pins in (("1502", 44), ("1504", 44), ("1508", 84)):
        (root / "test.pld").write_text(
            f"Name test;\nDevice f{part}plcc{pins};\n"
            "PIN 2 = A;\nPIN 4 = Y;\nY = A;\n")
        (root / "test.jed").unlink()
        result = run("cupl", "-jx", "test.pld")
        assert b"Design fits successfully" in result.stdout
        assert (root / "test.jed").stat().st_size > 0
print("Packaged CLI tools, fitters and Qt applications passed")
