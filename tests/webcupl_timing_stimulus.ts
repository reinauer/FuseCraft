// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import {
  parseTimingNetlist,
  makeTimingStimulus,
  timingFitterCommand,
} from "../src/webcupl/frontend/src/timing_stimulus.ts";
const netlist = parseTimingNetlist(
  "module gate (a,clk,io,q); input a; input clk; inout io; output q; endmodule",
);
test("stimulus uses physical levels, quarter-period clocks and released inouts", () => {
  const result = makeTimingStimulus(
    "ORDER: !a,!clk,io,q;\nVECTORS:\n0CXH\n1K1L\n",
    "Pin 1=!a;",
    netlist,
    100000,
    "gate.timing.vcd",
  );
  assert.equal(result.durationPs, 200000n);
  assert.ok(result.verilog.includes("__lincupl_drive_0 = 1'b1;"));
  assert.ok(result.verilog.includes("__lincupl_drive_2 = 1'bz;"));
  assert.ok(result.verilog.includes("#25000;"));
  assert.ok(result.verilog.includes("#50000;"));
  assert.ok(result.verilog.includes("$dumpvars(0, __lincupl_dut);"));
  assert.ok(!result.verilog.includes("drive_3"));
  assert.equal(result.notes.length, 2);
});
test("FIELD member polarity XORs with ORDER polarity and repeats retain duration", () => {
  const nets = parseTimingNetlist(
    "module gate (a,b,q); input a; input b; output q; endmodule",
  );
  const result = makeTimingStimulus(
    "ORDER: !f,q;\nVECTORS:\n$REPEAT 2;\n'1'H\n",
    "field f = [!a,b];",
    nets,
    1000,
  );
  assert.equal(result.durationPs, 2000n);
  assert.ok(result.verilog.includes("__lincupl_drive_0 = 1'b0;"));
  assert.ok(result.verilog.includes("__lincupl_drive_1 = 1'b0;"));
  assert.ok(result.verilog.includes("repeat (2)"));
});
test("unsupported stimulus fails before execution", () => {
  for (const states of ["0CPH", "0C01", "HCLH", "0CNR"]) {
    assert.throws(() =>
      makeTimingStimulus(
        "ORDER: a,clk,io,q;\nVECTORS:\n" + states + "\n",
        "",
        netlist,
        100001,
      ),
    );
  }
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,clk,io,q;\nVECTORS:\n0CPH\n", "", netlist),
  );
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,clk,io,q;\nVECTORS:\n0C01\n", "", netlist),
  );
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,io,q;\nVECTORS:\n00L\n", "", netlist),
  );
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,clk,io,q;\nVECTORS:\nHCLH\n", "", netlist),
  );
});
test("fitter invocation retains quoting and strategy choices", () => {
  assert.deepEqual(
    timingFitterCommand(
      'header\nfit1504 -i "two words.tt2" -CUPL -dev P1504C44 -JTAG OFF\n',
    ),
    {
      tool: "fit1504",
      args: [
        "-i",
        "two words.tt2",
        "-CUPL",
        "-dev",
        "P1504C44",
        "-JTAG",
        "OFF",
        "-str",
        "timing_netlist",
        "ON",
        "-str",
        "timing_report",
        "ON",
      ],
    },
  );
  assert.throws(() => timingFitterCommand("machfitr design"));
  assert.throws(() =>
    parseTimingNetlist("module gate(a); input [3:0] a; endmodule"),
  );
});
