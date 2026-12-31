# Security

Sentinel Browser Lite is experimental. There is no stable release with a
security support commitment. Reports should reproduce on the current `main`
branch; include the commit or preview tag you tested.

## Current boundaries

- The interface, renderer, JavaScript engine, image decoders and network workers
  run in one process. There is no product OS sandbox, AppContainer or site
  isolation. A native memory-safety bug may affect the whole process.
- JavaScript has per-page heap, stack and cooperative execution limits. These
  constrain resource use; they do not provide process isolation.
- Content Security Policy is not enforced. The current browser does not provide
  the full origin, frame and permissions model of a mature browser.
- Persistent cookies and `localStorage` use Windows DPAPI for the current user.
  Other programs running as that user are outside this protection. History and
  bookmarks are plain text.
- Preview binaries are unsigned. There is no automatic security update service.

Use a maintained browser with a sandbox for accounts and sensitive browsing.
[Compatibility](docs/compatibility.md) records related feature limitations.

## Report a vulnerability

Use [GitHub private vulnerability reporting](https://github.com/maminka19482/SentinelBrowserLITE/security/advisories/new).
Include the affected revision, Windows version, a small reproduction, and the
observed impact. Use synthetic data and avoid attaching a real browsing profile.
Keep undisclosed exploit details out of public issues and pull requests.

These known architectural gaps are already public. New crashes, data leaks or
bypasses still deserve a report; a missing sandbox does not make them irrelevant.
