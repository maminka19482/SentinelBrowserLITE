# Using Sentinel Browser Lite

Extract the complete portable package and start `SentinelBrowserLITE.exe`.
Keep `hagezi-light.txt` beside it. Type an address or search and press Enter.
Bare domains use HTTPS; localhost and loopback addresses default to HTTP.
Searches go to DuckDuckGo HTML. Local files open through **Open HTML** in Reader.

## Shortcuts

| Keys | Action |
| --- | --- |
| Ctrl+L, Ctrl+K, Alt+D | Focus and select the address |
| Enter, Alt+Enter in the address | Open here or in a new tab |
| Ctrl+T, Ctrl+Shift+T | New tab or reopen a closed web address |
| Ctrl+W, Ctrl+F4 | Close the active tab |
| Ctrl+Tab, Ctrl+Shift+Tab | Switch tabs |
| Ctrl+1 through Ctrl+8, Ctrl+9 | Select a tab or jump to the last |
| Alt+Left, Alt+Right | Back or forward |
| F5, Ctrl+R | Reload or stop a pending load |
| F6, Tab, Shift+Tab | Move between the address and page, or move focus |
| Ctrl+O, F9 | Open HTML or toggle Reader |
| Ctrl+D, Ctrl+B, Ctrl+H | Toggle bookmark, show bookmarks or history |
| Ctrl+S, Ctrl+P | Save HTML or print |
| Ctrl+Plus, Ctrl+Minus, Ctrl+0 | Increase, decrease or reset zoom |
| Alt+F, F11 | Menu or full screen |
| Esc | Leave full screen, cancel an address edit, stop loading, dismiss a notice or leave Reader |

Ctrl+wheel also changes zoom. Reader supports 50% to 250%; live page zoom changes
the default font size from 25% to 500%, so fixed-size content may scale unevenly.
Middle-click closes a tab. **All tabs** lists tabs that no longer fit.
Closing the last tab closes the window.

## Reader, files and media

**F9** extracts an article, main section or body from the current document.
Reader keeps text, headings, lists, tables, code and links, and removes site
scripts, forms, styles and images. Press F9 again to return. Local HTML input
must be nonempty and at most 2 MiB; local reading makes no network requests.
Following an absolute web link opens a web tab.

**Ctrl+S** saves current main markup or the extracted article as HTML. It does
not bundle all external resources or preserve every unsaved edit. Saved HTML
can contain links, references and form values; inspect it before sharing.
**Ctrl+P** opens the Windows print dialog. Printing stops after 400 sheets.

The **Play video** control downloads a supported self-contained H.264 MP4 after
activation. The player supplies play, pause, seek, mute and close controls.
Switching tabs, entering Reader or navigating away closes it. Streaming and DRM
are unsupported. Codec availability depends on Windows.

To convert a PNG to a separate WebP, use the menu or:

```powershell
.\SentinelBrowserLITE.exe --webp "C:\Pictures\input.png" "C:\Pictures\output.webp" 1024
```

The last number optionally limits the longest edge to 1-1536 pixels; the default
is 1280. The converter preserves aspect ratio and transparency and refuses to
overwrite an existing output. It accepts PNGs up to 16 MiB, 8192 pixels per axis
and 24 million pixels. Exit code 0 means success; 2 means a rejected conversion.

## Profiles and site data

The default profile is `%LOCALAPPDATA%\SentinelBrowserLITE`. To use another:

```powershell
.\SentinelBrowserLITE.exe --profile .\test-profile https://example.com/
```

Put `--profile` first. Give simultaneous instances separate profiles. Only one
process can write persistent site data in a profile at a time, and sharing a
folder can conflict with history or bookmark writes.

| File | Contents |
| --- | --- |
| `history.txt`, `bookmarks.txt` | URLs and titles, up to 200 each; plain text |
| `theme.txt` | Light or dark theme |
| `allow-sites.txt` | Filter exceptions saved through the menu |
| `block-domains.txt` | Optional extra ASCII hostnames, one per line; `#` starts a comment |
| `site-data.bin` | Persistent cookies and localStorage, protected with Windows DPAPI |

Storage is separated by scheme, host and effective port. Cookies follow host,
parent-domain and path scope, and are shared across ports. Secure cookies require
HTTPS. A fixed Public Suffix List prevents cookies on shared suffixes.
Session cookies end on exit. SessionStorage belongs to one tab and origin,
survives reloads and ends when the tab closes. DPAPI does not protect data from
other programs running as the same Windows user.

**Menu > Clear site data** clears cookies available to the displayed host
(including shared parent-domain cookies) and the displayed origin's storage
across the open tabs in that window after confirmation. Reload to see the
change; a site can write data again. **Clear recent pages** clears history and
the closed-address list, leaving bookmarks and site data alone.

## Domain filtering

The browser checks cross-host subresources against the bundled HaGeZi Multi
LIGHT snapshot and local additions. A listed domain includes its subdomains.
Direct navigation and requests to the page's own host are allowed. The filter
does not hide in-page ads or stop every tracker. Its fixed snapshot does not
update automatically. If the file is missing, only local additions apply.

Use **Menu > Allow ads and trackers on this site** to save an exception and
reload. The same menu can re-enable filtering. Restart after editing
`block-domains.txt` manually.
