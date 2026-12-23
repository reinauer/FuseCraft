// SPDX-License-Identifier: BSD-2-Clause
// The synthesizer and all project data stay in this worker's private memory.
let assetPromise;
async function asset(name) {
  const url = new URL(name, import.meta.url);
  if (url.protocol === 'file:') {
    const { readFile } = await import('node:fs/promises');
    return new Uint8Array(await readFile(url));
  }
  const response = await fetch(url);
  if (!response.ok) throw new Error(`Cannot load GHDL ${name}: ${response.status}`);
  return new Uint8Array(await response.arrayBuffer());
}
function relativePath(path, empty = false) {
  if (empty && path === '') return '';
  if (
    typeof path !== 'string' ||
    /[\\\0\r\n]/.test(path) ||
    /^[A-Za-z]:/.test(path) ||
    path.split('/').some((part) => !part || part === '.' || part === '..')
  )
    throw new Error('GHDL requires portable relative project paths');
  return path;
}
export async function runGhdl({
  files = [],
  cwd = '',
  args = [],
  onOutput = () => {},
  outputs = [],
} = {}) {
  const stdout = [],
    stderr = [];
  const emit = (stream, value) => {
    const line = String(value);
    (stream === 'stdout' ? stdout : stderr).push(line);
    onOutput(stream, line);
  };
  const host = globalThis.process?.versions?.node ? globalThis.process : null;
  const previousExit = host?.exitCode;
  let status = 1,
    module;
  try {
    const directory = relativePath(cwd, true);
    if (
      !Array.isArray(args) ||
      !args.every((arg) => typeof arg === 'string' && !arg.includes('\0'))
    )
      throw new Error('Invalid GHDL argument');
    if (!Array.isArray(files) || !Array.isArray(outputs)) throw new Error('Invalid GHDL files');
    for (const path of outputs) {
      if (typeof path !== 'string' || !path.startsWith('/'))
        throw new Error('Invalid GHDL output path');
      relativePath(path.slice(1));
    }
    const staged = files.map(({ path, data }) => {
      if (!(data instanceof Uint8Array)) throw new Error('Invalid GHDL file data');
      return { path: '/project/' + relativePath(path), data };
    });
    if (!assetPromise)
      assetPromise = Promise.all([
        asset('ghdl-core.wasm'),
        asset('ghdl-core.data'),
        import('./ghdl-core.js'),
      ]).catch((error) => {
        assetPromise = undefined;
        throw error;
      });
    const [wasm, data, { default: createGhdl }] = await assetPromise;
    module = await createGhdl({
      noInitialRun: true,
      wasmBinary: wasm,
      getPreloadedPackage: () =>
        data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength),
      print: (line) => emit('stdout', line),
      printErr: (line) => emit('stderr', line),
      quit: (code, error) => {
        status = code;
        throw error;
      },
      onExit: (code) => {
        status = code;
      },
    });
    module.FS.mkdirTree('/project');
    for (const { path, data: bytes } of staged) {
      module.FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
      module.FS.writeFile(path, bytes);
    }
    module.FS.mkdirTree('/project/' + directory);
    module.FS.chdir('/project/' + directory);
    const encoder = new TextEncoder();
    const pointers = ['/opt/ghdl/bin/ghdl', ...args].map((arg) => {
      const bytes = encoder.encode(arg);
      const pointer = module._malloc(bytes.length + 1);
      if (!pointer) throw new Error('GHDL ran out of memory preparing arguments');
      module.HEAPU8.set(bytes, pointer);
      module.HEAPU8[pointer + bytes.length] = 0;
      return pointer;
    });
    const argv = module._malloc((pointers.length + 1) * 4);
    if (!argv) throw new Error('GHDL ran out of memory preparing arguments');
    module.HEAPU32.set([...pointers, 0], argv / 4);
    status = module._fusecraft_ghdl_run(pointers.length, argv);
    for (const pointer of pointers) module._free(pointer);
    module._free(argv);
    if (!Number.isInteger(status)) throw new Error('GHDL did not return an exit status');
  } catch (error) {
    if (error?.name === 'ExitStatus' && Number.isInteger(error.status)) {
      status = error.status;
    } else {
      status = Number.isInteger(status) && status !== 0 ? status : 1;
      emit('stderr', error?.message || error);
    }
  } finally {
    // A failed tool invocation must not change the embedding Node process.
    if (host) host.exitCode = previousExit;
  }
  const generated = [];
  if (status === 0)
    for (const path of outputs) {
      try {
        generated.push({ path, data: module.FS.readFile(path).slice() });
      } catch {
        /* The caller checks which requested outputs are required. */
      }
    }
  return { status, stdout, stderr, files: generated };
}
