// SPDX-License-Identifier: BSD-2-Clause
// Run through Playwright CLI against a dedicated static counter workspace.
async function webcuplOfflineBrowserCheck(page) {
  await page
    .getByRole("textbox", { name: "CUPL source editor", exact: true })
    .waitFor({ state: "attached" });
  const offline = await page.evaluate(async () => {
    const registration = await Promise.race([
      navigator.serviceWorker.ready,
      new Promise((_, reject) =>
        setTimeout(
          () => reject(new Error("Offline installation did not finish")),
          30000,
        ),
      ),
    ]);
    const build = document.querySelector('meta[name="fusecraft-build"]').content;
    const channel = new MessageChannel();
    const status = await new Promise((resolve, reject) => {
      const timeout = setTimeout(
        () => reject(new Error("No offline worker status")),
        15000,
      );
      channel.port1.onmessage = ({ data }) => {
        clearTimeout(timeout);
        channel.port1.close();
        resolve(data);
      };
      registration.active.postMessage({ type: "FUSECRAFT_STATUS" }, [
        channel.port2,
      ]);
    });
    if (!status.ready || status.build !== build)
      throw new Error("This complete build is not cached yet");
    const manifest = await (
      await fetch(new URL("offline-manifest.json", document.baseURI))
    ).json();
    if (manifest.build !== build)
      throw new Error(
        "The online manifest differs from the loaded application",
      );
    return { ...status, scope: registration.scope, assets: manifest.assets };
  });
  const before = await page
    .locator(".project-breadcrumb span:last-child")
    .textContent();
  const context = page.context();
  try {
    await context.setOffline(true);
    await page.reload();
    await page
      .getByRole("textbox", { name: "CUPL source editor", exact: true })
      .waitFor({ state: "attached" });
    const restored = await page.evaluate(() => ({
      build: document.querySelector('meta[name="fusecraft-build"]').content,
      controlled: Boolean(navigator.serviceWorker.controller),
    }));
    if (restored.build !== offline.build || !restored.controlled)
      throw new Error(
        "Offline reload did not use the complete cached application",
      );
    if (
      before &&
      (await page
        .locator(".project-breadcrumb span:last-child")
        .textContent()) !== before
    )
      throw new Error("The local project changed during offline reload");
    const files = await page.evaluate(async (assets) => {
      let count = 0;
      for (const asset of assets) {
        const response = await fetch(new URL(asset.path, document.baseURI));
        if (!response.ok)
          throw new Error(`Offline asset unavailable: ${asset.path}`);
        const digest = await crypto.subtle.digest(
          "SHA-256",
          await response.arrayBuffer(),
        );
        const hash = Array.from(new Uint8Array(digest), (byte) =>
          byte.toString(16).padStart(2, "0"),
        ).join("");
        if (hash !== asset.sha256)
          throw new Error(`Offline asset differs: ${asset.path}`);
        count++;
      }
      return count;
    }, offline.assets);
    await page.getByRole("button", { name: "Simulate", exact: true }).click();
    await page.getByText("20 vectors", { exact: true }).waitFor();
    const count = await page.locator(".signal-row").allTextContents();
    if (!count.some((text) => text.includes("count")))
      throw new Error("Offline simulation produced no counter bus");
    return {
      offlineReload: true,
      offlineSimulation: true,
      verifiedAssets: files,
      build: offline.build,
      scope: offline.scope,
    };
  } finally {
    await context.setOffline(false);
  }
}
