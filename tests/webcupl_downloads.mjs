// SPDX-License-Identifier: BSD-2-Clause
// Exercise the landing-page script with the variants emitted by its assembler.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const variants = JSON.parse(readFileSync(0, "utf8"));
const source = readFileSync(new URL("../site/downloads.js", import.meta.url), "utf8");
const latest = "https://github.com/reinauer/FuseCraft/releases/latest";
function asset(tag, suffix, url, product = "fusecraft") {
  const name = `${product}-${tag}-${suffix}`;
  return { name, browser_download_url: url ??
    `https://github.com/reinauer/FuseCraft/releases/download/${tag}/${name}` };
}
async function check(release, { status = 200, failure, invalidJSON = false } = {}) {
  const cards = variants.map(({ platform, variants }) => {
    const link = { href: latest, textContent: `Browse ${platform} downloads` };
    const detail = { textContent: "Choose an archive on GitHub." };
    return {
      dataset: { downloadPlatform: platform, downloadVariants: variants },
      link, detail,
      querySelector: (selector) => selector === ".button" ? link : detail,
    };
  });
  const tag = { textContent: "" };
  let calls = 0;
  const document = { querySelector: (selector) => selector === ".download-options"
    ? { querySelectorAll: () => cards } : tag };
  const fetch = async (url, options) => {
    calls++;
    assert.equal(url, "https://api.github.com/repos/reinauer/FuseCraft/releases/latest");
    assert.equal(options.credentials, "omit");
    assert.equal(options.referrerPolicy, "no-referrer");
    assert.equal(options.cache, "no-store");
    if (failure) throw new Error(failure);
    return { ok: status === 200, json: async () => {
      if (invalidJSON) throw new SyntaxError("Invalid response");
      return release;
    } };
  };
  await vm.runInNewContext(source, {
    document, fetch, URL, AbortController, setTimeout, clearTimeout,
  });
  assert.equal(calls, 1);
  return { cards, tag: tag.textContent };
}
function fallback(result) {
  assert.equal(result.tag, "");
  for (const card of result.cards) {
    assert.equal(card.link.href, latest);
    assert.equal(card.link.textContent, `Browse ${card.dataset.downloadPlatform} downloads`);
  }
}
for (const tag of ["v1.0.0", "v9.0.0"]) {
  const release = { tag_name: tag, assets: [
    asset(tag, "macos-arm64.tar.gz"), asset(tag, "macos-universal.dmg"),
    asset(tag, "macos-x86_64.tar.gz"), asset(tag, "linux-x86_64.tar.gz"),
    asset(tag, "windows-x86_64.zip"),
  ] };
  const result = await check(release);
  assert.equal(result.tag, `Latest release: ${tag}. `);
  assert.ok(result.cards[0].link.href.endsWith("macos-universal.dmg"));
  for (const card of result.cards) {
    assert.ok(card.link.href.includes(`/download/${tag}/`));
    assert.equal(card.link.textContent, `Download for ${card.dataset.downloadPlatform}`);
  }
}
// The last LinCUPL release, before FuseCraft 3.0 is out
{
  const result = await check({ tag_name: "v2.1.0", assets: [
    asset("v2.1.0", "macos-universal.dmg", undefined, "lincupl"),
    asset("v2.1.0", "windows-x86_64.zip", undefined, "lincupl"),
    asset("v2.1.0", "linux-x86_64.tar.gz", undefined, "other")] });
  assert.ok(result.cards[0].link.href.endsWith("/lincupl-v2.1.0-macos-universal.dmg"));
  assert.equal(result.cards.find((card) => card.link.href.includes("linux")), undefined);
}
for (const suffix of ["macos-arm64.tar.gz", "macos-x86_64.tar.gz"]) {
  const result = await check({ tag_name: "v9.0", assets: [asset("v9.0", suffix)] });
  assert.ok(result.cards[0].link.href.endsWith(suffix));
  assert.equal(result.cards[1].link.href, latest);
  assert.equal(result.cards[2].link.href, latest);
}
for (const status of [403, 404, 429, 500]) fallback(await check({}, { status }));
fallback(await check({}, { failure: "Network unavailable" }));
fallback(await check({}, { invalidJSON: true }));
for (const release of [null, [], {}, { tag_name: 42, assets: [] },
  { tag_name: "v9.0", assets: {} }, { tag_name: " ", assets: [] },
  { tag_name: "v9.0", assets: [], draft: true },
  { tag_name: "v9.0", assets: [], prerelease: true }]) fallback(await check(release));
const badURLs = ["javascript:alert(1)", "https://example.com/file.zip",
  "https://github.com/other/project/releases/download/v9.0/file.zip",
  "https://user@github.com/reinauer/FuseCraft/releases/download/v9.0/file.zip",
  "https://github.com/reinauer/FuseCraft/releases/download/../../other/file.zip"];
const hostile = await check({ tag_name: "<img src=x>", assets: [null, {}, ...badURLs.map(
  (url) => asset("v9.0", "windows-x86_64.zip", url))] });
assert.equal(hostile.tag, "Latest release: <img src=x>. ");
for (const card of hostile.cards) assert.equal(card.link.href, latest);
console.log("Latest downloads: future releases, platform fallbacks, failed requests and invalid metadata pass");
