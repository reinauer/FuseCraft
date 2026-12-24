// SPDX-License-Identifier: BSD-2-Clause
import { isRtl, isVhdl, designStem, readVerilogProject } from '../../wasm/verilog_project.mjs';
import { parseDesign, parseDiagnostics, parseWaveform, type DeviceCatalog } from './artifacts.ts';
import type { BrowserToolProject, BrowserFile } from './browser_storage.ts';
import type { Diagnostic, GeneratorResult, Job, WorkspaceBackend } from './workspace';
import {
  addLc4kPreload,
  makeTimingStimulus,
  parseTimingNetlist,
  timingFitterCommand,
} from './timing_stimulus.ts';
import { timingDiagnostics } from './timing_diagnostics.ts';
import {
  compilerArgs,
  compareArgs,
  normalizeToolOptions,
  type ToolOptions,
} from './tool_options.ts';

type Result = { status: number; stdout: string[]; stderr: string[]; files: BrowserFile[] };
const decode = (files: BrowserFile[], path: string) => {
  const data = files.find((file) => file.path === path)?.data;
  if (!data) return '';
  try {
    return new TextDecoder('utf-8', { fatal: true }).decode(data);
  } catch {
    return Array.from(data, (c) => String.fromCharCode(c)).join('');
  }
};
const emptyJob = (): Job => ({
  id: '',
  running: false,
  cancelled: false,
  phase: '',
  action: '',
  source: '',
  output: '',
  exitCode: 0,
  duration: 0,
  diagnostics: [],
  waveform: '',
});
const generated =
  /\.(abs|doc|jed|lst|sim|so|wo|fit|tal|tt2|tt3|io|pin|pla|edf|vo|sdo|vcd|synth|rtlmap|cupl)$/i;
const simulationOutputs = /\.(sim|so|wo)$/i;
const isPalasm = (path: string) => /\.pds$/i.test(path);
const isAbel = (path: string) => /\.abl$/i.test(path);
/* The CUPL text of a design: RTL synthesis, ABEL-HDL and PALASM translation write it. */
const designText = (source: string, stem: string) =>
  isRtl(source) || isAbel(source) ? stem + '.synth' : isPalasm(source) ? stem + '.cupl' : source;

function rtlLabels(files: BrowserFile[], stem: string): Map<string, string> {
  const result = new Map<string, string>();
  try {
    for (const signal of JSON.parse(decode(files, stem + '.rtlmap')).signals) {
      if (typeof signal.name !== 'string' || typeof signal.symbol !== 'string') continue;
      result.set(signal.symbol.toLowerCase(), signal.name);
      if (Number.isInteger(signal.pin) && signal.pin > 0) result.set('p' + signal.pin, signal.name);
    }
  } catch {
    /* A design without a completed synthesis has no aliases yet. */
  }
  return result;
}
function inputSignature(files: BrowserFile[]): string {
  return files
    .filter((file) => /\.(v|sv|vhd|vhdl|vh|svh|pins|json)$/i.test(file.path))
    .sort((a, b) => a.path.localeCompare(b.path))
    .map((file) => file.path + '\0' + new TextDecoder().decode(file.data))
    .join('\0');
}
export function verilogDiagnostics(output: string): Diagnostic[] {
  return output.split(/\r?\n/).flatMap((line) => {
    const match = /^(.*\.(?:v|sv|vhd|vhdl|vh|svh)):(\d+)(?:[.:](\d+)(?:[-.]\d+)?)?:\s*(.*)$/i.exec(
      line,
    );
    if (!match) return [];
    let file = match[1];
    try {
      if (!isVhdl(file)) file = decodeURIComponent(file);
    } catch {
      /* Keep literal filenames. */
    }
    file = file.replace(/^\/project\//, '');
    return [
      {
        file,
        line: Number(match[2]),
        column: Number(match[3]) || 1,
        severity: /^warning\b/i.test(match[4])
          ? 'Warning'
          : /^note\b/i.test(match[4])
            ? 'Note'
            : 'Error',
        code: isVhdl(file) ? 'vhdl' : 'verilog',
        message: isVhdl(file) ? match[4].replace(/^(warning|error|note):\s*/i, '') : match[4],
        vector: 0,
      },
    ];
  });
}

/* Messages of the PALASM and ABEL-HDL front ends: file:line[:column]: severity: text.
 * The compiler names files relative to the directory of the source. */
export function translatedDiagnostics(output: string, source: string): Diagnostic[] {
  const slash = source.lastIndexOf('/');
  const prefix = slash < 0 ? '' : source.slice(0, slash + 1);
  return output.split(/\r?\n/).flatMap((line) => {
    const match = /^(.*\.(?:abl|pds)):(\d+)(?::(\d+))?:\s*(error|warning|note):\s*(.*)$/i.exec(
      line,
    );
    if (!match) return [];
    const named = match[1].replace(/^\.\//, '');
    const file = named.startsWith('/project/')
      ? named.slice('/project/'.length)
      : named.startsWith('/')
        ? named
        : prefix + named;
    const kind = match[4].toLowerCase();
    return [
      {
        file,
        line: Number(match[2]),
        column: Number(match[3]) || 1,
        severity: kind === 'warning' ? 'Warning' : kind === 'note' ? 'Note' : 'Error',
        code: isAbel(file) ? 'abel' : 'palasm',
        message: match[5],
        vector: 0,
      },
    ];
  });
}

export function createBrowserBackend(project: BrowserToolProject): WorkspaceBackend {
  let job = emptyJob();
  let stopWorker: (() => void) | undefined;
  const compiled = new Map<string, string>();
  const compiledRtl = new Map<string, string>();
  let assets: Promise<{ library: Uint8Array; catalog: DeviceCatalog }> | undefined;
  const assetUrl = (path: string) => new URL(path, document.baseURI);
  async function loadAssets() {
    if (!assets)
      assets = (async () => {
        const [library, catalog] = await Promise.all([
          fetch(assetUrl('wasm/fusecraft.dl')),
          fetch(assetUrl('devices.json')),
        ]);
        if (!library.ok || !catalog.ok)
          throw new Error('The compiler assets could not be loaded. Reload and try again.');
        return {
          library: new Uint8Array(await library.arrayBuffer()),
          catalog: (await catalog.json()) as DeviceCatalog,
        };
      })().catch((error) => {
        assets = undefined;
        throw error;
      });
    return assets;
  }
  function invoke(
    tool: string,
    args: string[],
    files: BrowserFile[],
    library: Uint8Array,
    cwd: string,
    active: Job,
    extra: { sources?: string[]; top?: string; source?: string } = {},
  ): Promise<Result> {
    return new Promise((resolve, reject) => {
      const worker = new Worker(assetUrl('wasm/worker.js'), { type: 'module' });
      const cleanup = () => {
        worker.terminate();
        if (stopWorker === cancel) stopWorker = undefined;
      };
      const cancel = () => {
        cleanup();
        reject(new Error('Stopped'));
      };
      stopWorker = cancel;
      worker.onerror = (event) => {
        cleanup();
        reject(
          new Error(
            event.message ||
              'The tool worker could not start. Check that the server serves JavaScript files with a JavaScript content type, then reload.',
          ),
        );
      };
      worker.onmessageerror = () => {
        cleanup();
        reject(new Error('The tool result could not be read'));
      };
      worker.onmessage = ({ data }) => {
        if (data.id !== active.id) return;
        if (data.line !== undefined) {
          if (job === active)
            active.output = (active.output + data.line + '\n').slice(0, 1024 * 1024);
          return;
        }
        cleanup();
        if (data.error) reject(new Error(data.error));
        else resolve(data.result);
      };
      worker.postMessage({ id: active.id, tool, args, files, library, cwd, ...extra });
    });
  }
  // The generators of File > New Project and New Simulation, in a worker of
  // their own: they neither wait for nor stop a running job.
  async function generate(
    requests: Parameters<WorkspaceBackend['tools']['generate']>[0],
  ): Promise<GeneratorResult[]> {
    const { library } = await loadAssets();
    const runs = requests.map((request) => {
      if (
        !['design', 'simulation'].includes(request.kind) ||
        typeof request.input !== 'string' ||
        (request.fromPld && request.kind !== 'simulation')
      )
        throw new Error('Unknown generator request');
      return {
        args: [
          request.kind === 'design' ? '--new-design' : '--new-simulation',
          ...(request.fromPld ? ['--from-pld'] : []),
          '-',
          '-u',
          '/library/fusecraft.dl',
          ...(request.print ? ['--print', request.print] : []),
          ...(request.write ? ['--output-dir', '.'] : []),
        ],
        input: request.input,
      };
    });
    const results = await new Promise<Result[]>((resolve, reject) => {
      const worker = new Worker(assetUrl('wasm/worker.js'), { type: 'module' });
      const id = crypto.randomUUID();
      const deadline = setTimeout(() => {
        worker.terminate();
        reject(new Error('The generator did not finish'));
      }, 30000);
      const finish = () => {
        clearTimeout(deadline);
        worker.terminate();
      };
      worker.onerror = (event) => {
        finish();
        reject(new Error(event.message || 'The generator could not start'));
      };
      worker.onmessageerror = () => {
        finish();
        reject(new Error('The generator result could not be read'));
      };
      worker.onmessage = ({ data }) => {
        if (data.id !== id || data.line !== undefined) return;
        finish();
        if (data.error) reject(new Error(data.error));
        else resolve(data.result);
      };
      worker.postMessage({ id, tool: 'generate', requests: runs, library });
    });
    return results.map((result, index) => ({
      status: result.status,
      output: result.stdout.map((line) => line + '\n').join(''),
      errors: result.stderr.map((line) => line + '\n').join(''),
      files: requests[index].write
        ? result.files.map((file) => ({ path: file.path, text: decode([file], file.path) }))
        : [],
    }));
  }
  async function executeTiming(
    active: Job,
    snapshot: Awaited<ReturnType<BrowserToolProject['snapshot']>>,
    options: ToolOptions,
    library: Uint8Array,
  ) {
    const stem = designStem(active.source);
    const slash = active.source.lastIndexOf('/');
    const cwd = slash < 0 ? '' : active.source.slice(0, slash);
    const prefix = cwd ? cwd + '/' : '';
    const basename = active.source.slice(slash + 1);
    const name = basename.startsWith('-') ? './' + basename : basename;
    const cancelled = () => job !== active || active.cancelled;
    const removed = snapshot.files
      .filter((file) => generated.test(file.path) && file.path.replace(/\.[^.]+$/, '') === stem)
      .map((file) => file.path);
    let files = snapshot.files.filter((file) => !removed.includes(file.path));
    async function phase(
      tool: string,
      args: string[],
      label: string,
      extra?: { sources?: string[]; top?: string; source?: string },
    ) {
      active.phase = label;
      active.output += `\n› ${tool} ${args.join(' ')}\n\n`;
      const result = await invoke(tool, args, files, library, cwd, active, extra);
      if (cancelled()) throw new Error('Stopped');
      active.exitCode = result.status;
      if (tool === 'cupl' && (isAbel(active.source) || isPalasm(active.source)))
        active.diagnostics.push(
          ...translatedDiagnostics([...result.stdout, ...result.stderr].join('\n'), active.source),
          ...parseDiagnostics(
            [...result.stdout, ...result.stderr].join('\n'),
            designText(active.source, stem),
            decode(result.files, designText(active.source, stem)),
          ),
        );
      else if (tool === 'cupl' || tool === 'verilog' || tool === 'vhdl')
        active.diagnostics.push(
          ...parseDiagnostics(
            [...result.stdout, ...result.stderr].join('\n'),
            active.source,
            decode(files, active.source),
          ),
        );
      if (tool === 'verilog' || tool === 'vhdl')
        active.diagnostics.push(
          ...verilogDiagnostics([...result.stdout, ...result.stderr].join('\n')),
        );
      if (result.status) throw new Error(`${label} failed with exit ${result.status}`);
      return result;
    }
    const compiledResult = await phase(
      isVhdl(active.source) ? 'vhdl' : isRtl(active.source) ? 'verilog' : 'cupl',
      [...compilerArgs(options.compiler), ...(isRtl(active.source) ? [] : [name])],
      'compile',
      { source: active.source },
    );
    files = compiledResult.files;
    const report = files.find((file) => file.path.toLowerCase() === (stem + '.fit').toLowerCase());
    if (!report)
      throw new Error(
        'No fitter timing report was produced. Timing simulation currently requires an ATF150x, XC9500XL, XC9500 or ispMACH 4000 design.',
      );
    // An ispMACH 4000 fit is run again from its PLA, which keeps the timing options.
    const plaPath = report.path.replace(/\.fit$/i, '.pla');
    const invocation = timingFitterCommand(decode(files, report.path), {
      path: plaPath.slice(prefix.length),
      text: decode(files, plaPath),
    });
    const fitted = await phase(invocation.tool, invocation.args, 'fit timing netlist');
    files = fitted.files;
    const netlistPath = report.path.replace(/\.fit$/i, '.vo');
    const sdfPath = report.path.replace(/\.fit$/i, '.sdo');
    if (
      !files.some((file) => file.path === netlistPath) ||
      !files.some((file) => file.path === sdfPath)
    )
      throw new Error('The fitter did not produce a timing netlist and SDF for this device.');
    const recordingPath = stem + '.timing.vcd';
    // machfitr writes no preload tasks; the simulation gets them, the
    // published netlist stays as the fitter wrote it.
    const netlistText =
      invocation.tool === 'machfitr'
        ? addLc4kPreload(decode(files, netlistPath))
        : decode(files, netlistPath);
    const netlist = parseTimingNetlist(netlistText);
    const stimulus = makeTimingStimulus(
      decode(files, stem + '.si'),
      decode(files, designText(active.source, stem)),
      netlist,
      options.vectorPeriodPs,
      recordingPath.slice(slash + 1),
    );
    active.output += stimulus.notes.join('\n') + '\n';
    const cellLibrary =
      invocation.tool === 'xc95fit'
        ? 'xc95xl_cells.v'
        : invocation.tool === 'machfitr'
          ? 'lc4k_cells.v'
          : 'atf150x_cells.v';
    const [cellResponse, checksResponse] = await Promise.all([
      fetch(assetUrl('wasm/' + cellLibrary)),
      fetch(assetUrl('wasm/fusecraft_timing_checks.v')),
    ]);
    if (!checksResponse.ok) throw new Error('The timing-check library could not be loaded');
    if (!cellResponse.ok)
      throw new Error('The timing cell library could not be loaded: ' + cellLibrary);
    if (cancelled()) return;
    const unique = (suffix: string) => {
      let name = '__fusecraft_' + suffix;
      while (files.some((file) => file.path === prefix + name)) name = '_' + name;
      return prefix + name;
    };
    const cellPath = unique('timing_cells.v'),
      benchPath = unique('timing_tb.v');
    const artifacts = files;
    files = [
      ...files
        .filter(
          (file) => file.path !== recordingPath && file.path !== prefix + 'fusecraft_timing_checks.v',
        )
        .map((file) =>
          file.path === netlistPath
            ? { ...file, data: new TextEncoder().encode(netlistText) }
            : file,
        ),
      {
        path: prefix + 'fusecraft_timing_checks.v',
        data: new Uint8Array(await checksResponse.arrayBuffer()),
      },
      { path: cellPath, data: new Uint8Array(await cellResponse.arrayBuffer()) },
      { path: benchPath, data: new TextEncoder().encode(stimulus.verilog) },
    ];
    const result = await phase('timing', [], 'simulate timing', {
      sources: [cellPath, netlistPath, benchPath],
      top: 'fusecraft_tb',
    });
    if (!result.stdout.some((line) => line.includes('FUSECRAFT_TIMING_COMPLETE')))
      throw new Error('Timing simulation stopped before its stimulus completed');
    const violations = timingDiagnostics(
      [...result.stdout, ...result.stderr].join('\n'),
      stem + '.si',
      decode(artifacts, stem + '.si'),
      decode(artifacts, designText(active.source, stem)),
      options.vectorPeriodPs,
      netlist.registers,
    );
    active.diagnostics.push(...violations);
    const recording = result.files.find((file) => file.path === recordingPath);
    if (!recording) throw new Error('Timing simulation produced no waveform recording');
    await project.publish(
      [...artifacts.filter((file) => file.path !== recordingPath), recording],
      snapshot.generation,
      removed,
    );
    if (cancelled()) return;
    compiled.set(active.source, decode(artifacts, active.source));
    if (isRtl(active.source)) compiledRtl.set(active.source, inputSignature(artifacts));
    active.waveform = recordingPath;
    active.exitCode = violations.length ? 1 : 0;
  }
  async function execute(
    active: Job,
    snapshot: Awaited<ReturnType<BrowserToolProject['snapshot']>>,
    options: ToolOptions,
  ) {
    const started = performance.now();
    const deadline = setTimeout(() => {
      if (job !== active || !active.running) return;
      active.output += '\nThe job exceeded three minutes.\n';
      active.cancelled = true;
      stopWorker?.();
      active.running = false;
      active.exitCode = -1;
    }, 180000);
    try {
      const { library } = await loadAssets();
      if (job !== active || active.cancelled) return;
      if (active.action === 'timing') {
        await executeTiming(active, snapshot, options, library);
        return;
      }
      const slash = active.source.lastIndexOf('/');
      const cwd = active.action === 'compare' || slash < 0 ? '' : active.source.slice(0, slash);
      const basename = active.source.slice(slash + 1);
      const name = basename.startsWith('-') ? `./${basename}` : basename;
      const stem = designStem(active.source);
      const sameStem = (path: string) => path.replace(/\.[^.]+$/, '') === stem;
      const stale = active.action === 'jedec' ? simulationOutputs : generated;
      let files =
        active.action === 'compare'
          ? snapshot.files
          : snapshot.files.filter((file) => !(stale.test(file.path) && sameStem(file.path)));
      const removePaths = snapshot.files
        .filter((file) => !files.includes(file))
        .map((file) => file.path);
      let generation = snapshot.generation;
      if (active.action === 'build' || active.action === 'simulate') {
        compiled.delete(active.source);
        compiledRtl.delete(active.source);
      }
      const phases =
        active.action === 'compare'
          ? ['compare']
          : active.action === 'jedec'
            ? ['simulate']
            : active.action === 'simulate'
              ? ['compile', 'simulate']
              : ['compile'];
      for (const phase of phases) {
        if (job !== active || active.cancelled) return;
        active.phase = phase;
        const tool =
          phase === 'compile'
            ? isVhdl(active.source)
              ? 'vhdl'
              : isRtl(active.source)
                ? 'verilog'
                : 'cupl'
            : phase === 'compare'
              ? 'jedcompare'
              : 'csim';
        const args =
          phase === 'compile'
            ? [...compilerArgs(options.compiler), ...(isRtl(active.source) ? [] : [name])]
            : phase === 'compare'
              ? [...compareArgs(options), '--', active.source, options.reference!]
              : [
                  active.action === 'jedec' ? '-flnw' : '-lnw',
                  isRtl(active.source) ? designStem(name) : name,
                ];
        active.output += `\n› ${tool} ${args.join(' ')}\n\n`;
        const result = await invoke(tool, args, files, library, cwd, active, {
          source: active.source,
        });
        if (job !== active || active.cancelled) return;
        active.exitCode = result.status;
        if (phase === 'compare') {
          if ((await project.snapshot()).generation !== snapshot.generation)
            throw new Error(
              'The project changed during comparison. Run it again on the saved files.',
            );
          // Equivalence is read-only, including when a limit stops the proof.
          break;
        }
        if (phase === 'compile' && isRtl(active.source))
          active.diagnostics.push(
            ...verilogDiagnostics([...result.stdout, ...result.stderr].join('\n')),
          );
        const translated =
          phase === 'compile' && (isAbel(active.source) || isPalasm(active.source));
        if (translated)
          active.diagnostics.push(
            ...translatedDiagnostics(
              [...result.stdout, ...result.stderr].join('\n'),
              active.source,
            ),
          );
        // The later phases report lines of the CUPL text a translated source becomes.
        const primary =
          phase !== 'compile'
            ? `${stem}.si`
            : translated
              ? designText(active.source, stem)
              : active.source;
        active.diagnostics.push(
          ...parseDiagnostics(
            [...result.stdout, ...result.stderr].join('\n'),
            primary,
            decode(translated ? result.files : files, primary),
          ),
        );
        const published =
          active.action === 'jedec'
            ? [
                ...files.filter(
                  (file) => !(simulationOutputs.test(file.path) && sameStem(file.path)),
                ),
                ...result.files.filter(
                  (file) => simulationOutputs.test(file.path) && sameStem(file.path),
                ),
              ]
            : result.files;
        generation = await project.publish(
          published,
          generation,
          phase === 'compile' || active.action === 'jedec' ? removePaths : [],
        );
        if (job !== active || active.cancelled) return;
        files = published;
        if (phase === 'compile' && !result.status) {
          compiled.set(active.source, decode(files, active.source));
          if (isRtl(active.source)) compiledRtl.set(active.source, inputSignature(files));
        }
        if (phase === 'simulate' && published.some((file) => file.path === `${stem}.wo`))
          active.waveform = `${stem}.wo`;
        if (result.status) break;
      }
    } catch (error) {
      if (job === active && !active.cancelled) {
        active.exitCode = -1;
        active.output += `\n${error instanceof Error ? error.message : String(error)}\n`;
      }
    } finally {
      clearTimeout(deadline);
      active.running = false;
      active.duration = performance.now() - started;
    }
  }
  return {
    files: {
      async describe() {
        const workspace = await project.describe();
        try {
          const { catalog } = await loadAssets();
          return { ...workspace, deviceCount: Object.keys(catalog).length };
        } catch {
          // Project files remain available if the compiler assets cannot load.
          return workspace;
        }
      },
      read: (path) => project.read(path),
      write: (path, text, revision) => project.write(path, text, revision),
      create: (path, text) => project.create(path, text),
      rename: (path, newPath, revision) => project.rename(path, newPath, revision),
    },
    tools: {
      async status() {
        return { ...job, diagnostics: [...job.diagnostics] };
      },
      async run(source, action, options = {}) {
        if (job.running) throw new Error('A job is already running');
        if (!['build', 'simulate', 'jedec', 'compare', 'timing'].includes(action))
          throw new Error('Unknown tool action');
        const checked = normalizeToolOptions(options);
        const snapshot = await project.snapshot();
        if (job.running) throw new Error('A job is already running');
        const fuseInput = action === 'jedec' || action === 'compare';
        if (
          !(fuseInput ? /\.jed$/i : /\.(pld|pds|abl|v|sv|vhd|vhdl)$/i).test(source) ||
          !snapshot.files.some((file) => file.path === source)
        )
          throw new Error(
            fuseInput
              ? 'Select a JEDEC file'
              : 'Select a CUPL, ABEL-HDL, PALASM, Verilog or VHDL source file to build',
          );
        if (
          action === 'compare' &&
          (!checked.reference ||
            !/\.jed$/i.test(checked.reference) ||
            !snapshot.files.some((file) => file.path === checked.reference))
        )
          throw new Error('Select an existing reference JEDEC file');
        if (
          (action === 'simulate' || action === 'jedec' || action === 'timing') &&
          !snapshot.files.some((file) => file.path === designStem(source) + '.si')
        )
          throw new Error('Add a companion .si file with simulation vectors');
        const active = {
          ...emptyJob(),
          id: crypto.randomUUID(),
          source,
          action,
          phase: action === 'compare' ? 'compare' : action === 'jedec' ? 'simulate' : 'compile',
          running: true,
        };
        job = active;
        void execute(active, snapshot, checked);
        return { ...active };
      },
      async stop() {
        if (job.running) {
          job.cancelled = true;
          job.running = false;
          job.exitCode = -1;
          stopWorker?.();
        }
        return { ...job };
      },
      async design(path) {
        const [{ files }, { catalog }] = await Promise.all([project.snapshot(), loadAssets()]);
        const source = decode(files, path);
        const stem = designStem(path);
        if (isRtl(path)) {
          const config = readVerilogProject(files, path);
          if (compiledRtl.get(path) !== inputSignature(files))
            return parseDesign(`Device ${config.device};`, '', catalog);
          const design = parseDesign(
            decode(files, stem + '.synth') || `Device ${config.device};`,
            decode(files, stem + '.sim'),
            catalog,
          );
          try {
            const map = JSON.parse(decode(files, stem + '.rtlmap'));
            design.assignments = map.signals
              .filter((signal: { pin: number }) => signal.pin > 0)
              .map((signal: { pin: number; name: string; direction: string }) => ({
                number: signal.pin,
                name: signal.name,
                output: signal.direction !== 'input',
                activeLow: false,
              }));
          } catch {
            /* Pin labels become available after synthesis. */
          }
          return design;
        }
        if (isPalasm(path) || isAbel(path))
          return parseDesign(
            compiled.get(path) === source ? decode(files, designText(path, stem)) : '',
            compiled.get(path) === source ? decode(files, stem + '.sim') : '',
            catalog,
          );
        return parseDesign(
          source,
          compiled.get(path) === source ? decode(files, stem + '.sim') : '',
          catalog,
        );
      },
      async waveform(path) {
        const { files } = await project.snapshot();
        const stem = path.replace(/\.wo$/i, '');
        const wave = parseWaveform(path, decode(files, path), {
          source:
            decode(files, `${stem}.pld`) ||
            decode(files, `${stem}.cupl`) ||
            decode(files, `${stem}.synth`),
          sim: decode(files, `${stem}.sim`),
        });
        const labels = rtlLabels(files, stem);
        wave.signals.forEach((signal) => {
          signal.name = labels.get(signal.name.toLowerCase()) || signal.name;
        });
        wave.errors.forEach((error) => {
          error.pin = labels.get(error.pin.toLowerCase()) || error.pin;
        });
        return wave;
      },
      generate,
      async devices() {
        const { catalog } = await loadAssets();
        return Object.entries(catalog)
          .map(([name, device]) => ({ name, ...device }))
          .sort((a, b) => a.name.localeCompare(b.name));
      },
    },
  };
}
