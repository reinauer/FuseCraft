export interface VerilogProject {
  top: string;
  device: string;
  sources: string[];
  pinFile: string;
  includeDirectories?: string[];
  defines?: Record<string, string>;
  architecture?: string;
  vhdlStandard?: "93" | "08";
  workLibrary?: string;
  generics?: Record<string, string>;
  librarySources?: { library: string; path: string }[];
}
export function isVerilog(path: string): boolean;
export function isVhdl(path: string): boolean;
export function isRtl(path: string): boolean;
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
