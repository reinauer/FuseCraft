// SPDX-License-Identifier: BSD-2-Clause
// Execute the real static application in isolated Chromium and Firefox contexts.
const assert = require("node:assert/strict");
const { createServer } = require("node:http");
const { readFile, stat, mkdir } = require("node:fs/promises");
const { resolve, extname, join, sep } = require("node:path");
const { createReadStream } = require("node:fs");
const { once } = require("node:events");
const playwright = require(
  process.env.PLAYWRIGHT_MODULE ||
    "../build/browser-tests/node_modules/playwright",
);

async function main() {
  const directory = resolve(process.argv[2] || "build/wasm/site");
  const screenshots = resolve(
    process.argv[3] || "build/browser-tests/screenshots",
  );
  await mkdir(screenshots, { recursive: true });
  const types = {
    ".html": "text/html",
    ".js": "text/javascript",
    ".css": "text/css",
    ".wasm": "application/wasm",
    ".json": "application/json",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".woff2": "font/woff2",
  };
  const server = createServer(async (request, response) => {
    try {
      assert.equal(request.method, "GET");
      const pathname = decodeURIComponent(
        new URL(request.url, "http://localhost").pathname,
      );
      let path = resolve(directory, "." + pathname);
      if (path !== directory && !path.startsWith(directory + sep))
        throw new Error("Outside site");
      if ((await stat(path)).isDirectory()) path = join(path, "index.html");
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
  const url = `http://127.0.0.1:${server.address().port}/`;
  const code = await readFile(
    join(__dirname, "webcupl_verilog_wasm_browser.js"),
    "utf8",
  );
  const check = new Function(
    code + "\nreturn webcuplVerilogWasmBrowserCheck;",
  )();
  try {
    for (const kind of ["chromium", "firefox"]) {
      for (const language of ["verilog", "vhdl"]) {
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
          const result = await check(
            page,
            url,
            true,
            async (stage) => {
              await page.screenshot({
                path: join(screenshots, `${kind}-${language}-${stage}.png`),
                animations: "disabled",
              });
            },
            kind === "chromium",
            language,
          );
          assert.deepEqual(errors, []);
          console.log(kind + " " + language + ": " + JSON.stringify(result));
        } catch (error) {
          await page
            .screenshot({
              path: join(screenshots, `${kind}-${language}-failure.png`),
            })
            .catch(() => {});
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
