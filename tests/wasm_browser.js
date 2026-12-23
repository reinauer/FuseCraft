// SPDX-License-Identifier: BSD-2-Clause
// Serve build/wasm over HTTP after wasm_parity.mjs generates parity.json.
// Open that directory in a dedicated Playwright CLI session, then run this file;
// tests/webcupl_wasm_browser.cjs does both.
async function wasmBrowserCheck(page) {
  const origin = new URL(page.url()).origin;
  const requests = [];
  const context = page.context();
  const recordRequest = (request) =>
    requests.push({
      method: request.method(),
      url: request.url(),
      body: request.postData(),
    });
  context.on("request", recordRequest);
  let results;
  try {
    results = await page.evaluate(async () => {
      async function fetchFile(path) {
        const response = await fetch(path);
        if (!response.ok) throw new Error(`${path}: HTTP ${response.status}`);
        return response;
      }
      const fixtures = await (await fetchFile("/parity.json")).json();
      const library = new Uint8Array(
        await (await fetchFile("/bin/fusecraft.dl")).arrayBuffer(),
      );
      const decode = (text) =>
        Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
      const normalizeFit = (data) => {
        const text = Array.from(data, (c) => String.fromCharCode(c)).join("");
        return Uint8Array.from(
          text.replace(
            /^(FIT150[248] completed in )\d+\.\d{2}( seconds)(\r?)$/gm,
            "$1<elapsed>$2$3",
          ),
          (c) => c.charCodeAt(0),
        );
      };
      const results = [];
      let checkedResponsiveness = false;
      if (!fixtures.cases.length)
        throw new Error("The parity fixture is empty");
      for (const [id, test] of fixtures.cases.entries()) {
        let ticks = 0;
        const timer = setInterval(() => ticks++, 0);
        const started = performance.now();
        const worker = new Worker("/bin/worker.mjs", { type: "module" });
        let timeout;
        let result;
        try {
          result = await new Promise((resolve, reject) => {
            timeout = setTimeout(
              () => reject(new Error(`${test.label}: worker timed out`)),
              30000,
            );
            worker.onerror = (event) =>
              reject(
                new Error(`${test.label}: ${event.message || "worker failed"}`),
              );
            worker.onmessageerror = () =>
              reject(
                new Error(
                  `${test.label}: worker response could not be decoded`,
                ),
              );
            worker.onmessage = ({ data }) => {
              if (data.line !== undefined) return;
              if (data.id !== id) {
                reject(new Error(`${test.label}: unexpected response ID`));
              } else if (data.error) {
                reject(new Error(`${test.label}: ${data.error}`));
              } else {
                resolve(data.result);
              }
            };
            worker.postMessage({
              id,
              tool: test.tool,
              args: test.args,
              epoch: test.epoch,
              cwd: test.cwd,
              fitterMode: test.fitterMode,
              library,
              files: test.files.map((file) => ({
                path: file.path,
                data: decode(file.data),
              })),
            });
          });
        } finally {
          clearTimeout(timeout);
          clearInterval(timer);
          worker.terminate();
        }
        if (result.status !== test.expected.status) {
          throw new Error(
            `${test.label}: expected status ${test.expected.status}, ` +
              `got ${result.status}\n${result.stdout.join("\n")}\n${result.stderr.join("\n")}`,
          );
        }
        const actualFiles = new Map(
          result.files.map((file) => [file.path, file.data]),
        );
        for (const file of test.expected.files) {
          let actual = actualFiles.get(file.path);
          let expected = decode(file.data);
          if (!actual) throw new Error(`${test.label}: missing ${file.path}`);
          if (test.expected.normalizedFitTiming && file.path.endsWith(".fit")) {
            actual = normalizeFit(actual);
            expected = normalizeFit(expected);
          }
          if (actual.length !== expected.length) {
            throw new Error(
              `${test.label}: ${file.path} length differs ` +
                `(${actual.length} != ${expected.length})`,
            );
          }
          for (let offset = 0; offset < expected.length; offset++) {
            if (actual[offset] !== expected[offset]) {
              throw new Error(
                `${test.label}: ${file.path} differs at byte ${offset}`,
              );
            }
          }
        }
        const output = [...result.stdout, ...result.stderr].join("\n");
        for (const diagnostic of test.expected.diagnostics ?? []) {
          if (!output.includes(diagnostic)) {
            throw new Error(`${test.label}: missing diagnostic ${diagnostic}`);
          }
        }
        if (
          !checkedResponsiveness &&
          test.tool === "cupl" &&
          test.args.some((arg) => arg.endsWith(".pld"))
        ) {
          if (!ticks)
            throw new Error(
              "The page timer did not run during the compiler job",
            );
          checkedResponsiveness = true;
        }
        results.push({
          label: test.label,
          status: result.status,
          comparedFiles: test.expected.files.length,
          pageTimerTicks: ticks,
          milliseconds: Math.round(performance.now() - started),
        });
      }
      if (!checkedResponsiveness)
        throw new Error("No compiler job tested page responsiveness");
      return results;
    });
  } finally {
    context.off("request", recordRequest);
  }
  for (const request of requests) {
    if (
      request.method !== "GET" ||
      request.body !== null ||
      new URL(request.url).origin !== origin
    ) {
      throw new Error(
        `Unexpected network request: ${request.method} ${request.url}`,
      );
    }
  }
  return {
    passed: results.length,
    comparedFiles: results.reduce(
      (sum, result) => sum + result.comparedFiles,
      0,
    ),
    staticRequests: requests.length,
    cases: results,
  };
}
