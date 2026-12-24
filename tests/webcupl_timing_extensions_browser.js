// SPDX-License-Identifier: BSD-2-Clause
// Dedicated static-site profile; all compiler/fitter/simulator workers are real.
async function webcuplTimingExtensionsBrowserCheck(page, url) {
  const source = `Name xctiming; Device xc9536xlpc44;
Pin 5 = clk; Pin 1 = a; Pin 2 = q;
q.d = a; q.ck = clk;
`;
  await page.goto(url);
  await page
    .getByRole("button", { name: "Compiler and JEDEC tools", exact: true })
    .waitFor();
  const writes = [];
  const observe = (request) => {
    if (!["GET", "HEAD"].includes(request.method())) writes.push(request.url());
  };
  page.on("request", observe);
  await page.evaluate(() => {
    window.webcuplTestConfirm = window.confirm;
    window.confirm = () => true;
  });
  try {
    async function run(vectors, periodNs) {
      await page
        .getByLabel("Project files or ZIP", { exact: true })
        .setInputFiles([
          {
            name: "xctiming.pld",
            mimeType: "text/plain",
            buffer: Buffer.from(source),
          },
          {
            name: "xctiming.si",
            mimeType: "text/plain",
            buffer: Buffer.from(vectors),
          },
        ]);
      await page
        .getByRole("treeitem", { name: /^xctiming\.pld(?: entry)?$/ })
        .waitFor();
      await page.getByRole("tab", { name: /^Timing/ }).click();
      await page
        .getByRole("button", { name: "Run Timing Simulation", exact: true })
        .click();
      const dialog = page.getByRole("dialog");
      await dialog
        .getByLabel("Vector period (ns)", { exact: true })
        .fill(String(periodNs));
      await dialog
        .getByRole("button", { name: "Run Timing Simulation", exact: true })
        .click();
      await page
        .locator(".recording-toolbar")
        .filter({ hasText: "xctiming.timing.vcd" })
        .waitFor({ timeout: 60000 });
      await page.getByRole("tab", { name: "Output", exact: true }).click();
      const output = await page.locator(".output-pane pre").innerText();
      if (
        !output.includes("› xc95fit") ||
        !output.includes("FUSECRAFT_TIMING_COMPLETE")
      )
        throw new Error("XC9500XL timing flow did not complete");
      return output;
    }
    const normal = await run("ORDER: clk,a,q;\nVECTORS:\n00*\nC1*\nC0*\n", 100);
    if (normal.includes("FUSECRAFT_TIMING_VIOLATION"))
      throw new Error("Slow test vectors unexpectedly violated timing");
    await page.getByRole("tab", { name: /^Timing/ }).click();
    await page
      .getByRole("table", { name: "Setup and hold requirements", exact: true })
      .getByRole("columnheader", { name: "CE setup (ns)" })
      .waitFor();
    const preload = await run(
      "ORDER: clk,!a,!q;\nVECTORS:\nP01\nP0N\n01*\n",
      100,
    );
    if (preload.includes("FUSECRAFT_TIMING_VIOLATION"))
      throw new Error("Suppressed preload activity produced violations");
    await page.getByRole("tab", { name: /^Waveforms/ }).click();
    await page.getByLabel("Cursor A tick", { exact: true }).fill("150000");
    await page.getByLabel("Filter VCD signals", { exact: true }).fill("dut.q");
    const raw = await page
      .locator(".timed-signal")
      .filter({ hasText: "__fusecraft_dut.q" })
      .innerText();
    if (!raw.trim().endsWith("1"))
      throw new Error(
        "Preload did not preserve raw Q across consecutive vectors",
      );
    const violating = await run(
      "ORDER: clk,a,q;\nVECTORS:\n00*\nC1*\nC0*\nC1*\nC0*\n",
      8,
    );
    if (!violating.includes("FUSECRAFT_TIMING_VIOLATION"))
      throw new Error("Fast test vectors did not report timing violations");
    if (
      !(await page.locator(".job-summary").innerText()).includes(
        "Timing violations",
      )
    )
      throw new Error(
        "Completed violation run was labelled as a failed simulator",
      );
    await page.getByRole("tab", { name: /^Problems/ }).click();
    await page
      .getByText(/(?:Setup|Hold) violation at/)
      .first()
      .waitFor();
    await page.getByRole("tab", { name: /^Waveforms/ }).click();
    await page.getByLabel("Cursor A tick", { exact: true }).waitFor();
    if (writes.length)
      throw new Error("Project data was uploaded: " + writes.join(", "));
    return {
      xc9500xl: true,
      preloadRawState: true,
      violationsReported: true,
      violationRecordingRetained: true,
      noUpload: true,
    };
  } finally {
    page.off("request", observe);
    await page.evaluate(() => {
      window.confirm = window.webcuplTestConfirm;
      delete window.webcuplTestConfirm;
    });
  }
}
