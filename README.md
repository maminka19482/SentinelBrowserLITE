# Sentinel Browser Lite

An experimental C++20 browser for Windows x64. It uses Win32/GDI, a patched
[litehtml](https://github.com/litehtml/litehtml) renderer,
[QuickJS-NG](https://github.com/quickjs-ng/quickjs) for JavaScript, and WinHTTP
for networking.

Sentinel adds the browser shell, DOM and Web APIs, resource limits, and engine
patches. It does not embed Chromium, CEF, Electron or WebView2.

Pages can render incompletely or fail to load. There is no OS sandbox or site
isolation, and CSP is not enforced. Use it for experiments and public reading,
not sensitive accounts. It is not ready to be a daily driver.

## What works today

- Tabs, back/forward history, bookmarks, keyboard navigation, zoom, and light and
  dark interface themes.
- Live HTML/CSS pages, linked stylesheets, images and static SVG.
- Classic JavaScript, CORS-checked module graphs and import maps, DOM changes,
  events, timers, Intl formatting and same-origin GET/HEAD/POST `fetch`/XHR.
  Framework behavior depends on the APIs a page uses.
- Basic URL-encoded GET/POST forms, cookies, `localStorage`, per-tab
  `sessionStorage`, and controls for clearing an origin's site data.
- Reader mode, local HTML reading, saving HTML, printing, and PNG-to-WebP conversion.
- Domain filtering using a bundled HaGeZi Multi LIGHT snapshot and local overrides.
- User-initiated playback of some self-contained H.264 MP4 files through Windows
  Media Foundation. Streaming, DRM and YouTube playback are not supported.

See [compatibility](docs/compatibility.md) for missing APIs, cookie behavior and
resource limits, and [SECURITY.md](SECURITY.md) for the security boundaries.

## Try it

Download a Windows x64 preview from
[Releases](https://github.com/maminka19482/SentinelBrowserLITE/releases), extract
the whole ZIP, and run `SentinelBrowserLITE.exe`. Keep `hagezi-light.txt` beside
the executable and keep the license files with the package. Preview executables
are unsigned and do not update automatically.

The build targets Windows 10 and 11 x64. Video playback also needs the Windows
media components and a compatible decoder.

```powershell
.\SentinelBrowserLITE.exe https://example.com/
.\SentinelBrowserLITE.exe --profile .\test-profile https://example.com/
.\SentinelBrowserLITE.exe --reader "C:\Docs\article.html"
```

Put `--profile` first when supplying it. Use a separate profile for experiments
and for each simultaneous instance. By default, data is stored in
`%LOCALAPPDATA%\SentinelBrowserLITE`; the executable folder is not a portable profile.

Type an address or search in the address field. Searches use DuckDuckGo HTML.
Press **Ctrl+L** to focus the address, **Ctrl+T** for a tab, **F9** for Reader,
**Ctrl+O** for local HTML, and **Ctrl+S** or **Ctrl+P** to save or print.
The [usage guide](docs/usage.md) covers shortcuts, profiles and filtering.

## Build from source

You need Windows x64, Git, Visual Studio 2022 or later with the C++ desktop tools
and Windows SDK, CMake 3.24 or later, and Ninja. Put Git, CMake and Ninja on `PATH`.
The first configuration downloads pinned, SHA-256-checked dependencies.

From PowerShell:

```powershell
git clone https://github.com/maminka19482/SentinelBrowserLITE.git
cd SentinelBrowserLITE
.\build.cmd
cmake --install build-release --prefix build-release\portable
.\build-release\portable\SentinelBrowserLITE.exe --profile .\build-release\test-profile
```

`build.cmd` selects the x64 MSVC environment, builds Release and runs CTest.
The installed folder includes the filter list and third-party notices.
`SBL_BUILD_DIR` selects another build directory. Passing a target, such as
`.\build.cmd page_test`, builds that target and skips CTest.

PowerShell 7 is needed for the separate desktop checks; Python 3 runs the load
report tests. See [CONTRIBUTING.md](CONTRIBUTING.md) for focused test commands
and where the main components live.

## Contribute

Rendering fixes, missing APIs, small failing pages and memory profiles are welcome.
For bugs, include the revision, expected behavior and a reproduction. A small
HTML/CSS/JS example is especially useful.

Read [the contribution guide](CONTRIBUTING.md) before changing the engine patches.
The [compatibility notes](docs/compatibility.md#priorities) list work that would
make the browser more useful. Report new vulnerabilities through
[private security reporting](https://github.com/maminka19482/SentinelBrowserLITE/security/advisories/new).

[Verification notes](docs/verification.md) contain dated measurements and earlier
experiments. They are a development log, not a list of supported websites.

## License and credits

Copyright (C) 2026 Sentinel Browser Lite contributors. Original project code,
tests and documentation are licensed under the
[GNU General Public License version 3 only](LICENSE) (`GPL-3.0-only`).
Third-party material retains its own notices and licenses.

Sentinel depends on litehtml, its bundled Gumbo parser, QuickJS-NG, libwebp, zlib,
Windows ICU, the Public Suffix List and HaGeZi's domain list. Versions, source
links, license texts and the local modifications are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
