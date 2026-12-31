# Sentinel Browser Lite

Sentinel is an experimental Windows x64 browser for reading articles, searching the web and using simple interactive pages. It draws web pages and local HTML with litehtml and Windows GDI. WinHTTP handles requests. QuickJS-NG runs classic scripts and a subset of JavaScript modules in the browser process. There is no WebView2 dependency.

**Use it for public, non-sensitive content.** The renderer and scripts share the application's process. Sentinel lacks a separate renderer sandbox. Complex applications, streaming sites and sign-ins that span several hosts can show incomplete layouts, missing controls or a blank page.

## Run on Windows

Extract the entire ZIP to a folder and open `SentinelBrowserLITE.exe`. Keep `hagezi-light.txt` next to the executable so the built-in domain filter has its rules. Keep the `licenses` folder with the distribution. The build targets 64-bit Windows 10 and 11 with per-monitor DPI support.

Type an address or search in the field and press Enter. Searches go to [DuckDuckGo HTML](https://html.duckduckgo.com/html/). Sentinel opens explicit web URLs as entered and uses HTTPS for bare domains. Localhost and loopback addresses default to HTTP. Use **Open HTML** for a local file.

PowerShell examples from the extracted folder:

```powershell
.\SentinelBrowserLITE.exe https://example.com/
.\SentinelBrowserLITE.exe "litehtml windows"
.\SentinelBrowserLITE.exe --reader "C:\Docs\article.html"
.\SentinelBrowserLITE.exe --profile .\test-profile https://example.com/
```

Put `--profile` first. Give simultaneous instances separate profile folders. Only one process can write persistent site data in a profile at a time. Sharing a folder also risks conflicting changes to history and bookmarks.

## Read, save and print

Press **F9** on a web page to extract readable text from the current document. Reader tries an article, then the main section, then the body. It keeps headings, paragraphs, lists, tables, code and links, and omits scripts, forms, site styles and images. It can show image descriptions. Press F9 again to return without reloading. If extraction fails, the web page remains open.

Local files open directly in Reader. Choose nonempty HTML up to 2 MiB. Local reading makes no network requests. Following an absolute HTTP or HTTPS link opens a web tab.

**Ctrl+S** saves the current main markup or the extracted article as HTML. The file can contain links, external references and form values. It does not bundle external resources or preserve every unsaved edit. Check the file before sharing it. **Ctrl+P** opens the Windows print dialog. Printing uses its own layout and stops after 400 sheets.

Sentinel reduces image dimensions during decoding when needed. To create a separate WebP file, choose **Menu > Convert PNG to WebP** or run:

```powershell
.\SentinelBrowserLITE.exe --webp "C:\Pictures\input.png" "C:\Pictures\small.webp" 1024
```

The optional last number limits the longest edge to 1 through 1536 pixels. The default is 1280. Sentinel preserves aspect ratio and transparency, leaves the source untouched and refuses to replace an existing output file. A WebP can take more disk space than the original PNG, even at smaller dimensions.

The converter accepts PNG input up to 16 MiB, 8192 pixels per axis and 24 million pixels in total. It returns exit code 0 for success and 2 for a rejected conversion.

## Interactive pages and video

Sentinel loads linked stylesheets and nested CSS imports. It can draw gradients, shadows, rounded backgrounds, group opacity and fixed headers. Static SVGs can appear inline, in images and in CSS backgrounds. SVGs with scripts, external references, text, animation or unsupported elements can be omitted.

Modules can import other JavaScript files from the same origin using relative paths or web URLs. Each page has 128 resource slots. Parsed scripts, module entries, stylesheets, images and frames take slots first, including duplicate references and inline scripts. Static imports then take one slot for at most two sequential imports from one file. A wide graph can therefore load well over 128 modules when the page itself leaves enough slots, but a graph that needs more slots, more than 256 distinct modules or more transfer allowance than remains will be rejected. Stylesheets and images discovered during layout also take slots. Dynamic `import()` is not followed. The [verification notes](docs/verification.md) describe the tested APIs and remaining layout gaps.

A page that builds a large DOM during startup can continue past the usual 120 ms operation limit in bounded slices. Sentinel returns to the window message loop between slices, so other tabs and window messages can run while the page finishes. Continuing depends on DOM progress. A script that only loops without changing the document still stops at the limit, and every page keeps its heap, markup, timer and job limits. Text typed while a page is starting is held and replayed before the finished page is published. Resize, visibility and location handlers are not dispatched during startup. Stopping or replacing the page cancels the suspended script and discards its partial result.

Scripts can ask the renderer about supported CSS. `CSS.supports()` covers a subset of declarations and selectors, inline style objects reject values the renderer parser does not accept, and a connected `<style>` element exposes bounded parsed rules through `sheet.cssRules` without fetching its imports. `getComputedStyle()` resolves `var()` in inline styles, including custom properties inherited from ancestors, with limits on depth, steps and expanded length. Invalid, cyclic and oversized substitutions read as empty. These reads do not apply stylesheet rules, so they are not a full cascade. `getBoundingClientRect()` uses the last completed layout. Performance marks and measures share a bounded list of 128 entries and navigation timing returns no entries.

Choose **Play video** with the mouse or focus it with Tab and press Enter. Sentinel then downloads a self-contained H.264 MP4 of up to 8 MiB, subject to the page's remaining transfer allowance. The Windows player provides play, pause, seek, mute and close controls. Switching tabs, entering Reader or leaving the page closes the player. Playback depends on the Windows media components and codecs available on the machine. Streaming, playlists, DRM and autoplay are unsupported.

## Tabs and shortcuts

One window can hold up to 256 tabs. Middle-click a tab to close it. The **All tabs** menu lists tabs that no longer fit. Closing the last tab closes the window. Hidden pages normally pause their timers after about ten seconds. A tab with an open dependent popup stays awake. Sleeping tabs retain their documents and decoded images so they can resume without another request.

| Keys | Action |
| --- | --- |
| Ctrl+L, Ctrl+K, Alt+D | Focus and select the address |
| Enter, Alt+Enter in the address field | Open here or in a new tab |
| Ctrl+T, Ctrl+Shift+T | Open a tab or reopen a closed web address |
| Ctrl+W, Ctrl+F4 | Close the active tab |
| Ctrl+Tab, Ctrl+Shift+Tab | Switch to the next or previous tab |
| Ctrl+1 through Ctrl+8, Ctrl+9 | Select a tab by position or jump to the last tab |
| Alt+Left, Alt+Right | Go back or forward |
| F5, Ctrl+R | Reload or stop a pending page load |
| F6, Tab, Shift+Tab | Switch between the address and page, or move focus forward or back |
| Ctrl+O, F9 | Open local HTML or toggle Reader |
| Ctrl+D, Ctrl+B, Ctrl+H | Toggle a bookmark, show bookmarks or show history |
| Ctrl+S, Ctrl+P | Save HTML or print |
| Ctrl+Plus, Ctrl+Minus, Ctrl+0 | Increase, decrease or reset zoom |
| Alt+F, F11 | Open the menu or toggle full screen |
| Esc | Leave full screen, cancel an address edit, stop loading, dismiss a notice or leave Reader |

Use Ctrl+wheel to zoom. Reader supports 50% to 250%. Web zoom adjusts the default font size from 25% to 500%, so pages with fixed sizes may scale unevenly. The theme menu changes Sentinel and Reader. Live pages keep their own colors.

## Blocking and profile data

The browser checks cross-host subresources against the bundled [HaGeZi Multi LIGHT list](https://github.com/hagezi/dns-blocklists/tree/3b5f11b75e8fc1be0acc5e8beb328332897f03a5) and any local additions. Listed domains include their subdomains. The filter leaves direct navigation and requests to the page's own host alone. It cannot hide in-page ads or catch every tracker. The distribution includes a fixed list with 103,021 entries and its GPLv3 license. It does not update automatically. If the file is missing, only local additions apply.

If a page breaks, choose **Menu > Allow ads and trackers on this site**. Sentinel saves the exception for that host and reloads the URL. The same menu can re-enable blocking.

The default folder is `%LOCALAPPDATA%\SentinelBrowserLITE`. The following profile files are plain text:

| File | Contents |
| --- | --- |
| `history.txt`, `bookmarks.txt` | Up to 200 URLs and titles in each file. URLs can include search terms and query parameters. |
| `theme.txt` | The selected light or dark theme. |
| `allow-sites.txt` | Site exceptions saved through the menu. |
| `block-domains.txt` | Optional extra domains, one ASCII hostname per line. Lines starting with `#` are comments. Restart after editing. |

**Menu > Clear recent pages** clears history and the in-memory list of closed addresses after confirmation. Bookmarks, filter preferences and site data remain.

Sentinel keeps cookies and Web Storage separate for each origin. An origin consists of the scheme, host and effective port. For example, `https://example.com` and `https://example.com:8443` have separate stores. Third-party subresources cannot send or set cookies. Requests use Windows certificate checks with automatic authentication disabled. Sites still receive requests, including search terms sent to the search provider.

- Persistent cookies and `localStorage` survive a restart. Sentinel protects `site-data.bin` with Windows Data Protection for your user account. Programs running as the same user may still read the data.
- Session cookies last until the browser exits. `sessionStorage` belongs to one tab and origin, survives reloads and ends when the tab closes.
- To remove both kinds of cookies and storage, open the site, choose **Menu > Clear site data**, check the origin and confirm. This clears that origin across the open tabs in this window. Reload to see the change. An open site can write data again.

## Build from source

Install the x64 Visual Studio C++ tools with a Windows SDK, CMake 3.24 or later and Ninja. The first configuration needs network access to obtain the pinned and hash-checked dependencies. In PowerShell at the source root:

```powershell
.\build.cmd
cmake --install build-release --prefix build-release\portable
.\build-release\portable\SentinelBrowserLITE.exe
```

`build.cmd` selects the x64 developer environment, builds Release with six parallel jobs and runs CTest. Set `SBL_BUILD_DIR` to choose another build folder. Passing a target such as `page_test` builds that target and skips CTest. The [verification notes](docs/verification.md) cover desktop checks, memory measurements, resource limits and known gaps.
