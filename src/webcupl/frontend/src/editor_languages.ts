// SPDX-License-Identifier: BSD-2-Clause
// The source languages of the editor: their Monarch tokenizers and
// editing rules, and the language of a file from its extension.
//
// The ABEL-HDL words are those of src/cupl/abel_lex.c (keywords and
// directives), abel_parse.c (istype attributes) and abel_logic.c (dot
// extensions); the PALASM words are those of src/cupl/palasm.c.
// tests/webcupl_editor_languages.ts checks them against those sources.
import type * as Monaco from 'monaco-editor/editor/editor.api.js';

export interface EditorLanguage {
  id: string;
  tokens: Monaco.languages.IMonarchLanguage;
  configuration: Monaco.languages.LanguageConfiguration;
}

/** The editor language of a file, from its extension. */
export function languageForPath(path: string): string {
  const extension = path.split('.').pop()?.toLowerCase() || '';
  if (['pld', 'si', 'inc', 'dev', 'synth'].includes(extension)) return 'cupl';
  if (['v', 'sv', 'vh', 'svh', 'vo'].includes(extension)) return 'verilog';
  if (['vhd', 'vhdl'].includes(extension)) return 'vhdl';
  if (extension === 'abl') return 'abel';
  if (extension === 'pds') return 'palasm';
  return 'plaintext';
}

const vhdl: EditorLanguage = {
  id: 'vhdl',
  tokens: {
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
  },
  configuration: {
    comments: { lineComment: '--' },
    brackets: [['(', ')']],
    autoClosingPairs: [
      { open: '(', close: ')' },
      { open: '"', close: '"' },
    ],
  },
};

const verilog: EditorLanguage = {
  id: 'verilog',
  tokens: {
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
  },
  configuration: {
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
  },
};

const cupl: EditorLanguage = {
  id: 'cupl',
  tokens: {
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
  },
  configuration: {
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
  },
};

/** ABEL-HDL keywords: the words that open or close a module's sections. */
export const abelSections = [
  'module',
  'title',
  'declarations',
  'equations',
  'test_vectors',
  'truth_table',
  'state_diagram',
  'fuses',
  'end',
];
/** The other keywords of the ABEL-HDL lexer. */
export const abelKeywords = [
  'async_reset',
  'case',
  'cycle',
  'device',
  'else',
  'enable',
  'endcase',
  'endwith',
  'external',
  'flag',
  'functional_block',
  'goto',
  'if',
  'in',
  'interface',
  'istype',
  'library',
  'macro',
  'node',
  'options',
  'pin',
  'property',
  'state',
  'state_register',
  'sync_reset',
  'then',
  'trace',
  'wait',
  'when',
  'with',
  'xor_factors',
];
/** Words after '@'. */
export const abelDirectives = [
  'alternate',
  'standard',
  'dcset',
  'onset',
  'dcstate',
  'page',
  'radix',
  'carry',
  'message',
  'exit',
  'const',
  'expr',
  'if',
  'ifdef',
  'ifndef',
  'ifb',
  'ifnb',
  'ifiden',
  'ifniden',
  'include',
  'setsize',
  'repeat',
  'irp',
  'irpc',
];
/** Dot extensions, with .C and .CK for the clock. */
export const abelExtensions = [
  'fb',
  'q',
  'pin',
  'com',
  'd',
  't',
  'j',
  'k',
  's',
  'r',
  'clk',
  'oe',
  'ar',
  'ap',
  'sr',
  'sp',
  'ce',
  'le',
  'lh',
  'aclr',
  'aset',
  'clr',
  'set',
  'pr',
  're',
  'fc',
  'ld',
  'c',
  'ck',
];

// ABEL-HDL as src/cupl/abel_lex.c reads it: a comment runs from '"' to the
// next '"' or the end of the line, or from // to the end of the line;
// strings are quoted with ' or `; ^b ^o ^d ^h start numbers and .X. .C.
// .Z. ... are special constants.
const abel: EditorLanguage = {
  id: 'abel',
  tokens: {
    ignoreCase: true,
    sections: abelSections,
    keywords: abelKeywords,
    directives: abelDirectives,
    tokenizer: {
      root: [
        [/"[^"]*"?/, 'comment'],
        [/\/\/.*$/, 'comment'],
        [/'(?:[^'\\]|\\.)*'?/, 'string'],
        [/`(?:[^`'\\]|\\.)*[`']?/, 'string'],
        [
          /(@)([a-z_]\w*)/,
          [
            'keyword.directive',
            { cases: { '@directives': 'keyword.directive', '@default': 'identifier' } },
          ],
        ],
        [/\?[a-z_][\w~]*/, 'keyword.directive'],
        [/\.(?:[cdfkpuxz]|sv[2-9])\./, 'number'],
        [new RegExp(`\\.(?:${abelExtensions.join('|')})\\b`), 'type'],
        [/\^[bodh]\w+/, 'number'],
        [/\d\w*/, 'number'],
        [
          /[a-z_][\w~]*/,
          { cases: { '@sections': 'keyword', '@keywords': 'keyword', '@default': 'identifier' } },
        ],
        [/!\$|:\+:|:\*:|[!&#$]/, 'operator'],
        [/:=|:>|\?:=|\?=|->|==|!=|<=|>=|<<|>>|\.\.|[=<>:+\-*\/%?]/, 'operator'],
      ],
    },
  },
  configuration: {
    comments: { lineComment: '//' },
    brackets: [
      ['[', ']'],
      ['(', ')'],
      ['{', '}'],
    ],
    autoClosingPairs: [
      { open: '[', close: ']' },
      { open: '(', close: ')' },
      { open: "'", close: "'" },
    ],
  },
};

/** PALASM: the title block, which takes the rest of its line as text. */
export const palasmHeaders = [
  'title',
  'pattern',
  'revision',
  'author',
  'authors',
  'company',
  'date',
];
/** Declarations, sections, the state machine and the storage of a pin. */
export const palasmKeywords = [
  'chip',
  'pin',
  'node',
  'nc',
  'equations',
  'signature',
  'string',
  'group',
  'simulation',
  'description',
  'state',
  'conditions',
  'global',
  'if',
  'then',
  'else',
  'case',
  'begin',
  'end',
  'otherwise',
  'moore_machine',
  'mealy_machine',
  'default_branch',
  'default_outputs',
  'hold_state',
  'next_state',
  'output_hold',
  'start_up',
  'power_up',
  'outf',
  'minimize_on',
  'minimize_off',
  'combinatorial',
  'comb',
  'registered',
  'reg',
  'latched',
  'lat',
  'input',
  'output',
  'io',
];
/** The commands of the SIMULATION section. */
export const palasmSimulation = [
  'setf',
  'clockf',
  'check',
  'checkq',
  'trace_on',
  'trace_off',
  'for',
  'while',
  'do',
  'to',
  'vector',
  'base',
  'preload',
  'prldf',
];
export const palasmExtensions = ['trst', 'clkf', 'rstf', 'setf'];

// PALASM as src/cupl/palasm.c reads it: ';' starts a comment that ends
// with the line; before EQUATIONS a title block word takes the rest of its
// line as text; SIMULATION has its own commands, and everything after
// DESCRIPTION is text.
const palasm: EditorLanguage = {
  id: 'palasm',
  tokens: {
    ignoreCase: true,
    keywords: palasmKeywords,
    simulation: palasmSimulation,
    constants: ['vcc', 'gnd'],
    tokenizer: {
      root: [
        [
          new RegExp(`^(\\s*)(${palasmHeaders.join('|')})(\\b:?)([^;]*)`),
          ['', 'keyword.header', 'keyword.header', ''],
        ],
        { include: '@sections' },
        { include: '@common' },
      ],
      equations: [{ include: '@sections' }, { include: '@common' }],
      simulation: [
        { include: '@sections' },
        [
          /[a-z_]\w*/,
          {
            cases: {
              '@simulation': 'keyword',
              '@keywords': 'keyword',
              '@constants': 'number',
              '@default': 'identifier',
            },
          },
        ],
        { include: '@common' },
      ],
      description: [[/.*$/, 'comment']],
      sections: [
        [/^\s*equations\b/, { token: 'keyword', switchTo: '@equations' }],
        [/^\s*state(?=\s*(?:;|$))/, { token: 'keyword', switchTo: '@equations' }],
        [/^\s*simulation\b/, { token: 'keyword', switchTo: '@simulation' }],
        [/^\s*description\b/, { token: 'keyword', switchTo: '@description' }],
      ],
      common: [
        [/;.*$/, 'comment'],
        [/'[^';]*'?/, 'string'],
        [new RegExp(`\\.(?:${palasmExtensions.join('|')})\\b`), 'type'],
        [/#[bodh][0-9a-f]+/, 'number'],
        [
          /[a-z_]\w*/,
          { cases: { '@keywords': 'keyword', '@constants': 'number', '@default': 'identifier' } },
        ],
        [/\d\w*/, 'number'],
        [/:\+:|:\*:|[\/*+]/, 'operator'],
        [/:=|->|\.\.|[=:]/, 'operator'],
      ],
    },
  },
  configuration: {
    comments: { lineComment: ';' },
    brackets: [
      ['[', ']'],
      ['(', ')'],
    ],
    autoClosingPairs: [
      { open: '[', close: ']' },
      { open: '(', close: ')' },
      { open: "'", close: "'" },
    ],
  },
};

export const editorLanguages: EditorLanguage[] = [vhdl, verilog, cupl, abel, palasm];
