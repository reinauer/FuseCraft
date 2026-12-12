// SPDX-License-Identifier: BSD-2-Clause
// Run against the frontend dev server; API routes are isolated fixtures.
async function webcuplTimingBrowserCheck(page, url, version) {
  const report = `** Path Delays **

Timing model : ATF1504AS, speed grade -10

Outputs
Pin Output Type Slew tPD from tCO clock tAO from tOE tOD OE
16 y comb fast 12.5 a - - - - - - on
17 q D fast - - 9.0 clk - - - - on

Registers
MC Register Type Clock Kind tSU tH data
5 q D clk global 3.5 0.0 a

Clock frequency
clk (global): register to register 12.0 ns, minimum clock period 15.0 ns, fMAX 66.7 MHz
`;
  const files = { 'gate.pld': 'Name gate; Device f1504ispplcc44; Pin 1 = a; Pin 16 = y; Pin 17 = q; y = a; q.d = a;', 'gate.fit': report };
  await page.route('**/api/**', async (route) => {
    const request = new URL(route.request().url());
    let body;
    if (request.pathname === '/api/workspace') body = { name: 'Timing test', root: '/timing-test', version,
      library: 'cupl.dl', files: Object.entries(files).map(([path, text]) => ({ path, size: text.length, editable: path.endsWith('.pld') })) };
    else if (request.pathname === '/api/file') body = { text: files[request.searchParams.get('path')], revision: '1', editable: false, encoding: 'utf-8', newline: '\n' };
    else if (request.pathname === '/api/design') body = { package: 'PLCC44', device: 'f1504ispplcc44', known: true, pins: 44, fuses: 0, terms: 0,
      assignments: [{ number: 1, name: 'a', output: false, activeLow: false }, { number: 16, name: 'y', output: true, activeLow: false }, { number: 17, name: 'q', output: true, activeLow: false }] };
    else if (request.pathname === '/api/job') body = { id: 'fixture', running: false, cancelled: false, phase: '', action: '', source: 'gate.pld', output: '', exitCode: 0, duration: 0, diagnostics: [], waveform: 'gate.wo' };
    else if (request.pathname === '/api/waveform') body = { path: 'gate.wo', count: 2, errors: [],
      signals: ['a', 'y', 'q'].map((name) => ({ name, bus: false, width: 1, output: name !== 'a', values: ['0', '1'] })) };
    else throw new Error('Unexpected API request: ' + request.pathname);
    await route.fulfill({ json: body });
  });
  await page.goto(url);
  await page.getByRole('tab', { name: /^Timing/ }).click();
  await page.getByRole('table', { name: 'Propagation delays' }).waitFor();
  await page.getByRole('button', { name: 'Delay (ns)', exact: true }).click();
  const table = page.getByRole('table', { name: 'Propagation delays' });
  const rows = await table.locator('tbody tr').allTextContents();
  if (!rows[0].includes('9.0') || !rows[1].includes('12.5')) throw new Error('Delays do not sort numerically');
  await table.getByRole('row').filter({ hasText: '12.5' }).click();
  if (await page.locator('.package-pin.timing-selected').count() !== 2) throw new Error('Path endpoints not selected in pinout');
  await page.getByRole('button', { name: 'Show signals', exact: true }).click();
  await page.locator('.signal-row.timing-selected').first().waitFor();
  const names = await page.locator('.signal-row.timing-selected').allTextContents();
  if (names.length !== 2 || !names.some((name) => name.includes('a')) || !names.some((name) => name.includes('y'))) throw new Error('Path signals not selected in waveform');
  await page.getByRole('tab', { name: /^Timing/ }).click();
  const setup = page.getByRole('table', { name: 'Setup and hold requirements' });
  if (!(await setup.innerText()).includes('0.0')) throw new Error('Zero hold requirement lost');
  return { numericSorting: true, pinSelection: true, waveformSelection: true, zeroHold: true };
}
