# Third-party notices

Sentinel Browser Lite's original code is licensed under `GPL-3.0-only`. The
components below retain their upstream licenses and copyright notices.
The build downloads pinned library sources and verifies their SHA-256 digests;
the domain list is included as a fixed data snapshot.

| Component | Pinned source | License text in this repository |
| --- | --- | --- |
| [litehtml](https://github.com/litehtml/litehtml) | `15a877d5f53bd3f3ccf53ff1ed82c984e0f3b6fe` | [BSD 3-Clause](licenses/litehtml.txt) |
| Gumbo, bundled with litehtml | `src/gumbo` at the litehtml pin | [Apache 2.0](licenses/gumbo.txt) |
| [QuickJS-NG](https://github.com/quickjs-ng/quickjs) | `v0.18.0` | [MIT](licenses/QuickJS-NG.txt) |
| [libwebp](https://github.com/webmproject/libwebp) | `4fa21912338357f89e4fd51cf2368325b59e9bd9` | [BSD 3-Clause](licenses/libwebp.txt), [patent grant](licenses/libwebp-PATENTS.txt) |
| [zlib](https://zlib.net/) | `1.4` | [zlib license](licenses/zlib.txt) |
| [HaGeZi Multi LIGHT](https://github.com/hagezi/dns-blocklists) | `2026.1222.1504.11` | [GNU GPLv3](licenses/hagezi.txt) |
| [Public Suffix List](https://publicsuffix.org/list/) | `2026-12-23_14-22-00_UTC`, `fb7b2f6c14cfb03225337305b59adbc9a0fadc1e` | [Mozilla Public License 2.0](licenses/public-suffix.txt) |

litehtml and QuickJS-NG are modified by the patch series under `patches/`.
The source in a build directory is therefore not an unmodified upstream release.
`cmake/litehtml.cmake`, `cmake/quickjs.cmake` and `CMakeLists.txt` record the
patch order, dependency URLs and checksums. zlib and libwebp sources are built
without local source patches. The filter snapshot notes in `data/README.md`
record the list's source revision and checksum.
The compiled cookie suffix table in `src/public_suffix.inc` is generated from
publicsuffix.org with `tools/update_public_suffix.py`; its header records the
snapshot SHA-256. The browser also uses the ICU library supplied by Windows.

Portable packages contain this file, the project GPLv3 license and upstream
license texts under `licenses/`. Distribute the complete package with its
notices. The matching project source includes the build scripts and patches.

The optional `tests/frameworks.ps1` script downloads React, React DOM, Vue, jQuery
and lodash for local compatibility checks. Their bundles are not committed here
or included in the browser package. Each retains its upstream license. The
choice of pinned fixtures was informed by context-dot-dev/blood-browser at
`7de0bf2`, as recorded in the script.
