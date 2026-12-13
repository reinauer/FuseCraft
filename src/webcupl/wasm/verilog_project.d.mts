export interface VerilogProject {
  top: string;
  device: string;
  sources: string[];
  pinFile: string;
  includeDirectories: string[];
  defines: Record<string, string>;
}
export function isVerilog(path: string): boolean;
export function designStem(path: string): string;
export function projectConfigPath(path: string): string;
export function normalizeVerilogProject(
  value: unknown,
  primary: string,
): VerilogProject;
export function readVerilogProject(
  files: { path: string; data: Uint8Array }[],
  source: string,
): VerilogProject;
export function verilogArguments(
  project: VerilogProject,
  primary: string,
): string[];
export function synthesisScript(
  project: VerilogProject,
  source: string,
  output: string,
): string;
export function defaultVerilogFiles(
  path: string,
): { path: string; text: string }[];
