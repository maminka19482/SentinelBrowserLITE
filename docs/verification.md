# Native browser verification

This file is a development log. Results apply to the dates, revisions and
fixtures recorded in each section; later code may supersede them. See the
[current compatibility notes](compatibility.md) and [build instructions](../CONTRIBUTING.md)
for the maintained overview.

## Completed parser bodies, January 1, 2027

Completed parser instruction buffers now store integer operands as reversible
varints and share their allocation with the compact function descriptor. They
return to the ordinary instruction representation before binding. Class methods,
accessors, constructors and field initializers become compactable after their
last parser edit. Cleanup reads compact instructions on the stack without a
new allocation. Parser reads stop after a bytecode-buffer allocation failure,
and failed buffers no longer accept additional atom references.

These MSVC x64 Release compile-only comparisons use the same original input
bytes and the allocator in script_bench. Figures are live backing allocations
above the 175,320-byte runtime baseline, excluding the input string and native
browser memory. Both large inputs still fail at the shipping 12 MiB heap limit;
successful diagnostic comparisons use the existing 96 MiB limit.

| Input | Bytes | Previous peak | Current peak | Previous retained | Current retained |
| --- | ---: | ---: | ---: | ---: | ---: |
| Original Gemini classic bundle | 6,084,806 | 35,232,870 | 27,233,022 | 19,795,766 | 17,192,982 |
| Original YouTube late bundle | 9,805,999 | 35,786,880 | 31,532,931 | 24,219,769 | 20,993,345 |

Retained figures include allocator fragmentation, not just compiled instructions.
The representation changes add encoding, copying and allocation work. They do
not establish faster compilation or full-page rendering below 50,000,000 bytes.
Shipping script-response and heap limits are unchanged.

A fresh build passed all 100 native CTests and the five report tests. The new
compiler regression checks class metadata, private brands, getters/setters,
generators, late captures, source locations beyond one million columns, signed
operands, source recovery, bytecode serialization and retry after allocation
failure. The generated DOM bridge bytecode is byte-for-byte identical to the
previous build. React, Vue, jQuery and Lodash replays passed, as did desktop smoke,
modules, startup and cancellation checks. The lifecycle check first timed out
waiting for a resume event while other builds were active, then passed in an
isolated rerun; the initial intermittent failure remains unexplained.

The overall original-homepage rendering and peak-memory requirement remains
unmet. These are compiler measurements, not a browser acceptance result.

## Response text decoding, January 1, 2027

HTML responses now become UTF-8 before DOM parsing, with BOM, HTTP charset and
HTML meta declarations taking precedence in that order. Plain text and JSON
navigation use BOM and HTTP metadata without HTML sniffing. The renderer receives
an explicit UTF-8 encoding for normalized markup, so an obsolete meta declaration
cannot decode it again. This change does not decode external scripts or CSS.

The existing WHATWG encoding decoders now borrow their input and replay malformed
sequences by rewinding a cursor. Bounded conversion counts output before reserving
one buffer; a size failure preserves the input. Valid UTF-8 uses the original
buffer. Native checks cover aliases, precedence, malformed input, legacy encodings,
allocation bounds and Unicode selection after rendering. The desktop fixture
checks Windows-1252 HTTP metadata against a conflicting UTF-8 meta declaration
and a UTF-16BE BOM against conflicting HTTP and HTML metadata.

A fresh MSVC x64 Release build passed all 100 native CTests and five report tests.
Desktop encoding, smoke and modules checks passed. A live Google run with a fresh
profile, a 1550 by 800 window, 25 ms samples, six seconds of settling and scrolling
peaked at 43,913,216 bytes of whole-process working set. The screenshot displayed
Unicode labels correctly, but Google still served the older search interface.
This is not acceptance of the requested full modern front page. The overall
YouTube, Google, Gemini and Twitch rendering and memory requirement remains unmet.

## CORS module downloads, December 31, 2026

HTTP(S) module graphs can now load from a CDN when each cross-origin response
passes the CORS check. The transport sends a serialized Origin without a default
port, rejects missing, mismatched or duplicate grants, checks redirect responses
before following Location, and uses an opaque Origin after a redirect between
foreign origins. Mixed-content checks, MIME validation, cancellation, filtering
and all existing resource budgets remain in force. This adds module GET support;
fetch/XHR remains same-origin.

Anonymous module graphs omit cross-origin cookies. Module elements using
crossorigin=use-credentials require an exact origin grant and
Access-Control-Allow-Credentials: true, including their static dependencies and
later import() calls. The module map still fetches each URL/type pair once.
Import-map resolution and linking accept external URLs without bypassing
transport authorization. Classic-script import credential propagation remains
incomplete.

The native CORS transport fixture covers successful and denied responses,
duplicate and oversized headers, credentialed and anonymous requests, default
port and IPv6 serialization, redirect taint, and permission checks at each hop.
The desktop modules fixture loads a two-server graph with import maps, JSON,
empty modules, static and dynamic imports, inserted modules and both credentials
modes. Existing rejected-module checks now verify that a response without CORS
permission cannot execute, rather than expecting no network request at all.

A live Release Gemini check with a fresh profile, a 1550 by 800 window,
25 ms sampling, a six-second settle and scrolling remained blank and reached
51,580,928 bytes of peak whole-process working set. A separate diagnostic
capture confirmed successful downloads of the original CDN module graph. Its
next required classic bundle was 6,084,806 bytes and exceeded the shipping
1 MiB response limit. Isolated compilation of those exact bytes failed at the
12 MiB heap ceiling; at the diagnostic 96 MiB ceiling it needed 35,232,870
additional peak allocator bytes and retained 19,795,766. These compiler numbers
exclude the input buffer and native browser memory. Full original homepage
rendering below 50,000,000 bytes remains unmet.

The transport follows the WHATWG Fetch CORS-check and redirect-origin rules,
and the HTML module credentials-mode mapping. These focused fixtures do not
establish full Fetch or HTML conformance.
The fresh Release build passed all 99 native CTests and five report tests.
The desktop modules and web-api fixtures also passed.

## Compiler descriptor storage, December 31, 2026

Completed QuickJS function definitions now retain their tree links and pack
their other fields until binding visits them. Restoration preserves the whole
descriptor, including inline scopes. Class definitions still held by the parser
and diagnostic bytecode dumps keep the ordinary representation. Destruction
can restore a descriptor on the stack without allocating, including after OOM.
The change has no hostname checks and does not alter executable bytecode,
source text, network response limits or the shipping 12 MiB JavaScript limit.

The following MSVC x64 Release compile-only comparisons use the same input
bytes before and after the change. Peak figures are additional live backing
allocations above an isolated QuickJS runtime baseline of 175,320 bytes,
measured with the allocator in `script_bench`; they exclude the input string
and Windows overhead. They are not process working-set measurements.

| Input | Bytes | Peak before | Peak after | Retained after compilation, both versions |
| --- | ---: | ---: | ---: | ---: |
| Generated 16,000 sibling functions with a forward capture | 516,946 | 9,427,883 | 4,911,717 | 2,277,865 |
| Saved original homepage `late,app` bundle | 9,805,999 | 47,314,254 | 35,786,880 | 24,219,769 |

The large bundle comparison uses the existing 96 MiB diagnostic compiler
ceiling. It still fails under the shipping 12 MiB ceiling. The reduction is
24.4% for this compiler workload; it does not establish a comparable decrease
in browser RAM or successful homepage rendering. In these single timing
samples, compilation took about 577 ms before and 671 ms after; compacting
descriptors adds CPU and allocation work.

A fresh build passed all 98 native CTests and the five Python load-report
tests. The additional compiler regression executes the generated sibling
script within 8 MiB, verifies OOM cleanup and retry, and exercises eval, nested
captures, argument scopes, generators, async functions and private class
fields. The updated compiler test passed after adding the mixed-syntax case.
React, Vue, jQuery and Lodash framework replays passed, along with desktop
smoke, interaction, startup, cancellation and lifecycle checks.

The same Release browser was checked against all four requested homepages
with a fresh profile per site, a 1550 by 800 window, 25 ms sampling, a 6-second
settle and scrolling. The counter is the Windows whole-process peak working
set, including loading. Screenshots were inspected independently of the
memory threshold.

| Page | Peak process working set, bytes | Visible result |
| --- | ---: | --- |
| YouTube | 50,884,608 | Placeholder grid |
| Google | 43,716,608 | Older search form with encoding defects; full modern interface unverified |
| Gemini | 50,147,328 | Blank page |
| Twitch | 60,092,416 | Placeholders and a script runtime-error banner |

The requested full original interfaces below 50,000,000 bytes remain unmet.
The Google memory-only exit status is not a rendering acceptance result.
Local screenshots and samples are in the worktree's `build-memory/live-*`
directories. These live samples are observations, not controlled memory
comparisons with earlier live content.

```powershell
.\build.cmd script_bench framework_bench
.\build-release\script_bench.exe --compiler-memory
.\build-release\script_bench.exe --compile-file PATH_TO_SAVED_BUNDLE
.\build-release\framework_bench.exe PATH_TO_FRAMEWORK_FIXTURES
pwsh -NoProfile -File tests/load-profile.ps1 -Exe build-release/SentinelBrowserLITE.exe -Url https://www.youtube.com/ -Output build-release/live-youtube -LimitMB 50 -SettleMs 6000 -Scroll
```

## Initial GitHub preview, December 31, 2026

A fresh MSVC x64 Release build with `SBL_TRACE_LOAD=OFF` passed the native
CTest suite serially. The installed package was used for the desktop checks:
`smoke`, `controls`, `interaction`, `cancellation`, `lifecycle`, `startup`,
`web-api`, `video`, `video-print`, `blocking`, `export`, `modules` and `site-data`.

Two checks needed a rerun. `interaction` first timed out submitting the
`/reject` form and passed when run again. `startup` first recorded a 1,234 ms
caption-read delay with four busy tabs; its isolated rerun measured 13, 9 and
15 ms with one, four and eight tabs. Both initial failures remain relevant
when interpreting these desktop checks; this was not a consistently clean run.

The first clean configuration also found that the old HaGeZi download URL
returned 404. The preview includes the existing list snapshot, verified against
its original SHA-256, together with its license. The library downloads and
patches applied in the fresh build directory.

The first hosted Windows build rejected several embedded JavaScript raw string
literals under Visual Studio 2022. They were split into smaller adjacent
literals, with the concatenated program checked for equality. The `.inc` files
also use LF on checkout so literal sizes do not depend on Git's CRLF setting.

## Frontpage and idle investigation, December 31, 2026

The acceptance requirement is the original YouTube and Reddit interfaces fully
loaded below 50,000,000 bytes of peak whole-process working set, including loading
and scrolling. Neither site meets it. Placeholders, missing modules and a finished
load indicator do not establish success. No videos were started.

The current Release source passes all 98 native CTests, the five Python load-report
tests, and desktop `smoke`, `interaction`, `startup`, `lifecycle` and `cancellation`.
The new CSS fixture checks inherited variable chains and nested fallbacks across
six siblings, hover changes and repeated viewport changes. Animation regressions
check visible pseudo-element frames, cancellation, damage, fixed ancestors and
atomic rejection of a mixed eligible/ineligible batch.

### Wikipedia idle rendering

On `/wiki/Web_browser`, the infinite opacity/scale animation on
`#ca-bookmark.mw-pulsating-dot::before` caused full DOM snapshots and page rebuilds.
Eligible empty, positioned pseudo-elements now apply opacity and shrinking scale
through the native paint path. Unsupported transforms, important declarations
and viewport-fixed renderer ancestries retain the snapshot fallback.

Two Release runs waited 30 seconds after loading at a 1550 by 800 window size.
Over the last approximately 20 seconds, CPU time fell from 17,688 ms in 19,967 ms
of wall time (88.6% of one core) to 875 ms in 19,971 ms (4.4%). The article remained
visible. Peak working set was 93,827,072 bytes before and 91,672,576 afterward;
this is a CPU fix, not a general 50 MB browser claim. The local records are under
`build-github/investigation-idle` and `build-github/idle-after`.
The final build repeated the 30-second wait and then scrolled the article. Its
last idle 19,964 ms used 78 ms of CPU (0.4% of one core); peak working set across
loading, waiting and scrolling was 93,798,400 bytes. The difference between idle
runs also shows why one timing is not a general performance guarantee.

### Original frontpages

Fresh traces again refused YouTube's required script and stylesheet at the 1 MiB
per-response limits. The saved homepage's corresponding files are 1,258,674 and
3,859,993 bytes. Its base script requests the 9,805,999-byte `late,app` bundle.
Compiling that bundle alone with the current compiler fails at the shipping
12 MiB heap ceiling. A separate compile-only diagnostic at 96 MiB succeeds,
with 47,314,254 bytes of additional peak backing allocations and 24,219,769 bytes
retained before releasing the compiled result. These compiler counts exclude
the input string and runtime baseline.

A separate current-source, offline **homepage** replay admitted the saved
scripts and CSS without changing production limits. It retained the 120 ms
operation deadline, 512 KiB script stack and interactive startup scheduling.
At a diagnostic 96 MiB heap ceiling it reached 99,889,152 bytes peak process
working set, with 52,843,793 bytes of final JS allocations, 29 snapshots and six
dynamic script requests. Unmapped scripts and fetches were failed offline; this
was still incomplete, not a successful homepage run. Unlike the older table
below, this measurement is not a watch-page replay. Logs and the generated
diagnostic are local to `build-idle-trace/home-replay-*`.

Reddit rendered its server-provided header, feed and community sidebar. Its four
embedded `data:text/javascript` module URLs were unavailable, so hydration and
the full interactive interface were not verified. The fresh diagnostic run
peaked at 54,611,968 bytes. The load report now separates its two navigations
(the first incomplete, followed by the homepage), while reporting Windows
process high-water marks once across the entire run.

CSS token vectors now share immutable storage; substitution explicitly copies
the tokens it modifies. An allocation-instrumented replay of the exact same
461,699-byte Reddit snapshot and 122,877-byte stylesheet retained 6,439,342 bytes
after layout versus 6,671,878 before, saving 232,536 bytes. Peak requested C++
allocation through layout fell from 6,968,601 to 6,625,350 bytes. The 1510 by 650
viewport had identical RGB checksum `9b01f3f2d2a4841c` and document height 2096.
These counts exclude JS, image downloads, the destination bitmap and Windows
overhead. They do not establish a similar process-working-set reduction.

After this change, a fresh Release YouTube load with scrolling still showed
placeholders and failed the ceiling at 50,253,824 bytes. Reddit failed at
56,184,832 bytes. Live feed content varies, so these and the earlier
live samples are not a controlled before/after comparison. The next required
work is reducing the original YouTube workload's compiler/runtime memory and
implementing bounded data-URL modules plus standards-correct cross-origin module
loading for Reddit. Raising response limits alone does not resolve either task.

```powershell
pwsh -NoProfile -File tests/load-profile.ps1 -Exe build-github/SentinelBrowserLITE.exe -Url https://www.youtube.com/ -Output build-github/frontpage-after/youtube -LimitMB 50 -SettleMs 6000 -Scroll
pwsh -NoProfile -File tests/load-profile.ps1 -Exe build-github/SentinelBrowserLITE.exe -Url https://www.reddit.com/ -Output build-github/frontpage-after/reddit -LimitMB 50 -SettleMs 6000 -Scroll
```

## YouTube on 31 December 2026

Windows x64 Release at `c348938` passed all 98 native tests serially and all 13 desktop scripts, including `web-api`. The live YouTube requirement remains unmet. Watch and home showed loading placeholders, and search returned an empty results area. No search submission, result navigation, playback or player controls were verified. A local MP4 test cannot establish YouTube playback.

| Live page | Peak process working set in bytes | Visible result |
| --- | ---: | --- |
| Search for NASA space station | 47,939,584 | Empty results area |
| Me at the zoo | 49,930,240 | Placeholder rows |
| Home | 51,159,040 | Placeholder grid |

Run these from the repository root. Each run writes screenshots and samples. Inspect the captures even when the memory check passes. The threshold is strictly below 50,000,000 bytes across the whole interaction.

```powershell
$exe = 'build-smooth/SentinelBrowserLITE.exe'
foreach ($path in 'watch?v=jNQXAC9IVRw','results?search_query=NASA+space+station','') {
    pwsh -NoProfile -File tests/load-profile.ps1 -Exe $exe -Url "https://www.youtube.com/$path" -Output build-smooth/youtube-checks -LimitMB 50 -SettleMs 6000 -Scroll
}
```

In earlier runs at `225b4ab` with `SBL_TRACE_LOAD=ON` and `-RequireTrace`, watch exceeded the 1 MiB response limit for two scripts, search and home for one each. Each page also exceeded the limit for one stylesheet and the 512 KiB limit for one frame. The largest sampled JS heap across these runs was 4,104,575 bytes. Those samples exclude the rejected scripts and cannot estimate the heap needed to execute them.

Run `python tests/load-report.py RUN` on a trace directory to see refusals by resource type. The report matches each refusal to the enclosing fetch on its worker thread. Unmatched refusals appear as `unknown`. Run `python tests/test_load_report.py` to check overlapping transfers and worker reuse.

### Compiler diagnostics

Build the excluded benchmark target explicitly with `cmake --build build-smooth --target script_bench` after changing QuickJS. For a locally saved script, run `build-smooth/script_bench.exe --compile-file FILE`. This compiles without executing, using a fresh runtime. A failure under 12 MiB triggers a diagnostic retry under 96 MiB and still returns a failing exit code. The deltas below exclude the input file and runtime baseline. All three samples exceed the browser's 1 MiB external script limit.

| Saved watch script | Input bytes | Peak heap delta in bytes | Retained heap delta in bytes | Fits 12 MiB alone |
| --- | ---: | ---: | ---: | --- |
| app.js | 1,258,673 | 8,609,446 | 4,276,201 | Yes |
| player.js | 3,435,949 | 21,814,992 | 10,369,646 | No |
| late.js | 9,805,979 | 47,974,430 | 25,536,751 | No |

The benchmark counts backing allocations, including unused arena space. The largest script took 584 ms to compile under the diagnostic heap limit. This single timing includes allocator instrumentation. The shipping operation deadline is 120 ms.

A local instrumented replay ran the saved watch scripts with a 184 MiB heap ceiling, 12-second deadline, 2 MiB stack, relayout and 45 ticks. The table gives medians of three runs per revision.

| Revision | Peak process working set in MB | Final QuickJS allocations in bytes |
| --- | ---: | ---: |
| Before QuickJS optimizations | 222.17 | 138,309,319 |
| `f70538b` | 202.52 | 119,479,390 |
| `7b8e42d` | 202.13 | 119,479,390 |
| `393e445` | 201.79 | 119,479,390 |
| `6aa246f` | 200.28 | 118,373,588 |
| `225b4ab` | 200.48 | 118,373,588 |
| `0ee77e5` | 197.59 | 115,983,004 |
| `8c93f4a` | 196.88 | 115,362,076 |
| `5e377d9` | 190.52 | 109,545,048 |
| `dcae829` | 187.71 | 107,334,484 |
| `bfbe035` | 180.59 | 101,162,912 |
| `0764693` | 177.03 | 98,533,740 |
| `d142850` | 174.81 | 96,722,842 |
| `c348938` | 172.79 | 95,188,170 |
| `bd22430` | 172.57 | 94,401,738 |

At `bd22430`, temporary compiler tables and parser definitions stopped reserving collector registry entries. This reduced the largest script's compile peak by 917,504 bytes and the median replay's final allocations by 786,432 bytes. The 0.22 MB change in process peak is within the spread of the three runs (171.76–173.10 MB). The discarded compilation test checks retained memory after a syntax error following 4,096 sibling functions.

The literal sizing change saved 1,810,898 bytes of retained allocations. The name cache saved another 1,534,672 bytes. Both runs used the regenerated bridge and retained 5,203,134 bytes of instructions, with a layout height of 3,893. Rebuild the script target before linking a replay so that the embedded bridge uses the same compiler as the page. The three runs at `c348938` held 512,840 objects after collection.

A diagnostic count before these changes found 47,291 seven-field objects with the same producer and consumer links. After literal sizing, 73,378 functions had private three-property vectors with string names. The cache keeps up to 256 weak lookup entries per realm. Functions keep separate identities and captures, and detach their property storage on mutation. Tests exercise collisions, deletion, redefinition, independent prototypes and collection.

From `5e377d9` through `0764693`, the median final allocation fell by 11,011,308 bytes. Reusing the first inline property slot for the external property pointer saved 2,210,564 bytes. Replacing GC list pointers with 32-bit region and offset indices saved 6,171,572 bytes including the runtime lookup table. Using the same encoding for captured bindings saved 2,629,172 bytes. The table retains its peak capacity until runtime teardown. The collector test exercises recovery after allocation failure and reclamation of cyclic graphs. The closure test forwards 513 bindings and updates them across collections.

Deriving captured variable addresses from the frame saved 2,390,584 bytes of final allocations. Keeping array length inside the existing object saved another 620,928 bytes. These changes left all three compilation peaks unchanged. The live watch peak varied from 52,424,704 bytes at `0ee77e5` to 49,946,624 at `8c93f4a`. Both runs showed placeholders, so neither establishes a working playback budget.

The three runs at `0764693` retained 5,196,633 bytes of instructions and produced a layout height of 3,893. Incremental compression lowered the compile peak without a measurable improvement in the full replay peak. The final replays still held 512,840 to 512,844 objects after garbage collection. These observations depend on a local capture and diagnostic executable outside the repository. The shipping limits were unchanged.

## Earlier release checks

The Windows x64 Release build passed 15 native tests and 12 desktop scripts on 23 December 2026. The live-site checks below cover a smaller set of interactions. A responsive window alone cannot establish a benchmark result.

The tested `SentinelBrowserLITE.exe` is 4,555,264 bytes. Its SHA-256 is `A15B9C1A227CB026178D1C9CA2C747DF1AC378D5CAD37C630A4E9315ECCFF604`. Run `Get-FileHash .\SentinelBrowserLITE.exe` in the extracted folder to compare your copy. Rebuilding can change the hash.

## Repeat the checks

Use the source tree on an interactive Windows x64 desktop with the build tools in the [README](../README.md), PowerShell 7 and `Start-ThreadJob`. The desktop scripts open their own windows, create temporary profiles and start local HTTP servers. Run them one at a time and leave focus with the test window. The video checks need Windows media components. The print check opens and cancels the Windows print dialog. The last command also contacts Example Domain.

```powershell
$env:SBL_BUILD_DIR = 'build-release'
.\build.cmd
if ($LASTEXITCODE) { throw 'Build or native suite failed' }
$stage = Join-Path $env:SBL_BUILD_DIR "portable-$([guid]::NewGuid())"
cmake --install $env:SBL_BUILD_DIR --prefix $stage
if ($LASTEXITCODE) { throw 'Installation failed' }
$exe = (Resolve-Path (Join-Path $stage 'SentinelBrowserLITE.exe')).Path
foreach ($test in 'modules','startup','site-data','controls','smoke','interaction','blocking',
                  'lifecycle','cancellation','export','video','video-print','web-api') {
    pwsh -NoProfile -File ".\tests\$test.ps1" -Exe $exe
    if ($LASTEXITCODE) { throw "$test failed" }
}
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 100
if ($LASTEXITCODE) { throw 'Tab stress failed' }
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 30 -ImageHeavy
if ($LASTEXITCODE) { throw 'Image stress failed' }
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 300 -TraceObjects
if ($LASTEXITCODE) { throw 'Extended tab stress failed' }
.\tests\measure.ps1 -Exe $exe -Runs 3 -Url https://example.com/ -ExpectedTitle '^Example Domain$' |
    Export-Csv -NoTypeInformation .\build-release\measurements.csv
```

To see individual raster and allocation counts, run `ctest --test-dir build-release -V -R '^(reader_stress|live_stress)$'`. Run `ctest --test-dir build-release --output-on-failure` to repeat the complete native suite without rebuilding. Omit `-Url` and `-ExpectedTitle` to measure only the three offline scenarios.

## Page load and scrolling measurements

For the diagnostic build, run these commands in an x64 Visual Studio developer shell. Run only one desktop measurement at a time. Each run prints its output directory. Substitute that path for `RUN` in the last command.

```powershell
cmake -S . -B build-load-profile -G Ninja -DCMAKE_BUILD_TYPE=Release -DSBL_TRACE_LOAD=ON
cmake --build build-load-profile --target SentinelBrowserLITE --parallel 2
pwsh -NoProfile -File tests/load-profile.ps1 -RequireTrace -Url https://css3test.com/ -Scroll -Disclosure -SettleMs 5000
pwsh -NoProfile -File tests/load-profile.ps1 -RequireTrace -Url https://browserbench.org/JetStream3.0/ -SettleMs 15500
python tests/load-report.py RUN
```

The profiler creates a temporary browser profile and records process counters, stage times and viewport captures. The trace contains fixed event names and numbers. Screenshots can contain page data. The default memory check fails at 100,000,000 bytes of peak process working set, including startup, interaction and the time spent waiting for asynchronous updates. Private commit and sampled QuickJS heap sizes describe overlapping parts of the process and cannot be added to the working set.

Initial load ends when the browser has finished running startup scripts and rendering their first snapshot. Asynchronous fetches, image decoding, timers and further layouts can continue. The report merges overlapping network intervals and separates activity before and after initial load. Stage memory deltas include concurrent work and allocator reuse. The wheel latency estimate runs from entry into the wheel handler through completion of the next window paint. The display can present that paint later.

### Development baseline on 26 December 2026

These measurements precede the latest changes to selectors, text layout, color schemes, scroll anchoring and the parser. They are separate from the 23 December release below.

| Page | Initial load | Peak working set | Observation |
| --- | ---: | ---: | --- |
| CSS3Test | 4,731 ms | 81,567,744 bytes | The live page displayed 79%. One disclosure expanded and collapsed. |
| JetStream 3.0 | 1,734 ms | 55,918,592 bytes | The SVG logo and backgrounds appeared. Initialization failed after the initial render and the page refused to run an incomplete suite. |

CSS3Test reported 5,135 passes out of 6,419 checks across 1,262 features in the saved replay. Its score averages the fractions passed within each feature. It does not measure visual similarity or the share of websites that render correctly. Use the native CSS tests to check layout, pixels, invalid declarations and script behavior independently. Use the live captures to check actual page content and interactions.

In the current source, `CssPage::load` sends authored test HTML through the same document conversion used for HTTP responses. Many interaction tests need fixed internal IDs to inspect individual boxes. In those cases the fixture compares height, initial scroll position and every visible pixel with the converted page, where the browser strips those IDs. `load_snapshot` takes previously converted markup, JavaScript snapshots or prepared renderer data directly. Fixture resources are supplied in memory. The live checks above also exercise actual network loading.

Network requests occupied the largest share of both loads. The table assigns each interval to one row. A request includes time waiting for the server. The overlap row covers intervals with two or more different recorded activities. Multiple simultaneous requests count as a single activity. Other time includes browser startup, scheduling and gaps between recorded operations. The trace measures elapsed time and does not track CPU usage.

| Activity during initial load | CSS3Test | JetStream 3.0 |
| --- | ---: | ---: |
| Network requests alone | 2,719 ms (57.5%) | 1,511 ms (87.1%) |
| Startup scripts alone | 1,195 ms (25.3%) | 0 ms |
| Rendering alone | 196 ms (4.1%) | 43 ms (2.5%) |
| Conversion, module discovery or painting alone | 15 ms (0.3%) | <1 ms |
| Overlapping activities | 363 ms (7.7%) | 77 ms (4.5%) |
| Other time | 243 ms (5.1%) | 102 ms (5.9%) |

Including overlap, CSS3Test spent 3,077 ms with at least one request in progress. The 156 module requests occupied 2,624 ms of that time. The script phase spanned 1,658 ms, including 1,449 ms in startup slices. The final render phase took 191 ms. JetStream ran its entire 27 ms startup slice while image requests were in progress. Its initial load time excludes subsequent benchmark initialization.

CSS3Test reached 76,980,224 bytes of resident memory by initial load completion. During the final render, the temporary HTML parser added about 9.2 MB and released it before the cascade. The cascade added 6.2 MB, computed styles 3.6 MB and layout boxes 7.3 MB. The largest sampled QuickJS heap was 10.12 MB. The overall resident peak came during a later disclosure update. Resident memory rose from 72.28 MB just before parsing to 81.57 MB when the new DOM was ready, then fell to 72.38 MB when the browser released the parser. JetStream reached 42.78 MB by initial load completion. The trace first recorded its overall peak during subsequent image decoding.

Of 35 CSS3Test scroll operations, 33 reused painted pixels. Median wheel handling took 0.67 ms and median wheel-to-paint time was 22.38 ms, with a 95th percentile of 25.78 ms.

## Drawing storage

`live_stress` paints two 1000 by 1000 images into a 3840 by 2160 test destination. It samples both images and the space between them. A second renderer prints the first 900 by 1200 sheet using the same decoded images. A separate case keeps those images in memory while drawing nested translucent blocks. Both cases yielded the same totals. The table adds the retained image bytes and the separately recorded peak drawing allocations, in bytes per page.

| Storage | Test allocation | Limit |
| --- | ---: | ---: |
| Decoded image pixels | 8,000,000 | 8,000,000 |
| Display strip and opacity snapshots | 1,044,480 | 1,048,576 |
| Total on screen | 9,044,480 | 9,048,576 |
| Additional print strip and opacity snapshots | 522,000 | 524,288 |
| Total while printing | 9,566,480 | 9,572,864 |

At this width the display strip holds 68 rows without opacity snapshots. Sentinel shortens the strip as needed for up to four nested opacity groups. Snapshots have a 384 KiB ceiling within each strip budget, which also counts retained bitmap capacity.

Windows reports additional memory for the process. The table excludes the test harness's 33,177,600-byte destination bitmap, decoder scratch space, video playback, downloads, markup, layout, fonts, JavaScript and Windows compositing. Other tabs can retain their own images and script heaps.

## Windows x64 results, 23 December 2026

CTest completed in 21.15 seconds. The desktop scripts passed all 178 WebP checks, exercised two origins across restarts and opened a player only after user activation. At 120 DPI, the 682 by 528 Reader window fit 12 controls without overlap at 200% zoom. A background tab suspended after 10,014 ms and resumed without reloading.

The startup test read tab captions while one, four and eight tabs ran scripts at the same time. The longest reads took 123, 125 and 124 ms respectively. Before Sentinel began running only the oldest due script timer per dispatch, the same test measured 124, 449 and 929 ms. All tabs finished. A separate test typed `ac` and moved the caret left during startup. After load, a page timer read `ac` and typing `b` produced `abc`.

### Video and cancellation

Media Foundation reported 14 rendered frames at the first playback check. The four-second clip paused, sought to the start and then to 1,200 ms, finished and replayed. The test covered direct and nested sources, changes made by click handlers, removal, tab switching and invalid input. Closing a stalled video took 31 ms.

The print test cancelled a plain page's dialog and closed the window. On a playing page it navigated while Print remained open and verified that the old player disappeared. Both cases used Cancel on the test window's own dialog. Neither submitted a print job.

Closing the browser took 25 ms while waiting for headers, 20 ms during a stalled body, 24 ms during stalled image requests and 22 ms during a stalled module request. With four image requests pending, the replacement page appeared in 33 ms. The cancellation test allows 1,500 ms for each action.

### Process memory and timing

Each cell is the median of three launches with separate profiles. The timer starts just after process launch and stops when the native window has the expected title. The HTTPS case also requires a history entry for the URL with a settled title. The script waits another 750 ms before sampling memory. Each of the 12 samples showed one process, no children and no WebView2, CEF or Electron modules. All 12 processes exited within five seconds of a window close request. This measurement checks elapsed time and leaves exit codes to the stress tests.

| Page | Private memory (MiB) | Working set (MiB) | Window ready (ms) | Close (ms) |
| --- | ---: | ---: | ---: | ---: |
| New tab | 2.54 | 13.98 | 74 | 19 |
| Local article in Reader | 4.39 | 16.94 | 126 | 22 |
| Local HTTP page with JavaScript | 8.87 | 24.11 | 252 | 23 |
| Example Domain over HTTPS | 8.91 | 26.49 | 352 | 25 |

### Earlier HTTPS samples

The previous 4,314,624-byte build produced the following single private-memory readings in separate profiles. They describe the earlier build only. Page content, system load and timing can all change the results.

| Page | Private memory (MiB) | Visible content and limitations |
| --- | ---: | --- |
| [Example Domain](https://example.com/) | 9.07 | The page displayed multilingual text and a link. |
| [Hacker News](https://news.ycombinator.com/) | 23.78 | Headlines and comment links were readable. The story column centered headlines away from the numbers. |
| [Wikipedia: Web browser](https://en.wikipedia.org/wiki/Web_browser) | 96.55 | The article, contents, links and an image appeared. Sentinel stopped scripts at the page limit. Some controls appeared empty. |
| [DuckDuckGo HTML](https://html.duckduckgo.com/html/?q=litehtml%20windows) | 25.38 | The search returned links, snippets and icons. Some result titles were clipped on the right. |

### Repeated use

The desktop stress test warms up for five cycles, then compares three checkpoints with that baseline. The table shows the largest increase for each counter across those checkpoints. Private memory is rounded for display after the test checks the byte count. Each gallery adds two 1000 by 1000 images.

| Run | Private memory (MiB) | Handles | GDI objects | USER objects | Children |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ordinary cycles | +0.5 | +7 | 0 | +2 | 0 |
| 30 gallery cycles | +0.2 | 0 | 0 | 0 | 0 |
| 300 ordinary cycles with window tracing | +0.5 | +4 | 0 | +2 | 0 |
| Allowed increase | +8 | +24 | +3 | +3 | 0 |

The 300-cycle run served 309 page requests. Warmup and all three checkpoints had 21 enumerated windows with the same distribution of window classes. USER counts were 34, 35, 36 and 36. Immediately after the last live tab closed, the browser process with one blank tab used 8.7 MiB of private memory. The window then loaded another page and exited with code zero.

Two earlier development runs exceeded the same limits. One reached +32 handles and +6 USER objects in 100 cycles. Another reached +4 USER objects in 300 cycles. The cause remains unresolved. The final runs stayed within the limits at equivalent tab states, which cannot rule out intermittent growth.

The 100-cycle run served 109 page requests. The gallery run served 38 requests each for the page and both images. The script includes warmup and checkpoint visits in these counts. It checks that the remaining blank tab can load another page after the last live tab closes and that the process then exits cleanly.

The native Reader test returned to its baseline count of live C++ bytes and allocations after 128 distinct pages and again after 504 cycles split equally between new and reused Readers. The 9,341 ms measurement includes warmup, the 504 cycles, allocation checks, a separate no-image case and cleanup. After teardown, Windows reported 4,188 KiB more private memory and one additional GDI object relative to the warmed, unloaded process. After 120 scripted page teardowns, `live_stress` measured 11,548 KiB less private memory and unchanged GDI, USER and handle counts. The highest sampled private memory was 1,292 KiB above baseline.

For sustained private memory, `reader_stress` compares batches 5 through 12 with the median of batches 2 through 4. The baseline was 14,912 KiB and the largest increase was 1,156 KiB, within the 2 MiB limit. The other sustained counters use batch 4. The test also compares every batch with batch 1 and rejects overall growth above 8 MiB or any increase in live C++ bytes or blocks. A previous version used batch 4 alone for sustained private memory and once failed by 40 KiB after an unusually low sample. The reason for that fluctuation remains unknown.

### Modules and script execution

The desktop `modules` fixture made six requests including the document for the classic and module entry graph. Equivalent relative and dot-segment paths loaded one copy of the shared module, and an entry reached through a same-origin redirect kept its final URL for `import.meta.url`. Sentinel skipped both `nomodule` scripts without a request or a slot, including the external fallback. The native discovery tests ignore imports in comments and strings, resolve `./`, `../`, root-relative and same-origin HTTP(S) specifiers, strip fragments for reuse, and reject bare specifiers, cross-origin specifiers, syntax errors and sources over 1 MiB without running the code. Dynamic `import()` is omitted from discovery and is not downloaded for that call.

Every module hop must stay on the document origin. In the policy fixture a cross-origin entry, a cross-origin redirect hop and a cross-origin static import each reported an error and no request reached the second server. The fixture reported five errors in all, including a module served as plain text and an oversized module, while a later independent entry still set its result.

External modules require a JavaScript content type. Each source has a 1 MiB limit and all downloads share the page transfer allowance. The document counted toward that allowance, so Sentinel discarded the twelfth 1 MiB module in the transfer fixture in full. Sentinel rejects import lists with more than 256 distinct modules before downloading dependencies. Closing or replacing the load cancels discovery and download. Sentinel drops stale results and waits for the first import in a pair to finish or fail before starting the second.

Static imports share the 128 page slots described under Resource limits. One slot covers at most two imports from one file, charged for new imports only and only when every pair fits. The first request of a pair runs at once and the second waits until the first completes or fails, so a failed first import neither loses nor reorders its pair. The wide fixture loaded 154 imports through an index, with 156 requests including the document. A page whose parsed resources left too few slots for five imports was capped with only the document request. Native tests also cover dependency cycles, which can run, and failed cycles and failed shared imports, where only modules that depend on the failed definition are rejected. Independent entries and shared imports remain available to later entries.

Sentinel runs classic scripts first, followed by module entries in document order. It drains available promise jobs after each successful module entry, so a job can run before the next entry. All entries share the operation's 4,096-job budget. A pending top-level `await` does not block `DOMContentLoaded` or `load`. It can resume on a later timer or fetch response after `load`, and Sentinel reports a late rejection once through the page error handler. Tests cover an immediately resolved await, a timer continuation that then rejects, a fetch continuation and a promise that never settles, after which a fresh page can still start. In a separate test, two batches of 2,500 jobs shared the 4,096-job limit. The second batch finished on the next timer tick.

Startup runs as a suspended stack so a script that keeps changing the document can continue past one 120 ms slice. The interrupt handler returns to the message loop only when DOM writes or snapshot output made progress since the last slice, up to 32 slices in all. Between slices the window can handle other messages, and the idle scheduler gives the oldest due startup one slice before returning to the loop. A script with no progress is interrupted at the deadline, its runtime is discarded and no partial title, markup or fetch from that operation is published. Stopping loading or replacing the navigation cancels the suspended stack in the same way, and a new page can start in its place.

While startup is suspended, only `tick` resumes the runtime. Sentinel holds back fetch responses and resize, location and visibility calls. It queues up to 128 pending edits, keeping the latest whole value for consecutive keystrokes on one control and any following change notification. It replays edits in batches before publishing the final snapshot. More edits can arrive between slices. Unprocessed values share a 6 MiB limit. Exceeding either bound interrupts the page. Editing a control that startup removed has no effect. Tests cover timer reads after load, checkbox changes, a startup with no progress, snapshot overflow and restart after cancellation. The desktop fixture checks the starting title, Stop button, scrollable initial layout and resize and visibility handling after load.

The 120 ms deadline is cooperative. A parser can keep running until the next interrupt check or the check after compilation. In a separate probe of module sources near 1 MiB, dense inputs that the compiler rejected took up to 66.88 ms, including runs that took up to 52.34 ms to return after cancellation. Valid padded sources took up to 49.67 ms without cancellation. The longest observed delay after cancelling a padded source was 31.22 ms. These measurements give no hard upper bound on latency.

## What the tests exercise

- The native tests check article filtering, URL handling and persistence, styles, clipping and scrolling, form events, image decoding, domain rules, origin checks, timers, script deadlines, document limits, conversion and printing. The printing tests use in-memory GDI destinations. They do not exercise a physical printer or spooler.
- `reader_stress` counts live C++ allocations across 128 distinct pages while another styled document stays open. It also creates and reuses Readers over 504 cycles. It tests throwing allocations and nested document name scopes. `live_stress` tears down 120 scripted layouts with pending callbacks.
- `smoke` and `interaction` exercise tabs, local files, Reader round trips, popups, keyboard input and same-origin fetch. Local servers log requests before replying. The checks confirm that the GET and HEAD redirect destinations are reachable directly and receive no cross-origin fetch. Form submissions switch to GET on 303 and retain the body on same-origin 307 and 308.
- `interaction` checks that forms use the values and field names set by handlers, omit disabled fields and keep the original submitter. It checks typing and caret position while images, styles or scripts arrive. If a handler hits its time limit, Sentinel suppresses the pending click or submission. The test confirms that the next link still works.
- Relative fetches use the document URL at the time of the call. A history change between calls produced requests under `/old/` and `/new/`. With an explicit base, both went to `/assets/`. The native script test also distinguishes the filename `data.json` from the unsupported `data:` scheme.
- Navigation cases cover native anchors, script fragment changes, Back and Forward through history entries, URL replacement, reload and redirects. Direct and redirected links to `#caf%C3%A9+tea` reached the `café+tea` element. The address field and script retained the escaped fragment and the literal plus sign.
- `blocking` checks that a second host receives no blocked probes, that the site exception allows scripts, frames and HTML and CSS images, and that the exception survives a restart. The test also navigates directly to the listed host.
- `controls` checks for overlapping or off-window controls at narrow and normal sizes, tab overflow, Reader zoom, theme persistence, viewport events and script-created images. The CSS fixture checks nested imports, redirects, cycles, a failed import, a relative SVG and a single download for a stylesheet used for both screen and print. `lifecycle` checks hidden and resumed events, suspension, bookmarks and a visible Reader over a sleeping document.
- `site_data`, `cookie_http` and the desktop `site-data` script exercise cookie paths, expiry, Secure and HttpOnly restrictions, redirects, storage quotas, tab isolation, restarts and failed writes. The desktop test cancels a deletion, confirms one and checks after restart that the other origin kept its data.
- The native script startup cases cover a productive long startup resumed by ticks, deferred input and change delivery, edits to removed controls, a never-progressing loop interrupted after the slice bound, snapshot overflow beyond the markup limit and restart after cancellation. `large_dom` builds 15,000 items with identity, clone, move and escaping checks. The desktop `modules` long-page fixture checks the starting title, Stop button, scrollable initial layout, resize and visibility after load, background-tab completion, Stop cancellation and replacement navigation. `startup` starts one, four and eight productive pages at once and requires every start to overlap without a long caption read.
- The native CSS inspection cases cover `CSS.supports()` declarations and selectors against the renderer parser, inline style validation and object identity, connected `<style>` sheet rules and rule interfaces, and `getComputedStyle()` custom-property inheritance, cycles, fallbacks, token-boundary joins and expansion limits. The sheet tests assert that inspection starts no fetches and that a detached sheet reads as null.
- `page` and `image` check SVG paths, strokes, alpha, gradients, viewBox scaling and rejected input. CSS checks include Grid columns and gaps, custom properties, `calc()`, media queries, fixed headers across drawing strips, gradients, shadows, rounded backgrounds and overlapping opacity groups.
- `cancellation` holds connections open during headers, the response body, four simultaneous image requests and a module download. `export` checks the WebP file format, dimensions, transparency, Unicode paths, invalid input and overwrite refusal.

## Earlier resource limits and compatibility

This table records an earlier implementation. The [current limits](compatibility.md#resource-budgets)
supersede it, including the main HTML and stylesheet limits and module support.

| Area | Behavior |
| --- | --- |
| HTML | Live input is limited to 3 MiB. The initial conversion bounds traversal at 30,000 nodes and depth 160. Main markup and appended frame text share 6 MiB. Reader input and output each have a 2 MiB limit. |
| Requests | Four workers share a 12 MiB response-body allowance per navigation. Each stylesheet or frame has a 512 KiB limit, each external script, module or fetch 1 MiB, and each image 4 MiB. Parsed resources are capped at 128 and take slots first, including inline scripts, duplicate references and inline SVG images. Static module imports use the remaining slots at one slot for at most two new imports from one file, charged only when all pairs fit. At most 256 distinct modules run per page. Nested stylesheets and images discovered by layout take one slot each while slots and allowance remain. |
| Images | PNG, JPEG, BMP, the first frame of GIF or ICO, static WebP and a subset of SVG can display. A decoded image fits a longest edge of at most 1024 pixels and the remaining image budget. Large or late images may lose detail or be omitted. |
| SVG | Inline and external SVGs go through a passive XML decoder with a 1 MiB input limit, 48 levels and 4,096 elements. Local paint references can work. Scripts, external references, text, animation, filters and unsupported elements can cause the whole image to be skipped. |
| Video | User activation starts a download of up to 8 MiB within the page allowance. The Windows player accepts a subset of self-contained H.264 MP4s. A playlist, external media reference, unsupported stream or missing decoder can prevent playback. |
| Scripts | The page runtime has a 12 MiB heap, a 512 KiB stack, up to 128 timers and 16 pending fetches. Each host operation has a 120 ms cooperative deadline and a 4,096-job budget. A productive startup can use up to 32 slices, returning to the message loop between slices. When a script exceeds its deadline without progress, Sentinel discards its runtime and partial output. The startup edit queue holds up to 128 pending edits within the markup limit. Static pages without runnable scripts or event attributes skip the runtime. |
| Modules | Static imports use paths relative to the importing file, root-relative paths or same-origin HTTP(S) URLs, with dot segments resolved and fragments ignored for reuse. Each redirect must stay on the document origin. A worker scans one module at a time per page in a temporary runtime without running it. External modules require a JavaScript MIME type, even if the server would otherwise omit `Content-Type`. Import lists over 256 distinct modules are rejected before downloading. One slot covers at most two sibling imports, and the second of a pair waits for the first to finish or fail. Cancellation is cooperative through the load stop token and the scan deadline. Bare package names, import maps and downloading through dynamic `import()` are unsupported. |
| Script APIs | Tests cover DOM prototype checks, `new Image()`, `URLSearchParams` and up to 128 user timing marks and measures. Navigation timing returns an empty list. `screen` uses viewport dimensions and 24-bit color depth. `getBoundingClientRect()` reads the last completed layout and returns a zero box for a detached element. A style change may take until the next layout to affect the result. |
| CSS inspection | `CSS.supports()` and inline style validation use the renderer parser. Native queries accept up to 1,024 UTF-8 bytes per argument and 128 bytes per property name. A connected `<style>` element exposes rules through `sheet.cssRules` without fetching imports. Incomplete, commented, over-deep or oversized sheet text yields no rules. Invalid or unsupported rules can be omitted. `getComputedStyle()` resolves inline `var()` references, including inherited custom properties, within depth 16 and 256 steps. Expansion checks intermediate output at 1,024 UTF-16 code units before native validation. Cyclic, invalid and oversized values can read as empty. These APIs do not compute the stylesheet cascade. |
| CSS rendering | The loader resolves nested imports against the final stylesheet URL. It stops cycles and limits expansion to 16 levels, 256 stylesheet applications and 12 MiB of CSS per layout. A value that parses can still paint incorrectly. Shadows and rounded corners are approximate. Sticky positioning, complex transforms and advanced Grid sizing remain limited. |
| Site data | An origin can hold up to 100 cookies. Each storage area allows 1,024 entries and 524,288 UTF-16 code units including accounting. Persistent data uses a Windows user-protected file with a 16 MiB limit. Session storage stays in memory. Storage events, IndexedDB and Cache Storage are unsupported. |

Sentinel supports ordinary links, URL-encoded forms and a limited DOM. Frames extract article content from same-origin HTML. They lack independent browsing contexts. The renderer and page scripts run in the browser process. Use a supported, sandboxed browser for sensitive activity.
