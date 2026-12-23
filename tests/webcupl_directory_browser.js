// SPDX-License-Identifier: BSD-2-Clause
// Run with Playwright CLI against a dedicated static FuseCraft Web session.
// The picker returns a real OPFS directory: this tests native writable streams
// and persisted handles, but does not claim OS folder-picker or permission UI
// coverage. It creates a separate test directory and never opens user files.
async function webcuplDirectoryBrowserCheck(page) {
  const folderName = `webcupl-directory-check-${Date.now()}`;
  const origin = new URL(page.url()).origin;
  const requests = [];
  const record = (request) =>
    requests.push({
      url: request.url(),
      method: request.method(),
      body: request.postData(),
    });
  page.context().on("request", record);
  const original = await page.evaluate(async (name) => {
    const directory = await (
      await navigator.storage.getDirectory()
    ).getDirectoryHandle(name, { create: true });
    const files = {};
    for (const path of ["counter.pld", "counter.si"]) {
      const response = await fetch(
        new URL(`examples/${path}`, document.baseURI),
      );
      if (!response.ok) throw new Error(`Missing example ${path}`);
      files[path] = await response.text();
    }
    files["notes.txt"] = "An unrelated original file.\n";
    for (const [path, contents] of Object.entries(files)) {
      const handle = await directory.getFileHandle(path, { create: true });
      const writer = await handle.createWritable();
      await writer.write(contents);
      await writer.close();
    }
    return files;
  }, folderName);
  await page.addInitScript((name) => {
    window.webcuplPickerCalls = 0;
    window.showDirectoryPicker = async () => {
      window.webcuplPickerCalls++;
      const directory = await (
        await navigator.storage.getDirectory()
      ).getDirectoryHandle(name);
      const queryPermission = directory.queryPermission.bind(directory);
      const opening = new Promise((resolve) => {
        window.releaseWebcuplFolderOpening = resolve;
      });
      // Keep the real native handle for writable streams and IndexedDB, but
      // pause its first permission check after the picker has returned.
      Object.defineProperty(directory, "queryPermission", {
        configurable: true,
        value: async (options) => {
          window.webcuplFolderOpening = true;
          await opening;
          delete directory.queryPermission;
          return queryPermission(options);
        },
      });
      return directory;
    };
  }, folderName);
  const readFolder = () =>
    page.evaluate(async (name) => {
      const directory = await (
        await navigator.storage.getDirectory()
      ).getDirectoryHandle(name);
      const files = {};
      for await (const handle of directory.values()) {
        if (handle.kind === "file")
          files[handle.name] = await (await handle.getFile()).text();
      }
      return files;
    }, folderName);
  const append = async (text) => {
    const mac = await page.evaluate(() => navigator.platform.includes("Mac"));
    await page.locator(".monaco-editor").click({ position: { x: 180, y: 80 } });
    await page.keyboard.press(mac ? "Meta+ArrowDown" : "Control+End");
    await page.keyboard.insertText(text);
    await page.getByText("1 unsaved", { exact: true }).waitFor();
  };
  try {
    await page.reload();
    await page
      .getByRole("button", { name: "Open project folder", exact: true })
      .click();
    await page
      .getByRole("button", { name: "Choose folder", exact: true })
      .click();
    await page.waitForFunction(() => window.webcuplFolderOpening);
    try {
      await page.getByText("Opening your project…", { exact: true }).waitFor();
      const build = page.locator("button").filter({ hasText: /^Build/ });
      if ((await build.count()) && !(await build.isDisabled()))
        throw new Error("Build remains enabled while switching projects");
      const simulate = page.locator(".design-toolbar button.primary");
      if (!(await simulate.isDisabled()))
        throw new Error("Simulation remains enabled while switching projects");
      const editor = page.locator('[aria-label="CUPL source editor"]');
      const protectedEditor = await editor.evaluate((element) => {
        const inert = Boolean(element.closest("[inert]"));
        element.focus();
        return inert && document.activeElement !== element;
      });
      if (!protectedEditor)
        throw new Error(
          "The previous editor remains interactive while opening a folder",
        );
    } finally {
      await page.evaluate(() => window.releaseWebcuplFolderOpening());
    }
    await page.getByText("Saved to local folder", { exact: true }).waitFor();
    await page
      .getByRole("textbox", { name: "CUPL source editor", exact: true })
      .waitFor({ state: "attached" });
    if ((await page.evaluate(() => window.webcuplPickerCalls)) !== 1)
      throw new Error("The folder was not selected through the picker");
    const comment = "\n/* Saved through the folder workspace. */\n";
    await append(comment);
    await page
      .getByRole("button", { name: "Save all files", exact: true })
      .click();
    await page.getByText("All changes saved", { exact: true }).waitFor();
    let files = await readFolder();
    if (files["counter.pld"] !== original["counter.pld"] + comment)
      throw new Error("Saving did not update the actual directory file");
    await page.getByRole("button", { name: "Simulate", exact: true }).click();
    await page.getByText("20 vectors", { exact: true }).waitFor();
    await page.getByText("Complete", { exact: true }).waitFor();
    files = await readFolder();
    for (const artifact of ["counter.jed", "counter.abs", "counter.wo"])
      if (!files[artifact]?.length)
        throw new Error(`Missing generated file ${artifact}`);
    for (const input of ["counter.si", "notes.txt"])
      if (files[input] !== original[input])
        throw new Error(`Original file changed: ${input}`);
    const remembered = await page.evaluate(async (name) => {
      const database = await new Promise((resolve, reject) => {
        const request = indexedDB.open("lincupl-webcupl-folders", 1);
        request.onsuccess = () => resolve(request.result);
        request.onerror = () => reject(request.error);
      });
      try {
        const saved = await new Promise((resolve, reject) => {
          const request = database
            .transaction("handles")
            .objectStore("handles")
            .get("active");
          request.onsuccess = () => resolve(request.result);
          request.onerror = () => reject(request.error);
        });
        const directory = await (
          await navigator.storage.getDirectory()
        ).getDirectoryHandle(name);
        if (!saved?.handle || !(await saved.handle.isSameEntry(directory)))
          throw new Error(
            "IndexedDB did not preserve the native folder handle",
          );
        return saved.id;
      } finally {
        database.close();
      }
    }, folderName);
    await page.reload();
    await page.getByText("Saved to local folder", { exact: true }).waitFor();
    await page
      .getByRole("treeitem", { name: "counter.jed", exact: true })
      .waitFor();
    if ((await page.evaluate(() => window.webcuplPickerCalls)) !== 0)
      throw new Error("Reload unnecessarily opened the folder picker");
    const external = files["counter.pld"] + "/* Saved by another editor. */\n";
    await page.evaluate(
      async ({ name, text }) => {
        const directory = await (
          await navigator.storage.getDirectory()
        ).getDirectoryHandle(name);
        const writer = await (
          await directory.getFileHandle("counter.pld")
        ).createWritable();
        await writer.write(text);
        await writer.close();
      },
      { name: folderName, text: external },
    );
    await append("/* Unsaved browser edit. */\n");
    await page
      .getByRole("button", { name: "Save all files", exact: true })
      .click();
    await page
      .locator(".error-banner")
      .filter({ hasText: "changed on disk" })
      .waitFor();
    const conflicted = await readFolder();
    if (conflicted["counter.pld"] !== external)
      throw new Error("A conflicting save overwrote the external edit");
    for (const artifact of ["counter.jed", "counter.abs", "counter.wo"])
      if (conflicted[artifact] !== files[artifact])
        throw new Error(`A failed save changed generated file ${artifact}`);
    await page.getByText("1 unsaved", { exact: true }).waitFor();
    // Approve discarding only this test's browser edit through the actual reload
    // command; the external edit must be the next compilation's source.
    await page.evaluate(() => {
      window.confirm = () => true;
    });
    await page
      .getByRole("button", { name: "Reload file", exact: true })
      .click();
    await page.getByText("All changes saved", { exact: true }).waitFor();
    await page.getByRole("button", { name: "Simulate", exact: true }).click();
    await page.getByText("20 vectors", { exact: true }).waitFor();
    await page.getByText("Complete", { exact: true }).waitFor();
    if ((await readFolder())["counter.pld"] !== external)
      throw new Error("Recovery failed to preserve the external edit");
    const errors = await page
      .locator(".error-banner, .browser-error")
      .allTextContents();
    if (errors.some(Boolean)) throw new Error(errors.join("\n"));
    for (const request of requests)
      if (
        request.method !== "GET" ||
        request.body !== null ||
        new URL(request.url).origin !== origin
      )
        throw new Error(
          `Unexpected network activity: ${request.method} ${request.url}`,
        );
    return {
      filesystem: "real OPFS (OS picker replaced)",
      switchLocksPreviousWorkspace: true,
      savedSource: true,
      generatedFiles: ["counter.jed", "counter.abs", "counter.wo"],
      rememberedHandle: remembered,
      reloadWithoutPicker: true,
      externalConflictPreserved: true,
      recoveredSimulationVectors: 20,
      networkRequests: requests.length,
    };
  } finally {
    page.context().off("request", record);
  }
}
