// SPDX-License-Identifier: BSD-2-Clause
// Keep an older dedicated counter workspace open, deploy a new static build,
// then run this through Playwright CLI without reloading the page first.
async function webcuplUpdateCheck(page) {
  const before = await page.evaluate(
    () => document.querySelector('meta[name="fusecraft-build"]').content,
  );
  const mac = await page.evaluate(() => navigator.platform.includes("Mac"));
  await page.getByRole("tab", { name: "counter.pld", exact: true }).click();
  await page.locator(".monaco-editor").click({ position: { x: 180, y: 80 } });
  await page.keyboard.press(mac ? "Meta+ArrowDown" : "Control+End");
  await page.keyboard.insertText(
    "\n/* retained through application update */\n",
  );
  await page.getByText("1 unsaved", { exact: true }).waitFor();
  await page.evaluate(async () =>
    (await navigator.serviceWorker.ready).update(),
  );
  await page
    .getByRole("button", { name: "Update and reload", exact: true })
    .waitFor();
  await page
    .getByRole("button", { name: "Update and reload", exact: true })
    .click();
  await page.waitForFunction(
    (before) =>
      document.querySelector('meta[name="fusecraft-build"]')?.content !== before,
    before,
  );
  await page
    .getByRole("textbox", { name: "CUPL source editor", exact: true })
    .waitFor({ state: "attached" });
  await page.getByText("All changes saved", { exact: true }).waitFor();
  await page.locator(".monaco-editor").click({ position: { x: 180, y: 80 } });
  await page.keyboard.press(mac ? "Meta+ArrowDown" : "Control+End");
  await page
    .locator(".view-line")
    .filter({ hasText: "retained through application update" })
    .waitFor();
  await page.getByRole("button", { name: "Simulate", exact: true }).click();
  await page.getByText("20 vectors", { exact: true }).waitFor();
  return {
    updatePreservedEdits: true,
    savedDraftsCleared: true,
    simulation: true,
  };
}
