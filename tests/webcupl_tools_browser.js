// SPDX-License-Identifier: BSD-2-Clause
// Use a dedicated workspace: this creates source files and optional new projects.
async function webcuplToolsBrowserCheck(page, newProject = false) {
  const suffix = Date.now().toString(36);
  const name = `gate_${suffix}`;
  const file = `${name}.pld`;
  const jed = `${name}.jed`;
  async function create(path) {
    await page.getByRole('button', { name: 'New file', exact: true }).click();
    await page.getByRole('dialog').getByRole('button', { name: 'Other file', exact: true }).click();
    await page.getByRole('textbox', { name: 'File name', exact: true }).fill(path);
    await page.getByRole('button', { name: 'Create file', exact: true }).click();
    await page.getByRole('tab', { name: path.split('/').pop(), exact: true }).waitFor();
  }
  if (newProject) {
    await page.evaluate(() => { window.webcuplTestConfirm = window.confirm; window.confirm = () => true; });
    try {
      await page.getByRole('button', { name: 'New project', exact: true }).click();
      await page.getByRole('dialog').getByLabel('Name', { exact: true }).fill(`Tools ${suffix}`);
      await page.getByRole('button', { name: 'Create project', exact: true }).click();
      await page.locator('.project-breadcrumb').filter({ hasText: `Tools ${suffix}` }).waitFor();
    } finally {
      await page.evaluate(() => { window.confirm = window.webcuplTestConfirm; delete window.webcuplTestConfirm; });
    }
  }
  await create(`notes_${suffix}.inc`);
  await page.getByRole('button', { name: 'Rename active file', exact: true }).click();
  await page.getByRole('textbox', { name: 'New file name', exact: true }).fill(`include/notes_${suffix}.inc`);
  await page.getByRole('button', { name: 'Rename file', exact: true }).click();
  await page.locator('.editor-breadcrumb').filter({ hasText: `include/notes_${suffix}.inc` }).waitFor();
  await create(file);
  await create(`${name}.si`);
  await page.getByRole('button', { name: 'Compiler and JEDEC tools', exact: true }).click();
  await page.getByRole('combobox', { name: 'Logic minimization', exact: true }).selectOption('2');
  await page.getByLabel('Export EDIF netlist', { exact: true }).check();
  await page.getByLabel('Export PLA equations', { exact: true }).check();
  await page.getByRole('button', { name: 'Done', exact: true }).click();
  await page.getByRole('button', { name: 'Simulate', exact: true }).click();
  await page.getByText('2 vectors', { exact: true }).waitFor();
  await page.getByRole('treeitem', { name: `${name}.edf`, exact: true }).waitFor();
  await page.getByRole('treeitem', { name: `${name}.pla`, exact: true }).waitFor();
  await page.getByRole('button', { name: 'Compiler and JEDEC tools', exact: true }).click();
  await page.getByRole('button', { name: 'JEDEC simulation', exact: true }).click();
  await page.getByRole('combobox', { name: 'JEDEC file', exact: true }).selectOption(jed);
  await page.getByRole('button', { name: 'Simulate JEDEC', exact: true }).click();
  await page.getByText('2 vectors', { exact: true }).waitFor();
  await page.getByRole('button', { name: 'Compiler and JEDEC tools', exact: true }).click();
  await page.getByRole('button', { name: 'Equivalence', exact: true }).click();
  await page.getByRole('combobox', { name: 'Left JEDEC file', exact: true }).selectOption(jed);
  await page.getByRole('combobox', { name: 'Right JEDEC file', exact: true }).selectOption(jed);
  await page.getByRole('button', { name: 'Compare JEDEC files', exact: true }).click();
  await page.locator('.output-pane pre').filter({ hasText: 'Equivalent:' }).waitFor();
  await page.getByRole('button', { name: 'Compiler and JEDEC tools', exact: true }).click();
  await page.getByRole('button', { name: 'Equivalence', exact: true }).click();
  await page.getByRole('combobox', { name: 'Left JEDEC file', exact: true }).selectOption(jed);
  await page.getByRole('combobox', { name: 'Right JEDEC file', exact: true }).selectOption(jed);
  await page.getByLabel('Maximum inputs', { exact: true }).fill('0');
  await page.getByRole('button', { name: 'Compare JEDEC files', exact: true }).click();
  await page.locator('.output-pane pre').filter({ hasText: 'inconclusive' }).waitFor();
  await page.getByRole('button', { name: 'Compiler and JEDEC tools', exact: true }).click();
  await page.getByRole('button', { name: 'Restore defaults', exact: true }).click();
  await page.getByRole('button', { name: 'Done', exact: true }).click();
  return { newProject, createdAndRenamed: true, compilerOptions: true, jedecSimulation: true, equivalence: true, boundedInconclusive: true };
}
