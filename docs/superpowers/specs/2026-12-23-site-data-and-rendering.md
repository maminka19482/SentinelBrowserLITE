# Site data and native rendering

Each HTTP or HTTPS origin gets its own cookies and persistent Web Storage in the chosen profile. A session storage area also belongs to one tab and expires with it. Bind these stores to the browser's committed document URL. A base element, redirects, another port, a sibling host and a page's scripts cannot choose a different store. Recheck each HTTP hop. Third-party subresources receive no credentials and cannot set cookies. This trades some compatibility with multi-host sign-in flows for the requested isolation. Keep data bounded, provide deletion and protect persistent values with the Windows user's data protection where possible.

Keep the Windows renderer. Render SVG as passive image data with the existing pixel budget. Exercise CSS improvements through page output and identify remaining engine gaps. Video should start only from a user gesture and use the same network policy as other resources. Prefer a native player owned by the active page, with bounded input and no unfiltered URL handoff. The target remains broad site compatibility. Document the exact working subset for each feature.

Use local test sites and temporary profiles. Preserve the previously verified release, avoid touching existing browser processes, and keep builds and integration within this checkout.

## Script and CSS compatibility follow-up

The live CSS3Test page must run its own scripts and show populated section results, counts and a score. Use the default URL and leave the workload and scoring logic intact. Keep diagnostic scripts, counters and increased limits out of Release. Separate the site's elapsed time from launch, networking, layout and paint measurements. Test scrolling in both directions and closing the window.

Support static same-origin module graphs within the existing transfer and concurrency limits. Keep 128 resource slots. A slot left after document parsing may cover two sequential sibling imports. A failed import must leave independent entries usable. Reject oversized dependency lists before scheduling part of the list. Check redirects, MIME types, deduplication, cycles, readiness order and cancellation.

Allow synchronous startup to yield to the window loop when it makes progress. Preserve the 12 MiB JavaScript heap, 512 KiB JavaScript stack, 120 ms cooperative deadline per slice and 4,096 jobs per operation. Cap startup at 32 slices. Publish only completed script updates. Preserve edits during startup and handle Stop, navigation and teardown while execution is suspended. Keep rendering within the existing image and drawing budgets, including nested opacity and printing.

Use the renderer's parser for CSS capability queries. Document the bounds on stylesheet inspection, inline custom properties and geometry. A recognized feature does not establish correct painting. Exercise HTML5Test, CSS3Test, BrowserBench, Speedometer 3.1 and the BrowserLeaks home page in the native Release browser with separate temporary profiles. Record unfinished tests and layout problems, and omit identifying data.
