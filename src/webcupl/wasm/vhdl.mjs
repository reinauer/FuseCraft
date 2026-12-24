// SPDX-License-Identifier: BSD-2-Clause
const identifier = /^[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)*$/;
const text = new TextDecoder("utf-8", { fatal: true });

// Bounds come from GHDL's elaborated types, rather than source expressions or
// normalized Verilog widths. A one-element array must remain an indexed port.
export function vhdlPortMetadata(data) {
  if (!(data instanceof Uint8Array) || data.byteLength > 1024 * 1024)
    throw new Error("VHDL synthesis produced invalid port metadata");
  const lines = text.decode(data).replaceAll("\r\n", "\n").split("\n");
  if (lines.shift() !== "FUSECRAFT_VHDL_PORTS\t1" || lines.pop() !== "")
    throw new Error("Unsupported VHDL port metadata format");
  const header = lines.shift()?.split("\t");
  const validName = (name) =>
    typeof name === "string" && name.length < 1024 && identifier.test(name);
  if (header?.length !== 2 || header[0] !== "TOP" || !validName(header[1]))
    throw new Error("Invalid VHDL top entity metadata");
  const names = new Set();
  let bits = 0;
  const ports = lines.map((line) => {
    const fields = line.split("\t");
    const [tag, name, mode, kind, leftText, rightText] = fields;
    if (
      fields.length !== 6 ||
      tag !== "PORT" ||
      !validName(name) ||
      !["input", "output", "inout"].includes(mode) ||
      !["scalar", "vector"].includes(kind) ||
      !/^-?\d+$/.test(leftText) ||
      !/^-?\d+$/.test(rightText)
    )
      throw new Error("Invalid VHDL port metadata");
    const left = Number(leftText),
      right = Number(rightText);
    if (
      ![left, right].every(
        (value) =>
          Number.isInteger(value) &&
          value >= -2147483648 &&
          value <= 2147483647,
      ) ||
      (kind === "scalar" && (left !== 0 || right !== 0))
    )
      throw new Error("Invalid VHDL port bounds");
    if (names.has(name.toLowerCase()))
      throw new Error("Duplicate VHDL port metadata");
    names.add(name.toLowerCase());
    bits += kind === "scalar" ? 1 : Math.abs(left - right) + 1;
    if (bits > 65536) throw new Error("VHDL top-level ports exceed 65536 bits");
    return { name, mode, kind, left, right };
  });
  return { top: header[1], ports };
}

// GHDL writes module and port names as the source spells them, while the
// port metadata holds lower-case identifiers. Verilog names are
// case-sensitive, so the instance takes its names from the netlist's header
// of the top module; a name the netlist does not show keeps the metadata form.
export function vhdlNetlistNames(netlist, top, ports) {
  const names = new Map();
  const identifier = /\\(\S+)|([A-Za-z_][A-Za-z0-9_$]*)/y;
  const header = /^[ \t]*module\s+(?:\\(\S+)|([A-Za-z_][A-Za-z0-9_$]*))/gm;
  let match;
  while ((match = header.exec(netlist))) {
    const module = match[1] ?? match[2];
    if (module.toLowerCase() !== top.toLowerCase()) continue;
    let i = header.lastIndex;
    while (/\s/.test(netlist[i] ?? "")) i++;
    if (netlist[i] !== "(") break;
    let entry = [], depth = 0;
    const finish = () => {
      const name = entry.at(-1);
      const port = name && ports.find((p) => p.name.toLowerCase() === name.toLowerCase());
      if (port) names.set(port.name, name);
      entry = [];
    };
    for (i++; i < netlist.length; ) {
      if (netlist.startsWith("(*", i)) {
        i += 2;
        while (i < netlist.length && !netlist.startsWith("*)", i)) {
          if (netlist[i] === '"')
            for (i++; i < netlist.length && netlist[i] !== '"'; i++)
              if (netlist[i] === "\\") i++;
          i++;
        }
        i += 2;
        continue;
      }
      identifier.lastIndex = i;
      const word = identifier.exec(netlist);
      if (word) {
        if (!depth) entry.push(word[1] ?? word[2]);
        i = identifier.lastIndex;
        continue;
      }
      const ch = netlist[i];
      if (ch === "[" || ch === "(") depth++;
      else if ((ch === "]" || ch === ")") && depth) depth--;
      else if (ch === "," || ch === ")") {
        finish();
        if (ch === ")") break;
      }
      i++;
    }
    return { top: module, names };
  }
  return { top, names };
}

export function wrapVhdlPorts(verilog, metadata) {
  if (!(verilog instanceof Uint8Array))
    throw new Error("VHDL synthesis produced no Verilog netlist");
  const metadataPorts = vhdlPortMetadata(metadata);
  const ports = metadataPorts.ports;
  const netlist = text.decode(verilog);
  const { top, names } = vhdlNetlistNames(netlist, metadataPorts.top, ports);
  // Escaping also handles VHDL identifiers which are Verilog keywords.
  const name = (value) => `\\${value} `;
  // Expose individual escaped bit names. Yosys collapses singleton arrays
  // and cannot represent every valid VHDL index as a Verilog range offset.
  const bits = (port) =>
    port.kind === "scalar"
      ? [name(port.name)]
      : Array.from(
          { length: Math.abs(port.left - port.right) + 1 },
          (_, offset) =>
            name(
              `${port.name}[${port.left + offset * (port.left <= port.right ? 1 : -1)}]`,
            ),
        );
  const declarations = ports.flatMap((port) =>
    bits(port).map((bit) => `  ${port.mode} ${bit}`),
  );
  const connections = ports.map((port) => {
    const values = bits(port);
    return `  .${name(names.get(port.name) ?? port.name)}(${values.length === 1 ? values[0] : `{${values.join(", ")}}`})`;
  });
  return new TextEncoder().encode(
    netlist +
      `\nmodule __fusecraft_vhdl_top (\n${declarations.join(",\n")}\n);\n` +
      `${name(top)} __fusecraft_vhdl_design (\n${connections.join(",\n")}\n);\nendmodule\n`,
  );
}

export async function preprocessVhdl(files, source, project, onOutput, runner) {
  const prefix = source.slice(0, source.lastIndexOf("/") + 1);
  const primary = source.slice(prefix.length);
  const sourcePath = (path) => "/project/" + prefix + path;
  const work = project.workLibrary.toLowerCase();
  const output = "/fusecraft-vhdl.v",
    metadata = "/fusecraft-vhdl.ports";
  const args = [
    "--synth",
    `--std=${project.vhdlStandard}`,
    `--work=${work}`,
    "--out=verilog",
    `-o=${output}`,
    `--fusecraft-ports=${metadata}`,
    ...Object.entries(project.generics).map(
      ([name, value]) => `-g${name}=${value}`,
    ),
  ];
  for (const { library, path } of project.librarySources)
    args.push(`--work=${library.toLowerCase()}`, sourcePath(path));
  args.push(
    `--work=${work}`,
    ...project.sources.filter((path) => path !== primary).map(sourcePath),
    sourcePath(primary),
    "-e",
    project.top.toLowerCase(),
  );
  if (project.architecture) args.push(project.architecture.toLowerCase());
  onOutput?.("stdout", "Loading VHDL synthesis tools…");
  const runGhdl = runner ?? (await import("./ghdl/ghdl.js")).runGhdl;
  const result = await runGhdl({
    files,
    args,
    cwd: prefix.replace(/\/$/, ""),
    onOutput,
    outputs: [output, metadata],
  });
  if (!Number.isInteger(result.status))
    throw new Error("GHDL did not return an exit status");
  if (result.status) return result;
  const get = (path) => result.files?.find((file) => file.path === path)?.data;
  return {
    status: 0,
    stdout: result.stdout ?? [],
    stderr: result.stderr ?? [],
    data: wrapVhdlPorts(get(output), get(metadata)),
  };
}
