// SPDX-License-Identifier: BSD-2-Clause
// Run wasm_browser.js (the native/WebAssembly parity cases replayed in
// browser workers), webcupl_timing_wasm_browser.js (a timing simulation
// in the complete static site) and webcupl_new_design_browser.js (the New
// Project and New Simulation wizards against native cupl) in headless
// Chromium and Firefox.
//
//   node tests/webcupl_wasm_browser.cjs build/wasm [screenshots] [native bin]
//
// build/wasm/parity.json must come from
//   node tests/wasm_parity.mjs build/native/bin build/wasm/bin build/wasm/parity.json
const assert = require("node:assert/strict");
const { createServer } = require("node:http");
const { readFile, stat, mkdir } = require("node:fs/promises");
const { resolve, extname, join, sep } = require("node:path");
const { createReadStream } = require("node:fs");
const { execFileSync } = require("node:child_process");
const { once } = require("node:events");
const playwright = require(
  process.env.PLAYWRIGHT_MODULE ||
    "../build/browser-tests/node_modules/playwright",
);

// The ORDER of webcupl_timing_wasm_browser.js: rst,a,b,c,en,pck,clk,q,w,y,p
const timingDesigns = {
  atf1502:
    "Name timingdemo; Device f1502plcc44;\n" +
    "Pin 43 = clk; Pin 4 = rst; Pin 5 = a; Pin 6 = b; Pin 8 = c; Pin 9 = en; Pin 11 = pck;\n" +
    "Pin 24 = q; Pin 25 = w; Pin 26 = y; Pin 27 = p;\n" +
    "q.d = a & b; q.ck = clk; q.ar = rst;\n" +
    "w = q # c;\n" +
    "y = a $ b; y.oe = en;\n" +
    "p.d = !p & pck; p.ck = clk; p.ar = rst;\n",
  lc4032v:
    "Name timingdemo; Device lc4032v-tq44;\n" +
    "Property lattice { tPD = 7.5 };\n" +
    // machfitr places the pins other than the clock
    "Pin 43 = clk; Pin = rst; Pin = a; Pin = b; Pin = c; Pin = en; Pin = pck;\n" +
    "Pin = q; Pin = w; Pin = y; Pin = p;\n" +
    "q.d = a & b; q.ck = clk; q.ar = rst;\n" +
    "w = q # c;\n" +
    "y = a $ b; y.oe = en;\n" +
    "p.d = !p & pck; p.ck = clk; p.ar = rst;\n",
};

// Help > About lists every third-party component, and each License and
// Source link resolves within the site; Qt-style duplicates stay out of the
// line naming FuseCraft's own license.
async function checkAbout(page, site) {
  await page.goto(site);
  await page.getByRole("button", { name: "About FuseCraft Web" }).click();
  const dialog = page.locator("dialog.about-dialog");
  await dialog.locator("summary", { hasText: "Third-party software" }).click();
  const rows = dialog.locator(".about-third-party tr");
  const names = await rows.locator("td:first-child").allInnerTexts();
  for (const name of ["Yosys", "Icarus Verilog", "GHDL", "Espresso", "React"])
    assert.ok(
      names.some((text) => text.includes(name)),
      `About does not list ${name}: ${names.join(", ")}`,
    );
  assert.equal(
    (await dialog.locator(".about-license").innerText()).trim(),
    "FuseCraft: BSD-2-Clause",
  );
  const links = await dialog
    .locator(".about-third-party a")
    .evaluateAll((anchors) => anchors.map((anchor) => anchor.href));
  const unique = [...new Set(links)];
  for (const link of unique) {
    const response = await page.request.head(link);
    assert.equal(response.status(), 200, `About link ${link}`);
  }
  return { components: names.length, links: unique.length };
}

async function main() {
  const directory = resolve(process.argv[2] || "build/wasm");
  const screenshots = resolve(
    process.argv[3] || "build/browser-tests/screenshots",
  );
  await mkdir(screenshots, { recursive: true });
  await stat(join(directory, "parity.json"));
  const types = {
    ".html": "text/html",
    ".js": "text/javascript",
    ".mjs": "text/javascript",
    ".css": "text/css",
    ".wasm": "application/wasm",
    ".json": "application/json",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".woff2": "font/woff2",
  };
  const server = createServer(async (request, response) => {
    try {
      assert.ok(["GET", "HEAD"].includes(request.method));
      const pathname = decodeURIComponent(
        new URL(request.url, "http://localhost").pathname,
      );
      if (pathname === "/") {
        // An empty page of this origin for the parity workers.
        response.writeHead(200, {
          "Content-Type": "text/html",
          "Cache-Control": "no-store",
        });
        response.end("<!DOCTYPE html><title>WebAssembly parity</title>");
        return;
      }
      let path = resolve(directory, "." + pathname);
      if (path !== directory && !path.startsWith(directory + sep))
        throw new Error("Outside the build directory");
      if ((await stat(path)).isDirectory()) path = join(path, "index.html");
      await stat(path);
      response.writeHead(200, {
        "Content-Type": types[extname(path)] || "application/octet-stream",
        "Cache-Control": "no-store",
      });
      createReadStream(path)
        .on("error", () => response.destroy())
        .pipe(response);
    } catch {
      response.writeHead(404);
      response.end("Not found");
    }
  });
  server.listen(0, "127.0.0.1");
  await once(server, "listening");
  const origin = `http://127.0.0.1:${server.address().port}`;
  const load = async (file, name) =>
    new Function(
      (await readFile(join(__dirname, file), "utf8")) + `\nreturn ${name};`,
    )();
  const parity = await load("wasm_browser.js", "wasmBrowserCheck");
  const timing = await load(
    "webcupl_timing_wasm_browser.js",
    "webcuplTimingWasmBrowserCheck",
  );
  const newDesign = await load(
    "webcupl_new_design_browser.js",
    "webcuplNewDesignBrowserCheck",
  );
  // The native cupl of the parity cases (build/native/bin beside build/wasm)
  const nativeBin = resolve(
    process.argv[4] || join(directory, "..", "native", "bin"),
  );
  const native = (args, input) =>
    execFileSync(
      join(nativeBin, process.platform === "win32" ? "cupl.exe" : "cupl"),
      args,
      { input, encoding: "utf8" },
    );
  const runs = [
    { name: "parity" },
    { name: "about", browsers: ["chromium"] },
    { name: "new-design" },
  ];
  for (const design of Object.keys(timingDesigns))
    runs.push({ name: "timing-" + design, design });
  try {
    for (const kind of ["chromium", "firefox"]) {
      for (const run of runs) {
        if (run.browsers && !run.browsers.includes(kind)) continue;
        const browser = await playwright[kind].launch({
          headless: true,
          ...(kind === "chromium" && process.env.PLAYWRIGHT_CHROMIUM_CHANNEL
            ? { channel: process.env.PLAYWRIGHT_CHROMIUM_CHANNEL }
            : {}),
        });
        const page = await browser.newPage({
          viewport: { width: 1500, height: 1100 },
        });
        const errors = [];
        page.on("pageerror", (error) => errors.push(String(error)));
        try {
          let result;
          if (run.name === "about") {
            result = await checkAbout(page, origin + "/site/");
          } else if (run.name === "new-design") {
            result = await newDesign(page, origin + "/site/", native);
          } else if (run.design) {
            result = await timing(
              page,
              origin + "/site/",
              timingDesigns[run.design],
            );
          } else {
            await page.goto(origin + "/");
            result = await parity(page);
            assert.ok(result.passed > 0, "No parity case ran");
            result = {
              passed: result.passed,
              comparedFiles: result.comparedFiles,
              staticRequests: result.staticRequests,
            };
          }
          assert.deepEqual(errors, []);
          console.log(`${kind} ${run.name}: ${JSON.stringify(result)}`);
        } catch (error) {
          await page
            .screenshot({
              path: join(screenshots, `${kind}-${run.name}-failure.png`),
            })
            .catch(() => {});
          if (run.design || run.name === "new-design")
            console.error(
              await page
                .locator("body")
                .innerText()
                .catch(() => "Page unavailable"),
            );
          throw error;
        } finally {
          await browser.close();
        }
      }
    }
  } finally {
    server.closeAllConnections();
    await new Promise((done) => server.close(done));
  }
}
main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
