// SPDX-License-Identifier: BSD-2-Clause
export type ToolAction = 'build' | 'simulate' | 'jedec' | 'compare' | 'timing';
export interface CompilerOptions {
  minimization: number;
  secureDevice: boolean;
  oneHot: boolean;
  bestPolarity: boolean;
  keepXor: boolean;
  shareTerms: boolean;
  noSharing: boolean;
  edif: boolean;
  pla: boolean;
  fusePlot: boolean;
}
export interface ToolOptions {
  compiler?: CompilerOptions;
  reference?: string;
  device?: string;
  sequential?: boolean;
  maxInputs?: number;
  maxStates?: number;
  maxTransitions?: number;
  vectorPeriodPs?: number;
}
export const defaultCompiler: CompilerOptions = {
  minimization: 4,
  secureDevice: false,
  oneHot: false,
  bestPolarity: false,
  keepXor: false,
  shareTerms: false,
  noSharing: false,
  edif: false,
  pla: false,
  fusePlot: false,
};
export const compilerFlags = {
  secureDevice: '-g',
  oneHot: '-o',
  bestPolarity: '-kb',
  keepXor: '-kx',
  shareTerms: '-ks',
  noSharing: '-r',
  edif: '-t',
  pla: '-b',
  fusePlot: '-f',
} as const;

export function normalizeToolOptions(options: ToolOptions = {}): ToolOptions {
  if (!options || typeof options !== 'object' || Array.isArray(options))
    throw new Error('Invalid tool options');
  if (
    options.compiler !== undefined &&
    (!options.compiler || typeof options.compiler !== 'object' || Array.isArray(options.compiler))
  )
    throw new Error('Invalid compiler options');
  const compiler = { ...defaultCompiler, ...options.compiler };
  if (
    !Number.isInteger(compiler.minimization) ||
    compiler.minimization < 0 ||
    compiler.minimization > 4
  )
    throw new Error('Select a minimization method from 0 to 4');
  for (const key of Object.keys(compilerFlags) as (keyof typeof compilerFlags)[])
    if (typeof compiler[key] !== 'boolean') throw new Error(`Invalid compiler option: ${key}`);
  if (compiler.shareTerms && compiler.noSharing)
    throw new Error('Term sharing cannot be both enabled and disabled');
  if (options.device !== undefined && !/^[a-z0-9_]*$/i.test(options.device))
    throw new Error('Use a device name from the device library');
  if (options.reference !== undefined && typeof options.reference !== 'string')
    throw new Error('Select a reference JEDEC file');
  if (options.sequential !== undefined && typeof options.sequential !== 'boolean')
    throw new Error('Invalid equivalence mode');
  for (const [key, min, max] of [
    ['maxInputs', 0, 20],
    ['maxStates', 1, 1000000],
    ['maxTransitions', 1, 1000000000],
  ] as const) {
    const value = options[key];
    if (value !== undefined && (!Number.isInteger(value) || value < min || value > max))
      throw new Error(`${key} must be between ${min} and ${max}`);
  }
  if (
    options.vectorPeriodPs !== undefined &&
    (!Number.isSafeInteger(options.vectorPeriodPs) ||
      options.vectorPeriodPs < 4 ||
      options.vectorPeriodPs > 1000000000000 ||
      options.vectorPeriodPs % 4)
  )
    throw new Error('The vector period must be a multiple of 4 ps, from 4 ps to 1 second');
  return { ...options, compiler };
}
export function compilerArgs(compiler: CompilerOptions = defaultCompiler): string[] {
  const checked = normalizeToolOptions({ compiler }).compiler!;
  return [
    '-jalxn',
    `-m${checked.minimization}`,
    ...Object.entries(compilerFlags)
      .filter(([key]) => checked[key as keyof CompilerOptions])
      .map(([, flag]) => flag),
  ];
}
export function compareArgs(options: ToolOptions = {}): string[] {
  const checked = normalizeToolOptions(options);
  const args: string[] = [];
  if (checked.device) args.push('-d', checked.device);
  if (checked.sequential) args.push('--sequential');
  if (checked.maxInputs !== undefined) args.push('--max-inputs', String(checked.maxInputs));
  if (checked.sequential) {
    if (checked.maxStates !== undefined) args.push('--max-states', String(checked.maxStates));
    if (checked.maxTransitions !== undefined)
      args.push('--max-transitions', String(checked.maxTransitions));
  }
  return args;
}
