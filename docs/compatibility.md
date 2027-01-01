# Compatibility and current limits

Status reviewed January 1, 2027. This describes the implementation and the
local checks recorded for the current source. It is not a web standards
conformance claim. The browser is still an experiment.

## Browsing and storage

| Area | Current behavior and gaps |
| --- | --- |
| Interface | Tabs, history, bookmarks, Reader, saving HTML, printing, keyboard controls and zoom are implemented. |
| Rendering | Patched litehtml handles live HTML/CSS, images and static SVG. Support varies by property and layout; a successful parser check does not establish correct rendering. |
| JavaScript | QuickJS-NG runs scripts with a custom DOM and Web API bridge. Engine language support does not imply browser API support. |
| Modules | Import maps and HTTP(S) module graphs use bounded discovery and downloads. Cross-origin module GETs require a matching Access-Control-Allow-Origin response and omit credentials. Embedded data-URL modules remain unsupported. |
| Forms | Basic URL-encoded GET and POST navigation works. Multipart uploads and text/plain submissions are not implemented. |
| Fetch and XHR | Same-origin GET, HEAD and POST work, including binary bodies up to 4 MiB. Browser-controlled headers are filtered. General fetch CORS, preflights and cross-origin credentials are missing. |
| Cookies | Host-only and parent-domain cookies support paths, expiry, deletion, Secure, HttpOnly and prefix checks. A bundled Public Suffix List prevents cookies on shared suffixes. Cookies are shared across ports; Secure cookies require HTTPS. SameSite and cross-origin credential behavior remain limited. |
| Web Storage | Origin-scoped localStorage and per-tab sessionStorage are implemented. Persistent localStorage and cookies use Windows DPAPI. Session cookies are not persisted. There is a clear-site-data control. |
| Internationalization | Windows ICU backs NumberFormat, DateTimeFormat, Collator, RelativeTimeFormat and ListFormat, with locale selection and format parts. Older Windows ICU versions support only long conjunction lists and may lack ListFormat.formatToParts; unavailable list options throw explicit errors. Other Intl APIs and full ECMA-402 conformance are not implemented. |
| Selection | A browsing document exposes a single Selection backed by Range, including directional boundaries, collapse, extension, containment and text reads. This does not establish complete contenteditable editing, native selection synchronization or live range mutation handling. |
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
| Response bodies per navigation | 64 MiB shared |
| Network workers | 4 |
| External classic script | 16 MiB each |
| Inline script, inert script data or module | 1 MiB each |
| Stylesheet | 8 MiB each |
| Extracted frame response | 512 KiB each |
| Image response | 4 MiB each, with separate decoded-image budgets |
| MP4 response | 8 MiB within the navigation allowance |
| JavaScript heap | 128 MiB per page, allocated on demand |
| JavaScript stack | 512 KiB per page |
| Interactive host operation | 1 second cooperative deadline, yielding to the UI every 8 ms |

Batch tests retain a 120 ms operation deadline. Productive startup scripts can continue in bounded slices while the UI processes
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

The January 1 compatibility work prioritizes working sites over the previous
50 MB target. A disposable-profile diagnostic accepted YouTube consent, completed
its consent-upgrade POST and reloaded without asking again (149.88 MB peak working
set). Gemini reached its editor after consent and reload (168.59 MB peak), after
fixes to DOM name reflection, stylesheet indexing and Selection. Its layout and
icon fonts still render incorrectly; typing and AI responses are not verified.
The user confirmed that YouTube search works, while the front page and opening
videos still do not work. Twitch's feed and playback remain unverified; startup
still fails on missing Path2D/canvas support. These results do not establish
full-site compatibility. See the [measurements](verification.md).

Memory reports should name the page, build configuration, sample interval and
counter. Process working set, private working set and private committed memory
measure different things. A single screenshot or a CSS feature-detection score
does not establish loading time, correctness or browser compatibility.

## Priorities

- Continue YouTube, Twitch and Gemini compatibility through actual interaction,
  correct layout and working media or chat. Keep measuring memory alongside
  admitted resources and runtime failures.
- Improve site compatibility with small failing page fixtures, especially forms,
  fetch, cookies, modules and layout. Record which resource or API caused a failure.
- Design an actual renderer sandbox and process boundary before claiming
  suitability for sensitive browsing. Define the IPC and origin boundaries.
- Implement and test CSP enforcement, frame policy and the missing parts of the
  origin model.
- Establish repeatable performance comparisons that check rendered content and
  rejected requests alongside memory and loading time.

These are areas for discussion and contributions, without a promised schedule.
