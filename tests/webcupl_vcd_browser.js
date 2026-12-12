// SPDX-License-Identifier: BSD-2-Clause
// Call after webcuplTimingBrowserCheck on its isolated fixture workspace.
async function webcuplVcdBrowserCheck(page) {
  const vcd = `$timescale 10 ps $end
$scope module tb $end
$var wire 1 ! a $end
$var wire 1 # y $end
$var wire 4 $ data [3:0] $end
$upscope $end
$enddefinitions $end
$dumpvars 0! 0# b0000 $ $end
#10 1! b0010 $
#15 1#
#30 0!
#35 0#
#50
`;
  const writes = [];
  const observe = (request) => { if (request.method() !== 'GET') writes.push(request.url()); };
  page.on('request', observe);
  try {
    await page.getByRole('tab', { name: /^Waveforms/ }).click();
    await page.getByLabel('Open VCD recording', { exact: true }).setInputFiles({ name: 'timing.vcd', mimeType: 'text/plain', buffer: Buffer.from(vcd) });
    await page.getByLabel('Cursor A tick', { exact: true }).fill('10');
    await page.getByLabel('Cursor B tick', { exact: true }).fill('15');
    if ((await page.getByLabel('Cursor difference', { exact: true }).innerText()) !== 'Δ 50 ps') throw new Error('Cursor delta is not in physical time');
    await page.getByRole('button', { name: 'Place cursor B', exact: true }).click();
    await page.getByLabel('Filter VCD signals', { exact: true }).fill('tb.y');
    if (!(await page.locator('.timed-signal').innerText()).includes('1')) throw new Error('Cursor value at delayed edge is wrong');
    await page.getByLabel('Filter VCD signals', { exact: true }).fill('');
    await page.getByLabel('Path signals', { exact: true }).check();
    if (await page.locator('.timed-signal').count() !== 2) throw new Error('Selected timing endpoints were not retained');
    await page.getByRole('button', { name: 'Zoom in in time', exact: true }).click();
    if (await page.getByLabel('Recording time position', { exact: true }).isDisabled()) throw new Error('Time pan is disabled after zoom');
    await page.getByRole('button', { name: 'Vector results', exact: true }).click();
    await page.getByText('2 vectors', { exact: true }).waitFor();
    await page.getByRole('button', { name: 'VCD recording', exact: true }).click();
    const large = 9007199254740993n;
    await page.getByLabel('Open VCD recording', { exact: true }).setInputFiles({ name: 'long.vcd', mimeType: 'text/plain', buffer: Buffer.from(vcd + `#${large} 1! #${large+1n} 0!`) });
    await page.getByLabel('Cursor A tick', { exact: true }).fill(String(large));
    await page.getByLabel('Cursor B tick', { exact: true }).fill(String(large + 1n));
    if ((await page.getByLabel('Cursor difference', { exact: true }).innerText()) !== 'Δ 10 ps') throw new Error('Large timestamp cursor precision was lost');
    if (writes.length) throw new Error('Opening a recording unexpectedly sent file data: ' + writes.join(', '));
    return { physicalTime: true, exactLargeTimestamps: true, twoCursors: true, connectedSignals: true, retainedVectors: true, localImport: true };
  } finally { page.off('request', observe); }
}
