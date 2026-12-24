// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef, useState, type CSSProperties, type PointerEvent } from 'react';
import {
  Activity,
  ArrowDownToLine,
  ArrowRight,
  BookOpen,
  Box,
  Braces,
  Check,
  CheckCheck,
  ChevronDown,
  ChevronRight,
  CircleAlert,
  CircleCheck,
  Clock3,
  Command,
  Cpu,
  FileCode2,
  FilePlus2,
  FolderPlus,
  Pencil,
  FileText,
  Files,
  FolderOpen,
  Hammer,
  Info,
  LoaderCircle,
  Maximize2,
  Moon,
  PanelLeftClose,
  PanelRightClose,
  Play,
  RefreshCw,
  Save,
  Search,
  Settings2,
  Square,
  Sun,
  Terminal,
  TriangleAlert,
  X,
} from 'lucide-react';
import type { editor as MonacoEditor } from 'monaco-editor';
import Editor from './Editor';
import VerilogDialog from './VerilogDialog';
import {
  isRtl,
  isVhdl,
  designStem,
  defaultVerilogFiles,
  projectConfigPath,
} from '../../wasm/verilog_project.mjs';
import Waveform from './Waveform';
import TimedWaveform from './TimedWaveform';
import { maxVcdBytes, parseVcd, type VcdDocument } from './vcd';
import TimingPanel, { type TimingSelection } from './TimingPanel';
import { parseTimingReport, type TimingReport } from './timing';
import Pinout from './Pinout';
import ProjectDialog, { NewFileChooser } from './ProjectDialogs';
import NewDesignDialog, { type NewDesignFile } from './NewDesignDialog';
import NewSimulationDialog from './NewSimulationDialog';
import ToolDialog from './ToolDialog';
import VectorEditor from './VectorEditor';
import AboutDialog from './AboutDialog';
import {
  defaultCompiler,
  type CompilerOptions,
  type ToolAction,
  type ToolOptions,
} from './tool_options';
import {
  basename,
  extension,
  remembered,
  type Buffer,
  type Design,
  type Diagnostic,
  type Job,
  type WaveData,
  type Workspace,
  type WorkspaceBackend,
} from './workspace';

type Pane = 'waveforms' | 'timing' | 'problems' | 'output';
type Modal = 'commands' | 'help' | null;
const emptyJob: Job = {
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
};
const useSaved = <T,>(key: string, initial: T) => {
  const [value, setValue] = useState(() => remembered(key, initial));
  useEffect(() => {
    try {
      localStorage.setItem(key, JSON.stringify(value));
    } catch {
      /* The workspace still works without persisted layout. */
    }
  }, [key, value]);
  return [value, setValue] as const;
};
function FileGlyph({ path }: { path: string }) {
  const ext = extension(path);
  return ['pld', 'pds', 'abl', 'v', 'sv', 'vhd', 'vhdl'].includes(ext) ? (
    <FileCode2 size={15} className="source-icon" />
  ) : ext === 'si' ? (
    <Activity size={15} className="vector-icon" />
  ) : ext === 'jed' ? (
    <Cpu size={15} className="jed-icon" />
  ) : (
    <FileText size={15} />
  );
}
function resize(e: PointerEvent<HTMLElement>, update: (dx: number, dy: number) => void) {
  const element = e.currentTarget,
    x = e.clientX,
    y = e.clientY;
  element.setPointerCapture(e.pointerId);
  document.body.classList.add('resizing');
  element.onpointermove = (p) => update(p.clientX - x, p.clientY - y);
  element.onpointerup = () => {
    element.onpointermove = null;
    document.body.classList.remove('resizing');
  };
  element.onlostpointercapture = () => {
    element.onpointermove = null;
    document.body.classList.remove('resizing');
  };
}
export interface ProjectActions {
  // A project of the New Project wizard's files.
  createProject?(name: string, save: () => Promise<void>, files: NewDesignFile[]): Promise<void>;
  openFiles(save: () => Promise<void>): Promise<void>;
  openFolder(save: () => Promise<void>): Promise<void>;
  download(): Promise<void>;
  reconnect?(save: () => Promise<void>): Promise<void>;
  update?(save: () => Promise<void>): Promise<void>;
  storage: 'browser' | 'folder';
  offline: string;
  locked: boolean;
}
export default function App({
  backend,
  projectActions,
}: {
  backend: WorkspaceBackend;
  projectActions?: ProjectActions;
}) {
  const [workspace, setWorkspace] = useState<Workspace | null>(null);
  const [buffers, setBuffers] = useState<Record<string, Buffer>>({});
  const buffersRef = useRef(buffers);
  buffersRef.current = buffers;
  const [tabs, setTabs] = useState<string[]>([]),
    [active, setActive] = useState(''),
    [target, setTarget] = useState('');
  const [job, setJob] = useState<Job>(emptyJob),
    [wave, setWave] = useState<WaveData | null>(null),
    [design, setDesign] = useState<Design | null>(null);
  const [recording, setRecording] = useState<VcdDocument | null>(null);
  const [recordingView, setRecordingView] = useState(false);
  const recordingInput = useRef<HTMLInputElement>(null);
  const [readingRecording, setReadingRecording] = useState(false);
  const [timing, setTiming] = useState<TimingReport | null>(null);
  const [timingPath, setTimingPath] = useState('');
  const [timingLoading, setTimingLoading] = useState(false);
  const [timingError, setTimingError] = useState('');
  const [timingReload, setTimingReload] = useState(0);
  const [timingSelection, setTimingSelection] = useState<TimingSelection | null>(null);
  const [pane, setPane] = useState<Pane>('waveforms'),
    [error, setError] = useState(''),
    [notice, setNotice] = useState('');
  const [online, setOnline] = useState(true),
    [launching, setLaunching] = useState(false);
  // The webcupl-* keys are from before FuseCraft Web was renamed; they keep
  // what browsers have saved.
  const [theme, setTheme] = useSaved('webcupl-theme', 'dark');
  const [sidebar, setSidebar] = useSaved('webcupl-sidebar', true),
    [inspector, setInspector] = useSaved('webcupl-inspector', true);
  const [sidebarWidth, setSidebarWidth] = useSaved('webcupl-sidebar-width', 218),
    [panelHeight, setPanelHeight] = useSaved('webcupl-panel-height', 304);
  const [panelOpen, setPanelOpen] = useSaved('webcupl-panel-open', true);
  const [modal, setModal] = useState<Modal>(null),
    [query, setQuery] = useState(''),
    [fileFilter, setFileFilter] = useState('');
  const [position, setPosition] = useState({ line: 1, column: 1 });
  const [fileDialog, setFileDialog] = useState<'file' | 'rename' | null>(null);
  // File > New: the chooser, the New Project wizard (for a new project or
  // a design in this one) and the New Simulation wizard
  const [newDialog, setNewDialog] = useState<'choose' | 'project' | 'design' | 'simulation' | null>(
    null,
  );
  const [simulationSource, setSimulationSource] = useState('');
  const [fileError, setFileError] = useState('');
  const [managing, setManaging] = useState(false);
  const [showTools, setShowTools] = useState(false);
  const [showVerilog, setShowVerilog] = useState(false);
  const [toolTab, setToolTab] = useState<'compiler' | 'timing'>('compiler');
  const [showAbout, setShowAbout] = useState(false);
  const [compiler, setCompiler] = useSaved<CompilerOptions>('webcupl-compiler', defaultCompiler);
  const [vectorView, setVectorView] = useSaved('webcupl-vector-view', false);
  const [vectorSource, setVectorSource] = useState('');
  const vectorCompanion = active.replace(
    /\.si$/i,
    designStem(target) === active.replace(/\.si$/i, '')
      ? isRtl(target) || /\.abl$/i.test(target)
        ? '.synth'
        : /\.pds$/i.test(target)
          ? '.cupl'
          : '.pld'
      : '.pld',
  );
  const vectorSourceBuffer = buffers[vectorCompanion]?.text;
  const editorRef = useRef<MonacoEditor.IStandaloneCodeEditor | null>(null);
  const state = useRef({ active, target, buffers, tabs, workspace });
  state.current = { active, target, buffers, tabs, workspace };
  const loadedWave = useRef(''),
    draftsLoaded = useRef(false);
  const busy = job.running || launching || managing || Boolean(projectActions?.locked);
  const dirty = Object.keys(buffers).filter((p) => buffers[p].text !== buffers[p].saved);
  const errors = job.diagnostics.filter((d) => d.severity !== 'Warning' && d.severity !== 'Note'),
    warnings = job.diagnostics.filter((d) => d.severity === 'Warning');
  const showError = (e: unknown) => setError(e instanceof Error ? e.message : String(e));
  const notify = (message: string) => {
    setNotice(message);
  };
  useEffect(() => {
    if (!notice) return;
    const t = setTimeout(() => setNotice(''), 3500);
    return () => clearTimeout(t);
  }, [notice]);
  useEffect(() => {
    document.documentElement.dataset.theme = theme;
  }, [theme]);
  useEffect(() => {
    if (!modal) return;
    const previous = document.activeElement as HTMLElement | null;
    const dialog = document.querySelector<HTMLElement>('.command-dialog');
    const selector = 'button:not(:disabled), input, a[href], [tabindex="0"]';
    dialog?.querySelector<HTMLElement>(selector)?.focus();
    const trap = (event: KeyboardEvent) => {
      if (event.key !== 'Tab' || !dialog) return;
      const controls = Array.from(dialog.querySelectorAll<HTMLElement>(selector));
      const first = controls[0],
        last = controls.at(-1);
      if (event.shiftKey && document.activeElement === first) {
        event.preventDefault();
        last?.focus();
      } else if (!event.shiftKey && document.activeElement === last) {
        event.preventDefault();
        first?.focus();
      }
    };
    document.addEventListener('keydown', trap);
    return () => {
      document.removeEventListener('keydown', trap);
      previous?.focus();
    };
  }, [modal]);

  function showRecording(path: string, text: string) {
    setRecording(parseVcd(path, text));
    setRecordingView(true);
    setPane('waveforms');
    setPanelOpen(true);
  }
  async function importRecording(file: File | undefined) {
    if (!file) return;
    setReadingRecording(true);
    try {
      if (file.size > maxVcdBytes) throw new Error('VCD file exceeds 64 MiB');
      showRecording(file.name, await file.text());
    } catch (error) {
      showError(error);
    } finally {
      setReadingRecording(false);
    }
  }
  async function openFile(path: string, line = 0) {
    try {
      if (extension(path) === 'vcd') {
        const document = await backend.files.read(path);
        showRecording(path, document.text);
        return;
      }
      if (!buffersRef.current[path]) {
        const data = await backend.files.read(path);
        const buffer = { ...data, saved: data.text };
        setBuffers((b) => ({ ...b, [path]: buffer }));
        buffersRef.current = { ...buffersRef.current, [path]: buffer };
      }
      setTabs((t) => (t.includes(path) ? t : [...t, path]));
      setActive(path);
      if (['pld', 'pds', 'abl', 'v', 'sv', 'vhd', 'vhdl'].includes(extension(path)))
        setTarget(path);
      if (['fit', 'tal'].includes(extension(path))) {
        setTimingPath(path);
        setPane('timing');
        setPanelOpen(true);
      }
      if (line)
        setTimeout(() => {
          editorRef.current?.revealLineInCenter(line);
          editorRef.current?.setPosition({ lineNumber: line, column: 1 });
          editorRef.current?.focus();
        }, 80);
    } catch (e) {
      showError(e);
    }
  }
  async function refresh() {
    const next = await backend.files.describe();
    setWorkspace(next);
    setOnline(true);
    return next;
  }
  useEffect(() => {
    let disposed = false;
    void refresh()
      .then(async (w) => {
        if (disposed) return;
        const stored = remembered<{
          tabs: string[];
          active: string;
          target: string;
          drafts: Record<string, Buffer>;
        }>(`webcupl-workspace:${w.root}`, { tabs: [], active: '', target: '', drafts: {} });
        const available = new Set(w.files.map((f) => f.path));
        const recovered = Object.fromEntries(
          Object.entries(stored.drafts || {}).filter(
            ([p, b]) =>
              available.has(p) && typeof b.text === 'string' && typeof b.revision === 'string',
          ),
        );
        if (Object.keys(recovered).length) {
          setBuffers(recovered);
          buffersRef.current = recovered;
          notify('Unsaved edits restored from this browser.');
        }
        const restored = (stored.tabs || []).filter((p) => available.has(p));
        const initial = available.has(stored.active)
          ? stored.active
          : restored[0] ||
            w.files.find((f) =>
              ['pld', 'pds', 'abl', 'v', 'sv', 'vhd', 'vhdl'].includes(extension(f.path)),
            )?.path ||
            w.files[0]?.path;
        setTabs(restored);
        setTarget(
          available.has(stored.target)
            ? stored.target
            : w.files.find((f) =>
                ['pld', 'pds', 'abl', 'v', 'sv', 'vhd', 'vhdl'].includes(extension(f.path)),
              )?.path || '',
        );
        draftsLoaded.current = true;
        if (initial) await openFile(initial);
      })
      .catch((e) => {
        if (!disposed) {
          showError(e);
          setOnline(false);
        }
      });
    const timer = setInterval(() => {
      void refresh().catch(() => setOnline(false));
    }, 4000);
    return () => {
      disposed = true;
      clearInterval(timer);
    };
  }, []);
  function persistWorkspace() {
    const { workspace, tabs, active, target } = state.current;
    if (!workspace || !draftsLoaded.current) return;
    const drafts = Object.fromEntries(
      Object.entries(buffersRef.current).filter(([, b]) => b.text !== b.saved),
    );
    localStorage.setItem(
      `webcupl-workspace:${workspace.root}`,
      JSON.stringify({ tabs, active, target, drafts }),
    );
  }
  useEffect(() => {
    const timer = setTimeout(() => {
      try {
        persistWorkspace();
      } catch {
        setError('Browser storage is full. Save your files to keep your current edits.');
      }
    }, 300);
    return () => clearTimeout(timer);
  }, [workspace?.root, buffers, tabs, active, target]);
  useEffect(() => {
    const unload = (e: BeforeUnloadEvent) => {
      if (Object.values(buffersRef.current).some((b) => b.text !== b.saved)) {
        e.preventDefault();
        e.returnValue = '';
      }
    };
    window.addEventListener('beforeunload', unload);
    return () => window.removeEventListener('beforeunload', unload);
  }, []);
  useEffect(() => {
    let cancelled = false,
      timer: ReturnType<typeof setTimeout>;
    async function poll() {
      try {
        const next = await backend.tools.status();
        if (cancelled) return;
        setJob((current) =>
          current.id === next.id &&
          current.running === next.running &&
          current.phase === next.phase &&
          current.output === next.output &&
          current.exitCode === next.exitCode
            ? current
            : next,
        );
        if (!next.running && next.waveform && loadedWave.current !== next.id) {
          loadedWave.current = next.id;
          try {
            if (/\.vcd$/i.test(next.waveform)) {
              const document = await backend.files.read(next.waveform);
              if (!cancelled) showRecording(next.waveform, document.text);
            } else {
              const result = await backend.tools.waveform(next.waveform);
              if (!cancelled) {
                setWave(result);
                setRecordingView(false);
              }
            }
          } catch (error) {
            if (!cancelled) {
              setWave(null);
              showError(error);
            }
          }
        }
      } catch {
        /* Workspace refresh reports a disconnected service. */
      }
      if (!cancelled) timer = setTimeout(poll, 250);
    }
    void poll();
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, []);
  useEffect(() => {
    if (!target) return;
    let cancelled = false;
    void backend.tools
      .design(target)
      .then((d) => {
        if (!cancelled) setDesign(d);
      })
      .catch(() => {
        if (!cancelled) setDesign(null);
      });
    return () => {
      cancelled = true;
    };
  }, [target, job.id, job.running]);
  const timingFiles =
    workspace?.files.filter((file) => /\.(fit|tal)$/i.test(file.path)).map((file) => file.path) ||
    [];
  const targetDirectory = target.slice(0, target.lastIndexOf('/') + 1);
  const targetStem = target.replace(/\.[^.]+$/, '').toLowerCase();
  const headerName = buffers[target]?.saved.match(/(?:^|[;\n])\s*Name\s+([^;\s]+)\s*;/i)?.[1];
  const reportStems = [
    targetStem,
    headerName ? (targetDirectory + headerName).toLowerCase() : '',
  ].filter(Boolean);
  const displayedTimingPath =
    timingPath ||
    timingFiles.find((path) => reportStems.includes(path.replace(/\.[^.]+$/, '').toLowerCase())) ||
    '';
  const timingContext = reportStems.includes(
    displayedTimingPath.replace(/\.[^.]+$/, '').toLowerCase(),
  );
  useEffect(() => {
    setTimingPath('');
    setTimingSelection(null);
  }, [target]);
  useEffect(() => {
    let cancelled = false;
    setTiming(null);
    setTimingError('');
    setTimingSelection(null);
    if (!displayedTimingPath) {
      setTimingLoading(false);
      return;
    }
    setTimingLoading(true);
    void backend.files
      .read(displayedTimingPath)
      .then((document) => {
        if (!cancelled) setTiming(parseTimingReport(displayedTimingPath, document.text));
      })
      .catch((error) => {
        if (!cancelled) setTimingError(error instanceof Error ? error.message : String(error));
      })
      .finally(() => {
        if (!cancelled) setTimingLoading(false);
      });
    return () => {
      cancelled = true;
    };
  }, [displayedTimingPath, job.id, job.running, timingReload]);
  function selectTiming(selection: TimingSelection) {
    setTimingSelection(selection);
    if (timingContext) setInspector(true);
  }
  useEffect(() => {
    let disposed = false;
    setVectorSource('');
    if (/\.si$/i.test(active)) {
      if (vectorSourceBuffer !== undefined) setVectorSource(vectorSourceBuffer);
      else
        void backend.files
          .read(vectorCompanion)
          .then((document) => {
            if (!disposed) setVectorSource(document.text);
          })
          .catch(() => {});
    }
    return () => {
      disposed = true;
    };
  }, [active, vectorCompanion, vectorSourceBuffer, job.id]);
  async function saveAll() {
    for (const [path, buffer] of Object.entries(buffersRef.current)) {
      if (buffer.text === buffer.saved || !buffer.editable) continue;
      const result = await backend.files.write(path, buffer.text, buffer.revision);
      setBuffers((current) => ({
        ...current,
        [path]: { ...current[path], saved: buffer.text, revision: result.revision },
      }));
      buffersRef.current = {
        ...buffersRef.current,
        [path]: { ...buffersRef.current[path], saved: buffer.text, revision: result.revision },
      };
    }
    // A project switch or application update can unmount before the debounce.
    // Persist the new revisions now so saved files cannot revive stale drafts.
    persistWorkspace();
  }
  async function run(action: ToolAction, selected?: string, options?: ToolOptions) {
    if (busy) return;
    const source = selected || state.current.target;
    setError('');
    setLaunching(true);
    setPanelOpen(true);
    try {
      await saveAll();
      const result = await backend.tools.run(source, action, {
        compiler,
        ...options,
      });
      setJob(result);
      if (action === 'simulate' || action === 'jedec') {
        setWave(null);
        setRecordingView(false);
      }
      setPane(action === 'simulate' || action === 'jedec' ? 'waveforms' : 'output');
      void refresh();
    } catch (e) {
      showError(e);
    } finally {
      setLaunching(false);
    }
  }
  async function manageFile(name: string) {
    setManaging(true);
    setFileError('');
    try {
      await saveAll();
      if (fileDialog === 'file') {
        // A .pld starts as the IDE's New Empty PLD.
        let text = '';
        if (/\.pld$/i.test(name)) {
          const [empty] = await backend.tools.generate([
            { kind: 'design', input: 'name=Design1\n', print: 'source' },
          ]);
          if (empty.status !== 0) throw new Error(empty.errors || 'The generator failed');
          text = empty.output;
        }
        if (isRtl(name)) {
          const additions = defaultVerilogFiles(name);
          const existing = await backend.files.describe();
          const conflict = additions.find((file) =>
            existing.files.some((old) => old.path === file.path),
          );
          if (conflict) throw new Error(`File already exists: ${conflict.path}`);
          for (const file of additions) await backend.files.create(file.path, file.text);
        } else await backend.files.create(name, text);
        await refresh();
        await openFile(name);
      } else if (fileDialog === 'rename') {
        const path = state.current.active;
        const buffer = buffersRef.current[path];
        if (!buffer) throw new Error('Open a source file to rename');
        await backend.files.rename(path, name, buffer.revision);
        const next = { ...buffersRef.current, [name]: buffer };
        if (name !== path) delete next[path];
        buffersRef.current = next;
        setBuffers(next);
        const nextTabs = state.current.tabs.map((tab) => (tab === path ? name : tab));
        const nextTarget =
          state.current.target === path
            ? /\.(pld|pds|abl|v|sv|vhd|vhdl)$/i.test(name)
              ? name
              : ''
            : state.current.target;
        setTabs(nextTabs);
        setActive(name);
        setTarget(nextTarget);
        state.current = { ...state.current, active: name, tabs: nextTabs, target: nextTarget };
        persistWorkspace();
        await refresh();
      }
      setFileDialog(null);
    } catch (error) {
      setFileError(error instanceof Error ? error.message : String(error));
    } finally {
      setManaging(false);
    }
  }
  function showFileDialog(kind: 'file' | 'rename') {
    setFileError('');
    setFileDialog(kind);
  }
  // The New Project wizard's files, added to this project.
  async function addDesign(files: NewDesignFile[], source: string) {
    const existing = await backend.files.describe();
    const conflict = files.find((file) => existing.files.some((old) => old.path === file.path));
    if (conflict)
      throw new Error(`Choose a new design name. This file already exists: ${conflict.path}`);
    for (const file of files) await backend.files.create(file.path, file.text);
    await refresh();
    for (const file of files.filter((f) => /\.pins$/i.test(f.path))) await openFile(file.path);
    await openFile(source);
    setNewDialog(null);
  }
  async function newSimulation() {
    if (!target) {
      showError(new Error('Select a design first: the New Simulation wizard reads its signals.'));
      return;
    }
    try {
      await saveAll();
      setSimulationSource(target);
      setNewDialog('simulation');
    } catch (error) {
      showError(error);
    }
  }
  async function reloadFile() {
    if (!active) return;
    if (
      dirty.includes(active) &&
      !confirm('Discard this file’s unsaved edits and load the saved version?')
    )
      return;
    try {
      const data = await backend.files.read(active);
      setBuffers((b) => ({
        ...b,
        [active]: { ...data, saved: data.text, loadVersion: Date.now() },
      }));
      setError('');
      notify('Saved file reloaded.');
    } catch (e) {
      showError(e);
    }
  }
  function closeTab(path: string) {
    if (dirty.includes(path) && !confirm(`Discard unsaved edits in ${basename(path)}?`)) return;
    const remaining = tabs.filter((p) => p !== path);
    setTabs(remaining);
    if (active === path) setActive(remaining.at(-1) || '');
    setBuffers((b) => {
      const next = { ...b };
      delete next[path];
      return next;
    });
  }
  useEffect(() => {
    function key(e: KeyboardEvent) {
      if (projectActions?.locked) return;
      if (fileDialog || newDialog || showTools || showVerilog || showAbout) return;
      if (e.key === 'Escape') {
        setModal(null);
        return;
      }
      if (!(e.metaKey || e.ctrlKey)) return;
      if (e.key.toLowerCase() === 's') {
        e.preventDefault();
        void saveAll()
          .then(() => notify('All changes saved.'))
          .catch(showError);
      }
      if (e.key.toLowerCase() === 'p' || e.key.toLowerCase() === 'k') {
        e.preventDefault();
        setQuery('');
        setModal('commands');
      }
      if (e.key === 'Enter') {
        e.preventDefault();
        void run(e.shiftKey ? 'simulate' : 'build');
      }
    }
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, [busy, fileDialog, newDialog, showTools, showVerilog, showAbout, compiler]);
  async function download() {
    if (!active) return;
    const file = buffers[active];
    if (!file) return;
    const url = URL.createObjectURL(new Blob([file.text], { type: 'text/plain' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = basename(active);
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
  async function projectAction(action: () => Promise<void>) {
    if (busy) return;
    setLaunching(true);
    try {
      await saveAll();
      await action();
    } catch (error) {
      showError(error);
    } finally {
      setLaunching(false);
    }
  }
  async function openProject(action: (save: () => Promise<void>) => Promise<void>) {
    if (busy) return;
    try {
      // Pickers need the original click gesture. Save before switching projects,
      // after the picker returns, rather than before opening the picker.
      await action(saveAll);
    } catch (error) {
      showError(error);
    }
  }
  function inspectPin(name: string) {
    const ed = editorRef.current;
    if (!ed) return;
    if (active !== target) {
      void openFile(target);
      return;
    }
    const match = ed.getModel()?.findMatches(name, false, false, true, null, true)[0];
    if (match) {
      ed.setSelection(match.range);
      ed.revealRangeInCenter(match.range);
      ed.focus();
    }
  }
  function diagnostic(d: Diagnostic) {
    if (d.file) void openFile(d.file, d.line);
  }
  const actions = [
    {
      name: 'Create a new file',
      detail: 'Files',
      icon: FilePlus2,
      run: () => setNewDialog('choose'),
    },
    {
      name: 'New simulation vectors',
      detail: 'Files',
      icon: Activity,
      run: () => void newSimulation(),
    },
    {
      name: 'Compiler and JEDEC tools',
      detail: 'Tools',
      icon: Settings2,
      run: () => {
        setToolTab('compiler');
        setShowTools(true);
      },
    },
    { name: 'Build current design', detail: '⌘ Enter', icon: Hammer, run: () => void run('build') },
    { name: 'Run simulation', detail: '⌘ ⇧ Enter', icon: Play, run: () => void run('simulate') },
    {
      name: 'Save all files',
      detail: '⌘ S',
      icon: Save,
      run: () =>
        void saveAll()
          .then(() => notify('All changes saved.'))
          .catch(showError),
    },
    {
      name: `Switch to ${theme === 'dark' ? 'light' : 'dark'} theme`,
      detail: 'Appearance',
      icon: theme === 'dark' ? Sun : Moon,
      run: () => setTheme(theme === 'dark' ? 'light' : 'dark'),
    },
    {
      name: 'Reload saved file',
      detail: 'Files',
      icon: RefreshCw,
      run: () => void reloadFile(),
    },
  ].filter((a) => a.name.toLowerCase().includes(query.toLowerCase()));
  const filteredFiles = (workspace?.files || []).filter((f) =>
    f.path.toLowerCase().includes(fileFilter.toLowerCase()),
  );
  const status = busy
    ? 'Working'
    : !job.id
      ? 'Ready'
      : job.cancelled
        ? 'Stopped'
        : job.exitCode !== 0
          ? 'Needs attention'
          : 'Complete';
  return (
    <div
      className="application"
      style={
        {
          '--sidebar-width': `${sidebarWidth}px`,
          '--panel-height': `${panelHeight}px`,
        } as CSSProperties
      }
    >
      <header className="topbar">
        <button
          type="button"
          className="brand"
          aria-label="About FuseCraft Web"
          aria-haspopup="dialog"
          title="About FuseCraft Web"
          onClick={() => setShowAbout(true)}
        >
          <span className="brand-mark">
            <Cpu size={20} strokeWidth={1.6} />
          </span>
          <span>
            Web<span className="brand-light">CUPL</span>
          </span>
        </button>
        <div className="project-breadcrumb">
          <span className="slash">/</span>
          <FolderOpen size={14} />
          <span>{workspace?.name || 'Connecting…'}</span>
        </div>
        <div className="spacer" />
        {projectActions && (
          <div className="browser-project-actions">
            {projectActions.createProject && (
              <button
                className="icon-button"
                aria-label="New project"
                title="New project"
                disabled={busy}
                onClick={() => setNewDialog('project')}
              >
                <FolderPlus size={17} />
              </button>
            )}
            <button
              className="icon-button"
              aria-label="Open project files or ZIP"
              title="Open project files or ZIP"
              disabled={busy}
              onClick={() => void openProject(projectActions.openFiles)}
            >
              <Files size={17} />
            </button>
            <button
              className="icon-button"
              aria-label="Open project folder"
              title="Open project folder"
              disabled={busy}
              onClick={() => void openProject(projectActions.openFolder)}
            >
              <FolderOpen size={17} />
            </button>
            <button
              className="icon-button"
              aria-label="Download project ZIP"
              title="Download project ZIP"
              disabled={busy}
              onClick={() => void projectAction(projectActions.download)}
            >
              <ArrowDownToLine size={17} />
            </button>
            {projectActions.reconnect && (
              <button
                className="browser-text-action"
                disabled={busy}
                onClick={() => void openProject(projectActions.reconnect!)}
              >
                Reconnect folder
              </button>
            )}
            {projectActions.update && (
              <button
                className="browser-text-action"
                disabled={busy}
                onClick={() => void openProject(projectActions.update!)}
              >
                Update and reload
              </button>
            )}
          </div>
        )}
        <button
          className="command-trigger"
          onClick={() => {
            setQuery('');
            setModal('commands');
          }}
        >
          <Search size={14} />
          <span>Search files and commands</span>
          <kbd>⌘ K</kbd>
        </button>
        <div className="top-divider" />
        <button
          className="icon-button"
          title="Keyboard shortcuts"
          aria-label="Keyboard shortcuts"
          onClick={() => setModal('help')}
        >
          <BookOpen size={17} />
        </button>
        <button
          className="icon-button"
          title="Toggle color theme"
          aria-label="Toggle color theme"
          onClick={() => setTheme(theme === 'dark' ? 'light' : 'dark')}
        >
          {theme === 'dark' ? <Sun size={17} /> : <Moon size={17} />}
        </button>
      </header>
      <div className="workbench">
        <nav className="activity-rail" aria-label="Workspace views">
          <button
            className={sidebar ? 'selected' : ''}
            aria-label="Toggle project explorer"
            onClick={() => setSidebar(!sidebar)}
          >
            <Files size={20} />
          </button>
          <button
            aria-label="Find a file"
            onClick={() => {
              setQuery('');
              setModal('commands');
            }}
          >
            <Search size={20} />
          </button>
          <button
            className={panelOpen && pane === 'waveforms' ? 'selected' : ''}
            aria-label="Show waveforms"
            onClick={() => {
              setPane('waveforms');
              setPanelOpen(true);
            }}
          >
            <Activity size={21} />
          </button>
          <button
            className={inspector ? 'selected' : ''}
            aria-label="Toggle device inspector"
            onClick={() => setInspector(!inspector)}
          >
            <Cpu size={20} />
          </button>
          <div className="spacer" />
          <button
            aria-label="Show build output"
            onClick={() => {
              setPane('output');
              setPanelOpen(true);
            }}
          >
            <Terminal size={19} />
          </button>
          <button
            aria-label="Workspace commands"
            onClick={() => {
              setQuery('');
              setModal('commands');
            }}
          >
            <Settings2 size={19} />
          </button>
          <div className="rail-monogram">LC</div>
        </nav>
        {sidebar && (
          <>
            <aside className="explorer">
              <div className="section-heading">
                WORKSPACE
                <button
                  className="icon-button"
                  aria-label="New file"
                  title="New file"
                  disabled={busy}
                  onClick={() => setNewDialog('choose')}
                >
                  <FilePlus2 size={15} />
                </button>
                <button
                  className="icon-button"
                  aria-label="Hide explorer"
                  onClick={() => setSidebar(false)}
                >
                  <PanelLeftClose size={15} />
                </button>
              </div>
              <div className="project-card">
                <div className="project-symbol">
                  <Braces size={20} />
                </div>
                <div>
                  <strong>{workspace?.name || 'Local project'}</strong>
                  <span>
                    {isVhdl(target)
                      ? 'VHDL logic project'
                      : isRtl(target)
                        ? 'Verilog logic project'
                        : /\.pds$/i.test(target)
                          ? 'PALASM logic project'
                          : /\.abl$/i.test(target)
                            ? 'ABEL-HDL logic project'
                            : 'CUPL logic project'}
                  </span>
                </div>
              </div>
              <label className="file-filter">
                <Search size={13} />
                <input
                  aria-label="Filter project files"
                  placeholder="Filter files…"
                  value={fileFilter}
                  onChange={(e) => setFileFilter(e.target.value)}
                />
                <kbd>/</kbd>
              </label>
              <div className="file-tree" role="tree" aria-label="Project files">
                {[
                  ['Source files', true],
                  ['Build artifacts', false],
                ].map(([label, editable]) => (
                  <section key={String(label)}>
                    <div className="tree-heading">
                      <ChevronDown size={12} />
                      {label}
                      <span>{filteredFiles.filter((f) => f.editable === editable).length}</span>
                    </div>
                    {filteredFiles
                      .filter((f) => f.editable === editable)
                      .map((f) => (
                        <button
                          role="treeitem"
                          aria-selected={active === f.path}
                          className={`file-item ${active === f.path ? 'active' : ''}`}
                          key={f.path}
                          onClick={() => void openFile(f.path)}
                          title={f.path}
                        >
                          <FileGlyph path={f.path} />
                          <span>{f.path}</span>
                          {dirty.includes(f.path) ? (
                            <i className="dirty-dot" />
                          ) : f.path === target ? (
                            <span className="target-marker">entry</span>
                          ) : null}
                        </button>
                      ))}
                    {!editable && !filteredFiles.some((f) => !f.editable) && (
                      <p className="tree-empty">
                        Generated files appear here
                        <br />
                        after your first build.
                      </p>
                    )}
                  </section>
                ))}
              </div>
              <div className="explorer-bottom">
                <span className="tiny-dot" />
                <span>
                  {projectActions
                    ? projectActions.storage === 'folder'
                      ? 'Saved to local folder'
                      : 'Saved in this browser'
                    : 'Local workspace'}
                </span>
                <span className="offline-pill">
                  {projectActions ? 'FILES STAY LOCAL' : 'OFFLINE READY'}
                </span>
              </div>
            </aside>
            <div
              className="resize-handle horizontal"
              role="separator"
              aria-label="Resize explorer"
              onPointerDown={(e) =>
                resize(e, (dx) => setSidebarWidth(Math.max(180, Math.min(360, sidebarWidth + dx))))
              }
            />
          </>
        )}
        <main className="main-workspace">
          <div className="design-toolbar">
            <div className="design-title">
              <span className="eyebrow">DESIGN</span>
              <strong>{target ? designStem(basename(target)) : 'Select a design'}</strong>
              <ChevronRight size={13} />
              <span className="device-chip">
                <Cpu size={12} />
                {design?.device || '—'}
              </span>
            </div>
            <div className="spacer" />
            {isRtl(target) && (
              <button
                className="button subtle"
                disabled={busy}
                onClick={() =>
                  void saveAll()
                    .then(() => setShowVerilog(true))
                    .catch(showError)
                }
              >
                <Braces size={14} /> {isVhdl(target) ? 'VHDL' : 'Verilog'} settings
              </button>
            )}
            <button
              className="icon-button"
              aria-label="Compiler and JEDEC tools"
              title="Compiler and JEDEC tools"
              disabled={busy}
              onClick={() => {
                setToolTab('compiler');
                setShowTools(true);
              }}
            >
              <Settings2 size={16} />
            </button>
            <button
              className="icon-button"
              aria-label="Save all files"
              title="Save all · ⌘S"
              disabled={busy || !dirty.length}
              onClick={() =>
                void saveAll()
                  .then(() => notify('All changes saved.'))
                  .catch(showError)
              }
            >
              <Save size={16} />
            </button>
            {busy ? (
              <button
                className="button subtle"
                onClick={() => void backend.tools.stop().catch(showError)}
              >
                <Square size={13} />
                Stop
              </button>
            ) : (
              <button
                className="button subtle"
                disabled={!target}
                onClick={() => void run('build')}
              >
                <Hammer size={14} />
                Build<kbd>⌘ ↵</kbd>
              </button>
            )}
            <button
              className="button primary"
              disabled={busy || !target}
              onClick={() => void run('simulate')}
            >
              {busy ? (
                <LoaderCircle className="spin" size={14} />
              ) : (
                <Play size={14} fill="currentColor" />
              )}
              <span>
                {busy
                  ? job.phase === 'compare'
                    ? 'Comparing…'
                    : job.phase === 'simulate' || job.phase === 'jedec'
                      ? 'Simulating…'
                      : 'Building…'
                  : 'Simulate'}
              </span>
            </button>
          </div>
          {error && (
            <div className="error-banner" role="alert">
              <CircleAlert size={16} />
              <span>{error}</span>
              {active && <button onClick={() => void reloadFile()}>Reload file</button>}
              <button aria-label="Dismiss error" onClick={() => setError('')}>
                <X size={15} />
              </button>
            </div>
          )}
          <div className="editor-and-inspector">
            <section className="editor-pane">
              <div className="editor-tabs" role="tablist" aria-label="Open files">
                {tabs.map((p) => (
                  <div className={`editor-tab ${active === p ? 'active' : ''}`} key={p}>
                    <button
                      role="tab"
                      aria-selected={active === p}
                      onClick={() => void openFile(p)}
                    >
                      <FileGlyph path={p} />
                      {basename(p)}
                      {dirty.includes(p) && <i className="dirty-dot" />}
                    </button>
                    <button
                      className="tab-close"
                      aria-label={`Close ${basename(p)}`}
                      onClick={() => closeTab(p)}
                    >
                      <X size={12} />
                    </button>
                  </div>
                ))}
                <div className="spacer" />
                <button
                  className="icon-button"
                  aria-label="Rename active file"
                  title="Rename active file"
                  disabled={busy || !buffers[active]?.editable}
                  onClick={() => showFileDialog('rename')}
                >
                  <Pencil size={14} />
                </button>
                <button
                  className="icon-button"
                  aria-label="Download active file"
                  title="Download active file"
                  onClick={() => void download()}
                  disabled={!active}
                >
                  <ArrowDownToLine size={14} />
                </button>
              </div>
              {active && buffers[active] ? (
                <>
                  <div className="editor-breadcrumb">
                    <FileGlyph path={active} />
                    <span>{active}</span>
                    <ChevronRight size={11} />
                    <span className="muted">
                      {isVhdl(active)
                        ? 'VHDL'
                        : isRtl(active)
                          ? 'VERILOG'
                          : extension(active) === 'pld'
                            ? 'Source'
                            : extension(active) === 'si'
                              ? 'Test vectors'
                              : 'Generated output'}
                    </span>
                    <div className="spacer" />
                    {extension(active) === 'si' && (
                      <div className="editor-view-switch" aria-label="Vector view">
                        <button aria-pressed={!vectorView} onClick={() => setVectorView(false)}>
                          Source
                        </button>
                        <button aria-pressed={vectorView} onClick={() => setVectorView(true)}>
                          Vector grid
                        </button>
                      </div>
                    )}
                    {!buffers[active].editable && <span className="readonly-label">READ ONLY</span>}
                  </div>
                  {extension(active) === 'si' && vectorView ? (
                    <VectorEditor
                      key={active}
                      text={buffers[active].text}
                      source={vectorSource}
                      readOnly={busy || !buffers[active].editable}
                      onChange={(text) =>
                        setBuffers((current) => ({
                          ...current,
                          [active]: { ...current[active], text },
                        }))
                      }
                    />
                  ) : (
                    <Editor
                      path={active}
                      buffer={buffers[active]}
                      theme={theme}
                      diagnostics={job.diagnostics}
                      onReady={(e) => {
                        editorRef.current = e;
                      }}
                      onPosition={(line, column) => setPosition({ line, column })}
                      onChange={(path, text) =>
                        setBuffers((b) => ({ ...b, [path]: { ...b[path], text } }))
                      }
                    />
                  )}
                </>
              ) : (
                <div className="editor-empty">
                  <div className="empty-chip">
                    <Cpu size={46} strokeWidth={1} />
                  </div>
                  <h2>
                    A little logic.
                    <br />
                    <span>Endless possibilities.</span>
                  </h2>
                  <p>Open a source file to start building.</p>
                  <button
                    className="button subtle"
                    onClick={() => {
                      setQuery('');
                      setModal('commands');
                    }}
                  >
                    Open a file <kbd>⌘ K</kbd>
                  </button>
                </div>
              )}
            </section>
            {inspector && (
              <aside className="inspector">
                <div className="section-heading">
                  DEVICE INSPECTOR
                  <button
                    className="icon-button"
                    aria-label="Hide device inspector"
                    onClick={() => setInspector(false)}
                  >
                    <PanelRightClose size={15} />
                  </button>
                </div>
                <div className="device-heading">
                  <div className="device-symbol">
                    <Cpu size={25} strokeWidth={1.3} />
                  </div>
                  <div>
                    <h2>{design?.device?.toUpperCase() || 'No device'}</h2>
                    <p>{design?.known ? 'Programmable logic device' : 'Select a source file'}</p>
                  </div>
                </div>
                {design?.known && (
                  <>
                    <div className="device-stats">
                      <div>
                        <b>{design.pins}</b>
                        <span>pins</span>
                      </div>
                      <div>
                        <b>{design.fuses.toLocaleString()}</b>
                        <span>fuses</span>
                      </div>
                      <div>
                        <b>{design.terms}</b>
                        <span>terms</span>
                      </div>
                    </div>
                    <div className="inspector-rule" />
                    <div className="small-heading">
                      PIN ASSIGNMENTS<span>{design.assignments.length}</span>
                    </div>
                    {!design.assignments.length && (
                      <p className="inspector-description muted">
                        Build this design to inspect its compiled pin assignments.
                      </p>
                    )}
                    <Pinout
                      design={design}
                      select={inspectPin}
                      selectedSignals={timingContext ? timingSelection?.signals : undefined}
                      selectedPins={timingContext ? timingSelection?.pins : undefined}
                    />
                    {timingContext && timingSelection && (
                      <p className="inspector-description">
                        Selected path: {timingSelection.signals.join(' → ')}
                      </p>
                    )}
                    <div className="pin-legend">
                      <span>
                        <i />
                        Input
                      </span>
                      <span>
                        <i />
                        Output
                      </span>
                      <span>Click to locate</span>
                    </div>
                    <div className="inspector-rule" />
                    <div className="small-heading">BUILD TARGET</div>
                    <p className="inspector-description">
                      {basename(target)}
                      <br />
                      <span>
                        {
                          ['No', 'Quick', 'Quine–McCluskey', 'Presto', 'Espresso'][
                            compiler.minimization
                          ]
                        }{' '}
                        minimization · JEDEC output
                      </span>
                    </p>
                  </>
                )}
                <div className="inspector-bottom">
                  <div className="small-heading">
                    <Box size={12} /> TOOLCHAIN
                  </div>
                  <div>FuseCraft {workspace?.version && <span>v{workspace.version}</span>}</div>
                  <p>Runs on your machine.</p>
                </div>
              </aside>
            )}
          </div>
          {panelOpen && (
            <>
              <div
                className="resize-handle vertical"
                role="separator"
                aria-label="Resize results panel"
                onPointerDown={(e) =>
                  resize(e, (_, dy) =>
                    setPanelHeight(
                      Math.max(170, Math.min(window.innerHeight - 280, panelHeight - dy)),
                    ),
                  )
                }
              />
              <section className="results-panel">
                <div className="results-tabs" role="tablist" aria-label="Build results">
                  <button
                    role="tab"
                    aria-selected={pane === 'waveforms'}
                    className={pane === 'waveforms' ? 'active' : ''}
                    onClick={() => setPane('waveforms')}
                  >
                    <Activity size={14} />
                    Waveforms{wave && <span>{wave.signals.length}</span>}
                  </button>
                  <button
                    role="tab"
                    aria-selected={pane === 'timing'}
                    className={pane === 'timing' ? 'active' : ''}
                    onClick={() => setPane('timing')}
                  >
                    <Clock3 size={14} />
                    Timing
                    {timing && (
                      <span>
                        {timing.paths.length + timing.registers.length + timing.clocks.length}
                      </span>
                    )}
                  </button>
                  <button
                    role="tab"
                    aria-selected={pane === 'problems'}
                    className={pane === 'problems' ? 'active' : ''}
                    onClick={() => setPane('problems')}
                  >
                    <CircleAlert size={14} />
                    Problems
                    <span className={errors.length ? 'has-errors' : ''}>
                      {job.diagnostics.length}
                    </span>
                  </button>
                  <button
                    role="tab"
                    aria-selected={pane === 'output'}
                    className={pane === 'output' ? 'active' : ''}
                    onClick={() => setPane('output')}
                  >
                    <Terminal size={14} />
                    Output
                  </button>
                  <div className="spacer" />
                  {job.id && !busy && (
                    <span className={`job-summary ${job.exitCode !== 0 ? 'failed' : ''}`}>
                      {job.exitCode === 0 ? <Check size={12} /> : <CircleAlert size={12} />}{' '}
                      {job.cancelled
                        ? 'Stopped'
                        : job.action === 'timing' &&
                            job.waveform &&
                            job.diagnostics.some((item) => item.code.startsWith('timing-'))
                          ? 'Timing violations'
                          : job.exitCode === 0
                            ? 'Finished'
                            : 'Failed'}{' '}
                      in {(job.duration / 1000).toFixed(2)}s
                    </span>
                  )}
                  <button
                    className="icon-button"
                    aria-label="Expand results panel"
                    onClick={() =>
                      setPanelHeight(
                        panelHeight > 400 ? 304 : Math.max(304, window.innerHeight - 320),
                      )
                    }
                  >
                    <Maximize2 size={13} />
                  </button>
                  <button
                    className="icon-button"
                    aria-label="Close results panel"
                    onClick={() => setPanelOpen(false)}
                  >
                    <X size={14} />
                  </button>
                </div>
                <div className="results-content">
                  {pane === 'waveforms' ? (
                    <div className="wave-results">
                      <div className="recording-toolbar">
                        <div className="recording-kind" aria-label="Waveform source">
                          <button
                            aria-pressed={!recordingView}
                            onClick={() => setRecordingView(false)}
                          >
                            Vector results
                          </button>
                          <button
                            aria-pressed={recordingView}
                            disabled={!recording}
                            onClick={() => setRecordingView(true)}
                          >
                            VCD recording
                          </button>
                        </div>
                        {recordingView && recording && (
                          <span title={recording.path}>{basename(recording.path)}</span>
                        )}
                        <div className="spacer" />
                        <input
                          ref={recordingInput}
                          type="file"
                          accept=".vcd"
                          hidden
                          aria-label="Open VCD recording"
                          onChange={(event) => {
                            void importRecording(event.target.files?.[0]);
                            event.target.value = '';
                          }}
                        />
                        <button
                          className="button subtle"
                          disabled={readingRecording}
                          onClick={() => recordingInput.current?.click()}
                        >
                          <FolderOpen size={13} />
                          {readingRecording ? 'Reading…' : 'Open VCD'}
                        </button>
                      </div>
                      {recordingView && recording ? (
                        <TimedWaveform
                          data={recording}
                          theme={theme}
                          selectedSignals={timingContext ? timingSelection?.signals : undefined}
                        />
                      ) : (
                        <Waveform
                          data={wave}
                          theme={theme}
                          run={() => void run('simulate')}
                          busy={busy}
                          selectedSignals={timingContext ? timingSelection?.signals : undefined}
                        />
                      )}
                    </div>
                  ) : pane === 'timing' ? (
                    <TimingPanel
                      report={timing}
                      runSimulation={() => {
                        setToolTab('timing');
                        setShowTools(true);
                      }}
                      busy={busy}
                      paths={timingFiles}
                      source={displayedTimingPath}
                      setSource={setTimingPath}
                      loading={timingLoading}
                      error={timingError}
                      selected={timingSelection}
                      select={selectTiming}
                      showSignals={() => setPane('waveforms')}
                      refresh={() => setTimingReload((value) => value + 1)}
                      contextDevice={timingContext ? design?.device?.toUpperCase() || '' : ''}
                      stale={
                        timingContext &&
                        (dirty.length > 0 ||
                          busy ||
                          (job.source === target && job.exitCode !== 0 && !job.waveform))
                      }
                    />
                  ) : pane === 'output' ? (
                    <div className="output-pane">
                      <div className="output-heading">
                        <Terminal size={15} />
                        <span>
                          {job.id
                            ? `${job.action === 'timing' ? 'Timing simulation' : job.action === 'simulate' ? 'Compile + simulate' : 'Compile'} · ${basename(job.source)}`
                            : 'Build output'}
                        </span>
                        <span className="muted">
                          {busy ? 'Running' : job.id ? `Exit ${job.exitCode}` : 'Ready'}
                        </span>
                      </div>
                      <pre>{job.output || 'Build a design to see compiler output here.'}</pre>
                    </div>
                  ) : (
                    <div className="problems-pane">
                      {job.diagnostics.length ? (
                        job.diagnostics.map((d, i) => (
                          <button className="diagnostic" key={i} onClick={() => diagnostic(d)}>
                            {d.severity === 'Warning' ? (
                              <TriangleAlert size={15} />
                            ) : d.severity === 'Note' ? (
                              <Info size={15} />
                            ) : (
                              <CircleAlert size={15} />
                            )}
                            <span>
                              <strong>{d.message}</strong>
                              <small>
                                {basename(d.file)}
                                {d.line ? `:${d.line}` : ''} · {d.code}
                              </small>
                            </span>
                            <ArrowRight size={14} />
                          </button>
                        ))
                      ) : (
                        <div className="problems-empty">
                          <CircleCheck size={25} />
                          <div>
                            <strong>
                              {job.id && job.exitCode === 0
                                ? 'Looking good.'
                                : 'No diagnostics yet.'}
                            </strong>
                            <p>
                              {job.id && job.exitCode === 0
                                ? 'The toolchain reported no errors or warnings.'
                                : 'Compiler and simulator messages will appear here.'}
                            </p>
                          </div>
                        </div>
                      )}
                    </div>
                  )}
                </div>
              </section>
            </>
          )}
        </main>
      </div>
      <footer className="statusbar">
        <div className={`connection ${online ? '' : 'disconnected'}`}>
          <span className="tiny-dot" />
          {online ? (projectActions ? projectActions.offline : 'Local connection') : 'Disconnected'}
        </div>
        <span className="status-divider" />
        <button
          onClick={() => {
            setPane('problems');
            setPanelOpen(true);
          }}
        >
          <CircleAlert size={12} />
          {errors.length}
          <TriangleAlert size={12} />
          {warnings.length}
        </button>
        <span className="save-status">
          {dirty.length ? (
            `${dirty.length} unsaved`
          ) : (
            <>
              <CheckCheck size={12} />
              All changes saved
            </>
          )}
        </span>
        <div className="spacer" />
        <span>
          {busy && <LoaderCircle size={12} className="spin" />}
          {status}
        </span>
        {active && (
          <>
            <span>
              Ln {position.line}, Col {position.column}
            </span>
            <span>{buffers[active]?.encoding || 'UTF-8'}</span>
            <span>{buffers[active]?.newline || 'LF'}</span>
            <span>{extension(active).toUpperCase()}</span>
          </>
        )}
      </footer>
      {notice && (
        <div className="toast" role="status">
          <CircleCheck size={17} />
          {notice}
        </div>
      )}
      {showAbout && (
        <AboutDialog
          version={workspace?.version || __FUSECRAFT_VERSION__}
          library={workspace?.library}
          deviceCount={workspace?.deviceCount}
          onClose={() => setShowAbout(false)}
        />
      )}
      {fileDialog && (
        <ProjectDialog
          kind={fileDialog}
          name={fileDialog === 'rename' ? active : 'Untitled.pld'}
          busy={managing}
          error={fileError}
          onClose={() => {
            if (!managing) setFileDialog(null);
          }}
          onSubmit={(name) => void manageFile(name)}
        />
      )}
      {newDialog === 'choose' && (
        <NewFileChooser
          design={target}
          onClose={() => setNewDialog(null)}
          onChoose={(choice) => {
            if (choice === 'file') {
              setNewDialog(null);
              showFileDialog('file');
            } else if (choice === 'simulation') void newSimulation();
            else setNewDialog('design');
          }}
        />
      )}
      {(newDialog === 'project' || newDialog === 'design') && (
        <NewDesignDialog
          mode={newDialog === 'project' ? 'project' : 'file'}
          tools={backend.tools}
          designer={workspace?.designer}
          onClose={() => setNewDialog(null)}
          onCreate={async (name, files, source) => {
            await saveAll();
            if (newDialog === 'design') return addDesign(files, source);
            await projectActions?.createProject?.(name, saveAll, files);
            setNewDialog(null);
          }}
        />
      )}
      {newDialog === 'simulation' && simulationSource && (
        <NewSimulationDialog
          source={simulationSource}
          files={backend.files}
          tools={backend.tools}
          onClose={() => setNewDialog(null)}
          onCreated={async (path) => {
            setNewDialog(null);
            await refresh();
            await openFile(path);
          }}
        />
      )}
      {showVerilog && (
        <VerilogDialog
          source={target}
          files={backend.files}
          onClose={() => setShowVerilog(false)}
          onSaved={async () => {
            const path = projectConfigPath(target);
            const document = await backend.files.read(path);
            const next = {
              ...buffersRef.current,
              [path]: { ...document, saved: document.text, loadVersion: Date.now() },
            };
            buffersRef.current = next;
            setBuffers(next);
            setDesign(await backend.tools.design(target));
            await refresh();
          }}
        />
      )}
      {showTools && (
        <ToolDialog
          files={workspace?.files || []}
          selected={active}
          target={target}
          initialTab={toolTab}
          compiler={compiler}
          onCompilerChange={setCompiler}
          onClose={() => setShowTools(false)}
          onRun={(source, action, options) => {
            setShowTools(false);
            void run(action, source, options);
          }}
        />
      )}
      {modal && (
        <div
          className="modal-backdrop"
          onPointerDown={(e) => {
            if (e.target === e.currentTarget) setModal(null);
          }}
        >
          <section
            className="command-dialog"
            role="dialog"
            aria-modal="true"
            aria-label={modal === 'commands' ? 'Files and commands' : 'Keyboard shortcuts'}
          >
            {modal === 'commands' ? (
              <>
                <div className="command-search">
                  <Search size={19} />
                  <input
                    autoFocus
                    placeholder="Find a file or run a command…"
                    value={query}
                    onChange={(e) => setQuery(e.target.value)}
                    onKeyDown={(e) => {
                      if (e.key === 'Enter') {
                        const file = workspace?.files.find((f) =>
                          f.path.toLowerCase().includes(query.toLowerCase()),
                        );
                        if (query && file) {
                          void openFile(file.path);
                          setModal(null);
                        }
                      }
                    }}
                  />
                  <button onClick={() => setModal(null)}>
                    <kbd>esc</kbd>
                  </button>
                </div>
                <div className="command-list">
                  <div className="small-heading">ACTIONS</div>
                  {actions.map((a) => (
                    <button
                      key={a.name}
                      onClick={() => {
                        setModal(null);
                        a.run();
                      }}
                    >
                      <a.icon size={16} />
                      <span>{a.name}</span>
                      <small>{a.detail}</small>
                    </button>
                  ))}
                  <div className="small-heading">PROJECT FILES</div>
                  {workspace?.files
                    .filter((f) => f.path.toLowerCase().includes(query.toLowerCase()))
                    .slice(0, 30)
                    .map((f) => (
                      <button
                        key={f.path}
                        onClick={() => {
                          void openFile(f.path);
                          setModal(null);
                        }}
                      >
                        <FileGlyph path={f.path} />
                        <span>{f.path}</span>
                        <small>{f.editable ? 'Source' : 'Artifact'}</small>
                      </button>
                    ))}
                </div>
                <div className="command-footer">
                  <Command size={12} /> Your tools, one shortcut away.
                  <span>Tab to navigate · Enter to select</span>
                </div>
              </>
            ) : (
              <>
                <div className="help-heading">
                  <div className="brand-mark">
                    <Cpu size={20} />
                  </div>
                  <h2>Make room for logic.</h2>
                  <button
                    className="icon-button"
                    aria-label="Close shortcuts"
                    onClick={() => setModal(null)}
                  >
                    <X size={18} />
                  </button>
                </div>
                <p className="help-intro">
                  FuseCraft Web brings logic design, compilation and simulation into one workspace. Files
                  and builds stay on this machine.
                  {projectActions &&
                    (projectActions.storage === 'folder'
                      ? ' Save writes directly to your connected folder. Build results are saved there too.'
                      : ' Save keeps a copy in this browser. Download a project ZIP to keep a separate backup.')}
                  {projectActions &&
                    ' File pickers may say “Upload”; files are only read locally and are never sent to the website.'}
                </p>
                <div className="shortcut-list">
                  {[
                    ['Files and commands', '⌘ / Ctrl K'],
                    ['Save all changes', '⌘ / Ctrl S'],
                    ['Build design', '⌘ / Ctrl Enter'],
                    ['Compile and simulate', '⌘ / Ctrl Shift Enter'],
                    ['Find in editor', '⌘ / Ctrl F'],
                  ].map(([label, key]) => (
                    <div key={label}>
                      <span>{label}</span>
                      <kbd>{key}</kbd>
                    </div>
                  ))}
                </div>
                <p className="help-footnote">
                  FuseCraft Web supports CUPL editing, builds, diagnostics and waveform inspection. Vector
                  editing is available in the .si source.{' '}
                  <a href="./licenses.txt" target="_blank" rel="noreferrer">
                    Third-party notices
                  </a>
                  .
                </p>
              </>
            )}
          </section>
        </div>
      )}
    </div>
  );
}
