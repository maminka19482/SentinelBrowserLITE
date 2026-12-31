# Site isolation and native rendering implementation plan

Spec: [Site data and native rendering](../specs/2026-12-23-site-data-and-rendering.md)

## Global constraints

Windows x64, C++20, no embedded browser. Retain the existing memory, cancellation and content filtering limits. Use separate build directories and disposable test profiles. Start with failing tests for missing behavior. No push, merge or change to the prior distribution.

## Task 1: Cookies and web storage

- [x] Own `src/site_data.*` or equivalent new storage files, `src/http.*`, `src/script.*`, `src/loader.*`, and storage tests. In `src/web.cpp` own only storage binding for page navigation and script creation. In `src/browser.h` own only a new tab storage field if needed. In `CMakeLists.txt` add storage wiring by the `target_link_libraries(http PRIVATE navigation winhttp normaliz)` line. Build in `build-origin`. The coordinator adds `Kind::Video` to the loader, with its own size/MIME handling, as a subresource. Keep it covered by your origin rules.
- [x] Test and implement strict canonical HTTP(S) scheme/host/effective-port isolation for HTTP Cookie/Set-Cookie on every hop and `document.cookie` with HttpOnly, Secure, paths, expiration, removal, safe names/values, prefix and same-site protections. No third-party subresource cookie reads or writes. Keep WinHTTP automatic cookies disabled. Derive trust from native URL state, never page arguments or `<base>`. Guard against cross-site POSTs and redirects. Reject domain widening.
- [x] Implement profile-backed `localStorage` and per-tab, per-origin `sessionStorage` (including reload, navigation and lifecycle), methods, string conversion, enumeration, property access, quotas and errors. Bound global and per-site growth. Use Windows DPAPI to protect persisted data with bounded, atomic writes. Session-only data must stay in memory. Provide `bool Loader::clear_site_data(std::wstring_view url)` for the coordinator's origin-specific removal command, including active session data. Allow same-origin tabs to see updates. Record any unsupported behavior including storage events or more advanced storage APIs.
- [x] Use native tests, run them, and report results and limitations. The coordinator owns desktop fixture tests, UI and docs. Keep other changes intact. Do not commit or delegate. Report in `.superpowers/sdd/2026-12-23-site-data-and-rendering/task-1-report.md`.

## Task 2: SVG, CSS and video compatibility

- [x] Investigate the full CSS, SVG and video support requested. Own `src/image.*`, `src/document.*`, `src/reader.*`, `src/page_data.h`, new SVG/CSS files, their tests and `CMakeLists.txt` wiring directly after `target_link_libraries(image PUBLIC webp windowscodecs)`. Use `build-visual`. Keep `<video>` and `<source>` attributes in markup. The coordinator is implementing video playback and its interaction separately. Document your recommended video integration and limitations alongside the CSS support assessment.
- [x] Implement real static inline and external SVG rendering, including useful paths, fills, strokes, viewBox, proportions and alpha. Keep SVG inert, no script execution, file access, external requests or unbounded recursion. Work within page resource and decoded-pixel limits. Aim for quality and broad support through available safe native APIs or pinned vetted dependencies with license notices. No embedded browser. If loader or web edits are needed, provide the coordinator exact integration instructions instead of editing those files.
- [x] Examine the actual pinned litehtml CSS support and fill high-impact gaps, including as much modern CSS as feasible. Test rendering with meaningful pixel/layout assertions; distinguish working features, approximations and remaining gaps explicitly. Preserve existing styling, control IDs and lifetime limits. Do not claim full CSS conformance absent evidence.
- [x] Verify native tests and record the support matrix and required integration in `.superpowers/sdd/2026-12-23-site-data-and-rendering/task-2-report.md`. Do not commit or delegate. The coordinator owns desktop tests, video, release docs and integration.

## Task 3: Integrate and verify

- [x] Add a multi-origin desktop regression for cookie handling and both storage lifetimes across navigation, redirects, reloads, different tabs and process restarts. Add per-site data deletion to the native menu with confirmation.
- [x] Implement and test direct and nested video sources, gesture-only loading with the existing loader, bounded decoding and playback with native controls, cancellation and resource cleanup. Check playback with a small real clip and local requests.
- [ ] Integrate both agent changes, review origin isolation and rendering, run native suites and desktop regressions, stress memory, and record remaining limits and current commands in the guides. Stage a separate tested package for this iteration.

## Script and CSS follow-up

- [x] Exercise static module graphs through the native runtime and local servers, including 154 sibling imports, failures, redirects, MIME checks, shared limits and cancellation.
- [x] Add regressions for DOM identity and serialization, CSS declarations, stylesheets, media queries, computed inline variables, geometry and performance timing.
- [x] Keep startup responsive and cancellable. Verify pending edits, timer reads, caret position, resize, background completion and overlapping starts in up to eight tabs.
- [x] Measure a saved result page before and after delaying opacity snapshots. Verify clipping, blending, 4K drawing and printing with the existing limits.
- [ ] Confirm the live site's own counters and timer, check all five URLs and record limitations in [the verification guide](../../verification.md). Verify the separately extracted executable against the Release build.
