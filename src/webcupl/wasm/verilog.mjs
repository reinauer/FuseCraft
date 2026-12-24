// SPDX-License-Identifier: BSD-2-Clause
import {
  readVerilogProject,
  designStem,
  synthesisScript,
  isVhdl,
} from "./verilog_project.mjs";
import { preprocessVhdl } from "./vhdl.mjs";

function tree(files) {
  const root = Object.create(null);
  for (const { path, data } of files) {
    const names = path.split("/");
    if (
      !names.length ||
      names.some((name) => !name || name === "." || name === "..") ||
      /[\\\0-\x1f]/.test(path)
    )
      throw new Error(`Invalid project path: ${path}`);
    let directory = root;
    for (const part of names.slice(0, -1)) {
      if (
        directory[part] instanceof Uint8Array ||
        typeof directory[part] === "string"
      )
        throw new Error(`A project file is also a directory: ${path}`);
      directory = directory[part] ??= Object.create(null);
    }
    directory[names.at(-1)] = data;
  }
  return root;
}
function readTree(files, path) {
  let node = files;
  for (const part of path.split("/")) node = node?.[part];
  return typeof node === "string" ? new TextEncoder().encode(node) : node;
}
function temporaryPath(files, name) {
  while (files.some(({ path }) => path === name || path.startsWith(name + "/")))
    name = "_" + name;
  return name;
}

// Preprocess with Icarus using its argument files, so directory names and
// macro values never have to pass through Yosys's command-script tokenizer.
export async function preprocessVerilog(
  files,
  source,
  project,
  onOutput,
  factory,
) {
  const prefix = source.slice(0, source.lastIndexOf("/") + 1);
  const directory = "/project/" + prefix;
  const stdout = [],
    stderr = [];
  const print = (stream, line) => {
    (stream === "stdout" ? stdout : stderr).push(line);
    onOutput?.(stream, line);
  };
  const create = factory ?? (await import("./icarus-ivlpp.mjs")).default;
  const module = await create({
    print: (line) => print("stdout", line),
    printErr: (line) => print("stderr", line),
  });
  for (const file of files) {
    const path = "/project/" + file.path;
    module.FS.mkdirTree(path.slice(0, path.lastIndexOf("/")));
    module.FS.writeFile(path, file.data);
  }
  module.FS.mkdirTree(directory);
  module.FS.chdir(directory);
  module.FS.writeFile(
    "/defines",
    "D:__ICARUS__=1\nD:SYNTHESIS=1\nD:YOSYS=1\nrelative include:true\n" +
      Object.entries(project.defines)
        .map(([name, value]) => `D:${name}=${value}\n`)
        .join("") +
      `I:${directory}\n` +
      project.includeDirectories
        .map((path) => `I:${directory}${path}\n`)
        .join(""),
  );
  module.FS.writeFile(
    "/sources",
    [
      source.slice(prefix.length),
      ...project.sources.filter((path) => path !== source.slice(prefix.length)),
    ]
      .map((path) => directory + path)
      .join("\n") + "\n",
  );
  const host = globalThis.process?.versions?.node ? globalThis.process : null;
  const previous = host?.exitCode;
  let status;
  try {
    status = module.callMain([
      "-L",
      "-F",
      "/defines",
      "-f",
      "/sources",
      "-o",
      "/preprocessed.v",
    ]);
  } finally {
    if (host) host.exitCode = previous;
  }
  if (!Number.isInteger(status))
    throw new Error("The Verilog preprocessor did not return an exit status");
  const data = status
    ? undefined
    : new TextEncoder().encode(
        new TextDecoder()
          .decode(module.FS.readFile("/preprocessed.v"))
          .replace(
            /^(`line[ \t]+\d+[ \t]+")([^\r\n]*)("[^\r\n]*)$/gm,
            (_, start, file, end) =>
              start + encodeURI(file).replaceAll('"', "%22") + end,
          ),
      );
  return { status, stdout, stderr, data };
}

export async function runVerilog(job, dependencies = {}) {
  const { source, files, args, onOutput } = job;
  const project = readVerilogProject(files, source);
  const prefix = source.slice(0, source.lastIndexOf("/") + 1);
  const edif = designStem(source) + ".edf";
  tree(files); // Validate all virtual paths before creating either tool instance.
  const vhdl = isVhdl(source);
  const preprocessed = vhdl
    ? await (dependencies.preprocessVhdl ?? preprocessVhdl)(
        files,
        source,
        project,
        onOutput,
        dependencies.runGhdl,
      )
    : await (dependencies.preprocessVerilog ?? preprocessVerilog)(
        files,
        source,
        project,
        onOutput,
      );
  if (preprocessed.status) return { ...preprocessed, files };
  // Keep project filenames out of Yosys's command tokenizer. The EDIF is
  // published under the original design name only after synthesis returns.
  const input = temporaryPath(files, "__fusecraft_rtl.v");
  const output = temporaryPath(files, "__fusecraft_rtl.edf");
  const script = synthesisScript(project, input, output);
  const stdout = [...preprocessed.stdout],
    stderr = [...preprocessed.stderr];
  const decoders = {};
  const stream = (name, lines) => {
    const decoder = new TextDecoder();
    let pending = "";
    const emit = (bytes) => {
      pending += bytes
        ? decoder.decode(bytes, { stream: true })
        : decoder.decode();
      let index;
      while ((index = pending.indexOf("\n")) >= 0) {
        const line = pending.slice(0, index).replace(/\r$/, "");
        pending = pending.slice(index + 1);
        lines.push(line);
        onOutput?.(name, line);
      }
      if (!bytes && pending) {
        lines.push(pending);
        onOutput?.(name, pending);
        pending = "";
      }
    };
    decoders[name] = () => emit(null);
    return emit;
  };
  onOutput?.(
    "stdout",
    vhdl
      ? "Mapping VHDL logic to the device…"
      : "Loading Verilog synthesis tools…",
  );
  const runYosys =
    dependencies.runYosys ?? (await import("./yosys/bundle.js")).runYosys;
  let result;
  const progress = new Map();
  try {
    result = await runYosys(
      ["--no-color", "-Q", "-T", "-e", "Exporting x-bit", "-p", script],
      tree([...files, { path: input, data: preprocessed.data }]),
      {
        decodeASCII: false,
        stdout: stream("stdout", stdout),
        stderr: stream("stderr", stderr),
        fetchProgress({ source: name, totalLength, doneLength }) {
          const percent = totalLength
            ? Math.floor((doneLength / totalLength) * 10) * 10
            : 0;
          if (percent && percent !== progress.get(name)) {
            progress.set(name, percent);
            onOutput?.("stdout", `Loading synthesis tools: ${percent}%`);
          }
        },
      },
    );
  } catch (error) {
    if (typeof error?.code === "number")
      return { status: error.code || 1, stdout, stderr, files };
    throw error;
  } finally {
    Object.values(decoders).forEach((flush) => flush());
  }
  const data = readTree(result, output);
  if (!(data instanceof Uint8Array))
    throw new Error(
      `${vhdl ? "VHDL" : "Verilog"} synthesis produced no EDIF netlist`,
    );
  const compiled = await (
    dependencies.runTool ?? (await import("./run.mjs")).runTool
  )({
    ...job,
    tool: "cupl",
    args: [
      ...args,
      "--edif",
      edif.slice(prefix.length),
      "--pins",
      project.pinFile,
      project.device,
      "./" + source.slice(prefix.length),
    ],
    files: [
      ...files.filter((file) => file.path !== edif),
      { path: edif, data },
    ],
  });
  return {
    ...compiled,
    stdout: [...stdout, ...compiled.stdout],
    stderr: [...stderr, ...compiled.stderr],
  };
}
