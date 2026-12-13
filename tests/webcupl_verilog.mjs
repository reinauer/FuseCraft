// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import {
  defaultVerilogFiles,
  normalizeVerilogProject,
  readVerilogProject,
  synthesisScript,
} from "../src/webcupl/wasm/verilog_project.mjs";
import { runVerilog } from "../src/webcupl/wasm/verilog.mjs";
const encode = (text) => new TextEncoder().encode(text);
const files = defaultVerilogFiles("folder with spaces/counter.v").map(
  ({ path, text }) => ({ path, data: encode(text) }),
);
const project = readVerilogProject(files, "folder with spaces/counter.v");

test("portable Verilog projects validate their files and refuse host paths", () => {
  assert.equal(project.top, "counter");
  assert.equal(project.device, "g22v10");
  for (const path of [
    "../outside.v",
    "/outside.v",
    "C:/outside.v",
    "nested\\outside.v",
  ])
    assert.throws(
      () =>
        normalizeVerilogProject(
          { ...project, sources: ["counter.v", path] },
          "counter.v",
        ),
      /relative project path/,
    );
  assert.throws(
    () =>
      normalizeVerilogProject(
        { ...project, top: "counter; shell bad" },
        "counter.v",
      ),
    /top module/,
  );
  assert.throws(
    () => normalizeVerilogProject({ ...project, unknown: true }, "counter.v"),
    /Unknown/,
  );
  assert.throws(
    () =>
      readVerilogProject(
        files.filter((file) => !file.path.endsWith(".pins")),
        "folder with spaces/counter.v",
      ),
    /not found/,
  );
  assert.equal(
    normalizeVerilogProject(
      {
        ...project,
        includeDirectories: [".", "headers with spaces"],
        defines: { LABEL: '"hello world"' },
      },
      "counter.v",
    ).defines.LABEL,
    '"hello world"',
  );
  const script = synthesisScript(
    project,
    "prepared.v",
    "folder with spaces/counter.edf",
  );
  assert.match(script, /hierarchy -check -top counter/);
  assert.match(script, /check -noinit -assert/);
  assert.match(script, /delete t:\$scopeinfo/);
  assert.match(
    script,
    /write_edif -attrprop -pvector bra "folder with spaces\/counter.edf"/,
  );
  assert.doesNotMatch(script, /abc -g|setundef/);
});

test("synthesis hands its EDIF to the existing compiler without publishing private intermediates", async () => {
  let invoked = false;
  const result = await runVerilog(
    {
      source: "folder with spaces/counter.v",
      cwd: "folder with spaces",
      files,
      args: ["-jalxn"],
      library: encode("library"),
    },
    {
      preprocessVerilog: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        data: encode("expanded"),
      }),
      runYosys: async (args, input, options) => {
        assert.equal(
          input["folder with spaces"]["counter.v"].length,
          files[0].data.length,
        );
        assert.equal(
          new TextDecoder().decode(input["__lincupl_rtl.v"]),
          "expanded",
        );
        return {};
      },
      runTool: async () => {
        invoked = true;
      },
    },
  ).catch((error) => error);
  // A malformed/missing synthesized netlist must never reach the compiler.
  assert.equal(invoked, false);
  assert.ok(result instanceof Error);
  assert.match(result.message, /no EDIF netlist/);

  const compiled = await runVerilog(
    {
      source: "folder with spaces/counter.v",
      cwd: "folder with spaces",
      files,
      args: ["-jalxn"],
    },
    {
      preprocessVerilog: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        data: encode("expanded"),
      }),
      runYosys: async (args, input, options) => {
        assert.equal(
          new TextDecoder().decode(input["__lincupl_rtl.v"]),
          "expanded",
        );
        assert.ok(args.includes("Exporting x-bit"));
        options.stdout(encode("synthesis complete\n"));
        return { "folder with spaces": { "counter.edf": "(edif counter)" } };
      },
      runTool: async (job) => {
        assert.equal(job.tool, "cupl");
        assert.deepEqual(job.args, [
          "-jalxn",
          "--edif",
          "counter.edf",
          "--pins",
          "counter.pins",
          "g22v10",
          "./counter.v",
        ]);
        assert.equal(job.files.length, files.length + 1);
        assert.ok(!job.files.some((file) => file.path === "__lincupl_rtl.v"));
        return {
          status: 0,
          stdout: ["compiled"],
          stderr: [],
          files: job.files,
        };
      },
    },
  );
  assert.deepEqual(compiled.stdout, ["synthesis complete", "compiled"]);
});

test("preprocessing or synthesis failures never invoke the compiler", async () => {
  let calls = 0;
  const dependencies = {
    runTool: async () => {
      calls++;
    },
    runYosys: async () => {
      throw { code: 3 };
    },
    preprocessVerilog: async () => ({
      status: 1,
      stdout: [],
      stderr: ["missing include"],
    }),
  };
  const job = { source: "folder with spaces/counter.v", files, args: [] };
  assert.equal((await runVerilog(job, dependencies)).status, 1);
  dependencies.preprocessVerilog = async () => ({
    status: 0,
    stdout: [],
    stderr: [],
    data: encode("expanded"),
  });
  assert.equal((await runVerilog(job, dependencies)).status, 3);
  assert.equal(calls, 0);
});
