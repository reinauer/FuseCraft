// SPDX-License-Identifier: BSD-2-Clause
// Run on a complete static build in an isolated browser context. No API mocks.
async function webcuplVerilogWasmBrowserCheck(
  page,
  url,
  simulate = true,
  onStage = async () => {},
  offline = false,
) {
  const requests = [];
  const observe = (request) =>
    requests.push({
      url: request.url(),
      method: request.method(),
      body: request.postData(),
    });
  page.on("request", observe);
  try {
    await page.goto(url);
    await page
      .getByRole("button", { name: "New project", exact: true })
      .waitFor();
    await page.evaluate(() => {
      window.confirm = () => true;
    });
    await page
      .getByRole("button", { name: "New project", exact: true })
      .click();
    let dialog = page.getByRole("dialog");
    await dialog.getByLabel("Project name").fill("Verilog counter");
    await dialog.getByLabel("Design language").selectOption("verilog");
    await dialog
      .getByRole("button", { name: "Create project", exact: true })
      .click();
    await page
      .getByRole("button", { name: "Verilog settings", exact: true })
      .waitFor();
    await page
      .getByRole("button", { name: "Verilog settings", exact: true })
      .click();
    dialog = page.getByRole("dialog", { name: "Verilog project settings" });
    if (
      (await dialog.getByLabel("Top module", { exact: true }).inputValue()) !==
      "counter"
    )
      throw new Error("The new project lost its Verilog top module");
    if (
      (await dialog.getByLabel("Device", { exact: true }).inputValue()) !==
      "g22v10"
    )
      throw new Error("The new project did not select a 22V10");
    const definitions = dialog.getByLabel(
      "Definitions · one NAME=value per line",
      { exact: true },
    );
    await definitions.fill("WIDTH=4\nEMPTY=\nSYNTHESIS");
    await onStage("settings");
    await dialog
      .getByRole("button", { name: "Save settings", exact: true })
      .click();
    await page.getByRole("button", { name: /^Build/ }).click();
    await page
      .getByRole("treeitem", { name: "counter.jed", exact: true })
      .waitFor({ timeout: 120000 });
    await page.getByText("Complete", { exact: true }).waitFor();
    if ((await page.getByRole('tab', {name: /^Problems/}).locator('span').innerText()) !== '0')
      throw new Error('The new Verilog example compiled with unexpected diagnostics');
    const pins = await page.locator(".pin-name").allTextContents();
    if (!pins.includes("count[0]") || !pins.includes("clk"))
      throw new Error(
        "The chip diagram did not retain Verilog port labels: " +
          pins.join(","),
      );
    if (simulate) {
      await page.getByRole("button", { name: "Simulate", exact: true }).click();
      await page
        .getByText("5 vectors", { exact: true })
        .waitFor({ timeout: 120000 });
      await page.getByText("Complete", { exact: true }).waitFor();
      if ((await page.getByRole('tab', {name: /^Problems/}).locator('span').innerText()) !== '0')
        throw new Error('The supplied Verilog vectors simulated with unexpected diagnostics');
      const wave = await page.locator(".signal-row").allTextContents();
      if (!wave.some((name) => name.includes("count[0]")))
        throw new Error("The waveform lost its original Verilog labels");
    }
    const cachedSynthesis = await page.evaluate(async () => {
      const urls = [];
      for (const name of await caches.keys()) {
        const cache = await caches.open(name);
        urls.push(...(await cache.keys()).map((request) => request.url));
      }
      return urls.filter((url) => url.includes('/wasm/yosys/'));
    });
    if (!cachedSynthesis.some((url) => url.endsWith('/yosys.core.wasm')))
      throw new Error('The synthesis runtime was not retained for offline reload');
    await onStage("complete");
    if (offline) {
      await page.getByText('Offline ready', {exact:true}).waitFor();
      await page.context().setOffline(true);
      try {
        await page.reload();
        await page.getByRole('button', {name: 'Simulate', exact:true}).waitFor();
        await page.getByRole('button', {name: 'Simulate', exact:true}).click();
        await page.getByText('5 vectors', {exact:true}).waitFor({timeout:120000});
        await page.getByText('Complete', {exact:true}).waitFor();
      } finally { await page.context().setOffline(false); }
      await page.evaluate(() => { window.confirm = () => true; });
    }
    await page
      .getByLabel("Project files or ZIP", { exact: true })
      .setInputFiles([
        {
          name: "bad design.sv",
          mimeType: "text/plain",
          buffer: Buffer.from(
            "module bad(input a, output q);\nassign q = ;\nendmodule\n",
          ),
        },
        {
          name: "bad design.pins",
          mimeType: "text/plain",
          buffer: Buffer.from("a : 2\nq : 23\n"),
        },
        {
          name: "bad design.rtl.json",
          mimeType: "application/json",
          buffer: Buffer.from(
            JSON.stringify({
              top: "bad",
              device: "g22v10",
              sources: ["bad design.sv"],
              pinFile: "bad design.pins",
            }),
          ),
        },
      ]);
    await page
      .getByRole("treeitem", { name: /^bad design\.sv(?: entry)?$/ })
      .waitFor();
    await page.getByRole("button", { name: /^Build/ }).click();
    await page
      .getByText("Needs attention", { exact: true })
      .waitFor({ timeout: 120000 });
    await page.getByRole("tab", { name: /^Problems/ }).click();
    const diagnostic = page
      .locator(".diagnostic")
      .filter({ hasText: "bad design.sv" })
      .first();
    await diagnostic.waitFor();
    await diagnostic.click();
    await page.getByText("Ln 2, Col 1", { exact: true }).waitFor();
    for (const request of requests) {
      if (
        !["GET", "HEAD"].includes(request.method) ||
        request.body !== null ||
        new URL(request.url).origin !== new URL(url).origin ||
        /\/api\//.test(request.url)
      )
        throw new Error(
          "Unexpected network activity: " + JSON.stringify(request),
        );
    }
    return {
      newProject: true,
      settings: true,
      yosys: true,
      cupl: true,
      device: "g22v10",
      simulation: simulate,
      sourceDiagnostics: true,
      noUploads: true,
      offlineReload: offline,
    };
  } finally {
    page.off("request", observe);
  }
}
