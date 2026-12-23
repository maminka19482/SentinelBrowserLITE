# Native browser verification

This report distinguishes the pixels Sentinel keeps for one page from the memory Windows attributes to the process. A page can meet the drawing target while the process uses substantially more memory.

## Repeat the checks

Use the source tree on a Windows x64 desktop with the build tools in the [README](../README.md), PowerShell 7 and `Start-ThreadJob`. The desktop tests open their own windows, use temporary profiles and start local HTTP servers. The optional live measurement also contacts Example Domain. Close any copy running from `dist` before reinstalling.

```powershell
.\build.cmd
if ($LASTEXITCODE) { throw 'Build or native suite failed' }
cmake --install build-release --prefix dist
if ($LASTEXITCODE) { throw 'Installation failed' }
$exe = (Resolve-Path .\dist\SentinelBrowserLITE.exe).Path
foreach ($test in 'smoke','interaction','blocking','controls','lifecycle','cancellation','export') {
    pwsh -NoProfile -File ".\tests\$test.ps1" -Exe $exe
    if ($LASTEXITCODE) { throw "$test failed" }
}
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 100
if ($LASTEXITCODE) { throw 'Tab stress failed' }
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 30 -ImageHeavy
if ($LASTEXITCODE) { throw 'Image stress failed' }
pwsh -NoProfile -File .\tests\leaks.ps1 -Exe $exe -Cycles 300
if ($LASTEXITCODE) { throw 'Extended tab stress failed' }
.\tests\measure.ps1 -Exe $exe -Runs 3 -Url https://example.com/ -ExpectedTitle '^Example Domain$' |
    Export-Csv -NoTypeInformation .\build-release\measurements.csv
```

To see individual raster and allocation counts, run `ctest --test-dir build-release -V -R '^(reader_stress|live_stress)$'`. Run `ctest --test-dir build-release --output-on-failure` to repeat the complete native suite without rebuilding.

## Drawing storage

`live_stress` paints two 1000 by 1000 images into a 3840 by 2160 test destination. It samples both images and the space between them. A second renderer prints from the same decoded images while the display surface remains allocated. The table uses decimal bytes.

| Storage | Test allocation | Limit |
| --- | ---: | ---: |
| Decoded image pixels | 8,000,000 | 8,000,000 |
| Display strip | 1,044,480 | 1,048,576 |
| Total on screen | 9,044,480 | 9,048,576 |
| Additional print strip | 522,000 | 524,288 |
| Total while printing | 9,566,480 | 9,572,864 |

The display strip holds 68 rows at this width. Sentinel reuses it as it draws and discards hidden surfaces. The test harness supplies its own 33,177,600-byte destination bitmap. The table excludes that bitmap, decoder scratch space, downloads, markup, layout, fonts, JavaScript and Windows compositing. The limit applies separately to each page. Additional tabs can retain their own images and script heaps.

## Windows x64 results, 23 December 2026

All 12 native tests passed in both the release build and an independent build after the Reader test correction described below. The installed executable passed all seven desktop checks above, including 178 WebP checks. At 120 DPI, the 682 by 528 Reader window fit 12 controls without overlap at 200% zoom. The background tab suspended after 10,024 ms and resumed without reloading.

The executable measured here is 4,314,624 bytes. Its SHA-256 is `54873F80F433ECEA1F1B016AC635AAC72F185246D0DE2A9B0368AB7DA647C061`. Use `Get-FileHash .\SentinelBrowserLITE.exe` in the extracted folder to compare your copy. A new build can have a different hash.

### Desktop checks with a disposable profile

I opened `tests/fixtures/story.html` through the file picker and saved the Reader article. The 607-byte file kept both headings and omitted the script and button. Cancelling the Windows print dialog returned to Reader without submitting a job. F11 expanded the article to 1920 by 1080 pixels, and Escape restored the original window. The Bookmarks and History menus showed the same local test page. Cancelling **Clear recent pages** left both files intact.

The conversion dialog resized a 1500 by 918 screenshot to 1280 by 783. The WebP occupied 44,626 bytes and the original PNG remained unchanged at 43,154 bytes. Reducing pixel dimensions can save drawing memory even when the file on disk grows.

### Process memory and timing

Each cell is the median of three launches with separate profiles. The timer starts just after process launch and stops when the native window has the expected title. The HTTPS case also requires a matching history entry. The script waits another 750 ms before sampling memory. Each of the 12 samples showed one process, no children and no WebView2, CEF or Electron modules. All 12 windows closed cleanly.

| Page | Private memory (MiB) | Working set (MiB) | Window ready (ms) | Close (ms) |
| --- | ---: | ---: | ---: | ---: |
| New tab | 2.44 | 15.48 | 67 | 16 |
| Local article in Reader | 4.29 | 17.36 | 67 | 42 |
| Local HTTP page with JavaScript | 8.60 | 23.52 | 257 | 19 |
| Example Domain over HTTPS | 9.16 | 26.61 | 331 | 19 |

Separate HTTPS checks used a fresh profile for each page. The figures below are single private-memory samples taken at the time of each screenshot. Page content, system load and timing can all change the results.

| Page | Private memory (MiB) | Visible content and limitations |
| --- | ---: | --- |
| [Example Domain](https://example.com/) | 9.07 | The page displayed multilingual text and a link. |
| [Hacker News](https://news.ycombinator.com/) | 23.78 | Headlines and comment links were readable. The story column centered headlines away from the numbers. |
| [Wikipedia: Web browser](https://en.wikipedia.org/wiki/Web_browser) | 96.55 | The article, contents, links and an image appeared. Sentinel stopped scripts at the page limit. Some controls appeared empty. |
| [DuckDuckGo HTML](https://html.duckduckgo.com/html/?q=litehtml%20windows) | 25.38 | The search returned links, snippets and icons. Some result titles were clipped on the right. |

### Repeated use and cancellation

The desktop stress test warms up for five cycles, then compares three checkpoints with that baseline. The table shows the largest increase for each counter across those checkpoints. Private memory is rounded for display after the test checks the byte count. Each gallery adds two 1000 by 1000 images.

| Run | Private memory (MiB) | Handles | GDI objects | USER objects | Children |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ordinary cycles | +0.4 | +7 | +2 | +3 | 0 |
| 30 gallery cycles | +0.2 | 0 | 0 | 0 | 0 |
| 300 ordinary cycles | +0.6 | +4 | +2 | +3 | 0 |
| Allowed increase | +8 | +24 | +3 | +3 | 0 |

The 300-cycle run used 9.3, 9.2 and 9.2 MiB of private memory at cycles 100, 200 and 300. The USER count rose from 33 after warmup to 36, 35 and 35 at those checkpoints. The first count reached the allowed increase. The limits apply to these three checkpoints. After the last live tab closed, the window with one blank tab used 6.9 MiB and 37 USER objects. It loaded the test page again. These samples cannot rule out every leak.

In a separate check I sampled the same window with just one blank tab open. Each cycle loaded the local scripted page, entered and left Reader, opened a blank tab and closed the web tab. After five warmup cycles, the window used 6.8 MiB of private memory. After 10, 20 and 30 more cycles it used 6.5, 6.6 and 6.6 MiB. Handles stayed at 269. GDI objects rose from 29 to 31 and USER objects from 34 to 35 at the first checkpoint. Both counts then stayed level.

The native Reader test returned to its baseline count of live C++ bytes and allocations after 128 distinct pages and again after 504 reuse cycles. In the release build, Windows still reported 4,340 KiB more private memory and one additional GDI object after teardown. After 120 scripted page teardowns, the live-page test measured 660 KiB more private memory and unchanged GDI, USER and handle counts.

One earlier `reader_stress` run failed its 2 MiB growth check by 40 KiB. The test had used a single low reading of 13,516 KiB at batch 4 as its reference. Batch 5 reached 15,604 KiB, below both batches 2 and 3. Live C++ allocation and Windows object counts stayed flat. The cause of the change in Windows private memory is unknown.

The test now compares each of batches 5 through 12 against the fixed median of batches 2 through 4. The 2 MiB limit still applies to every later sample. The separate 8 MiB checks and the zero-growth checks on live C++ bytes and blocks remain in place. Across six repeats, the largest increase among 48 later samples was 1,172 KiB. A separate check confirmed that the test accepts exactly 2 MiB of growth and rejects one byte more. Only the measurement method changed. The browser executable stayed the same.

During the installed cancellation check, closing took 44 ms while waiting for headers and 16 ms while reading a stalled body. With four stalled image requests, the replacement page appeared in 48 ms and closing took 16 ms.

## What the tests exercise

- The native tests check article filtering, URL handling and persistence, styles, clipping and scrolling, form events, image decoding, domain rules, origin checks, timers, script deadlines, document limits, conversion and printing. The printing tests use in-memory GDI destinations. They do not exercise a physical printer or spooler.
- `reader_stress` counts live C++ allocations across 128 distinct pages while another styled document stays open. It also creates and reuses Readers over 504 cycles. It tests throwing allocations and nested document name scopes. `live_stress` tears down 120 scripted layouts with pending callbacks.
- `smoke` and `interaction` exercise tabs, local files, Reader round trips, popups, keyboard input and same-origin fetch. Local servers log requests before replying. The checks confirm that the GET and HEAD redirect destinations are reachable directly and receive no cross-origin fetch. Form submissions switch to GET on 303 and retain the body on same-origin 307 and 308.
- `interaction` checks that forms use the values and field names set by handlers, omit disabled fields and keep the original submitter. It checks typing and caret position while images, styles or scripts arrive. If a handler hits its time limit, Sentinel suppresses the pending click or submission. The test confirms that the next link still works.
- Relative fetches use the document URL at the time of the call. A history change between calls produced requests under `/old/` and `/new/`. With an explicit base, both went to `/assets/`. The native script test also distinguishes the filename `data.json` from the unsupported `data:` scheme.
- Navigation cases cover native anchors, script fragment changes, Back and Forward through history entries, URL replacement, reload and redirects. Direct and redirected links to `#caf%C3%A9+tea` reached the `café+tea` element. The address field and script retained the escaped fragment and the literal plus sign.
- `blocking` checks that a second host receives no blocked probes, that the site exception allows scripts, frames and HTML and CSS images, and that the exception survives a restart. The test also navigates directly to the listed host.
- `controls` checks for overlapping or off-window controls at narrow and normal sizes, tab overflow, Reader zoom, theme persistence, viewport events, redirected CSS, script-created images and image request counts. `lifecycle` checks hidden and resumed events, suspension, bookmarks and a visible Reader over a sleeping document.
- `cancellation` holds connections open during headers, the response body and four simultaneous image requests. It requires closing or displaying a replacement page within 1,500 ms. `export` checks the WebP file format, dimensions, transparency, Unicode paths, invalid input and overwrite refusal.

## Resource limits and compatibility

| Area | Behavior |
| --- | --- |
| HTML | Live input is limited to 3 MiB. The initial conversion bounds traversal at 30,000 nodes and depth 160. Main markup and appended frame text share 6 MiB. Reader input and output each have a 2 MiB limit. |
| Requests | Four workers share a 12 MiB response-body allowance per navigation. Each stylesheet or frame has a 512 KiB limit, each script or fetch 1 MiB, and each image 4 MiB. The initial 128 resource slots include inline scripts and duplicate references. Images discovered by layout use the slots left over. Scripted fetch has a separate pending-request limit. |
| Images | PNG, JPEG, BMP, the first frame of GIF or ICO, and static WebP can display. A decoded image fits a longest edge of at most 1024 pixels and the remaining image budget. Large or late images may lose detail or be omitted. |
| Scripts | A script-capable page gets a 12 MiB JavaScript heap limit, 512 KiB stack limit, a 120 ms interrupt deadline per host operation, up to 128 timers and 16 pending fetches. Static pages without runnable scripts or event attributes skip the script runtime. |
| Page layout | Script viewport sizes follow the renderer's client dimensions. Monitor DPI is reported separately. CSS pixel sizing and zoom are approximate. External stylesheets are supported; imports depend on styles already available to the page. |

Sentinel implements a limited DOM, classic scripts, ordinary links and URL-encoded forms. Frame support extracts article content from same-origin HTML. It lacks full embedded browsing contexts, module scripts, a complete CSS engine, SVG rendering, media playback, persistent web storage and a general download manager. Some interactive sites will not work. No test establishes universal compatibility or process isolation. Use a supported, sandboxed browser for sensitive activity.
