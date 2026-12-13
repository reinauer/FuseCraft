// SPDX-License-Identifier: BSD-2-Clause
// Exercise the shipped synthesizer and compiler, including source locations.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const directory = resolve(process.argv[2] || 'build/wasm/bin');
const { runVerilog } = await import(pathToFileURL(join(directory, 'verilog.mjs')));
const { runTool } = await import(pathToFileURL(join(directory, 'run.mjs')));
const { defaultVerilogFiles } = await import(pathToFileURL(join(directory, 'verilog_project.mjs')));
const library = new Uint8Array(await readFile(join(directory, 'lincupl.dl')));
const encode = (text) => new TextEncoder().encode(text);
const source = 'folder with spaces/counter.v';
const cwd = 'folder with spaces';
const defaults = defaultVerilogFiles(source);
const examples = [
  ['counter', defaults[0].text, true],
  ['clock_enable', 'module counter(input clk,reset,output reg[3:0] count); always@(posedge clk) if(reset) count<=count+1; endmodule', true],
  ['initial', 'module counter(input clk,reset,output reg[3:0] count); initial count=0; always@(posedge clk) count<=count+1; endmodule', false, /init|initialized/i],
  ['x_literal', "module counter(input clk,reset,output[3:0] count); assign count=4'bxxxx; endmodule", false, /Exporting x-bit/],
];
for (const [name, text, success, diagnostic] of examples) {
  const files = defaults.map(({ path, text: original }) => ({ path, data: encode(path === source ? text : original) }));
  const result = await runVerilog({ source, cwd, files, library, args: ['-jalxn', '-m4'] });
  const output = [...result.stdout, ...result.stderr].join('\n');
  assert.equal(result.status === 0, success, name + ':\n' + output);
  if (diagnostic) assert.match(output, diagnostic);
  if (success) {
    assert.ok(result.files.some((file) => file.path.endsWith('.jed')), name);
    assert.doesNotMatch(output, /\[0022ca\]|\[0016cb\]/, 'Generated source should need no manual headers or register-control defaults');
  }
  if (name === 'counter') {
    const simulated = await runTool({tool:'csim',args:['-lnw','counter'],cwd,library,files:result.files});
    assert.equal(simulated.status, 0, [...simulated.stdout,...simulated.stderr].join('\n'));
    assert.doesNotMatch([...simulated.stdout,...simulated.stderr].join('\n'), /\[0026sa\]/,
      'The supplied vectors must have a complete matching design header');
    assert.ok(simulated.files.some((file) => file.path === cwd + '/counter.wo'));
  }
  console.log(name + ': ' + (success ? 'compiled' : 'rejected'));
}
const config = {top:'counter',device:'g22v10',sources:['helper.v','counter.v'],pinFile:'counter.pins',includeDirectories:['headers with spaces'],defines:{EMPTY:''}};
const files = defaults.map(({path,text}) => ({path,data:encode(path === source ?
  '`include "config.vh"\n`define MASK 1\nmodule counter(input clk,reset,output reg[3:0] count);wire rst; helper h(reset,rst);always@(posedge clk) if(rst) count<=0; else count<=count+`STEP;endmodule\n'
  : path.endsWith('.rtl.json') ? JSON.stringify(config) : text)}));
files.push({path:cwd+'/helper.v',data:encode('module helper(input a,output y);assign y=a & `MASK;endmodule\n')},
  {path:cwd+'/headers with spaces/config.vh',data:encode("`define STEP (4'd1 `EMPTY)\n")});
const combined = await runVerilog({source,cwd,files,library,args:['-jalxn','-m4']});
assert.equal(combined.status,0,[...combined.stdout,...combined.stderr].join('\n'));
console.log('hierarchy, source ordering, spaced includes and empty definitions: compiled');
const spacedSource = cwd + '/long counter with spaces.v';
const spaced = await runVerilog({source:spacedSource,cwd,library,args:['-jalxn','-m4'],
  files:defaultVerilogFiles(spacedSource).map(({path,text}) => ({path,data:encode(text)}))});
assert.equal(spaced.status,0,[...spaced.stdout,...spaced.stderr].join('\n'));
const spacedSimulation = await runTool({tool:'csim',args:['-lnw','long counter with spaces'],cwd,library,files:spaced.files});
const spacedOutput = [...spacedSimulation.stdout,...spacedSimulation.stderr].join('\n');
assert.equal(spacedSimulation.status,0,spacedOutput);
assert.doesNotMatch(spacedOutput,/\[0026sa\]/,'Long spaced filenames must retain matching vector metadata');
console.log('long primary filename with spaces: compiled and simulated without header warnings');
const logicSource = cwd + '/combinational logic.v';
const logicVectors = Array.from({length:16}, (_, value) => {
  const bits = Array.from({length:4}, (_, bit) => (value >> bit) & 1);
  const y = (bits[0] && !bits[1]) || (bits[2] && bits[3]);
  const z = bits.reduce((parity, bit) => parity ^ bit, 0);
  return bits.join('') + (y ? 'H' : 'L') + (z ? 'H' : 'L');
});
const logicFiles = defaultVerilogFiles(logicSource).map(({path,text}) => ({path,data:encode(
  path === logicSource ? 'module combinational_logic(input [3:0] a,output y,z);\nassign y=(a[0]&~a[1])|(a[2]&a[3]);\nassign z=a[0]^a[1]^a[2]^a[3];\nendmodule\n'
  : path.endsWith('.pins') ? 'a[0]:2\na[1]:3\na[2]:4\na[3]:5\ny:23\nz:22\n'
  : path.endsWith('.si') ? text.replace(/ORDER:[\s\S]*/, 'ORDER: P2,P3,P4,P5,P23,P22;\nVECTORS:\n'+logicVectors.join('\n')+'\n')
  : text)}));
const logic = await runVerilog({source:logicSource,cwd,library,args:['-jalxn','-m4'],files:logicFiles});
assert.equal(logic.status,0,[...logic.stdout,...logic.stderr].join('\n'));
const logicSimulation = await runTool({tool:'csim',args:['-lnw','combinational logic'],cwd,library,files:logic.files});
assert.equal(logicSimulation.status,0,[...logicSimulation.stdout,...logicSimulation.stderr].join('\n'));
console.log('combinational primary filename with spaces: compiled and all 16 input combinations simulated');
const fittedDevice = 'f1502ispplcc44';
for (const basename of ['fitted logic', 'fitted "logic"']) {
  const fittedSource = cwd + '/' + basename + '.v';
  const fittedFiles = defaultVerilogFiles(fittedSource).map(({path,text}) => ({path,data:encode(
    path === fittedSource ? 'module fitted_logic(input a,output y); assign y=!a; endmodule\n'
    : path.endsWith('.pins') ? 'a:2\ny:4\n'
    : path.endsWith('.rtl.json') ? JSON.stringify({...JSON.parse(text),top:'fitted_logic',device:fittedDevice})
    : path.endsWith('.si') ? text.replace('Device g22v10;', 'Device '+fittedDevice+';')
      .replace(/ORDER:[\s\S]*/, 'ORDER: P2,P4;\nVECTORS:\n0H\n1L\n')
    : text)}));
  const fitted = await runVerilog({source:fittedSource,cwd,library,args:['-jalxn','-m4'],files:fittedFiles});
  assert.equal(fitted.status,0,basename+':\n'+[...fitted.stdout,...fitted.stderr].join('\n'));
  assert.ok(fitted.files.some((file) => file.path === cwd+'/'+basename+'.jed'));
  for (const jedec of [false,true]) {
    const simulated = await runTool({tool:'csim',cwd,library,
      args:jedec ? ['-flnw',fittedDevice,basename] : ['-lnw',basename],
      files:jedec ? fitted.files.filter((file) => /\.(jed|si)$/.test(file.path)) : fitted.files});
    const output = [...simulated.stdout,...simulated.stderr].join('\n');
    assert.equal(simulated.status,0,(jedec ? 'JEDEC' : 'ABS')+':\n'+output);
    assert.doesNotMatch(output,/\[0026sa\]/,'The fitted design must keep matching vector metadata');
    assert.ok(simulated.files.some((file) => file.path === cwd+'/'+basename+'.wo'));
  }
  console.log('ATF1502 '+basename+': fitted and simulated through ABS and standalone JEDEC');
}
