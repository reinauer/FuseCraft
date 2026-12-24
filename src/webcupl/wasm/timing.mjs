// SPDX-License-Identifier: BSD-2-Clause
// Each stage has a fresh virtual filesystem. No project files leave the worker.
export async function runTiming({ files, sources, top = "fusecraft_tb", cwd = "", onOutput }) {
  function projectPath(path) {
    if (typeof path !== "string" || !path || /[\\\0\r\n]/.test(path) ||
        path.split("/").some((part) => !part || part === "." || part === ".."))
      throw new Error(`Invalid timing simulation path: ${path}`);
    return `/project/${path}`;
  }
  if (!/^[A-Za-z_][A-Za-z0-9_$]*$/.test(top)) throw new Error("Invalid testbench module name");
  if (!Array.isArray(sources) || !sources.length) throw new Error("No timing simulation sources");
  const sourcePaths = sources.map(projectPath);
  const directory = cwd ? projectPath(cwd) : "/project";
  for (const file of files) projectPath(file.path);
  const stdout = [], stderr = [];
  const print = (stream, line) => {
    (stream === "stdout" ? stdout : stderr).push(line);
    onOutput?.(stream, line);
  };
  async function stage(factory, args, extra = {}) {
    const module = await factory({
      print: (line) => print("stdout", line),
      printErr: (line) => print("stderr", line),
    });
    module.FS.mkdirTree(directory);
    for (const file of files) {
      const path = projectPath(file.path);
      module.FS.mkdirTree(path.slice(0, path.lastIndexOf("/")));
      module.FS.writeFile(path, file.data);
    }
    for (const [path, data] of Object.entries(extra)) module.FS.writeFile(path, data);
    module.FS.chdir(directory);
    const host = globalThis.process?.versions?.node ? globalThis.process : null;
    const previous = host?.exitCode;
    let status;
    try { status = module.callMain(args); }
    finally { if (host) host.exitCode = previous; }
    if (!Number.isInteger(status)) throw new Error("The timing tool did not return an exit status");
    return { module, status };
  }
  const preprocessor = (await import("./icarus-ivlpp.mjs")).default;
  let result = await stage(preprocessor, ["-L", "-F", "/defines", "-f", "/sources", "-o", "/preprocessed.v"], {
    "/defines": "D:__ICARUS__=1\nD:FUSECRAFT_SDF_ANNOTATE=1\nD:FUSECRAFT_TIMING_CHECKS=1\n" + `I:${directory}\n`,
    "/sources": sourcePaths.join("\n") + "\n",
  });
  if (result.status) return { status: result.status, stdout, stderr, files: [] };
  const preprocessed = result.module.FS.readFile("/preprocessed.v");
  const compiler = (await import("./icarus-ivl.mjs")).default;
  result = await stage(compiler, ["-C", "/compiler.conf", "/preprocessed.v"], {
    "/preprocessed.v": preprocessed,
    "/compiler.conf": `basedir:/\nroot:${top}\nout:/simulation.vvp\ngeneration:2005\ngeneration:specify\n` +
      "functor:cprop\nfunctor:nodangle\nflag:DLL=vvp.tgt\n",
  });
  if (result.status) return { status: result.status, stdout, stderr, files: [] };
  const executable = result.module.FS.readFile("/simulation.vvp");
  const simulator = (await import("./icarus-vvp.mjs")).default;
  result = await stage(simulator, ["-n", "-m", "system", "-m", "v2005_math", "-m", "v2009", "-m", "va_math", "/simulation.vvp"], {
    "/simulation.vvp": executable,
  });
  const annotationFailure = [...stdout, ...stderr].find((line) =>
    /sdf/i.test(line) && /warning|error|unable|failed/i.test(line) &&
    !/TIMINGCHECK not supported|Timing checks are not supported/i.test(line));
  if (result.status || annotationFailure) {
    if (annotationFailure) print("stderr", "Timing simulation failed to apply all SDF propagation delays.");
    return { status: result.status || 1, stdout, stderr, files: [] };
  }
  const recordings = [];
  function collect(path) {
    for (const name of result.module.FS.readdir(path)) {
      if (name === "." || name === "..") continue;
      const full = `${path}/${name}`;
      const mode = result.module.FS.stat(full).mode;
      if (result.module.FS.isDir(mode)) collect(full);
      else if (/\.vcd$/i.test(name)) {
        if (result.module.FS.stat(full).size > 64 * 1024 * 1024)
          throw new Error("Timing recording exceeds 64 MiB");
        recordings.push({ path: full.slice(9), data: result.module.FS.readFile(full) });
      }
    }
  }
  collect("/project");
  return { status: result.status, stdout, stderr, files: recordings };
}
