// SPDX-License-Identifier: BSD-2-Clause
import test from 'node:test';
import assert from 'node:assert/strict';
import { parseVcd, valueAt, displayValue, formatTime, timeToPixel, pixelToTime } from '../src/webcupl/frontend/src/vcd.ts';
const header = `$timescale 10 ps $end
$scope module tb $end
$var wire 1 ! clk $end
$scope module dut $end
$var reg 4 # data [3:0] $end
$var wire 4 # alias [3:0] $end
$var real 1 r voltage $end
$upscope $end
$upscope $end
$enddefinitions $end
`;
test('hierarchy, aliases, unknowns, high impedance and real values', () => {
  const document = parseVcd('test.vcd', header + '$dumpvars 0! bx # r1.25 r $end #20 1! b10 # #40 bz #');
  assert.equal(document.signals[1].name, 'tb.dut.data');
  assert.equal(document.signals[1].trace, document.signals[2].trace);
  assert.equal(valueAt(document.signals[1].trace, 10n), 'xxxx');
  assert.equal(valueAt(document.signals[1].trace, 20n), '0010');
  assert.equal(valueAt(document.signals[1].trace, 40n), 'zzzz');
  assert.equal(valueAt(document.signals[3].trace, 40n), '1.25');
  assert.equal(formatTime(document, 40n), '400 ps');
  assert.equal(displayValue(document.signals[1].trace, '0010', 'hex'), '0x2');
});
test('timestamps and pixel transforms retain ticks beyond Number precision', () => {
  const start = 9007199254740992n;
  const document = parseVcd('long.vcd', header + `#${start} 0! #${start + 1n} 1! #${start + 2n} 0!`);
  assert.equal(document.signals[0].trace.events[1].time, start + 1n);
  assert.equal(valueAt(document.signals[0].trace, start + 1n), '1');
  assert.equal(timeToPixel(start + 1n, start, 2n, 800), 400);
  assert.equal(pixelToTime(400, start, 2n, 800), start + 1n);
});
test('last same-time value wins and missing timescale stays ticks', () => {
  const document = parseVcd('delta.vcd', header.replace('$timescale 10 ps $end', '') + '#0 0! 1! #9 1!');
  assert.deepEqual(document.signals[0].trace.events, [{ time: 0n, value: '1' }]);
  assert.equal(document.end, 9n);
  assert.equal(document.unit, 'ticks');
  assert.ok(document.notes.length);
});
test('malformed recordings are rejected without partially accepting values', () => {
  for (const changes of ['#10 1! #9 0!', '#18446744073709551616 0!', '#bad', 'b11111 #', 'rNaN r', '0missing', '$unknown']) {
    assert.throws(() => parseVcd('bad.vcd', header + changes));
  }
  assert.throws(() => parseVcd('bad.vcd', header.replace('wire 4 # alias', 'wire 3 # alias')));
  assert.throws(() => parseVcd('bad.vcd', '$scope module missing $end'));
  assert.throws(() => parseVcd('bad.vcd', header.replace('10 ps', '7 ps')));
});
