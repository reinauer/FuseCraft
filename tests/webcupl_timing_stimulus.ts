// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import { readFileSync } from "node:fs";
import {
  addLc4kPreload,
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
  assert.ok(result.verilog.includes("__fusecraft_drive_0 = 1'b1;"));
  assert.ok(result.verilog.includes("__fusecraft_drive_2 = 1'bz;"));
  assert.ok(result.verilog.includes("#25000;"));
  assert.ok(result.verilog.includes("#50000;"));
  assert.ok(result.verilog.includes("$dumpvars(0, __fusecraft_dut);"));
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
  assert.ok(result.verilog.includes("__fusecraft_drive_0 = 1'b0;"));
  assert.ok(result.verilog.includes("__fusecraft_drive_1 = 1'b0;"));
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

test("XC9500XL and XC9500 rerun retains the report package and forces SDF over a design OFF property", () => {
  assert.deepEqual(
    timingFitterCommand(
      "xc95fit fit report\n\nDesign:  two words.tt2\nDevice:  XC9572XL-10-VQ44\n",
    ),
    {
      tool: "xc95fit",
      args: [
        "two words.tt2",
        "-p",
        "XC9572XL-10-VQ44",
        "-str",
        "Verilog_sim",
        "sdf",
        "-str",
        "timing_report",
        "ON",
      ],
    },
  );
  assert.throws(() =>
    timingFitterCommand(
      "xc95fit fit report\nDesign: design.jed\nDevice: XC9572XL-PC44",
    ),
  );
  assert.deepEqual(
    timingFitterCommand(
      "xc95fit fit report\nDesign: design.pla\nDevice: xc9572-pc84",
    ).args.slice(0, 3),
    ["design.pla", "-p", "xc9572-pc84"],
  );
  assert.throws(() =>
    timingFitterCommand(
      "xc95fit fit report\nDesign: design.tt2\nDevice: XC2C64A-VQ44",
    ),
  );
});

test("ispMACH 4000 rerun fits the PLA with the timing options cupl passes", () => {
  const report = "Design two fitted to la4064v-tq100 (LA4064V-T100)\n\nMacrocells 1 of 64\n";
  assert.deepEqual(
    timingFitterCommand(report, {
      path: "-two.pla",
      text:
        "#$ PROPERTY lattice TPD = 5;\r\n#$ PROPERTY lattice fmax_target = 200 ;\r\n" +
        "#$ PROPERTY lattice TIMER_DIV = 128;\r\n#$ PROPERTY lattice Verilog_sim = off;\r\n" +
        "#$ PROPERTY atmel tPD = 9;\r\n.i 2\r\n",
    }),
    {
      tool: "machfitr",
      args: [
        "./-two.pla",
        "-str",
        "tPD",
        "5",
        "-str",
        "fmax_target",
        "200",
        "-str",
        "Verilog_sim",
        "sdf",
        "-str",
        "timing_report",
        "ON",
      ],
    },
  );
  assert.throws(() => timingFitterCommand(report));
  assert.throws(() => timingFitterCommand(report, { path: "two.tt2", text: ".i 2" }));
  assert.throws(() =>
    timingFitterCommand("Design two fitted to mach445-12jc", { path: "two.pla", text: ".i 2" }),
  );
});

test("P vectors load mapped raw Q, release register pads and suppress clocks", () => {
  const fitted = parseTimingNetlist(
    "// FUSECRAFT_PRELOAD 19 q\nmodule gate(a,clk,q); input a; input clk; inout q; endmodule",
  );
  const made = makeTimingStimulus(
    "ORDER: !a,clk,!q;\nVECTORS:\n0P1\n1PN\n1CL\n",
    "",
    fitted,
    1000,
  );
  assert.equal(made.durationPs, 3000n);
  assert.equal(
    (made.verilog.match(/\.fusecraft\$preload_begin\(\)/g) || []).length,
    1,
  );
  assert.equal(
    (made.verilog.match(/\.fusecraft\$preload_end\(\)/g) || []).length,
    1,
  );
  const preload = made.verilog.slice(
    made.verilog.indexOf(".fusecraft$preload_begin"),
    made.verilog.indexOf(".fusecraft$preload_end"),
  );
  assert.match(preload, /fusecraft\$preload\(19, 1'b1\)/);
  assert.match(preload, /drive_0 = 1'b0/);
  assert.match(preload, /drive_2 = 1'bz/);
  assert.match(preload, /drive_1 = 1'bz/);
  assert.ok(!preload.includes("#250;"));
  assert.match(preload, /#1000;/);
});

test("preload releases mapped input pads and non-clock tokens", () => {
  const fitted = parseTimingNetlist(
    "// FUSECRAFT_PRELOAD 4 d\nmodule gate(d,clk,q); input d; input clk; output q; endmodule",
  );
  const made = makeTimingStimulus(
    "ORDER: !d,clk,q;\nVECTORS:\n00L\n1PL\n01L\n",
    "",
    fitted,
    1000,
  );
  const preload = made.verilog.slice(
    made.verilog.indexOf(".fusecraft$preload_begin"),
    made.verilog.indexOf(".fusecraft$preload_end"),
  );
  assert.match(preload, /fusecraft\$preload\(4, 1'b1\)/);
  assert.match(preload, /drive_0 = 1'bz/);
  assert.match(preload, /drive_1 = 1'bz/);
});
test("preload accepts only emitted mappings and rejects ambiguous aliases", () => {
  const fitted = parseTimingNetlist(
    "// FUSECRAFT_PRELOAD 19 q\n// FUSECRAFT_PRELOAD 19 q_alias\nmodule gate(a,clk,q); input a; input clk; inout q; endmodule",
  );
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,clk,q,node;\nVECTORS:\n0P11\n", "", fitted),
  );
  assert.throws(() =>
    makeTimingStimulus("ORDER: a,clk,q,q_alias;\nVECTORS:\n0P10\n", "", fitted),
  );
  assert.throws(() =>
    parseTimingNetlist(
      "// FUSECRAFT_PRELOAD 19 q\n// FUSECRAFT_PRELOAD 20 q\nmodule gate(q); output q; endmodule",
    ),
  );
  const unknown = makeTimingStimulus(
    "ORDER: a,clk,q;\nVECTORS:\n0PX\n",
    "",
    fitted,
  );
  assert.match(unknown.verilog, /fusecraft\$preload\(19, 1'bx\)/);
});

test("preload task arguments are not mistaken for module ports", () => {
  const fitted = parseTimingNetlist(
    "// FUSECRAFT_PRELOAD 19 q\nmodule gate(a,q); input a; output q;\n task fusecraft$preload; input integer pin; input value; begin end endtask\nendmodule",
  );
  assert.deepEqual(
    fitted.ports.map((port) => port.name),
    ["a", "q"],
  );
  assert.deepEqual(fitted.preload, [{ key: 19, name: "q" }]);
});

test("escaped keyword ports remain declarations before preload tasks", () => {
  const fitted = parseTimingNetlist(
    "// FUSECRAFT_REGISTER MC2$reg task\nmodule gate(\\task ,\\function );\ninput \\task ;\noutput \\function ;\n task fusecraft$preload; input integer pin; input value; begin end endtask\nendmodule",
  );
  assert.deepEqual(fitted.ports, [
    { name: "task", direction: "input" },
    { name: "function", direction: "output" },
  ]);
  assert.deepEqual(fitted.registers, [{ instance: "MC2$reg", name: "task" }]);
});

test("physical ORDER names resolve to generated netlist symbols without editing vectors", () => {
  const vectors = "ORDER: P1,P2,P23;\nVECTORS:\nC1*\nC0*\n";
  const source = "Device g22v10; Pin 1 = vclk; Pin 2 = va; Pin 23 = vq;";
  const netlist = parseTimingNetlist(
    "module part(vclk,va,vq); input vclk; input va; output vq; endmodule",
  );
  const result = makeTimingStimulus(vectors, source, netlist);
  assert.match(result.verilog, /vclk/);
  assert.doesNotMatch(result.verilog, /\\P1/);
  assert.equal(vectors, "ORDER: P1,P2,P23;\nVECTORS:\nC1*\nC0*\n");
});

test("ispMACH 4000 netlists gain preload tasks for the storage that drives pins", () => {
  // A Windows checkout may turn the fixtures' line ends into CRLF.
  const read = (name: string) =>
    readFileSync(new URL(`timing/${name}`, import.meta.url), "utf8").replace(
      /\r\n/g,
      "\n",
    );
  const fitted = read("lc4k_preload.vo");
  // The desktop runner (timing_simulation_test) expects the same text.
  const preloaded = addLc4kPreload(fitted);
  assert.equal(preloaded, read("lc4k_preload_expected.vo"));
  assert.equal(addLc4kPreload(preloaded), preloaded);
  const other = "module gate(a,q); input a; output q;\n    atf150x_dff r (.d(a), .q(q));\nendmodule\n";
  assert.equal(addLc4kPreload(other), other);
  const parsed = parseTimingNetlist(preloaded);
  assert.deepEqual(parsed.preload, [
    { key: 14, name: "q" },
    { key: 15, name: "l" },
  ]);
  assert.deepEqual(parsed.registers, [
    { instance: "A13$reg", name: "q" },
    { instance: "A14$latch", name: "l" },
  ]);
  assert.deepEqual(
    parsed.ports.map((port) => port.name),
    ["a", "q", "l", "y", "clk"],
  );
  const result = makeTimingStimulus(
    "ORDER: clk,a,q,l,y;\nVECTORS:\n0P10*\nC0HL*\n",
    "Pin 43 = clk; Pin 2 = a; Pin 14 = q; Pin 15 = l; Pin 16 = y;",
    parsed,
  );
  assert.match(result.verilog, /\.fusecraft\$preload\(14, 1'b1\);/);
  assert.match(result.verilog, /\.fusecraft\$preload\(15, 1'b0\);/);
  // Without storage at a pin there is nothing to preload.
  assert.throws(
    () =>
      makeTimingStimulus(
        "ORDER: clk,a,y;\nVECTORS:\n0P1\n",
        "Pin 43 = clk; Pin 2 = a; Pin 16 = y;",
        parseTimingNetlist(
          addLc4kPreload(fitted.replace(/P1[45]\$obuf.*\n/g, "")),
        ),
      ),
    /no register preload mappings/,
  );
});
