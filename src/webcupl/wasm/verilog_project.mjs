// SPDX-License-Identifier: BSD-2-Clause
export const isVerilog = (path) => /\.(v|sv)$/i.test(path);
export const isVhdl = (path) => /\.(vhd|vhdl)$/i.test(path);
export const isRtl = (path) => isVerilog(path) || isVhdl(path);
export const designStem = (path) =>
  path.replace(/\.(pld|pds|abl|v|sv|vhd|vhdl|jed)$/i, "");
export const projectConfigPath = (path) => designStem(path) + ".rtl.json";
const vhdlIdentifier = /^[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)*$/;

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
  const vhdl = isVhdl(primary);
  const language = vhdl ? "VHDL" : "Verilog";
  if (!value || typeof value !== "object" || Array.isArray(value))
    throw new Error(`The ${language} project settings must be a JSON object`);
  const keys = [
    "top",
    "device",
    "sources",
    "pinFile",
    "includeDirectories",
    "defines",
    ...(vhdl
      ? [
          "architecture",
          "vhdlStandard",
          "workLibrary",
          "generics",
          "librarySources",
        ]
      : []),
  ];
  for (const key of Object.keys(value))
    if (!keys.includes(key))
      throw new Error(`Unknown ${language} project setting: ${key}`);
  const top = value.top === undefined ? designStem(primary) : value.top;
  if (
    typeof top !== "string" ||
    !(vhdl ? vhdlIdentifier : /^[A-Za-z_][A-Za-z0-9_$]*$/).test(top)
  )
    throw new Error(
      vhdl
        ? "Enter a valid VHDL top entity name"
        : "Enter a valid Verilog top module name",
    );
  if (typeof value.device !== "string" || !/^[A-Za-z0-9_]+$/.test(value.device))
    throw new Error(`Select a device in the ${language} project settings`);
  const sources = value.sources === undefined ? [primary] : value.sources;
  if (!Array.isArray(sources) || !sources.length || sources.length > 65)
    throw new Error(`List between one and 65 ${language} source files`);
  for (const path of sources) {
    relativePath(path, "Source file");
    if (!(vhdl ? isVhdl(path) : isVerilog(path)))
      throw new Error(
        vhdl
          ? "VHDL source files must end in .vhd or .vhdl; mixed-language projects are not supported"
          : "Verilog source files must end in .v or .sv",
      );
  }
  if (!sources.includes(primary))
    throw new Error("The source list must include the primary file");
  if (new Set(sources).size !== sources.length)
    throw new Error("The source list contains duplicates");
  const pinFile = relativePath(
    value.pinFile === undefined ? designStem(primary) + ".pins" : value.pinFile,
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
  if (vhdl) {
    if (includeDirectories.length || Object.keys(defines).length)
      throw new Error(
        "VHDL projects use libraries and generics instead of include directories and definitions",
      );
    const architecture =
      value.architecture === undefined ? "" : value.architecture;
    if (
      typeof architecture !== "string" ||
      (architecture && !vhdlIdentifier.test(architecture))
    )
      throw new Error("Enter a valid VHDL architecture name");
    const vhdlStandard =
      value.vhdlStandard === undefined ? "08" : value.vhdlStandard;
    if (vhdlStandard !== "93" && vhdlStandard !== "08")
      throw new Error("Select VHDL-1993 or VHDL-2008");
    const workLibrary =
      value.workLibrary === undefined ? "work" : value.workLibrary;
    if (typeof workLibrary !== "string" || !vhdlIdentifier.test(workLibrary))
      throw new Error("Enter a valid VHDL work library name");
    const generics = value.generics === undefined ? {} : value.generics;
    if (
      !generics ||
      typeof generics !== "object" ||
      Array.isArray(generics) ||
      Object.keys(generics).length > 64
    )
      throw new Error("Generics must be an object of names and string values");
    const genericNames = new Set();
    for (const [name, setting] of Object.entries(generics)) {
      if (
        !vhdlIdentifier.test(name) ||
        typeof setting !== "string" ||
        !setting ||
        /[\0\r\n]/.test(setting)
      )
        throw new Error(`Invalid VHDL generic: ${name}`);
      if (genericNames.has(name.toLowerCase()))
        throw new Error(`Duplicate VHDL generic: ${name}`);
      genericNames.add(name.toLowerCase());
    }
    const librarySources =
      value.librarySources === undefined ? [] : value.librarySources;
    if (!Array.isArray(librarySources) || librarySources.length > 64)
      throw new Error("List at most 64 dependency library source files");
    const libraryFiles = new Set();
    for (const entry of librarySources) {
      if (
        !entry ||
        typeof entry !== "object" ||
        Array.isArray(entry) ||
        Object.keys(entry).some((key) => !["library", "path"].includes(key)) ||
        typeof entry.library !== "string" ||
        !vhdlIdentifier.test(entry.library)
      )
        throw new Error(
          "Each library source needs a valid library name and relative path",
        );
      relativePath(entry.path, "Library source");
      if (!isVhdl(entry.path))
        throw new Error("Library source files must end in .vhd or .vhdl");
      const key = entry.library.toLowerCase() + "\0" + entry.path;
      if (libraryFiles.has(key))
        throw new Error("The library source list contains duplicates");
      libraryFiles.add(key);
    }
    return {
      top,
      device: value.device,
      sources: [...sources],
      pinFile,
      architecture,
      vhdlStandard,
      workLibrary,
      generics: { ...generics },
      librarySources: librarySources.map(({ library, path }) => ({
        library,
        path,
      })),
    };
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
      `Add ${projectConfigPath(source)} using ${isVhdl(source) ? "VHDL" : "Verilog"} project settings`,
    );
  if (file.data.byteLength > 1024 * 1024)
    throw new Error("RTL project settings exceed 1 MiB");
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
  for (const name of [
    ...project.sources,
    project.pinFile,
    ...(project.librarySources ?? []).map((entry) => entry.path),
  ]) {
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
    ...(project.includeDirectories ?? []).flatMap((path) => [
      "--include",
      path,
    ]),
    ...Object.entries(project.defines ?? {}).flatMap(([name, value]) => [
      "--define",
      `${name}=${value}`,
    ]),
    ...(isVhdl(primary)
      ? [
          "--vhdl-standard",
          project.vhdlStandard,
          "--work-library",
          project.workLibrary,
          ...(project.architecture
            ? ["--architecture", project.architecture]
            : []),
          ...Object.entries(project.generics).flatMap(([name, value]) => [
            "--generic",
            `${name}=${value}`,
          ]),
          ...project.librarySources.flatMap(({ library, path }) => [
            "--library-source",
            `${library}=${path}`,
          ]),
        ]
      : []),
    project.device,
  ];
}

// Quote Yosys script words, independently of any shell quoting.
const quote = (value) =>
  '"' + value.replaceAll("\\", "\\\\").replaceAll('"', '\\"') + '"';
export function synthesisScript(project, source, output) {
  const systemVerilog = project.sources.some((path) => /\.sv$/i.test(path));
  const top = project.sources.some(isVhdl) ? "__fusecraft_vhdl_top" : project.top;
  return (
    [
      `read_verilog ${systemVerilog ? "-sv " : ""}${quote(source)}`,
      `hierarchy -check -top ${top}`,
      "tribuf",
      `synth -top ${top} -flatten -noabc -nofsm`,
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
  const vhdl = isVhdl(path);
  const stem = designStem(path);
  const primary = path.split("/").pop();
  const name = stem
    .split("/")
    .pop()
    .replace(/[^A-Za-z0-9_]/g, "_");
  const cleaned = vhdl ? name.replace(/_+/g, "_").replace(/^_|_$/g, "") : name;
  const top = (vhdl ? /^[A-Za-z]/ : /^[A-Za-z_]/).test(cleaned)
    ? cleaned
    : "logic_" + (cleaned || "design");
  const project = {
    top,
    device: "g22v10",
    sources: [primary],
    pinFile: stem.split("/").pop() + ".pins",
    ...(vhdl
      ? {
          vhdlStandard: "08",
          workLibrary: "work",
          architecture: "rtl",
          generics: {},
          librarySources: [],
        }
      : { includeDirectories: [], defines: {} }),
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
      text: vhdl
        ? `library ieee;\nuse ieee.std_logic_1164.all;\nuse ieee.numeric_std.all;\n\nentity ${top} is\n    port (clk, reset : in std_logic;\n          count : out unsigned(3 downto 0));\nend entity;\n\narchitecture rtl of ${top} is\n    signal value : unsigned(3 downto 0);\nbegin\n    count <= value;\n    process(clk)\n    begin\n        if rising_edge(clk) then\n            if reset = '1' then value <= (others => '0');\n            else value <= value + 1;\n            end if;\n        end if;\n    end process;\nend architecture;\n`
        : `module ${top}(\n    input clk,\n    input reset,\n    output reg [3:0] count\n);\n    always @(posedge clk)\n        if (reset) count <= 4'd0;\n        else count <= count + 4'd1;\nendmodule\n`,
    },
    {
      path: stem + ".pins",
      text: "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n",
    },
    {
      path: stem + ".si",
      text:
        simulationHeader +
        "ORDER: P1,P2,P20,P21,P22,P23;\nVECTORS:\nC1LLLL\nC0LLLH\nC0LLHL\nC0LLHH\nC0LHLL\n",
    },
    { path: stem + ".rtl.json", text: JSON.stringify(project, null, 2) + "\n" },
  ];
}
