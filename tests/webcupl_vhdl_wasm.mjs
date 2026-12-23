// SPDX-License-Identifier: BSD-2-Clause
// Exercise the shipped GHDL, Yosys, compiler and fuse-map simulator together.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const directory = resolve(process.argv[2] || 'build/wasm/bin');
const { runVerilog } = await import(pathToFileURL(join(directory, 'verilog.mjs')));
const { runTool } = await import(pathToFileURL(join(directory, 'run.mjs')));
const { defaultVerilogFiles } = await import(pathToFileURL(join(directory, 'verilog_project.mjs')));
const library = new Uint8Array(await readFile(join(directory, 'fusecraft.dl')));
const encode = (text) => new TextEncoder().encode(text);
const decode = (bytes) => new TextDecoder().decode(bytes);
const cwd = 'folder with "quotes"';
const source = cwd + '/counter.vhd';
const base = defaultVerilogFiles(source);
const output = (result) => [...result.stdout, ...result.stderr].join('\n');
const makeFiles = ({ code, settings = {}, pins, vectors, additions = [] } = {}) => [
  ...base.map(({ path, text }) => ({
    path,
    data: encode(
      path === source && code !== undefined
        ? code
        : path.endsWith('.rtl.json')
          ? JSON.stringify({ ...JSON.parse(text), ...settings })
          : path.endsWith('.pins') && pins !== undefined
            ? pins
            : path.endsWith('.si')
              ? text
                  .replace('Device g22v10;', 'Device ' + (settings.device || 'g22v10') + ';')
                  .replace(/ORDER:[\s\S]*/, vectors ?? text.slice(text.indexOf('ORDER:')))
              : text,
    ),
  })),
  ...additions.map(([path, text]) => ({
    path: cwd + '/' + path,
    data: encode(text),
  })),
];
async function compileAndSimulate(name, options = {}) {
  const compiled = await runVerilog({
    source,
    cwd,
    library,
    files: makeFiles(options),
    args: ['-jalxn', '-m4'],
  });
  assert.equal(compiled.status, 0, name + ':\n' + output(compiled));
  if (options.warning) assert.match(output(compiled), options.warning);
  assert.ok(compiled.files.some((file) => file.path === cwd + '/counter.jed'));
  for (const jedec of [false, true]) {
    const simulated = await runTool({
      tool: 'csim',
      cwd,
      library,
      args: jedec
        ? ['-flnw', options.settings?.device || 'g22v10', 'counter']
        : ['-lnw', 'counter'],
      files: jedec
        ? compiled.files.filter((file) => /\.(jed|si)$/.test(file.path))
        : compiled.files,
    });
    assert.equal(simulated.status, 0, name + (jedec ? ' JEDEC:\n' : ' ABS:\n') + output(simulated));
    assert.doesNotMatch(output(simulated), /\[0026sa\]/);
  }
  console.log(name + ': compiled, ABS and JEDEC vectors passed');
  return JSON.parse(decode(compiled.files.find((file) => file.path.endsWith('.rtlmap')).data));
}

await compileAndSimulate('22V10 counter');
await compileAndSimulate('IEEE math_real constant evaluation', {
  code: await readFile(new URL('./vhdl_math_real.vhd', import.meta.url), 'utf8'),
  settings: { top: 'rtl_top' },
  pins: 'a[8]:2\na[9]:3\na[10]:4\na[11]:5\ny[11]:23\ny[10]:22\ny[9]:21\ny[8]:20\n',
  vectors:
    'ORDER: P2,P3,P4,P5,P23,P22,P21,P20;\nVECTORS:\n' +
    Array.from({ length: 16 }, (_, value) => {
      const bits = value.toString(2).padStart(4, '0');
      return bits + bits.replaceAll('0', 'L').replaceAll('1', 'H');
    }).join('\n') +
    '\n',
});
await compileAndSimulate('inactive generate retains recoverable arithmetic warning', {
  code:
    'entity counter is port(a:in bit; q:out bit); end;\n' +
    'architecture rtl of counter is begin\n' +
    'dead: if false generate constant unused:integer:=2**100; begin end generate;\n' +
    'q<=a; end;\n',
  pins: 'a:2\nq:23\n',
  vectors: 'ORDER: P2,P23;\nVECTORS:\n0L\n1H\n',
  warning: /warning: arithmetic overflow/i,
});
await compileAndSimulate('unused function retains recoverable arithmetic warning', {
  code:
    'entity counter is port(a:in bit; q:out bit); end;\n' +
    'architecture rtl of counter is\n' +
    'function unused return boolean is begin return (2**100)=0; end;\n' +
    'begin q<=a; end;\n',
  pins: 'a:2\nq:23\n',
  vectors: 'ORDER: P2,P23;\nVECTORS:\n0L\n1H\n',
  warning: /warning: arithmetic overflow/i,
});
const ieee = 'library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;\n';
const helper = 'package helper is constant LAST_BIT:integer:=9; end package;\n';
const offsetCode =
  ieee +
  `library utility; use utility.helper.all;
entity counter is generic(BASE:integer:=7; INVERT:boolean:=false);
port(a:in std_logic_vector(BASE to LAST_BIT); q:out std_logic_vector(9 downto 7);
one:out std_logic_vector(15 to 15)); end;
architecture rtl of counter is begin
q(9)<=a(7); q(8)<=not a(8) when INVERT else a(8); q(7)<=a(9); one(15)<=a(7) xor a(9);
end;
`;
const vectors = Array.from({ length: 8 }, (_, value) => {
  const a = [(value >> 2) & 1, (value >> 1) & 1, value & 1];
  return a.join('') + [a[0], 1 - a[1], a[2], a[0] ^ a[2]].map((bit) => (bit ? 'H' : 'L')).join('');
});
for (const standard of ['08', '93']) {
  const map = await compileAndSimulate('offset arrays and libraries VHDL-' + standard, {
    code: offsetCode,
    pins: 'A[7]:2\na[8]:3\na[9]:4\nq[9]:23\nq[8]:22\nq[7]:21\none[15]:20\n',
    vectors: 'ORDER: P2,P3,P4,P23,P22,P21,P20;\nVECTORS:\n' + vectors.join('\n') + '\n',
    settings: {
      workLibrary: 'design',
      vhdlStandard: standard,
      generics: { BASE: '7', INVERT: 'true' },
      librarySources: [{ library: 'utility', path: 'support files/helper.vhd' }],
    },
    additions: [['support files/helper.vhd', helper]],
  });
  for (const name of ['a[7]', 'a[8]', 'a[9]', 'q[9]', 'q[8]', 'q[7]', 'one[15]'])
    assert.ok(
      map.signals.some((signal) => signal.name === name),
      'Original index missing: ' + name,
    );
}
await compileAndSimulate('ATF1502 inverter', {
  code:
    ieee +
    'entity counter is port(a:in std_logic; q:out std_logic); end; architecture rtl of counter is begin q<=not a; end;\n',
  settings: { device: 'f1502ispplcc44' },
  pins: 'a:2\nq:4\n',
  vectors: 'ORDER: P2,P4;\nVECTORS:\n0H\n1L\n',
});
const exitCodeBeforeFailure = process.exitCode;
const handlersBeforeFailure = process.listeners('uncaughtException');
const failed = await runVerilog({
  source,
  cwd,
  library,
  args: ['-ja'],
  files: makeFiles({
    code:
      ieee +
      'entity counter is port(q:out std_logic); end;\narchitecture rtl of counter is begin q<=missing; end;\n',
    pins: 'q:23\n',
  }),
});
assert.notEqual(failed.status, 0);
assert.equal(process.exitCode, exitCodeBeforeFailure);
assert.deepEqual(process.listeners('uncaughtException'), handlersBeforeFailure);
assert.match(output(failed), /counter\.vhd:3:\d+:.*missing/);
assert.ok(!failed.files.some((file) => /\.(jed|edf)$/.test(file.path)));
console.log('invalid VHDL: rejected with original source location');
await compileAndSimulate('fresh invocation after invalid source');
const { runGhdl } = await import(pathToFileURL(join(directory, 'ghdl/ghdl.js')));
for (const path of ['../outside.vhd', '/outside.vhd', 'a/../outside.vhd', 'a//design.vhd']) {
  const rejected = await runGhdl({ files: [{ path, data: encode('') }] });
  assert.notEqual(rejected.status, 0);
  assert.deepEqual(rejected.files, []);
  assert.match(output(rejected), /portable relative project paths/);
}
console.log('runtime file paths: confined to the project');
