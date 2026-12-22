import { runTool } from "./run.mjs";

// The caller starts one worker per invocation and can cancel it with terminate().
self.onmessage = async ({ data }) => {
  self.onmessage = null;
  const { id, ...job } = data;
  try {
    // A batch of generator runs (File > New Project previews): each in its
    // own module, one result each.
    if (job.tool === "generate") {
      const results = [];
      for (const request of job.requests)
        results.push(await runTool({ ...request, tool: "cupl", library: job.library, files: [] }));
      self.postMessage({ id, result: results });
      return;
    }
    const run =
      job.tool === "timing"
        ? (await import("./timing.mjs")).runTiming
        : job.tool === "verilog" || job.tool === "vhdl"
          ? (await import("./verilog.mjs")).runVerilog
          : runTool;
    const result = await run({
      ...job,
      onOutput: (stream, line) => self.postMessage({ id, stream, line }),
    });
    self.postMessage({ id, result });
  } catch (error) {
    self.postMessage({ id, error: String(error) });
  } finally {
    self.close();
  }
};
