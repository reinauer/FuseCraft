#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check setup/hold diagnostics and preload on all timing storage cells.

Usage: timing_cells.py IVERILOG VVP
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CELLS = [ROOT / "src/fit150x/atf150x_cells.v",
         ROOT / "src/xc95fit/xc95xl_cells.v"]


def run_case(work, cell, body, expected, checks=True):
    latch = cell.endswith("latch")
    port = "t" if cell.endswith("tff") else "d"
    clock = "g" if latch else "clk"
    # Invert the stimulus for a latch, whose closing edge is falling.
    clock_expr = "~clk" if latch else "clk"
    source = f"""`timescale 1ps/1ps
module tb;
reg d, clk, ce, ar, ap;
wire q;
{cell} #(.TIMING_CHECKS(1), .SETUP_PS(2000), .HOLD_PS(1000),
    .CE_SETUP_PS(2000), .CE_HOLD_PS(1000)) dut
    (.{port}(d), .{clock}({clock_expr}), .ce(ce), .ar(ar), .ap(ap), .q(q));
initial begin
    $dumpfile("recording.vcd"); $dumpvars(0, tb);
    #0; d=0; clk=0; ce=1; ar=0; ap=0;
    #0;
    {body}
    #10000; $display("COMPLETE"); $finish;
end
endmodule
"""
    (work / "tb.v").write_text(source)
    args = [sys.argv[1], "-g2012", "-I", str(ROOT / "src/shared"),
            "-s", "tb", "-o", "model.vvp"]
    if checks:
        args.append("-DFUSECRAFT_TIMING_CHECKS")
    args += ["tb.v", *(str(p) for p in CELLS)]
    result = subprocess.run(args, cwd=work, text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([sys.argv[2], "model.vvp"], cwd=work,
                            text=True, capture_output=True)
    assert result.returncode == 0 and "COMPLETE" in result.stdout, result.stdout + result.stderr
    assert "BAD_STATE" not in result.stdout, result.stdout
    got = []
    for line in result.stdout.splitlines():
        if not line.startswith("FUSECRAFT_TIMING_VIOLATION\t"):
            continue
        _, stamp, instance, kind, signal, required, observed = line.split("\t")
        assert instance == "tb.dut.checked.timing_checks", instance
        got.append((int(stamp), kind, signal, int(required), int(observed)))
    want = [(time, kind, port if signal == "data" else signal, required, observed)
            for time, kind, signal, required, observed in expected]
    assert sorted(got) == sorted(want), (cell, body, got, want, result.stdout)
    vcd = (work / "recording.vcd").read_text()
    assert "$enddefinitions" in vcd and "#" in vcd, vcd


def check_input_termination(work):
    source = """`timescale 1ps/1ps
module tb;
reg pad;
wire a0,a1,a2,a3,x0,x1;
atf150x_ibuf #(.TERM(0)) floating (.pad(pad),.o(a0));
atf150x_ibuf #(.TERM(1)) pull_up (.pad(pad),.o(a1));
atf150x_ibuf #(.TERM(2)) pull_down (.pad(pad),.o(a2));
atf150x_ibuf #(.TERM(3)) keeper (.pad(pad),.o(a3));
xc95xl_ibuf #(.KEEPER(0)) xc_floating (.pad(pad),.o(x0));
xc95xl_ibuf #(.KEEPER(1)) xc_keeper (.pad(pad),.o(x1));
task check; input [5:0] expected; begin
    if ({a0,a1,a2,a3,x0,x1} !== expected)
        $display("BAD_STATE input %b",{a0,a1,a2,a3,x0,x1});
end endtask
initial begin
    pad=1'bz; #1; check(6'bx10xxx);
    pad=1; #1; check(6'b111111);
    pad=1'bz; #1; check(6'bx101x1);
    pad=1'bx; #1; check(6'bxxxxxx);
    pad=1'bz; #1; check(6'bx101x1);
    pad=0; #1; check(6'b000000);
    pad=1'bz; #1; check(6'bx100x0);
    $display("COMPLETE"); $finish;
end
endmodule
"""
    (work / "tb.v").write_text(source)
    result = subprocess.run([sys.argv[1], "-g2012", "-s", "tb", "-o", "model.vvp",
                             "tb.v", *(str(p) for p in CELLS)], cwd=work,
                            text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([sys.argv[2], "model.vvp"], cwd=work,
                            text=True, capture_output=True)
    assert result.returncode == 0 and "COMPLETE" in result.stdout, result.stdout + result.stderr
    assert "BAD_STATE" not in result.stdout, result.stdout


def main():
    count = 0
    with tempfile.TemporaryDirectory(prefix="fusecraft-cell-checks-") as temp:
        work = Path(temp)
        for cell in ("atf150x_dff", "atf150x_tff", "atf150x_latch",
                     "xc95xl_dff", "xc95xl_tff"):
            cases = [
                ("#10000; d=1; #1999; clk=1;",
                 [(11999, "setup", "data", 2000, 1999)]),
                ("#10000; clk=1; #999; d=1;",
                 [(10999, "hold", "data", 1000, 999)]),
                ("#8000; d=1; #2000; clk=1; #1000; d=0;", []),
                ("ce=0; #8500; ce=1; #1500; clk=1;",
                 [(10000, "setup", "ce", 2000, 1500)]),
                ("#10000; clk=1; #500; ce=0;",
                 [(10500, "hold", "ce", 1000, 500)]),
                ("ce=0; #9999; d=1; #1; clk=1; #1; d=0;", []),
                ("ar=1; #9999; d=1; #1; clk=1; #1; d=0; ce=0;", []),
                ("#10000; d=1; clk=1;",
                 [(10000, "setup", "data", 2000, 0),
                  (10000, "hold", "data", 1000, 0)]),
                ("#10000; clk=1; #0; d=1;",
                 [(10000, "setup", "data", 2000, 0),
                  (10000, "hold", "data", 1000, 0)]),
                ("#5000000000; d=1; #1500; clk=1;",
                 [(5000001500, "setup", "data", 2000, 1500)]),
                ("#9007199254740992; d=1; #1999; clk=1;",
                 [(9007199254742991, "setup", "data", 2000, 1999)]),
                ("#8000; dut.preload_begin; dut.preload(1'b1); "
                 "#1000; clk=1; #500; d=1; #500; ar=1; "
                 "#2000; if(q!==1'b1) $display(\"BAD_STATE preload reset\"); "
                 "ar=0; d=0; #1000; dut.preload_end; #1000; "
                 "if(q!==1'b1) $display(\"BAD_STATE preload clock\");", []),
                ("#8000; dut.preload_begin; dut.preload(1'b1); clk=1'bz; "
                 "#1000; dut.preload_end; #1000; clk=1; #1000; "
                 "if(q!==1'b1) $display(\"BAD_STATE unknown preload clock\");", []),
                ("#8000; dut.preload_begin; dut.preload(1'bx); "
                 "#1000; clk=1; #1000; if(q!==1'bx) $display(\"BAD_STATE X preload\");", []),
            ]
            for body, expected in cases:
                run_case(work, cell, body, expected)
                count += 1
            run_case(work, cell, "#10000; d=1; clk=1;", [], checks=False)
            count += 1
        check_input_termination(work)
    print(f"PASS: {count} storage timing/preload scenarios")
    print("PASS: input keepers, pull-ups, pull-downs and floating/unknown levels")


if __name__ == "__main__":
    main()
