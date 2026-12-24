#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the combined site's paths and non-destructive assembly."""
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("webcupl_site", ROOT / "tools/webcupl_site.py")
site = importlib.util.module_from_spec(spec)
spec.loader.exec_module(site)


class Links(HTMLParser):
    def __init__(self):
        super().__init__()
        self.paths = []
        self.downloads = []

    def handle_starttag(self, tag, attrs):
        attributes = dict(attrs)
        if "data-download-platform" in attributes:
            self.downloads.append({
                "platform": attributes["data-download-platform"],
                "variants": attributes["data-download-variants"],
            })
        for key, value in attrs:
            if key in ("href", "src") and value:
                parsed = urlsplit(value)
                if not parsed.scheme and parsed.path:
                    self.paths.append(parsed.path)


class SiteTests(unittest.TestCase):
    def test_browser_modules_use_standard_javascript_extension(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, output = root / "bin", root / "site/wasm"
            source.mkdir()
            modules = {
                "worker.mjs": 'import {runTool} from "./run.mjs";',
                "run.mjs": ('import cupl from "./cupl.mjs"; '
                            "const fitter = await import('./fit150x.mjs');"),
                "cupl.mjs": 'new URL("cupl.wasm", import.meta.url);',
                "fit150x.mjs": 'new URL("fit150x.wasm", import.meta.url);',
            }
            for name, content in modules.items():
                (source / name).write_text(content)
            payload = b"\x00asm\x01\x00\x00\x00"
            (source / "cupl.wasm").write_bytes(payload)
            subprocess.run([sys.executable, ROOT / "tools/webcupl_assets.py",
                            "--tools", source, output], check=True)
            self.assertFalse(list(output.glob("*.mjs")))
            for name, original in modules.items():
                self.assertEqual((source / name).read_text(), original)
                staged = (output / Path(name).with_suffix(".js")).read_text()
                self.assertNotIn(".mjs", staged)
            self.assertIn('"./run.js"', (output / "worker.js").read_text())
            self.assertIn("import('./fit150x.js')", (output / "run.js").read_text())
            self.assertIn('"cupl.wasm"', (output / "cupl.js").read_text())
            self.assertEqual((output / "cupl.wasm").read_bytes(), payload)

    def test_site_links_and_app_scope(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            app = root / "app"
            app.mkdir()
            (app / "index.html").write_text("application")
            (app / "service-worker.js").write_text("worker")
            (app / "licenses.txt").write_text("notices")
            output = root / "website"
            site.assemble(app, output)
            self.assertFalse((output / "service-worker.js").exists())
            self.assertEqual((output / "playground/service-worker.js").read_text(), "worker")
            self.assertNotIn("downloads.js", (output / "playground/index.html").read_text())
            self.assertFalse((output / "playground/downloads.js").exists())
            self.assertTrue((output / ".nojekyll").is_file())
            for page in output.glob("*.html"):
                contents = page.read_text()
                self.assertNotIn("@VERSION@", contents)
                self.assertNotIn("@DOWNLOADS@", contents)
                links = Links()
                links.feed(contents)
                for path in links.paths:
                    self.assertTrue((output / path).exists(), path)
            (output / "keep.txt").write_text("existing deployment")
            with self.assertRaisesRegex(ValueError, "empty output"):
                site.assemble(app, output)
            self.assertEqual((output / "keep.txt").read_text(), "existing deployment")

    def test_rejects_incomplete_or_overlapping_inputs(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            app = root / "app"
            app.mkdir()
            for output in [app, app / "nested", root]:
                with self.assertRaisesRegex(ValueError, "separate"):
                    site.assemble(app, output)
            with self.assertRaisesRegex(ValueError, "complete static"):
                site.assemble(app, root / "output")

    def test_live_download_selection(self):
        links = Links()
        links.feed(site.download_section())
        subprocess.run(["node", ROOT / "tests/webcupl_downloads.mjs"],
                       input=json.dumps(links.downloads), text=True, check=True)

    def test_download_fallback_and_optional_store(self):
        html = site.download_section()
        self.assertEqual(html.count(f'href="{site.RELEASES}"'), 4)
        self.assertNotIn("/releases/download/", html)
        self.assertNotIn("Latest release:", html)
        self.assertIn("Browse Mac downloads", html)
        self.assertNotIn("App Store", html)
        store = "https://apps.apple.com/app/fusecraft/id123456789"
        self.assertIn(store, site.download_section(store))
        with self.assertRaisesRegex(ValueError, "public.*listing"):
            site.download_section(mac_app_store_url="https://example.com/id123")


if __name__ == "__main__":
    unittest.main()
