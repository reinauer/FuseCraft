// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import {
  parseTimingReport,
  signalMatches,
} from "../src/webcupl/frontend/src/timing.ts";

const atf = `\n** Path Delays **\n
Timing model : ATF1504AS(L), speed grade -10 (the fastest; -str tPD N selects grade -N)
Technology   : AS (5 V) assumed; the legacy mode cannot tell an ASV part.
Output buffer: VCCIO 5.0 V
The delays follow the internal timing model of the data sheet: worst-case
estimates in ns, summed along the paths of the fitted design.

Outputs
Pin  Output Type Slew tPD from tCO clock tAO from tOE tOD OE
16   y      comb fast 12.5 a - - - - 7.0 6.0 PT enable
17   q      D    slow - - 10.0+ clk 11.0~ rst - - on

Registers
MC   Register Type Clock Kind tSU tH data
5    q        D    clk   global 3.5 0.0 a
6    buried   T    -     -      -   -   -

Clock frequency
clk (global and PT): register to register 12.0 ns, minimum clock period 15.0 ns, fMAX 66.7 MHz

+ : slow-slew delay unavailable; the actual delay is longer.
Creating pla file design.pla
`;
test("ATF report retains endpoints, zero hold, estimate markers and clock limits", () => {
  const report = parseTimingReport("design.fit", atf.replaceAll("\n", "\r\n"));
  assert.equal(report.device, "ATF1504AS(L)");
  assert.equal(report.grade, "-10");
  assert.equal(report.paths.length, 5);
  assert.deepEqual(report.paths[0].signals, ["a", "y"]);
  assert.equal(report.paths[0].pin, "16");
  assert.equal(report.paths[0].delay.value, 12.5);
  assert.equal(report.paths[3].delay.text, "10.0+");
  assert.equal(report.paths[4].delay.text, "11.0~");
  assert.equal(report.registers[0].hold.value, 0);
  assert.equal(report.registers[0].data, "a");
  assert.equal(report.registers[1].hold.value, null);
  assert.equal(report.clocks[0].period.value, 15);
  assert.equal(report.clocks[0].frequency.value, 66.7);
  assert.ok(
    report.notes.some((note) => note.includes("actual delay is longer")),
  );
  assert.ok(!report.notes.some((note) => note.includes("Creating pla")));
});
test("ispMACH 4000 reports keep the Path column out of the delays", () => {
  const report = parseTimingReport(
    "t.fit",
    `Design t fitted to lc4032v-tq48 (LC4032V-T48)

** Path Delays **

Timing model : LC4032V, speed grade -5 (5 ns)

Outputs
Pin   Output          Type Slew Path      tPD from               tCO clock               tR from               tOE    tOD OE
3     q               D    fast direct      - -                 3.35 clk                  - -                    -      - on
44    t               C    fast ORP      5.45 a                    - -                    - -                 9.00   9.00 global

Registers
MC    Register        Type Clock           Kind       tSU    tH data             tSU CE  tH CE
A6    q               D    clk             block     3.00  0.00 d                     -      -
`,
  );
  assert.equal(report.device, "LC4032V");
  assert.equal(report.grade, "-5");
  assert.ok(!report.notes.some((note) => note.includes("Unrecognized")));
  const delays = report.paths.map((path) => [path.kind, path.from, path.to, path.delay.value]);
  assert.deepEqual(delays.slice(0, 2), [
    ["tCO", "clk", "q", 3.35],
    ["tPD", "a", "t", 5.45],
  ]);
  assert.equal(report.registers.length, 1);
  assert.equal(report.registers[0].setup.value, 3);
});
test("unavailable timing data has no fabricated limits", () => {
  const report = parseTimingReport(
    "missing.fit",
    "** Path Delays **\n\nTiming data for ATF1508BE is not available yet.",
  );
  assert.equal(report.device, "ATF1508BE");
  assert.equal(report.grade, "");
  assert.equal(
    report.paths.length + report.registers.length + report.clocks.length,
    0,
  );
  assert.match(report.notes.join(" "), /not available/);
  assert.equal(
    parseTimingReport("plain.fit", "Design fits successfully").format,
    "unknown",
  );
});
test("MACH reports retain min/max pass counts without inventing time or endpoints", () => {
  const report = parseTimingReport(
    "design.TAL",
    `* TIMING ANALYSIS *
Timing Analysis KEY:
One unit of delay time is equivalent to one pass
through the Central Switch Matrix.
                    TSU       TCO       TPD       TCR
                  #passes   #passes   #passes   #passes
SIGNAL NAME       min  max  min  max  min  max  min  max
               q   1    3    0    0   ..   ..    1    2
               y  ..   ..   ..   ..    1    2   ..   ..
`,
  );
  assert.equal(report.paths.length, 4);
  assert.equal(report.paths[0].unit, "passes");
  assert.equal(report.paths[0].minimum.value, 1);
  assert.equal(report.paths[0].delay.value, 3);
  assert.equal(report.paths[1].delay.value, 0);
  assert.equal(report.paths[0].from, "");
  assert.equal(report.clocks.length, 0);
});
test("MACH5 levels and indeterminate paths stay structural", () => {
  const report = parseTimingReport(
    "design.tal",
    "* TIMING ANALYSIS *\nTiming Analysis KEY:\nSIGNAL NAME       BLOCK  #levels\nDesign contains recursive combinatorial paths of indeterminate timing.",
  );
  assert.equal(report.paths.length, 0);
  assert.match(report.conditions[0], /levels/);
  assert.match(report.notes.join(" "), /indeterminate/);
});
test("cross-selection handles polarity and qualified waveform names", () => {
  assert.ok(signalMatches("!q", ["Q"]));
  assert.ok(signalMatches("tb.dut.q", ["q"]));
  assert.ok(!signalMatches("q1", ["q"]));
});

test("XC9500XL reports retain CE limits, macrocell names and derived-clock endpoints", () => {
  const report = parseTimingReport(
    "xc95.fit",
    `xc95fit fit report
Design: xc95.tt2
Device: XC9536XL-PC44

** Path Delays **

Timing model : XC9536XL, speed grade -5
Grades       : -5 -7 -10
Output buffer: fast slew 1.5, slow slew 3.5 ns

Outputs
Pin Output Type Slew tPD from tCO clock tAO from tOE tOD OE
19 q D fast - - 7.0 clk - - 5.0 5.0 PT

Registers
MC Register Type Clock Kind tSU tH data tSU CE tH CE
FB1_1 q D clk global 2.5 0.0 a 4.5 1.0
FB1_2 r D q derived 3.0 1.5 a - -

Clock frequency
clk (global, 2 registers): register to register 9.0 ns (q to r), minimum clock period 9.0 ns, fMAX 111.1 MHz
other (PT, 1 registers): minimum clock period 5.0 ns, fMAX 200.0 MHz

Derived clocks
q (derived, 2 registers): register to register 8.0 ns (r to s), minimum clock period 8.0 ns, fMAX 125.0 MHz
`,
  );
  assert.equal(report.format, "xc9500xl");
  assert.equal(report.registers[0].location, "FB1_1");
  assert.equal(report.registers[0].ceSetup.value, 4.5);
  assert.equal(report.registers[0].ceHold.value, 1);
  assert.equal(report.registers[1].ceSetup.value, null);
  assert.equal(report.paths[1].from, "-");
  assert.equal(report.clocks.length, 3);
  assert.equal(report.clocks[0].from, "q");
  assert.equal(report.clocks[0].to, "r");
  assert.equal(report.clocks[1].path.value, null);
  assert.equal(report.clocks[1].frequency.value, 200);
  assert.equal(report.clocks[2].from, "r");
  assert.equal(report.clocks[2].to, "s");
});
