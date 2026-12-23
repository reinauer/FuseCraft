// SPDX-License-Identifier: BSD-2-Clause
// Only the landing page looks up releases; project files stay in FuseCraft Web.
(async () => {
  const options = document.querySelector(".download-options");
  if (!options) return;
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 5000);
  try {
    const response = await fetch(
      "https://api.github.com/repos/reinauer/FuseCraft/releases/latest",
      {
        headers: { Accept: "application/vnd.github+json" },
        credentials: "omit",
        referrerPolicy: "no-referrer",
        cache: "no-store",
        signal: controller.signal,
      },
    );
    if (!response.ok) return;
    const release = await response.json();
    if (
      !release || release.draft || release.prerelease ||
      typeof release.tag_name !== "string" || !release.tag_name.trim() ||
      !Array.isArray(release.assets)
    ) return;

    for (const card of options.querySelectorAll("[data-download-platform]")) {
      for (const [suffix, description] of JSON.parse(card.dataset.downloadVariants)) {
        const asset = release.assets.find((candidate) => {
          if (
            typeof candidate?.name !== "string" ||
            // Releases before FuseCraft 3.0 were called lincupl-...
            !(candidate.name.startsWith("fusecraft-") || candidate.name.startsWith("lincupl-")) ||
            !candidate.name.endsWith("-" + suffix) ||
            typeof candidate.browser_download_url !== "string"
          ) return false;
          try {
            const url = new URL(candidate.browser_download_url);
            return url.origin === "https://github.com" &&
              !url.username && !url.password && !url.search && !url.hash &&
              url.pathname.startsWith("/reinauer/FuseCraft/releases/download/");
          } catch {
            return false;
          }
        });
        if (!asset) continue;
        const link = card.querySelector(".button");
        link.href = asset.browser_download_url;
        link.textContent = `Download for ${card.dataset.downloadPlatform}`;
        card.querySelector(".download-detail").textContent = description;
        break;
      }
    }
    document.querySelector("[data-release-tag]").textContent =
      `Latest release: ${release.tag_name}. `;
  } catch {
    // Offline visitors and API failures retain the working latest-release links.
  } finally {
    clearTimeout(timeout);
  }
})();
