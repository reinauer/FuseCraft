// SPDX-License-Identifier: BSD-2-Clause
export const isVerilog = (path) => /\.(v|sv)$/i.test(path);
export const designStem = (path) => path.replace(/\.(pld|v|sv|jed)$/i, "");
export const projectConfigPath = (path) => designStem(path) + ".rtl.json";

function relativePath(value, label, directory = false) {
  if (directory && value === ".") return value;
  if (
    typeof value !== "string" ||
    !value ||
    /[\\:\0-\x1f\x7f]/.test(value) ||
    value.split("/").some((part) => !part || part === "." || part === "..")
  )
    throw new Error(`${label} must be a relative project path without '..'`);
  return value;
}

export function normalizeVerilogProject(value, primary) {
  if (!value || typeof value !== "object" || Array.isArray(value))
    throw new Error("The Verilog project settings must be a JSON object");
  const keys = [
    "top",
    "device",
    "sources",
    "pinFile",
    "includeDirectories",
    "defines",
  ];
  for (const key of Object.keys(value))
    if (!keys.includes(key))
      throw new Error(`Unknown Verilog project setting: ${key}`);
  const top =
    value.top === undefined ? primary.replace(/\.(v|sv)$/i, "") : value.top;
  if (typeof top !== "string" || !/^[A-Za-z_][A-Za-z0-9_$]*$/.test(top))
    throw new Error("Enter a valid Verilog top module name");
  if (typeof value.device !== "string" || !/^[A-Za-z0-9_]+$/.test(value.device))
    throw new Error("Select a device in the Verilog project settings");
  const sources = value.sources === undefined ? [primary] : value.sources;
  if (!Array.isArray(sources) || !sources.length || sources.length > 65)
    throw new Error("List between one and 65 Verilog source files");
  for (const path of sources) {
    relativePath(path, "Source file");
    if (!isVerilog(path))
      throw new Error("Verilog source files must end in .v or .sv");
  }
  if (!sources.includes(primary))
    throw new Error("The source list must include the primary file");
  if (new Set(sources).size !== sources.length)
    throw new Error("The source list contains duplicates");
  const pinFile = relativePath(
    value.pinFile === undefined
      ? primary.replace(/\.(v|sv)$/i, ".pins")
      : value.pinFile,
    "Pin file",
  );
  const includeDirectories =
    value.includeDirectories === undefined ? [] : value.includeDirectories;
  if (!Array.isArray(includeDirectories) || includeDirectories.length > 64)
    throw new Error("Invalid include directory list");
  includeDirectories.forEach((path) =>
    relativePath(path, "Include directory", true),
  );
  const defines = value.defines === undefined ? {} : value.defines;
  if (
    !defines ||
    typeof defines !== "object" ||
    Array.isArray(defines) ||
    Object.keys(defines).length > 64
  )
    throw new Error(
      "Defines must be a JSON object of macro names and string values",
    );
  for (const [name, value] of Object.entries(defines)) {
    if (
      !/^[A-Za-z_][A-Za-z0-9_]*$/.test(name) ||
      typeof value !== "string" ||
      /[\0\r\n]/.test(value)
    )
      throw new Error(`Invalid Verilog definition: ${name}`);
  }
  return {
    top,
    device: value.device,
    sources: [...sources],
    pinFile,
    includeDirectories: [...includeDirectories],
    defines: { ...defines },
  };
}

export function readVerilogProject(files, source) {
  const file = files.find((file) => file.path === projectConfigPath(source));
  if (!file)
    throw new Error(
      `Add ${projectConfigPath(source)} using Verilog project settings`,
    );
  if (file.data.byteLength > 1024 * 1024)
    throw new Error("Verilog project settings exceed 1 MiB");
  let value;
  try {
    value = JSON.parse(
      new TextDecoder("utf-8", { fatal: true }).decode(file.data),
    );
  } catch {
    throw new Error(`Invalid JSON in ${file.path}`);
  }
  const primary = source.split("/").pop();
  const project = normalizeVerilogProject(value, primary);
  const prefix = source.slice(0, source.lastIndexOf("/") + 1);
  for (const name of [...project.sources, project.pinFile]) {
    if (!files.some((file) => file.path === prefix + name))
      throw new Error(`Project file not found: ${prefix + name}`);
  }
  return project;
}

export function verilogArguments(project, primary) {
  return [
    "--top",
    project.top,
    "--pins",
    project.pinFile,
    ...project.sources
      .filter((path) => path !== primary)
      .flatMap((path) => ["--source", path]),
    ...project.includeDirectories.flatMap((path) => ["--include", path]),
    ...Object.entries(project.defines).flatMap(([name, value]) => [
      "--define",
      `${name}=${value}`,
    ]),
    project.device,
  ];
}

// Quote Yosys script words, independently of any shell quoting.
const quote = (value) =>
  '"' + value.replaceAll("\\", "\\\\").replaceAll('"', '\\"') + '"';
export function synthesisScript(project, source, output) {
  const systemVerilog = project.sources.some((path) => /\.sv$/i.test(path));
  return (
    [
      `read_verilog ${systemVerilog ? "-sv " : ""}${quote(source)}`,
      `hierarchy -check -top ${project.top}`,
      "tribuf",
      `synth -top ${project.top} -flatten -noabc -nofsm`,
      "dffunmap",
      "clean",
      "check -noinit -assert",
      "delete t:$scopeinfo",
      "setattr -unset src",
      "setattr -mod -unset src",
      "autoname",
      `write_edif -attrprop -pvector bra ${quote(output)}`,
    ].join(";\n") + ";\n"
  );
}

export function defaultVerilogFiles(path) {
  const stem = path.replace(/\.(v|sv)$/i, "");
  const primary = path.split("/").pop();
  const name = stem
    .split("/")
    .pop()
    .replace(/[^A-Za-z0-9_]/g, "_");
  const top = /^[A-Za-z_]/.test(name) ? name : "logic_" + name;
  const project = {
    top,
    device: "g22v10",
    sources: [primary],
    pinFile: stem.split("/").pop() + ".pins",
    includeDirectories: [],
    defines: {},
  };
  const designName =
    "rtl_" +
    Array.from(
      new TextEncoder().encode(stem.split("/").pop()).slice(0, 18),
      (byte) =>
        /[A-Za-z0-9]/.test(String.fromCharCode(byte))
          ? String.fromCharCode(byte)
          : "_",
    ).join("") +
    "_d0";
  const simulationHeader = `Name ${designName};\nPartNo ;\nDate ;\nRevision ;\nDesigner ;\nCompany ;\nAssembly ;\nLocation ;\nDevice g22v10;\n\n`;
  return [
    {
      path,
      text: `module ${top}(\n    input clk,\n    input reset,\n    output reg [3:0] count\n);\n    always @(posedge clk)\n        if (reset) count <= 4'd0;\n        else count <= count + 4'd1;\nendmodule\n`,
    },
    {
      path: stem + ".pins",
      text: "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n",
    },
    {
      path: stem + ".si",
      text: simulationHeader + "ORDER: P1,P2,P20,P21,P22,P23;\nVECTORS:\nC1LLLL\nC0LLLH\nC0LLHL\nC0LLHH\nC0LHLL\n",
    },
    { path: stem + ".rtl.json", text: JSON.stringify(project, null, 2) + "\n" },
  ];
}
