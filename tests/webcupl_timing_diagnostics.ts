// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import { timingDiagnostics } from "../src/webcupl/frontend/src/timing_diagnostics.ts";
const vectors = "ORDER: a,q;\nVECTORS:\n0L\n$REPEAT 2;\n1H\n";
test("cell timing checks identify time, required interval, pin and repeated SI row", () => {
  const output =
    "normal output\nFUSECRAFT_TIMING_VIOLATION\t1500\tfusecraft_tb.__fusecraft_dut.FB1_1$ff\tsetup\td\t1000\t500\nFUSECRAFT_TIMING_VIOLATION\t2500\tfusecraft_tb.__fusecraft_dut.MC2$ff\thold\tce\t700\t250\n";
  const parsed = timingDiagnostics(output, "part.si", vectors, "", 1000);
  assert.equal(parsed.length, 2);
  assert.equal(parsed[0].line, 5);
  assert.equal(parsed[0].vector, 2);
  assert.equal(parsed[1].line, 5);
  assert.equal(parsed[1].vector, 3);
  assert.equal(parsed[0].code, "timing-setup");
  assert.match(
    parsed[0].message,
    /1500 ps.*FB1_1\$ff.*required 1000 ps, observed 500 ps/,
  );
  assert.equal(parsed[1].severity, "Error");
  assert.equal(parsed[1].file, "part.si");
});
test("malformed records fail explicitly while unrelated messages remain output", () => {
  assert.deepEqual(
    timingDiagnostics("WARNING: other message", "part.si", vectors, "", 1000),
    [],
  );
  assert.throws(() =>
    timingDiagnostics(
      "FUSECRAFT_TIMING_VIOLATION\tbad",
      "part.si",
      vectors,
      "",
      1000,
    ),
  );
});
test("many violations keep bounded diagnostics and report the omitted count", () => {
  const record = "FUSECRAFT_TIMING_VIOLATION\t1500\tdut.ff\thold\td\t1000\t500\n";
  const parsed = timingDiagnostics(
    record.repeat(10003),
    "part.si",
    vectors,
    "",
    1000,
  );
  assert.equal(parsed.length, 10001);
  assert.equal(parsed[9999].code, "timing-hold");
  assert.equal(parsed[10000].code, "timing-limit");
  assert.match(parsed[10000].message, /3 additional.*recording is retained/);
});

test("register metadata identifies the source signal without dropping the cell path", () => {
  const record =
    "FUSECRAFT_TIMING_VIOLATION\t1500\tdut.FB1_1$reg.checked.timing_checks\tsetup\td\t1000\t500\n";
  const parsed = timingDiagnostics(record, "part.si", vectors, "", 1000, [
    { instance: "FB1_1$reg", name: "q" },
  ]);
  assert.match(
    parsed[0].message,
    /in q \(dut\.FB1_1\$reg\.checked\.timing_checks\)/,
  );
});
