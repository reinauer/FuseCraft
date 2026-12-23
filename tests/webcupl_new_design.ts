// SPDX-License-Identifier: BSD-2-Clause
// The specs FuseCraft Web's New Project and New Simulation wizards hand native
// cupl, and what they read back from it.
//   node --experimental-strip-types tests/webcupl_new_design.ts build/bin
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { join, resolve } from "node:path";
import test from "node:test";
import {
  designSpec,
  headerDefaults,
  looksLikeClock,
  numberRows,
  parseSimulationSpec,
  rtlProblem,
  rtlProject,
  simulationInput,
  simulationSpec,
  specPinNumbers,
  syncPinRows,
  today,
  type PinRow,
} from "../src/webcupl/frontend/src/new_design.ts";

const bin = resolve(process.argv[2] || "build/bin");
const cupl = join(bin, process.platform === "win32" ? "cupl.exe" : "cupl");
const run = (args: string[], input: string) =>
  execFileSync(cupl, args, { input, encoding: "utf8", stdio: ["pipe", "pipe", "pipe"] });
const cases = new URL("./new_simulation/", import.meta.url);

test("the dialog's defaults and rows", () => {
  assert.equal(today(new Date(2027, 0, 5)), "01/05/2027");
  assert.deepEqual(headerDefaults("", new Date(2026, 11, 22)), {
    name: "NewDesign",
    partno: "00",
    date: "12/22/2026",
    revision: "01",
    designer: "Engineer",
    company: "FuseCraft",
    assembly: "None",
    location: "None",
  });
  assert.equal(headerDefaults("Ada").designer, "Ada");
  const rows = syncPinRows([], { input: 2, output: 1, pinnode: 1 });
  assert.deepEqual(
    rows.map((row) => `${row.kind}:${row.name}`),
    ["input:in0", "input:in1", "output:out0", "pinnode:node0"],
  );
  // Rows keep their place and edits when the counts change.
  const edited = rows.map((row, i) => (i === 1 ? { ...row, name: "b", edited: true, number: "5" } : row));
  const more = syncPinRows(edited, { input: 3, output: 0, pinnode: 1 });
  assert.deepEqual(
    more.map((row) => row.name),
    ["in0", "b", "in2", "node0"],
  );
  assert.equal(more[1].number, "5");
});

test("the spec numbers the pins as native cupl does", () => {
  let rows: PinRow[] = syncPinRows([], { input: 3, output: 2, pinnode: 1 });
  rows[1] = { ...rows[1], number: "4", edited: true };
  rows[2] = { ...rows[2], name: "clk", comment: "Clock; rising edge" };
  rows[3] = { ...rows[3], activeLow: true };
  rows[5] = { ...rows[5], number: "25" };
  const header = { ...headerDefaults("Ada Lovelace", new Date(2026, 11, 22)), name: "Gate\nTwo" };
  const spec = designSpec({ header, device: "g22v10", language: "cupl", rows });
  assert.equal(
    spec,
    "name=Gate Two\npartno=00\ndate=12/22/2026\nrevision=01\ndesigner=Ada Lovelace\n" +
      "company=FuseCraft\nassembly=None\nlocation=None\ndevice=g22v10\nlanguage=cupl\n" +
      "input=*;in0;0;\ninput=4;in1;0;\ninput=*;clk;0;Clock; rising edge\n" +
      "output=*;out0;1;\noutput=*;out1;0;\npinnode=25;node0;0;\n",
  );
  const printed = run(["--new-design", "-", "--print", "spec"], spec);
  const numbers = specPinNumbers(printed);
  assert.equal(numbers.length, rows.length);
  assert.equal(numbers[1], "4");
  assert.equal(numbers[5], "25");
  assert.ok(numbers.every(Boolean), printed);
  rows = numberRows(rows, numbers);
  assert.deepEqual(rows.map((row) => row.number), numbers);
  assert.equal(numberRows(rows, numbers), rows, "unchanged numbers keep the rows");
  // Numbered rows still go to the generator as "*": the same spec.
  assert.equal(designSpec({ header, device: "g22v10", language: "cupl", rows }), spec);
  assert.throws(
    () => designSpec({ header, device: "g22v10", language: "cupl", rows: [{ ...rows[0], name: "a;b" }] }),
    /Remove the ";"/,
  );
});

test("Verilog and VHDL settings follow the IDE", () => {
  const verilog = JSON.parse(rtlProject("logic/gate.sv", "gate", "g22v10"));
  assert.deepEqual(verilog, {
    top: "gate",
    device: "g22v10",
    sources: ["gate.sv"],
    pinFile: "gate.pins",
    includeDirectories: [],
    defines: {},
  });
  const vhdl = JSON.parse(rtlProject("gate.vhd", "gate", "g22v10"));
  assert.equal(vhdl.vhdlStandard, "08");
  assert.equal(vhdl.workLibrary, "work");
  assert.equal(rtlProblem("gate.v", "gate", "g22v10"), "");
  assert.match(rtlProblem("gate.vhd", "_gate", "g22v10"), /VHDL entity/);
  assert.match(rtlProblem("gate.v", "gate", "f1502 plcc"), /device/);
  const spec =
    "name=My Gate\ndevice=g22v10\nlanguage=vhdl\ninput=*;a;0;\noutput=*;q;0;\n";
  assert.equal(run(["--new-design", "-", "--print", "module"], spec), "My_Gate\n");
});

test("signal lines survive the trip through the wizard's table", () => {
  for (const name of ["quirks", "unicode", "counter"]) {
    const design = readFileSync(new URL(`${name}.pld`, cases));
    const printed = execFileSync(cupl, ["--new-simulation", "--from-pld", "-", "--print", "spec"], {
      input: design,
      encoding: "utf8",
    });
    const spec = parseSimulationSpec(printed);
    assert.ok(spec.signals.length > 0, name);
    assert.ok(spec.header[0].startsWith("name="), name);
    const again = simulationSpec(spec, 8);
    const golden = readFileSync(new URL(`${name}.si`, cases), "utf8").replaceAll("\r\n", "\n");
    assert.equal(run(["--new-simulation", "-"], again), golden, name);
  }
  // Names with the separators, edited in the table
  const spec = parseSimulationSpec("name=X\nvectors=2\nfile=x\nsignal=1;clk;0;clock;1\n");
  assert.deepEqual(spec.header, ["name=X"]);
  spec.signals.push({ include: true, name: "a;b\\c", pin: "", activeLow: true, role: "output" });
  const text = simulationSpec(spec, 2);
  assert.match(text, /^signal=;a\\;b\\\\c;1;output;1$/m);
  assert.deepEqual(parseSimulationSpec(text).signals[1].name, "a;b\\c");
  assert.match(run(["--new-simulation", "-"], text), /ORDER: clk, %2, !a;b\\c;/);
});

test("the wizard's clock guess and design text", () => {
  assert.ok(looksLikeClock("CLK", "7"));
  assert.ok(looksLikeClock("Clock", ""));
  assert.ok(looksLikeClock("ck_in", "1"));
  assert.ok(!looksLikeClock("ck_in", "2"));
  assert.deepEqual(simulationInput("logic/count.v").path, "logic/count.synth");
  assert.deepEqual(simulationInput("count.abl").path, "count.synth");
  assert.deepEqual(simulationInput("count.pds").path, "count.cupl");
  assert.deepEqual(simulationInput("count.pld"), { path: "count.pld", missing: "" });
  assert.match(simulationInput("count.pds").missing, /Compile the PALASM design first/);
});
