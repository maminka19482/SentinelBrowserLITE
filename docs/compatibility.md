# Compatibility and current limits

Status reviewed December 31, 2026. This describes the implementation and the
local checks recorded for the current source. It is not a web standards
conformance claim. The browser is still an experiment.

## Browsing and storage

| Area | Current behavior and gaps |
| --- | --- |
| Interface | Tabs, history, bookmarks, Reader, saving HTML, printing, keyboard controls and zoom are implemented. |
| Rendering | Patched litehtml handles live HTML/CSS, images and static SVG. Support varies by property and layout; a successful parser check does not establish correct rendering. |
| JavaScript | QuickJS-NG runs scripts with a custom DOM and Web API bridge. Engine language support does not imply browser API support. |
| Modules | HTTP(S) modules, import maps and CORS-authorized CDN graphs use bounded discovery and downloads. Module elements preserve their credentials mode through static and dynamic dependencies. Embedded data-URL modules are unsupported; classic-script import credentials and other module-fetch policies remain incomplete. |
| Forms | Basic URL-encoded GET and POST navigation works. Multipart uploads and text/plain submissions are not implemented. |
| Fetch and XHR | GET and HEAD only, using same-origin transport rules. Standard CORS and general request bodies are missing. Author headers are restricted; Authorization is not exposed. |
| Cookies | Paths, expiry, deletion, Secure, HttpOnly and prefix checks are implemented. Jars are separated by exact scheme, host and effective port. Parent-domain cookies are rejected and SameSite behavior is simplified. Cross-host sign-in flows can fail. |
| Web Storage | Origin-scoped localStorage and per-tab sessionStorage are implemented. Persistent localStorage and cookies use Windows DPAPI. Session cookies are not persisted. There is a clear-site-data control. |
| Frames | Limited same-origin article extraction. No independent browsing contexts; contentWindow and contentDocument do not provide ordinary frame access. |
| Video | Some small, self-contained H.264 MP4 files play after user activation through Windows Media Foundation. No streaming, DRM or verified YouTube playback. |
| Security | No OS sandbox, renderer process isolation or site isolation. CSP is not enforced. See SECURITY.md. |
| Updates | No automatic updater or signed binary distribution. |

The runtime probe did not expose IndexedDB, Cache Storage, workers, service
workers, WebSockets, WebCrypto, passkeys, mediaDevices or the Permissions API.
Canvas `getContext('2d')` returned null. These gaps affect many modern applications.

Local checks cover cookies, storage restarts and tab separation. A local page
served with `Content-Security-Policy: default-src 'none'; script-src 'none'`
still executed inline script. Heap and execution limits do not compensate for
that missing policy or for the absence of an OS sandbox.

## Resource budgets

These limits can refuse resources a site needs. Incomplete content can use less
memory than a correctly loaded page.

| Resource | Limit |
| --- | --- |
| Main HTML response | 10 MiB |
| Main markup and appended frame text | 6 MiB |
| Reader input and output | 2 MiB each |
| Response bodies per navigation | 12 MiB shared |
| Network workers | 4 |
| External script or module | 1 MiB each |
| Stylesheet | 1 MiB each |
| Extracted frame response | 512 KiB each |
| Image response | 4 MiB each, with separate decoded-image budgets |
| MP4 response | 8 MiB within the navigation allowance |
| JavaScript heap | 12 MiB per page |
| JavaScript stack | 512 KiB per page |
| Host operation | 120 ms cooperative deadline |

Productive startup scripts can continue in bounded slices while the UI processes
messages. There are additional limits on DOM size, resources, modules, timers and
queued work. See `src/document.h`, `src/script.cpp`, `src/loader.cpp` and
`src/loader.h` for the enforced values. Increasing one limit may move a failure
to another budget.

## Live-page observations

The December 31 checks loaded Hacker News, a Wikipedia article, an MDN CSS page
and the QuickJS-NG GitHub page. GitHub retained placeholders in some dynamic
sections. YouTube showed placeholders or empty areas; playback was not verified.
The Wikipedia article's repeating bookmark pseudo-element animation now updates
paint directly when its opacity and shrinking scale can be applied safely.
One 20-second idle comparison fell from 88.6% to 4.4% of one CPU core; this does
not establish idle behavior on other pages.
These are individual observations, not a supported-sites list.

The requested original YouTube and Reddit homepages fully working below
50,000,000 bytes of peak process working set remain unverified and unmet.
YouTube's required script and stylesheet exceed the shipping per-response limits.
A diagnostic offline homepage replay that admitted the saved scripts reached
99,889,152 bytes before all resources were available. Reddit displayed its
server-rendered feed, but four embedded data-URL modules were unavailable; the
latest Release loading-and-scrolling run peaked at 56,184,832 bytes. A partial
page below the ceiling is not a successful result. See the [measurements](verification.md).

Compacting completed compiler descriptors reduced additional peak allocations
for that same saved 9.8 MB bundle from 47.31 MB to 35.79 MB with identical
retained compiled memory. It still fails the shipping JS heap limit. New checks
of YouTube, Google, Gemini and Twitch also remain short of full original
homepage rendering below 50 MB; the verification log records their screenshots'
visible results and whole-process peaks separately from compiler allocation.

Memory reports should name the page, build configuration, sample interval and
counter. Process working set, private working set and private committed memory
measure different things. A single screenshot or a CSS feature-detection score
does not establish loading time, correctness or browser compatibility.

## Priorities

- Reduce the compilation and retained memory of the original YouTube homepage
  workload before admitting its larger resources. Continue Reddit module-loader
  compatibility with bounded data URLs and remaining module-fetch policies.
- Improve site compatibility with small failing page fixtures, especially forms,
  fetch, cookies, modules and layout. Record which resource or API caused a failure.
- Design an actual renderer sandbox and process boundary before claiming
  suitability for sensitive browsing. Define the IPC and origin boundaries.
- Implement and test CSP enforcement, frame policy and the missing parts of the
  origin model.
- Establish repeatable performance comparisons that check rendered content and
  rejected requests alongside memory and loading time.

These are areas for discussion and contributions, without a promised schedule.
