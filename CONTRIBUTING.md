# Contributing

Start with a reproducible problem or a small change you can verify. For a larger
feature, open an issue describing the intended behavior and the part of the
browser it affects before spending time on an implementation.

## Build and test

Use Windows x64 with the MSVC C++ desktop tools, Windows SDK, Git, CMake 3.24+ and
Ninja on `PATH`. The build script finds Visual Studio and sets up its x64 shell.

```powershell
.\build.cmd
```

This builds Release and runs the native CTest suite. Tests use local fixtures;
configuration needs the network to download the pinned libraries.
For a focused change:

```powershell
.\build.cmd page_test
ctest --test-dir build-release -R '^page$' --output-on-failure
.\build.cmd css_test
ctest --test-dir build-release -R '^css_' --output-on-failure
```

Use a fresh build directory when checking dependency or patch changes:

```powershell
$env:SBL_BUILD_DIR = 'build-clean'
.\build.cmd
cmake --install build-clean --prefix build-clean\portable
```

The desktop scripts need PowerShell 7 and an interactive Windows desktop. Run
them serially in separate PowerShell processes. They launch their own browser
with a disposable profile and a local fixture server. Start with:

```powershell
pwsh -NoProfile -File tests/smoke.ps1 -Exe build-release/SentinelBrowserLITE.exe
pwsh -NoProfile -File tests/site-data.ps1 -Exe build-release/SentinelBrowserLITE.exe
pwsh -NoProfile -File tests/modules.ps1 -Exe build-release/SentinelBrowserLITE.exe
```

Other focused scripts include `controls`, `interaction`, `cancellation`,
`lifecycle`, `startup`, `web-api`, `video`, `video-print`, `blocking` and `export`.
Some drive dialogs or depend on installed Windows media components. Hosted CI
runs the native suite; it does not establish that every desktop interaction or
live website works.

Run `python tests/test_load_report.py` when changing load reports. Optional
framework checks are described in `tests/frameworks.ps1`; their downloaded
bundles stay in ignored build directories.

## Find the code

| Area | Files |
| --- | --- |
| Window, tabs and controls | `src/main.cpp`, `browser.cpp`, `shell.cpp` |
| Navigation and resource loading | `src/navigation.cpp`, `loader.cpp`, `web.cpp`, `http.cpp` |
| Cookies and Web Storage | `src/site_data.cpp` |
| HTML parsing and rendering integration | `src/document.cpp`, `reader.cpp`, `css_*.cpp` |
| JavaScript and DOM bridge | `src/script.cpp`, `dom.inc` and the other `src/*.inc` files |
| Images, SVG and video | `src/image.cpp`, `svg*.cpp`, `video.cpp`, `mp4.cpp` |
| Upstream changes | `patches/litehtml/`, `patches/quickjs/`, `cmake/` |
| Native and desktop checks | `tests/`, `tests/css/`, `tests/fixtures/` |

The build stages and patches pinned upstream source under the build directory.
Edits in `build*/vendor`, `build*/litehtml-css` or other generated source will
not become part of the project. Put changes in the tracked patch files and
update their ordered lists in CMake. Verify that they apply in a fresh build.
Keep the leading space on blank context lines in unified diffs.
QuickJS headers, engine code and the generated DOM bridge must use the same
patched representation.
Keep individual embedded JavaScript raw string literals below 12,000 UTF-8 bytes
so they compile with Visual Studio 2022. Adjacent literals preserve the program.

## Reports and pull requests

For a rendering or script bug, include the page URL or a small local HTML
reproduction, expected and actual behavior, Windows version, browser revision,
and any relevant console output or screenshot. Remove credentials, cookies and
personal data. Use [private reporting](SECURITY.md) for new security issues.

Keep a pull request focused. Explain the user-visible result, the reason for the
change, and the checks you ran. Include a regression case when it captures a
real bug. Do not add tests solely to increase a count. If you could not run a
check, say which one. Match the surrounding code without reformatting unrelated
files or adding comments that repeat the code.

For performance claims, record the build configuration, page or fixture,
viewport, sample period and memory counter. Report refused resources and
unfinished pages. A lower measurement caused by omitted content is not evidence
that the same workload became cheaper.

By submitting a contribution, you agree to license your original changes under
`GPL-3.0-only`. Retain notices on upstream and other third-party material.
There is no contributor license agreement or copyright assignment.
Please follow the [code of conduct](CODE_OF_CONDUCT.md).
