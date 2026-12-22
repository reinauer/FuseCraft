// SPDX-License-Identifier: BSD-2-Clause
// Run on a complete static build in an isolated browser context. No API mocks.
async function webcuplVerilogWasmBrowserCheck(
  page,
  url,
  simulate = true,
  onStage = async () => {},
  offline = false,
  language = "verilog",
) {
  const vhdl = language === "vhdl";
  const title = vhdl ? "VHDL" : "Verilog";
  const badFile = vhdl ? "bad design.vhd" : "bad design.sv";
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
    // File > New Project: the wizard's design with the ports clk, reset and
    // count0 on a 22V10.
    let dialog = page.getByRole("dialog", { name: "New project" });
    await dialog.getByLabel("Name", { exact: true }).fill("counter");
    await dialog.getByLabel("Language", { exact: true }).selectOption(language);
    await dialog.getByLabel("Device", { exact: true }).fill("g22v10");
    await dialog.getByLabel("Input 1 name", { exact: true }).fill("clk");
    await dialog.getByLabel("Input 2 name", { exact: true }).fill("reset");
    await dialog.getByLabel("Output 1 name", { exact: true }).fill("count0");
    await dialog
      .getByLabel("Pin constraints preview")
      .filter({ hasText: "count0 :" })
      .waitFor();
    await dialog
      .getByRole("button", { name: "Create project", exact: true })
      .click();
    await page
      .getByRole("button", { name: title + " settings", exact: true })
      .waitFor();
    await page
      .getByRole("button", { name: title + " settings", exact: true })
      .click();
    dialog = page.getByRole("dialog", { name: title + " project settings" });
    if (
      (await dialog
        .getByLabel(vhdl ? "Top entity" : "Top module", { exact: true })
        .inputValue()) !== "counter"
    )
      throw new Error("The new project lost its Verilog top module");
    if (
      (await dialog.getByLabel("Device", { exact: true }).inputValue()) !==
      "g22v10"
    )
      throw new Error("The new project did not select a 22V10");
    if (vhdl) {
      await dialog
        .getByLabel("VHDL standard", { exact: true })
        .selectOption("93");
      await dialog.getByLabel("Work library", { exact: true }).fill("design");
      await dialog
        .getByLabel("Architecture · optional", { exact: true })
        .fill("rtl");
    } else {
      await dialog
        .getByLabel("Definitions · one NAME=value per line", { exact: true })
        .fill("WIDTH=4\nEMPTY=\nSYNTHESIS");
    }
    await onStage("settings");
    await dialog
      .getByRole("button", { name: "Save settings", exact: true })
      .click();
    await page.getByRole("button", { name: /^Build/ }).click();
    await page
      .getByRole("treeitem", { name: "counter.jed", exact: true })
      .waitFor({ timeout: 120000 });
    await page.getByText("Complete", { exact: true }).waitFor();
    if (
      (await page
        .getByRole("tab", { name: /^Problems/ })
        .locator("span")
        .innerText()) !== "0"
    )
      throw new Error(
        "The new Verilog example compiled with unexpected diagnostics",
      );
    const pins = await page.locator(".pin-name").allTextContents();
    if (!pins.includes("count0") || !pins.includes("clk"))
      throw new Error(
        "The chip diagram did not retain Verilog port labels: " +
          pins.join(","),
      );
    if (simulate) {
      // File > New > New simulation reads the synthesized design and shows
      // its ports by their RTL names.
      await page.getByRole("button", { name: "New file", exact: true }).click();
      await page
        .getByRole("dialog")
        .getByRole("button", { name: "New simulation", exact: true })
        .click();
      const wizard = page.getByRole("dialog", {
        name: "New simulation file (.si)",
      });
      await wizard
        .getByLabel("Simulation preview")
        .filter({ hasText: "ORDER:" })
        .waitFor();
      if (
        (await wizard.getByLabel("clk role", { exact: true }).inputValue()) !==
        "clock"
      )
        throw new Error("The wizard did not take the RTL clk for a clock");
      // The design is combinational: csim refuses C on its inputs.
      await wizard
        .getByLabel("clk role", { exact: true })
        .selectOption("input");
      await wizard
        .getByLabel("Simulation preview")
        .filter({ hasText: "VECTORS:\n00" })
        .waitFor();
      await wizard
        .getByRole("button", { name: "Create simulation", exact: true })
        .click();
      await page.getByRole("tab", { name: "counter.si", exact: true }).waitFor();
      await page.getByRole("button", { name: "Simulate", exact: true }).click();
      await page
        .getByText("8 vectors", { exact: true })
        .waitFor({ timeout: 120000 });
      await page.getByText("Complete", { exact: true }).waitFor();
      // The wizard's header is that of the synthesized CUPL text, whose
      // empty fields it fills, as the desktop wizard does: csim notes the
      // difference, but reports no error.
      if (
        await page
          .getByRole("tab", { name: /^Problems/ })
          .locator("span.has-errors")
          .count()
      )
        throw new Error("The wizard's vectors simulated with errors");
      const wave = await page.locator(".signal-row").allTextContents();
      if (!wave.some((name) => name.includes("count0")))
        throw new Error("The waveform lost its original Verilog labels");
    }
    const cachedSynthesis = await page.evaluate(async () => {
      const urls = [];
      for (const name of await caches.keys()) {
        const cache = await caches.open(name);
        urls.push(...(await cache.keys()).map((request) => request.url));
      }
      return urls.filter(
        (url) => url.includes("/wasm/yosys/") || url.includes("/wasm/ghdl/"),
      );
    });
    if (!cachedSynthesis.some((url) => url.endsWith("/yosys.core.wasm")))
      throw new Error(
        "The synthesis runtime was not retained for offline reload",
      );
    if (
      vhdl &&
      !cachedSynthesis.some(
        (url) => url.includes("/ghdl/") && url.endsWith(".wasm"),
      )
    )
      throw new Error("GHDL was not retained for offline reload");
    await onStage("complete");
    if (offline) {
      await page.getByText("Offline ready", { exact: true }).waitFor();
      await page.context().setOffline(true);
      try {
        await page.reload();
        await page
          .getByRole("button", { name: "Simulate", exact: true })
          .waitFor();
        await page
          .getByRole("button", { name: "Simulate", exact: true })
          .click();
        await page
          .getByText("8 vectors", { exact: true })
          .waitFor({ timeout: 120000 });
        await page.getByText("Complete", { exact: true }).waitFor();
      } finally {
        await page.context().setOffline(false);
      }
      await page.evaluate(() => {
        window.confirm = () => true;
      });
    }
    await page
      .getByLabel("Project files or ZIP", { exact: true })
      .setInputFiles([
        {
          name: badFile,
          mimeType: "text/plain",
          buffer: Buffer.from(
            vhdl
              ? "entity bad is port(a:in bit; q:out bit); end;\narchitecture rtl of bad is begin q<=missing; end;\n"
              : "module bad(input a, output q);\nassign q = ;\nendmodule\n",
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
              sources: [badFile],
              pinFile: "bad design.pins",
            }),
          ),
        },
      ]);
    await page
      .getByRole("treeitem", {
        name: vhdl
          ? /^bad design\.vhd(?: entry)?$/
          : /^bad design\.sv(?: entry)?$/,
      })
      .waitFor();
    await page.getByRole("button", { name: /^Build/ }).click();
    await page
      .getByText("Needs attention", { exact: true })
      .waitFor({ timeout: 120000 });
    await page.getByRole("tab", { name: /^Problems/ }).click();
    const diagnostic = page
      .locator(".diagnostic")
      .filter({ hasText: badFile })
      .first();
    await diagnostic.waitFor();
    await diagnostic.click();
    await page
      .getByText(vhdl ? /^Ln 2, Col \d+$/ : "Ln 2, Col 1", { exact: true })
      .waitFor();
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
      language,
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
