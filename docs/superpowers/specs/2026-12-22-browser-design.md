# Sentinel Browser Lite

Build a Windows desktop browser that can open modern sites, with a direct Win32 reading path for articles and local HTML. The user chose a hybrid and authorized Mistral Vibe's DeepSeek V4.1 Flash 1017 for implementation. The adjacent demo is a reference only.

## Approaches

The chosen hybrid pairs the installed Evergreen WebView2 runtime with a litehtml and GDI reader. WebView2 alone would simplify maintenance but would leave all page painting outside the app. A litehtml-only browser would miss JavaScript-dependent sites. No embedded engine guarantees access to every provider.

## Behavior and limits

Open an empty native tab without starting the runtime. Share a lazy environment and a private app profile among live tabs. Support address entry and searches, navigation and reload, real popups in tabs, bookmarks and history, zoom, shortcuts, downloads, and recovery. Hide inactive controls and reduce memory use when safe. Keep site security checks and permission prompts. Avoid disrupting playback. Never expose a native file or command interface to web pages.

Read the current document on demand, retaining the live page for a return trip. Allow direct offline reading without starting a web engine. Treat content as untrusted. Keep a small markup vocabulary for text and links, omit active content and images, and impose size and nesting limits. Render through Windows in bounded strips. Measure actual app-owned raster bytes per reader page, preferring under 10,000,000 and requiring under 20,000,000. Separately sample the process tree, including web engine children. Layout objects, OS compositing and arbitrary web pages have separate costs.

## Builder choices

Use C++20, x64 MSVC, CMake, Windows controls, GDI, and an app-local history under LocalAppData. Use DuckDuckGo for searches. Keep tabs in one window. Use explicit reader selection so navigating a URL never loads it twice. Exercise the Release executable with a local fixture and real web pages. Document limitations and reproducible measurements.
