// SPDX-License-Identifier: BSD-2-Clause
// Run on the complete static site in a dedicated browser profile. No API mocks.
// tests/webcupl_wasm_browser.cjs runs it: File > New Project fills the
// wizard, its previews must be what native `cupl --new-design` prints for
// the same spec, and the project builds; File > New Simulation must offer
// what `cupl --new-simulation --from-pld` makes of the design, and simulates.
// native(args, stdin) runs the native cupl and returns its standard output.
async function webcuplNewDesignBrowserCheck(page, url, native) {
  const until = async (read, expected, what) => {
    const deadline = Date.now() + 30000;
    let value;
    while (Date.now() < deadline) {
      value = await read();
      if (value === expected) return;
      await page.waitForTimeout(100);
    }
    throw new Error(`${what} differs from native cupl:\n--- browser\n${value}\n--- native\n${expected}`);
  };
  await page.goto(url);
  await page.getByRole("button", { name: "New project", exact: true }).waitFor();
  await page.evaluate(() => {
    window.webcuplTestConfirm = window.confirm;
    window.confirm = () => true;
  });
  try {
    await page.getByRole("button", { name: "New project", exact: true }).click();
    const dialog = page.getByRole("dialog", { name: "New project" });
    const field = (label) => dialog.getByLabel(label, { exact: true });
    // The desktop dialog's defaults
    const defaults = {
      Name: "NewDesign",
      Partno: "00",
      Revision: "01",
      Designer: "Engineer",
      Company: "FuseCraft",
      Assembly: "None",
      Location: "None",
      Device: "g16v8a",
      File: "NewDesign.pld",
      "Input pins": "2",
      "Output pins": "1",
      Pinnodes: "0",
    };
    for (const [label, value] of Object.entries(defaults))
      if ((await field(label).inputValue()) !== value)
        throw new Error(`${label} is not ${value} by default`);
    if (!/^\d\d\/\d\d\/\d{4}$/.test(await field("Date").inputValue()))
      throw new Error("The date is not today as MM/DD/YYYY");
    await field("Name").fill("gate");
    await field("Designer").fill("Ada Lovelace");
    await field("Device").fill("g22v10");
    await field("Input pins").fill("3");
    await dialog.getByLabel("Input 2 number", { exact: true }).fill("5");
    await dialog.getByLabel("Input 3 name", { exact: true }).fill("clk");
    await dialog.getByLabel("Input 3 description", { exact: true }).fill("Clock");
    await dialog.getByLabel("Output 1 active low", { exact: true }).check();
    const date = await field("Date").inputValue();
    const spec =
      `name=gate\npartno=00\ndate=${date}\nrevision=01\ndesigner=Ada Lovelace\n` +
      "company=FuseCraft\nassembly=None\nlocation=None\ndevice=g22v10\nlanguage=cupl\n" +
      "input=*;in0;0;\ninput=5;in1;0;\ninput=*;clk;0;Clock\noutput=*;out0;1;\n";
    const source = native(["--new-design", "-"], spec);
    await until(() => dialog.getByLabel("Source preview").inputValue(), source, "The source preview");
    // The generator's numbers fill the pins left to it.
    const numbered = native(["--new-design", "-", "--print", "spec"], spec)
      .split("\n")
      .filter((line) => /^(input|output)=/.test(line))
      .map((line) => line.slice(line.indexOf("=") + 1).split(";")[0]);
    const shown = [];
    for (const label of ["Input 1", "Input 2", "Input 3", "Output 1"])
      shown.push(await dialog.getByLabel(label + " number", { exact: true }).inputValue());
    if (shown.join() !== numbered.join())
      throw new Error(`The pin numbers ${shown} are not ${numbered}`);
    // Verilog adds the pin constraints, as the desktop dialog shows them.
    await field("Language").selectOption("verilog");
    const verilog = spec.replace("language=cupl", "language=verilog");
    await until(
      () => dialog.getByLabel("Source preview").inputValue(),
      native(["--new-design", "-"], verilog),
      "The Verilog preview",
    );
    await until(
      () => dialog.getByLabel("Pin constraints preview").inputValue(),
      native(["--new-design", "-", "--print", "pins"], verilog),
      "The pin constraints preview",
    );
    if ((await field("File").inputValue()) !== "gate.v")
      throw new Error("The file does not follow the language");
    await field("Language").selectOption("cupl");
    await until(() => dialog.getByLabel("Source preview").inputValue(), source, "The CUPL preview");
    await dialog.getByRole("button", { name: "Create project", exact: true }).click();
    await page.locator(".project-breadcrumb").filter({ hasText: "gate" }).waitFor();
    await page.getByRole("treeitem", { name: /^gate\.pld(?: entry)?$/ }).waitFor();
    await page.getByRole("button", { name: /^Build/ }).click();
    await page.getByRole("treeitem", { name: "gate.jed", exact: true }).waitFor({ timeout: 120000 });
    await page.getByText("Complete", { exact: true }).waitFor();

    // File > New > New simulation reads the saved design.
    await page.getByRole("button", { name: "New file", exact: true }).click();
    await page.getByRole("dialog").getByRole("button", { name: "New simulation", exact: true }).click();
    const wizard = page.getByRole("dialog", { name: "New simulation file (.si)" });
    const vectors = native(["--new-simulation", "--from-pld", "-"], source);
    await until(() => wizard.getByLabel("Simulation preview").inputValue(), vectors, "The .si preview");
    if ((await wizard.getByLabel("Save .SI As", { exact: true }).inputValue()) !== "gate.si")
      throw new Error("The wizard does not suggest gate.si");
    // Edits of the table go through `cupl --new-simulation` as signal lines.
    const signals = native(["--new-simulation", "--from-pld", "-", "--print", "spec"], source);
    await wizard.getByLabel("Initial Vectors", { exact: true }).fill("4");
    await wizard.getByLabel("Include in0", { exact: true }).uncheck();
    // The wizard takes clk for a clock; make it a plain input.
    if ((await wizard.getByLabel("clk role", { exact: true }).inputValue()) !== "clock")
      throw new Error("The wizard does not take clk for a clock");
    await wizard.getByLabel("clk role", { exact: true }).selectOption("input");
    const edited = signals
      .replace("vectors=8", "vectors=4")
      .replace(/^signal=(\d*);in0;0;input;1$/m, "signal=$1;in0;0;input;0")
      .replace(/^signal=(\d*);clk;0;clock;1$/m, "signal=$1;clk;0;input;1");
    if (edited === signals) throw new Error("The wizard's signals are not as expected:\n" + signals);
    await until(
      () => wizard.getByLabel("Simulation preview").inputValue(),
      native(["--new-simulation", "-"], edited),
      "The edited .si preview",
    );
    await wizard.getByRole("button", { name: "Create simulation", exact: true }).click();
    await page.getByRole("tab", { name: "gate.si", exact: true }).waitFor();
    await page.getByRole("button", { name: "Simulate", exact: true }).click();
    await page.getByText("4 vectors", { exact: true }).waitFor({ timeout: 120000 });
    await page.getByText("Complete", { exact: true }).waitFor();
    return { preview: true, numbers: numbered.join(","), build: true, simulation: true };
  } finally {
    await page.evaluate(() => {
      window.confirm = window.webcuplTestConfirm;
      delete window.webcuplTestConfirm;
    });
  }
}
