# Hosting the FuseCraft website

The website is a single static document root:

```
/                 Project introduction and download links
/privacy.html     Website and browser-workspace privacy information
/playground/      FuseCraft Web, including its compiler and simulator
```

No server-side compiler, project upload endpoint, database or account
service is required. The compiler, simulator, equivalence checker, and
ATF150x and MACH fitters run in browser workers. HDL synthesis also runs
locally, using Yosys and GHDL. All fonts, editor files and tool assets are bundled.
The native `fusecraft-web /path/to/project` launcher remains available separately.

The browser bundle includes all fitter engines built from this repository
and its submodule. Catalog entries that require other vendor executables
remain unavailable in the static application; their catalog descriptions
alone do not provide those fitters.

## Build and inspect

Build `webcupl_static` as described in [webcupl.md](webcupl.md), then run:

```sh
python3 tools/webcupl_site.py build/wasm/site build/website
python3 -m http.server 8767 --bind 127.0.0.1 --directory build/website
```

Visit `http://127.0.0.1:8767/` and `/playground/`. The assembly command
requires an empty destination so it cannot mix two builds or overwrite an
existing deployment. Use a new directory for each build. Deploy that whole
directory atomically, rather than replacing individual files in a live site.
Product version comes from the top-level CMake project.

The main download button opens the page's Downloads section. The landing
page requests the latest published release from GitHub and creates direct
links for Mac, Linux and Windows. It prefers a universal DMG for Mac, then
an Apple Silicon archive, then an Intel archive. New releases appear without
rebuilding the website. If JavaScript is disabled or the request fails,
the buttons open GitHub's latest-release page. FuseCraft Web itself makes no GitHub
API request. Release creation and application signing remain separate from
website publication.

Once the Mac App Store listing is public, set the repository Actions
variable `MAC_APP_STORE_URL` to its `https://apps.apple.com/.../id...` URL
and rebuild the website. For local builds use `--mac-app-store-url`.
The Mac option then offers both the direct download and the App Store
link. No store badge or placeholder appears before a URL is configured.

## Manual publication

The `FuseCraft Web website` workflow builds the tools and website, checks native
output parity and storage behavior, and produces `fusecraft-website` as an
artifact on GitHub. It has no publishing job, server credentials or access
to the web server. Manual workflow runs also only build the artifact.

To publish a build yourself:

1. Download `fusecraft-website` from a successful workflow run and extract it
   locally, or use your locally assembled `build/website` directory.
2. Inspect the landing page, download links and `/playground/` locally.
3. Upload the complete directory to a new directory on your web server
   using your own transfer tools. Keep the previous build available, then
   switch the document root or symlink to the new directory atomically.
4. Configure `fusecraft.dev` and `www.fusecraft.dev` for your server, with
   HTTPS for both and a redirect from `www.fusecraft.dev` to `fusecraft.dev`.
   `fusecraft.org` and `cupl.dev` (and their `www.` hosts) redirect there too.
5. Check the public landing page, `/playground/`, downloads, offline reload
   and application updates after the switch.

`web.cupl.dev` is unnecessary. If it has already been advertised, configure
an HTTPS redirect at that host to `https://fusecraft.dev/playground/`.

## Static server configuration

Serve `build/website` as the document root. Use HTTPS outside localhost;
service workers and direct folder access require a secure context.
Redirect `/playground` to `/playground/`. Do not rewrite missing asset
requests to `index.html`: installation must fail visibly if a compiler
module or other asset is missing.

Serve `.js` as JavaScript and `.wasm` as `application/wasm`. The website
uses `.js` for its module workers and tool loaders so that standard server
MIME mappings suffice. The separate Node-compatible tool build retains
`.mjs`; hosting that directory directly requires a JavaScript MIME mapping
for `.mjs` too. A module served as `application/octet-stream` is rejected
by the browser before it can run.
Revalidate `index.html` and `service-worker.js` on deployment. Hashed
frontend assets may be cached long-term; stable paths under `wasm/` must
revalidate. No SharedArrayBuffer or cross-origin isolation headers are
required. Any optional content-security policy must permit same-origin
workers and WebAssembly compilation; test editor workers as well.

The service worker is scoped to `/playground/` and caches only application
assets, never project files. A complete content-verified cache is required
before the UI says **Offline ready**. A failed or mixed deployment leaves
the previous cache intact. Updates wait until the user saves and reloads;
other open workspace tabs must be closed before activating an update.
Browser storage eviction can still remove a cached application or saved
browser project. Download backups or use a connected local folder.

Large synthesis runtimes are downloaded and verified on first use. Compile
a Verilog project before relying on Verilog synthesis offline, and a VHDL
project before relying on VHDL synthesis offline. Their source archives
and license materials are served by the same static site.

Avoid embedding FuseCraft Web in an iframe: a top-level page provides the browser
permissions and storage behavior needed for local folder access. File
pickers can use the word “Upload”, but FuseCraft Web reads those bytes locally;
it never posts project contents to the host. Hosting access logs may
record ordinary requests for static assets.
