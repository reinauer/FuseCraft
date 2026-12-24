// SPDX-License-Identifier: BSD-2-Clause
// Call after webcuplTimingBrowserCheck on its isolated fixture workspace.
async function webcuplTimingRunBrowserCheck(page) {
  let invocation;
  let result;
  await page.route("**/api/run", async (route) => {
    invocation = route.request().postDataJSON();
    result = {
      id: "timing-complete",
      running: false,
      cancelled: false,
      phase: "simulate timing",
      action: "timing",
      source: "gate.pld",
      output: "FUSECRAFT_TIMING_COMPLETE",
      exitCode: 0,
      duration: 100,
      diagnostics: [],
      waveform: "gate.timing.vcd",
    };
    await route.fulfill({ json: result });
  });
  await page.route("**/api/job", async (route) => {
    if (result) await route.fulfill({ json: result });
    else await route.fallback();
  });
  await page.route("**/api/file?*", async (route) => {
    if (
      new URL(route.request().url()).searchParams.get("path") !==
      "gate.timing.vcd"
    )
      return route.fallback();
    await route.fulfill({
      json: {
        text: "$timescale 1 ps $end\n$scope module fusecraft_tb $end\n$var wire 1 ! y $end\n$upscope $end\n$enddefinitions $end\n#0 0! #3000 1! #10000",
        revision: "vcd",
        editable: false,
        encoding: "utf-8",
        newline: "\n",
      },
    });
  });
  await page.getByRole("tab", { name: /^Timing/ }).click();
  await page
    .getByRole("button", { name: "Run Timing Simulation", exact: true })
    .click();
  const dialog = page.getByRole("dialog");
  await dialog.getByLabel("Vector period (ns)", { exact: true }).fill("20");
  await dialog
    .getByRole("button", { name: "Run Timing Simulation", exact: true })
    .click();
  await page.getByLabel("Cursor A tick", { exact: true }).waitFor();
  if (
    invocation?.action !== "timing" ||
    invocation?.source !== "gate.pld" ||
    invocation?.options.vectorPeriodPs !== 20000
  )
    throw new Error(
      "Timing action did not preserve the selected source and period",
    );
  if (
    (await page
      .getByRole("button", { name: "VCD recording", exact: true })
      .getAttribute("aria-pressed")) !== "true"
  )
    throw new Error("Generated VCD was not opened automatically");
  if (
    !(await page.locator(".recording-toolbar").innerText()).includes(
      "gate.timing.vcd",
    )
  )
    throw new Error("Wrong recording was opened");
  return {
    timingControls: true,
    explicitPeriod: true,
    automaticRecording: true,
  };
}
