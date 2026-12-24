// SPDX-License-Identifier: BSD-2-Clause
// Run on the complete static site in a dedicated browser profile. No API mocks.
// tests/webcupl_wasm_browser.cjs runs it with ATF1502 and LC4032V designs.
async function webcuplTimingWasmBrowserCheck(page, url, source) {
  await page.goto(url);
  await page
    .getByRole("button", { name: "Compiler and JEDEC tools", exact: true })
    .waitFor();
  const vectors =
    "Name timingdemo;\nORDER: rst,a,b,c,en,pck,clk,q,w,y,p;\nVECTORS:\n1000000****\n010010C****\n001010C****\n";
  const writes = [];
  const observe = (request) => {
    if (!["GET", "HEAD"].includes(request.method())) writes.push(request.url());
  };
  page.on("request", observe);
  try {
    await page.evaluate(() => {
      window.webcuplTestConfirm = window.confirm;
      window.confirm = () => true;
    });
    await page
      .getByLabel("Project files or ZIP", { exact: true })
      .setInputFiles([
        {
          name: "timingdemo.pld",
          mimeType: "text/plain",
          buffer: Buffer.from(source),
        },
        {
          name: "timingdemo.si",
          mimeType: "text/plain",
          buffer: Buffer.from(vectors),
        },
      ]);
    await page
      .getByRole("treeitem", { name: /^timingdemo\.pld(?: entry)?$/ })
      .waitFor();
    await page.getByRole("tab", { name: /^Timing/ }).click();
    await page
      .getByRole("button", { name: "Run Timing Simulation", exact: true })
      .click();
    const dialog = page.getByRole("dialog");
    await dialog
      .getByRole("button", { name: "Run Timing Simulation", exact: true })
      .click();
    await page
      .locator(".recording-toolbar")
      .filter({ hasText: "timingdemo.timing.vcd" })
      .waitFor({ timeout: 60000 });
    await page.getByLabel("Cursor A tick", { exact: true }).waitFor();
    if (!(await page.locator(".timed-axis").innerText()).includes("ps"))
      throw new Error("The real simulator recording has no time axis");
    await page.getByRole("tab", { name: /^Timing/ }).click();
    await page
      .getByRole("table", { name: "Propagation delays", exact: true })
      .waitFor();
    await page.getByRole("tab", { name: "Output", exact: true }).click();
    const output = await page.locator(".output-pane pre").innerText();
    if (
      !output.includes("FUSECRAFT_TIMING_COMPLETE") ||
      !output.includes("› timing")
    )
      throw new Error("The bundled timing tool did not complete");
    if (writes.length)
      throw new Error("Project data left the browser: " + writes.join(", "));
    return {
      bundledCompiler: true,
      bundledFitter: true,
      bundledIcarus: true,
      sdfRecording: true,
      automaticRecording: true,
      reportTables: true,
      noUpload: true,
    };
  } finally {
    page.off("request", observe);
    await page.evaluate(() => {
      if (window.webcuplTestConfirm) window.confirm = window.webcuplTestConfirm;
      delete window.webcuplTestConfirm;
    });
  }
}
