// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef } from 'react';
import type * as Monaco from 'monaco-editor/editor/editor.api.js';
import 'monaco-editor/editor/browser/coreCommands.js';
import 'monaco-editor/editor/contrib/wordOperations/browser/wordOperations.js';
import 'monaco-editor/editor/contrib/linesOperations/browser/linesOperations.js';
import 'monaco-editor/editor/contrib/multicursor/browser/multicursor.js';
import 'monaco-editor/editor/contrib/contextmenu/browser/contextmenu.js';
import 'monaco-editor/editor/contrib/find/browser/findController.js';
import 'monaco-editor/editor/contrib/folding/browser/folding.js';
import 'monaco-editor/editor/contrib/hover/browser/hoverContribution.js';
import 'monaco-editor/editor/contrib/comment/browser/comment.js';
import 'monaco-editor/editor/contrib/clipboard/browser/clipboard.js';
import EditorWorker from 'monaco-editor/editor/editor.worker.js?worker';
import type { Buffer, Diagnostic } from './workspace';
import { extension } from './workspace';
(globalThis as typeof globalThis & { MonacoEnvironment: unknown }).MonacoEnvironment = {
  getWorker: () => new EditorWorker(),
};

interface Props {
  path: string;
  buffer?: Buffer;
  theme: string;
  diagnostics: Diagnostic[];
  onChange: (path: string, text: string) => void;
  onReady: (editor: Monaco.editor.IStandaloneCodeEditor) => void;
  onPosition: (line: number, column: number) => void;
}
export default function Editor(props: Props) {
  const host = useRef<HTMLDivElement>(null);
  const editor = useRef<Monaco.editor.IStandaloneCodeEditor | null>(null);
  const library = useRef<typeof Monaco | null>(null);
  const latest = useRef(props);
  latest.current = props;
  const models = useRef(new Map<string, Monaco.editor.ITextModel>());
  const views = useRef(new Map<string, Monaco.editor.ICodeEditorViewState | null>());
  const loads = useRef(new Map<string, number | undefined>());
  const active = useRef('');
  const switching = useRef(false);
  function sync() {
    const { path, buffer, diagnostics, theme } = latest.current;
    const m = library.current,
      ed = editor.current;
    if (!m || !ed || !buffer) return;
    m.editor.setTheme(theme === 'light' ? 'cupl-light' : 'cupl-dark');
    const changedFile = active.current !== path;
    if (changedFile) {
      if (active.current) views.current.set(active.current, ed.saveViewState());
      let model = models.current.get(path);
      if (!model) {
        model = m.editor.createModel(
          buffer.text,
          ['pld', 'si', 'inc', 'dev', 'synth'].includes(extension(path))
            ? 'cupl'
            : ['v', 'sv', 'vh', 'svh', 'vo'].includes(extension(path))
              ? 'verilog'
              : ['vhd', 'vhdl'].includes(extension(path))
                ? 'vhdl'
                : 'plaintext',
        );
        models.current.set(path, model);
      }
      switching.current = true;
      ed.setModel(model);
      active.current = path;
      ed.restoreViewState(views.current.get(path) || null);
      switching.current = false;
    }
    const model = ed.getModel()!;
    // Only disk reloads and opening a file replace model content. Echoing
    // asynchronous React updates back into a live model damages undo groups.
    if (
      (changedFile || loads.current.get(path) !== buffer.loadVersion) &&
      model.getValue() !== buffer.text
    ) {
      switching.current = true;
      model.setValue(buffer.text);
      switching.current = false;
    }
    loads.current.set(path, buffer.loadVersion);
    ed.updateOptions({ readOnly: !buffer.editable });
    m.editor.setModelMarkers(
      model,
      'cupl',
      diagnostics
        .filter((d) => d.file === path && d.line > 0)
        .map((d) => ({
          startLineNumber: d.line,
          endLineNumber: d.line,
          startColumn: Math.max(1, d.column),
          endColumn: Math.max(2, d.column + 1),
          message: `[${d.code}] ${d.message}`,
          severity: d.severity === 'Warning' ? m.MarkerSeverity.Warning : m.MarkerSeverity.Error,
        })),
    );
  }
  useEffect(() => {
    let disposed = false;
    let listeners: Monaco.IDisposable[] = [];
    void import('monaco-editor/editor/editor.api.js').then((m) => {
      if (disposed || !host.current) return;
      library.current = m;
      m.languages.register({ id: 'vhdl' });
      m.languages.setMonarchTokensProvider('vhdl', {
        ignoreCase: true,
        keywords: [
          'library',
          'use',
          'entity',
          'architecture',
          'is',
          'of',
          'begin',
          'end',
          'port',
          'generic',
          'map',
          'in',
          'out',
          'inout',
          'buffer',
          'signal',
          'constant',
          'variable',
          'type',
          'subtype',
          'array',
          'record',
          'range',
          'to',
          'downto',
          'process',
          'if',
          'then',
          'elsif',
          'else',
          'case',
          'when',
          'others',
          'for',
          'while',
          'loop',
          'generate',
          'function',
          'procedure',
          'return',
          'package',
          'body',
          'component',
          'configuration',
          'with',
          'select',
          'and',
          'or',
          'xor',
          'xnor',
          'nand',
          'nor',
          'not',
          'mod',
          'rem',
          'sll',
          'srl',
          'sla',
          'sra',
          'rol',
          'ror',
          'abs',
          'all',
          'assert',
          'report',
          'severity',
          'wait',
          'until',
        ],
        types: [
          'bit',
          'bit_vector',
          'boolean',
          'integer',
          'natural',
          'positive',
          'std_logic',
          'std_ulogic',
          'std_logic_vector',
          'std_ulogic_vector',
          'signed',
          'unsigned',
        ],
        tokenizer: {
          root: [
            [/--.*/, 'comment'],
            [/"(?:[^"]|"")*"/, 'string'],
            [/'[^']'/, 'string'],
            [/\b\d[\d_]*(?:#[\da-f_.]+#|(?:\.\d[\d_]*)?)(?:e[+-]?\d[\d_]*)?/i, 'number'],
            [
              /[a-z][\w]*/i,
              { cases: { '@keywords': 'keyword', '@types': 'type', '@default': 'identifier' } },
            ],
            [/[<>=:+\-*/&]+/, 'operator'],
          ],
        },
      });
      m.languages.setLanguageConfiguration('vhdl', {
        comments: { lineComment: '--' },
        brackets: [['(', ')']],
        autoClosingPairs: [
          { open: '(', close: ')' },
          { open: '"', close: '"' },
        ],
      });
      m.languages.register({ id: 'verilog' });
      m.languages.setMonarchTokensProvider('verilog', {
        keywords: [
          'module',
          'endmodule',
          'input',
          'output',
          'inout',
          'wire',
          'reg',
          'logic',
          'assign',
          'always',
          'always_ff',
          'always_comb',
          'always_latch',
          'begin',
          'end',
          'if',
          'else',
          'case',
          'casex',
          'casez',
          'endcase',
          'default',
          'posedge',
          'negedge',
          'parameter',
          'localparam',
          'generate',
          'endgenerate',
          'genvar',
          'for',
          'integer',
          'signed',
          'unsigned',
          'function',
          'endfunction',
          'task',
          'endtask',
          'initial',
        ],
        tokenizer: {
          root: [
            [/\/\*/, 'comment', '@comment'],
            [/\/\/.*/, 'comment'],
            [/`[a-zA-Z_]\w*/, 'keyword'],
            [/[a-zA-Z_$][\w$]*/, { cases: { '@keywords': 'keyword', '@default': 'identifier' } }],
            [/\d*'[sS]?[bBoOdDhH][a-fA-F0-9xXzZ?_]+|\b\d+\b/, 'number'],
            [/"([^"\\]|\\.)*"/, 'string'],
            [/[~!%^&*+=|?:<>\/-]+/, 'operator'],
          ],
          comment: [
            [/[^/*]+/, 'comment'],
            [/\*\//, 'comment', '@pop'],
            [/[/*]/, 'comment'],
          ],
        },
      });
      m.languages.setLanguageConfiguration('verilog', {
        comments: { lineComment: '//', blockComment: ['/*', '*/'] },
        brackets: [
          ['(', ')'],
          ['[', ']'],
          ['{', '}'],
        ],
        autoClosingPairs: [
          { open: '(', close: ')' },
          { open: '[', close: ']' },
          { open: '{', close: '}' },
        ],
      });
      m.languages.register({ id: 'cupl' });
      m.languages.setMonarchTokensProvider('cupl', {
        ignoreCase: true,
        keywords: [
          'name',
          'partno',
          'date',
          'revision',
          'designer',
          'company',
          'assembly',
          'location',
          'device',
          'pin',
          'pinnode',
          'field',
          'sequence',
          'present',
          'next',
          'if',
          'else',
          'default',
          'table',
          'order',
          'vectors',
        ],
        tokenizer: {
          root: [
            [/\/\*/, 'comment', '@comment'],
            [/\/\/.*/, 'comment'],
            [/\$[a-z_]\w*/, 'keyword'],
            [/[a-z_]\w*/, { cases: { '@keywords': 'keyword', '@default': 'identifier' } }],
            [/\.[a-z]+/, 'type'],
            [/'[hbod]'[a-f\d]+/, 'number'],
            [/\d+/, 'number'],
            [/"[^"\n]*"/, 'string'],
            [/[!#$&=:+<>]/, 'operator'],
          ],
          comment: [
            [/[^/*]+/, 'comment'],
            [/\*\//, 'comment', '@pop'],
            [/[/*]/, 'comment'],
          ],
        },
      });
      m.languages.setLanguageConfiguration('cupl', {
        comments: { blockComment: ['/*', '*/'] },
        brackets: [
          ['[', ']'],
          ['(', ')'],
          ['{', '}'],
        ],
        autoClosingPairs: [
          { open: '[', close: ']' },
          { open: '(', close: ')' },
          { open: '"', close: '"' },
        ],
      });
      m.editor.defineTheme('cupl-dark', {
        base: 'vs-dark',
        inherit: true,
        rules: [
          { token: 'keyword', foreground: 'C8AEF3' },
          { token: 'comment', foreground: '71827E' },
          { token: 'number', foreground: 'E5BC7B' },
          { token: 'type', foreground: '8BCFD1' },
          { token: 'identifier', foreground: 'D6DFE0' },
          { token: 'operator', foreground: 'B3BEC6' },
          { token: 'string', foreground: '9DCEAB' },
        ],
        colors: {
          'editor.background': '#14191F',
          'editor.foreground': '#D6DFE0',
          'editorLineNumber.foreground': '#46535F',
          'editorLineNumber.activeForeground': '#9CAFB7',
          'editor.lineHighlightBackground': '#1A222A',
          'editor.selectionBackground': '#29423F',
          'editorCursor.foreground': '#8DE2BE',
          'editorIndentGuide.background1': '#222C34',
          'editorWidget.background': '#202A33',
          'editorWidget.border': '#34414C',
          'editorGutter.background': '#14191F',
        },
      });
      m.editor.defineTheme('cupl-light', {
        base: 'vs',
        inherit: true,
        rules: [
          { token: 'keyword', foreground: '7952A5' },
          { token: 'comment', foreground: '74877E' },
        ],
        colors: {
          'editor.background': '#FFFFFF',
          'editorLineNumber.foreground': '#B0BABE',
          'editor.lineHighlightBackground': '#F6F8F8',
        },
      });
      editor.current = m.editor.create(host.current, {
        model: null,
        editContext: false,
        theme: latest.current.theme === 'light' ? 'cupl-light' : 'cupl-dark',
        fontFamily: '"JetBrains Mono Variable", monospace',
        fontSize: 12.5,
        lineHeight: 23,
        fontLigatures: true,
        minimap: { enabled: false },
        padding: { top: 22, bottom: 24 },
        lineNumbersMinChars: 4,
        scrollBeyondLastLine: false,
        automaticLayout: true,
        smoothScrolling: true,
        cursorSmoothCaretAnimation: 'on',
        cursorBlinking: 'smooth',
        renderLineHighlight: 'line',
        overviewRulerBorder: false,
        hideCursorInOverviewRuler: true,
        roundedSelection: true,
        scrollbar: { verticalScrollbarSize: 9, horizontalScrollbarSize: 9 },
        tabSize: 4,
        fixedOverflowWidgets: true,
        ariaLabel: 'CUPL source editor',
      });
      const instance = editor.current;
      listeners = [
        instance.onDidChangeModelContent(() => {
          if (!switching.current)
            latest.current.onChange(active.current, editor.current!.getValue());
        }),
        instance.onDidChangeCursorPosition((e) =>
          latest.current.onPosition(e.position.lineNumber, e.position.column),
        ),
      ];
      latest.current.onReady(instance);
      sync();
    });
    return () => {
      disposed = true;
      listeners.forEach((l) => l.dispose());
      editor.current?.dispose();
      models.current.forEach((m) => m.dispose());
    };
  }, []);
  useEffect(sync, [props.path, props.buffer, props.theme, props.diagnostics]);
  return <div className="editor-host" ref={host} />;
}
