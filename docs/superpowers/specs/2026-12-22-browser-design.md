# Sentinel Browser Lite: native Windows design

This specification reflects the decision to use a native rendering path for every page. The neighboring litehtml demo remains a separate project. The application must build and run without a WebView2 SDK, runtime or helper process. Site compatibility is a goal to test with actual content, including scripts and forms. Unsupported browser APIs and resource limits must be documented.

## Ownership and lifetime

The Win32 thread owns windows, tabs, JavaScript and layout. Each live page owns its document, image and stylesheet maps, a renderer and an optional script runtime. The renderer releases its document before releasing the page's names or resources. Printing holds a shared reference to the live page across the native dialog and reuses its images. Reader extracts a separate text document from existing markup and releases the hidden drawing surface. A local Reader needs no loader or script engine.

Four workers handle transport, parsing and decoding. Each navigation owns a stop source and byte counters. Results return to the UI through a bounded queue and carry the tab ID and navigation token. A replacement load cancels the old token. The worker closes its request handle and retains callback state and buffers through the closing notification. Late results cannot be applied to a different navigation.

`src/page_names.cpp` replaces the pinned litehtml string table implementation for this build. Standard names remain shared. Each document owns its dynamic names, and nested calls restore the previous name scope. Recheck identifier ordering and the stress tests when changing the dependency pin.

## Page behavior

- Parse HTML with Gumbo. Discover classic scripts in document order, linked stylesheets, images and frames. Avoid a second DOM for static pages with no executable code or event attributes.
- Resolve image references against the document base or the final stylesheet URL. Deduplicate resolved requests, including failed or blocked images. Use the same loader, filter and byte limits for images discovered during layout, on resize or after script changes.
- Apply host and redirect rules before each network hop. Keep Windows certificate verification enabled. Restrict scripted fetches to the page's origin. Do not expose a filesystem or command interface to scripts.
- Pass page client dimensions to JavaScript before startup. Post size changes after layout because a handler can navigate. Report monitor DPI separately. Preserve native edits newer than the last script snapshot, apply explicit control changes promptly and combine other pending layout updates.
- Use native controls for the address and toolbar, a page window for layout and native menus for actions and dropdowns. Keep navigation, bookmarks, keyboard access, Reader, zoom, theme, HTML saving, printing and PNG conversion available in one window.

## Drawing and memory

Target fewer than 10,000,000 bytes of retained drawing pixels per page, with a maximum of 20,000,000 bytes. Allow 8,000,000 decoded image bytes, one reusable 1 MiB display strip and a separate 512 KiB print strip. This yields a combined ceiling of 9,572,864 bytes. Decode smaller images directly and encode WebP only on explicit export. This avoids conversion work during browsing.

Measure process private bytes and working set independently. Layout, JavaScript, pending downloads, decoder scratch space, system objects and other tabs consume additional memory. Test repeated creation and teardown, distinct document names, cancellation, late results and reuse of a surviving tab. Record both live allocations and operating-system counters.

## Interface

The compact native layout keeps page content central. The tab row selects documents and the address row navigates within one. A new tab centers the address field, with room below for bookmarks, history and local reading. Segoe UI keeps Windows controls legible across DPI settings. Georgia and a limited line length distinguish Reader text from controls. Teal highlights links, focus and the selected tab. System glyphs mark common navigation actions. Stable spacing and hover feedback keep frequent operations predictable without animation.

See [verification](../../verification.md) for limits, measurements and test commands.
