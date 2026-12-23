import createCompiler from "./cupl.mjs";
import createSimulator from "./csim.mjs";
import createComparer from "./jedcompare.mjs";
import { availableFitters } from "./fitters.mjs";

function projectPath(path) {
  if (
    typeof path !== "string" ||
    !path ||
    path.split("/").some((part) => !part || part === "." || part === "..") ||
    /[\\\0]/.test(path)
  )
    throw new Error(`Invalid project path: ${path}`);
  return `/project/${path}`;
}

function writeFiles(FS, files) {
  for (const { path, data } of files) {
    const fullPath = projectPath(path);
    FS.mkdirTree(fullPath.slice(0, fullPath.lastIndexOf("/")));
    FS.writeFile(fullPath, data);
  }
}

function readFiles(FS, directory = "/project") {
  const files = [];
  for (const name of FS.readdir(directory).sort()) {
    if (name === "." || name === "..") continue;
    const path = `${directory}/${name}`;
    const mode = FS.stat(path).mode;
    if (FS.isDir(mode)) files.push(...readFiles(FS, path));
    else if (FS.isFile(mode))
      files.push({
        path: path.slice("/project/".length),
        data: FS.readFile(path),
      });
  }
  return files;
}

function invoke(module, args) {
  // Emscripten sets the Node host's exit code even when callMain catches exit.
  const host = globalThis.process?.versions?.node ? globalThis.process : null;
  const previous = host?.exitCode;
  try {
    const status = module.callMain([...args]);
    if (!Number.isInteger(status))
      throw new Error("The tool did not return an exit status");
    return status;
  } finally {
    if (host) host.exitCode = previous;
  }
}

// Each invocation owns fresh globals and a virtual filesystem. No host files
// are mounted, including under Node. The worker can terminate the whole job.
// input is the text of standard input (cupl --new-design - reads its spec
// there); without it the tools read an empty standard input.
export async function runTool({
  tool,
  args,
  files,
  library,
  epoch,
  cwd = "",
  fitterMode = "legacy",
  input = "",
  onOutput,
}) {
  if (
    ![
      "cupl",
      "csim",
      "jedcompare",
      "machfitr",
      "xc95fit",
      "fit1502",
      "fit1504",
      "fit1508",
    ].includes(tool)
  )
    throw new Error(`Unknown tool: ${tool}`);
  if (epoch !== undefined && (!Number.isSafeInteger(epoch) || epoch < 0))
    throw new Error("The output timestamp must be a nonnegative integer");
  if (!["legacy", "extended"].includes(fitterMode))
    throw new Error("Unknown fitter mode");
  for (const file of files) projectPath(file.path);
  const directory = cwd ? projectPath(cwd) : "/project";
  if (typeof input !== "string") throw new Error("Standard input must be text");
  const stdinBytes = new TextEncoder().encode(input);
  let stdinOffset = 0;
  // The new-design generators run no fitter.
  const generator =
    tool === "cupl" &&
    args.some((arg) => arg === "--new-design" || arg === "--new-simulation");
  const stdout = [],
    stderr = [];
  const common = {
    print: (line) => {
      stdout.push(line);
      onOutput?.("stdout", line);
    },
    printErr: (line) => {
      stderr.push(line);
      onOutput?.("stderr", line);
    },
    stdin: () =>
      stdinOffset < stdinBytes.length ? stdinBytes[stdinOffset++] : null,
    preRun: [
      ({ FS, ENV }) => {
        FS.mkdir("/library");
        FS.writeFile("/library/fusecraft.dl", library);
        FS.mkdirTree(directory);
        FS.chdir(directory);
        ENV.FUSECRAFT_SHARE = "/library";
        ENV.FUSECRAFT_FIT150X_MODE = fitterMode;
        ENV.PATH = "/bin";
        if (epoch !== undefined) ENV.SOURCE_DATE_EPOCH = String(epoch);
      },
    ],
  };
  // Prepare the fitters before entering the compiler so its synchronous
  // phase handoff remains unchanged. Each fitter owns its virtual files.
  const engines = new Map();
  const requested = generator
    ? []
    : tool === "cupl"
      ? availableFitters
      : tool === "machfitr" || tool === "xc95fit"
        ? [tool]
        : tool.startsWith("fit150")
          ? ["fit150x"]
          : [];
  await Promise.all(
    requested.map(async (name) => {
      if (!availableFitters.includes(name))
        throw new Error(`This build does not include the ${name} fitter`);
      const { default: createFitter } =
        name === "machfitr"
          ? await import("./machfitr.mjs")
          : name === "xc95fit"
            ? await import("./xc95fit.mjs")
          : await import("./fit150x.mjs");
      engines.set(
        name,
        await createFitter({
          ...common,
          thisProgram: tool === "cupl" ? name : tool,
        }),
      );
    }),
  );
  if (tool === "machfitr" || tool === "xc95fit" || tool.startsWith("fit150")) {
    const fitter = engines.get(tool.startsWith("fit150") ? "fit150x" : tool);
    writeFiles(fitter.FS, files);
    const status = invoke(fitter, args);
    return { status, stdout, stderr, files: readFiles(fitter.FS) };
  }
  const factory =
    tool === "cupl"
      ? createCompiler
      : tool === "csim"
        ? createSimulator
        : createComparer;
  const module = await factory({
    ...common,
    thisProgram: tool,
  });
  writeFiles(module.FS, files);
  if (tool === "cupl" && !generator) {
    module.FS.mkdir("/bin");
    const names = availableFitters.flatMap((name) =>
      name === "fit150x" ? ["fit1502", "fit1504", "fit1508"] : [name],
    );
    for (const name of names) {
      module.FS.writeFile(`/bin/${name}`, new Uint8Array());
      module.FS.chmod(`/bin/${name}`, 0o755);
    }
    let used = false;
    module.runFitter = (argv) => {
      const name = argv[0].replaceAll("\\", "/").split("/").pop().toLowerCase();
      const deviceOption = argv.findIndex((arg) => /^-dev(?:ice)?$/i.test(arg));
      const atf = /^fit150[248]$/.test(name);
      if (!names.includes(name) || used) return -1;
      if (
        atf &&
        (deviceOption < 0 || !argv[deviceOption + 1]?.includes(name.slice(3)))
      )
        return -1;
      const fitter = engines.get(atf ? "fit150x" : name);
      used = true;
      writeFiles(fitter.FS, readFiles(module.FS));
      const status = invoke(fitter, argv.slice(1));
      writeFiles(module.FS, readFiles(fitter.FS));
      return status;
    };
  }
  const status = invoke(module, args);
  return { status, stdout, stderr, files: readFiles(module.FS) };
}
