#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Assemble the project website and FuseCraft Web under one static document root."""

import argparse
from html import escape
import json
import re
import shutil
from pathlib import Path
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
RELEASES = "https://github.com/reinauer/FuseCraft/releases/latest"


def download_section(mac_app_store_url=""):
    """Render lasting fallback links and the preferred asset variants."""
    if mac_app_store_url:
        parsed = urlsplit(mac_app_store_url)
        if (parsed.scheme != "https" or parsed.netloc != "apps.apple.com"
                or not re.search(r"/id\d+/?$", parsed.path)):
            raise ValueError("Use the public https://apps.apple.com listing URL")
    platforms = [
        ("Mac", [("macos-universal.dmg", "Intel and Apple Silicon · DMG"),
                 ("macos-arm64.tar.gz", "Apple Silicon · tar.gz"),
                 ("macos-x86_64.tar.gz", "Intel · tar.gz")]),
        ("Linux", [("linux-x86_64.tar.gz", "x86-64 · tar.gz")]),
        ("Windows", [("windows-x86_64.zip", "x86-64 · ZIP")]),
    ]
    options = []
    for platform, variants in platforms:
        store = (f'<a class="app-store-link" href="{escape(mac_app_store_url, quote=True)}">'
                 'Get it on the Mac App Store</a>') if platform == "Mac" and mac_app_store_url else ""
        options.append(f'<article class="download-option" data-download-platform="{platform}" '
                       f'data-download-variants="{escape(json.dumps(variants), quote=True)}">'
                       f'<h3>{platform}</h3><p class="download-detail">Choose an archive on GitHub.</p>'
                       f'<a class="button secondary" href="{RELEASES}">'
                       f'Browse {platform} downloads</a>{store}</article>')
    return ('<div class="download-options">' + ''.join(options) + '</div>'
            f'<p class="download-release"><span data-release-tag></span><a href="{RELEASES}">'
            'Release notes, checksums and all downloads</a></p>')


def assemble(app: Path, destination: Path, mac_app_store_url="") -> None:
    app, destination = app.resolve(), destination.resolve()
    if app == destination or app in destination.parents or destination in app.parents:
        raise ValueError("Application and website directories must be separate")
    if not (app / "index.html").is_file() or not (app / "service-worker.js").is_file():
        raise ValueError("Build the complete static FuseCraft Web application first")
    if destination.exists() and any(destination.iterdir()):
        raise ValueError("Use an empty output directory for each website build")
    version = re.search(r"project\(fusecraft\s+VERSION\s+([\d.]+)",
                        (ROOT / "CMakeLists.txt").read_text()).group(1)
    downloads = download_section(mac_app_store_url)
    destination.mkdir(parents=True, exist_ok=True)
    for source in (ROOT / "site").iterdir():
        if source.is_file():
            (destination / source.name).write_text(
                source.read_text().replace("@VERSION@", version).replace("@DOWNLOADS@", downloads))
    assets = destination / "assets"
    assets.mkdir()
    for source, name in [
        ("doc/images/webcupl.png", "webcupl.png"),
        ("doc/images/fusecraft.png", "fusecraft-desktop.png"),
        ("src/gui/common/icons/png/fusecraft-128.png", "fusecraft.png"),
    ]:
        shutil.copyfile(ROOT / source, assets / name)
    shutil.copytree(app, destination / "playground")
    (destination / ".nojekyll").touch()
    print(f"FuseCraft {version} website: {destination}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("application", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--mac-app-store-url", default="", help="Public Mac App Store listing URL")
    args = parser.parse_args()
    assemble(args.application, args.destination, args.mac_app_store_url)
