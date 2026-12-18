# BookOrbit cover library

This describes the library as implemented in
`src/activities/browser/BookOrbitLibraryView.cpp` (rendering, browse input, cover work),
`BookOrbitLibraryLayout.h` (geometry) and `BookOrbitLibraryPhase2.cpp` (tools, dashboard).
The layout and controls described here have not had visual or hardware acceptance yet. Simulator
screenshots and the geometry gate show that the firmware draws them; they do not show that the
layout is approved.

The library enters directly into the title-sorted server catalog. All means all online
catalog books in the current scope, including downloaded ones. Downloaded is an explicit
tools action and uses this account's local index. Each grid/title row identifies local or
online availability; Reading cards say whether the book can be read offline. Confirm opens
detail, where another Confirm explicitly downloads the displayed EPUB and size, or opens
the indexed local file. Reading never depends on a cover request.

## Composition on the two supported portraits

`bookorbit_library_layout::forScreenWidth()` derives every horizontal value from the
screen width, clamped to 480..528. Vertical bands are fixed and end inside 792 px, so both
heights share them; the X4 Classic's 800 px portrait keeps 8 px more bottom margin. Wider
screens are capped at 528 and stay left-aligned. `test/bookorbit_library_layout` checks
every width from 480 to 528 and the vertical stacking.

| Band (top y) | Contents |
| --- | --- |
| Header, y12 / y14 / y44 | heading (my library, the downloaded view, or the last segment of a scoped location), 28 px bold; battery icon right-aligned at the content edge with its percentage to its left; book count right-aligned in 160 px under it |
| Status tabs, y66, 36 high | All / Reading / Unread / Finished; the active one filled, the others framed; tab focus is a 2 px ring 4 px outside the tab. No tab is active in 已下載 |
| Tools rail, y110, 32 high | the active sort and view (covers, list or cards; in 已下載 the local sort and any local search) on the left; the 88 px Tools button on the right, 2 px frame, filled and ringed when focused |
| Rule, y150 | full content width |
| Books, y156..708 | covers grid (3 rows, pitch 184, cells 176 high), six title rows (pitch 92, 88 high) or two Reading cards (pitch 276, 262 high) |
| Empty state, y300 | centered message, plus "change the filter" when a status/search filter is set |
| Footer, y714 / y738 / y746 / y770 | notice (offline, list notice, or the local-book count outside 已下載; may be empty in 已下載) and the exact range `a-b / total`; rule; four front-button labels in equal cells, separated by short rules (a label is blank when its button does nothing, e.g. Confirm on an empty list); one extra key line |

| Width-dependent value | X3 (528 x 792) | X4 Classic (480 x 800) |
| --- | --- | --- |
| Content right edge / width | 508 / 488 | 460 / 440 |
| Heading width | 388 | 340 |
| Tab width / pitch | 116 / 124 | 104 / 112 |
| Tools button x / rail text width | 420 / 388 | 372 / 340 |
| Grid cell width / pitch / text width | 238 / 250 / 120 | 214 / 226 / 96 |
| Title row text / author / availability-status | 408 / 224 / 172 | 360 / 198 / 150 |
| Reading card text width | 324 | 276 |
| Notice width / button-label cell | 344 / 122 | 296 / 110 |

Inside a slot, relative to the slot's top-left:

| Surface | Cover | Text |
| --- | --- | --- |
| Covers grid | 90 x 134 at (+8, +21) | x+108: title up to 3 lines (22 px, 26 advance) from y+14, one author line below it, availability y+124, status y+143, a 5 px progress bar at y+163 when there is progress |
| Title rows | 52 x 78 at (+8, +5) | x+72: title up to 2 lines (21 px, 25 advance) from y+8; at y+62 the author on the left and availability · status right-aligned on the right; unselected rows are divided by a rule under the text column |
| Reading cards | 112 x 166 at (+16, +48) | x+148: title up to 2 lines (26 px, 31 advance) from y+28, author, availability y+150, a 9 px progress bar at y+182, status y+202 |

Selection is a closed outline around the slot: 4 px in the grid and on Reading cards
(unselected cards keep a 1 px frame), 3 px on title rows. It is never Journal crop
brackets or an inverted row. While tabs or Tools have focus no book is outlined. No
empty book cells are fabricated. Reading uses two cards when the cover view is active and six
rows in the title view. Other status tabs and 已下載 use the six-cell grid or six rows,
including when 已下載 is entered from Reading.

Unread is the default and stays unlabeled; the status line shows the reading state and
its progress percentage (not on Finished books or the Finished tab). Availability says
downloaded, online, or catalog-only (僅有書目, from the offline snapshot); in 已下載, where
every book is local, only a missing file is labeled. While selecting books, a mark box
precedes the status line.

Every string on the screen is collected first and its glyphs are prewarmed from the SD font
in one batch (`prewarmTextRuns`) before anything is drawn. The packaged Chinese UI shares
one resident 14pt SD fallback that `drawTextSized` scales without allocating a second font
or bitmap; measurement and wrapping use the same font and scale as rendering, and the last
allowed line ends in "...".

## Controls

All actions are reachable with physical buttons. The front arrows select; the side
Up/Down buttons move one visible screen. The footer's four labels follow the current
button mapping (`mapLabels`) and change with focus.

| Focus | Front Left / Right | Confirm (short) | Confirm held ≥ 600 ms, released | Back |
| --- | --- | --- | --- | --- |
| Books | previous / next book; Left on the first book focuses the Tools button | detail (or mark the book while selecting) | tools; the book under it is never opened or marked | ends selection mode first; otherwise one level up, and at the level the library opened on it leaves (Home's 書庫 tile, or Settings when entered from there) |
| Tools button | Left: Finished tab; Right: back to the books | tools | tools | back to the books |
| Status tabs | Left walks Finished → … → All and stops there; Right walks back through Tools to the books | apply that status in the current scope/sort/search and return straight to the books | same as short | back to the books, without applying the tab |
| Tools list | move through actions | run the action | | back to the browse screen |
| Detail | move through open/download/status/rating actions | explicit action | | the same selected book and query |

Confirm on the books is decided on release, so a long hold never also opens the book. A
Confirm or Back still held from the previous activity is ignored. Only the first book of
the list leads Left to the Tools button; on later screens Left on a screen's first book
selects the previous book. Right from the tabs/Tools lands on the first book of the visible
screen. A side button pressed while a tab or Tools has focus returns focus to the books and
pages. At the list's first or last screen it only moves focus back.

Tools keeps the original order: view switch, scoped search, sort/status options, 已下載,
locations (author/series/categories), parent location, Retry, Exit. Phase 2 entries follow:
select books, download selected, clear selection, 下載此清單 (named scopes and searches only),
resume/retry/discard the bulk job, 閱讀動態 (dashboard), snapshot refresh, and in 已下載
the index rebuild.

The tabs are always visible directly above the books; categories do not replace them.
Side buttons move one visible screen, including the final partial server page, and keep
the current selection when a load fails. The server pages at 20 books and facets at 60,
so a 20-book batch has screens of 6/6/6/2. The explicit parent action and a short Back
restore the previous location, query and page. Exit returns to the caller or Home. View
changes and detail returns keep the selected book, sort, status, search, scope and server
page.

## Idle timing and redraws

Browsing never waits for optional work:

- Optional cover work starts only after 350 ms with no key edge and while no
  navigation key is held. It does at most one network request or one EPUB
  parse/decode per loop turn, and only for the visible screen.
- Every key edge resets the idle timer. A key edge during a cover transfer aborts it
  through the transport's abort callback, and the edge is handled in the same turn. The
  interrupted cover is not counted as a failure and is attempted again on the next idle
  stretch, so the same thumbnail can be requested more than once.
- Covers are repainted in batches. Covers that arrive during one idle stretch are shown
  with one repaint once the visible screen has nothing left to try, or 1.2 s after the
  first arrival on a slow link. Any navigation redraw also shows every cover that has
  arrived.
- Cover validity for the visible screen is memoized: one complete-row check per visible
  book, reset when the rows or the screen change. A selection move does not re-read every
  cached BMP.
- A tab that is already shown redraws without a request. Moving focus Left on All, or
  using a side button at a list edge without focus to clear, draws nothing.

## Dashboard

The dashboard (閱讀動態) is never refreshed while browsing, idle or not. Only opening its
tool refreshes it, and only when the cached rows are older than 15 minutes or came from a
failed sign-in. The refresh is one widgets request plus bounded single-section requests
(up next in series, recently added, want to read). It stops at once, keeping the old rows,
when a poll sees a new press of Back, Confirm, Left, Right, Up or Down whose key is still
down. A release never stops it, so the release of the Confirm that opened the tool does
not cancel it. A tap pressed and released entirely between two polls can be missed. A
Confirm press that stopped the refresh is not also taken as a row choice. Offline, or on
failure, the cached rows are shown, or this device's local reading totals when nothing is
cached. The Journal Home draws its shelf and summary from the same cache and sends no
request of its own.

## Real cover contract and bounds

Server contract was inspected in `koreader-catalog.controller.ts` /
`koreader-catalog.service.ts` and `packages/types/src/koreader.ts` from the previously
pinned BookOrbit source reference. Summary `hasCover` advertises optional media.
`GET /api/v1/koreader/plugin/catalog/books/:bookId/thumbnail` checks access and streams
the stored thumbnail; it supports ETag but no width/height/format query. The client
also verified `metadata/lib/cover.ts` and `common/book-cover-storage.ts` at the same
server commit: generated `thumbnail.jpg` fits inside 400 x 600, without enlargement.
Stock BookOrbit 3.11.0 thumbnails are progressive 8-bit JPEGs (for example 400 x 600,
128,525 bytes), which commonly exceed 96 KiB.

Every device requests the same stock endpoint with no query and no server change. The
device policy (`device_target::supportsStockBookOrbitThumbnails()`, passed by the browser
to the cover cache) only bounds the local input: the X3 and the X4 Classic stream at most
256 KiB to the SD scratch file and admit progressive JPEG; the combined X4 build keeps the
96 KiB ceiling and baseline-only JPEG. The BMP cache key and 112 x 166 target are
unchanged; the browser scales each BMP to fit its slot's cover box.
The client
constructs this endpoint from a numeric ID (at most 20 digits), never from the supplied
`thumbnailUrl`. It uses the existing configured BookOrbit base, credentials, TLS heap
gate and transport. A redirect is not followed by this request method. No third-party
cover service is contacted and no new certificate/auth/provider policy is installed.

Only the current screen's six (or two) covers are attempted, on the idle schedule above.
Books without an advertised cover, and books whose cached BMP is already valid, cost no
request. A failure is attempted once per loaded server page; Retry/refresh can reload that
page. A cover interrupted by a key press is not a failure and is tried again on the next
idle stretch. Each request has a 3-second transport timeout and streams at most 96 KiB
(256 KiB on X3 and X4 Classic) to a single scratch file, never buffering the body in RAM. Any
failure, overflow, empty/truncated body or cancel removes the scratch file, and the
connection is ended even if opening the scratch file fails. The TLS connection is
released before decoding. No full-size cover is kept and library media is never touched.

Supported stored images: baseline 8-bit JPEG and noninterlaced 8-bit PNG, source at most
512 x 768; on X3 and X4 Classic also progressive 8-bit JPEG within the same dimensions,
which must end in EOI so a cut-off file is not accepted. JPEGDEC decodes progressive at
1/8 scale from the DC scan, so its buffers shrink. The header check is bounded (at most
512 single-byte reads and 128 markers; APP segments are skipped by seek), so malformed
marker fill cannot stall browsing. Unsupported/oversized/corrupt images are not cached;
the slot shows the first-character placeholder and the title and author beside it.
The firmware's existing converters resize to at most 112 x 166 with preserved aspect
ratio, producing a one-bit BMP of at most 3,000 bytes. No source image or whole page
bitmap is allocated. JPEG MCU scratch is bounded by 16 source rows (at most 8 KiB);
PNG row buffers are at most about 2 KiB each plus the existing streaming inflater.
Actual free heap and network timing on physical hardware remain hardware acceptance.

Cache: `/.crosspoint/bookorbit/lib_<owner-key>/covers/<numeric-id>.bmp`, at most 48
live thumbnails per owner. One raw scratch and one converted temp are written at a
time. Startup recovers app-owned temp/backup transactions with a bounded directory
scan; unresolved storage state disables optional media. New conversions must pass
closed-file BMP header, dimensions and complete-row readback before atomic
temp/backup promotion. Offline reads reuse validated BMPs without networking.
Cache pressure evicts only numeric BMPs in this dedicated owner directory and protects the current visible books.
Existing downloaded EPUBs, metadata/progress/bookmarks and other caches are untouched.
Thumbnail freshness is cache-until-eviction; ETag revalidation is not implemented.

## Local EPUB covers (Home, Journal, Downloaded)

A downloaded book is an EPUB on the card, so its own cover is used whenever no catalog BMP
is available (never fetched, none on the server, offline). `util/CoverThumb.h` is shared
by the Journal/BookOrbit Home, the legacy Home and both BookOrbit lists:

- Metadata comes from `book.bin` when it exists, else an OPF-only parse of the EPUB
  (`Epub::loadMetadataOnly()`, as CrossPoint 2.1.0's `generateThumbBmpFromSource()`); a
  full cache build (spine + TOC) never happens on these passes. The EPUB file is checked
  on the card first; nothing is called for a missing or non-EPUB path.
- An existing thumbnail costs one header read. A complete BMP is drawn; Epub's empty
  "no cover image" marker is kept (no re-extraction every visit); a file whose header
  does not parse, whose rows run past EOF (torn write) or that does not fit its box is
  removed and rebuilt. Exact-box thumbnails (`thumb_WxH`, letterboxed) must fit on both
  axes; cover-cropped ones (`thumb_H`, JPEG/PNG/XTC scaled by the larger fit factor) fill
  the 0.6:1 box on one axis and may overflow the other, either way (a 1080x1920 cover at
  H 400 is 240 x 426), up to 8x its box side. A failed decode leaves nothing and is retried
  on a later visit.
- Home: after the first paint, one slot per pass, once per slot per visit, no network.
  The thumbnail template is derived from the book path in memory (a stored template
  from older firmware can be stale); Home writes no store. A slot with no usable local
  art -- including an online dashboard pick -- shows this account's already-cached
  catalog BMP through a read-only lookup (`BookOrbitCoverCache::cachedPath()`: owner-
  scoped directory, complete-row check, no scan, recovery, download or write).
- Lists: the catalog BMP stays first; a downloaded row without one gets its EPUB's
  112 x 166 thumbnail after the same 350 ms idle gate, at most one parse/decode per loop
  pass, also offline, and is shown in the same batched repaint as fetched covers. Per-row
  state resets whenever the rows change. A cover that cannot be drawn falls back to a
  plain framed block with the title's first character, never a second copy of the title.
- Progressive JPEG covers decode on JPEGDEC's 1/8 grid, so with an output box the source
  may be up to 4096 x 6144 (`JpegSourceLimits.h`); baseline and full-size decodes keep
  the 2048 x 3072 cap.

Host coverage: `test/cover_thumbs` (production policy headers and wiring). Cover
appearance and timing on hardware remain visual acceptance.

Catalog cache version 3 adds the `hasCover` bit and still reads versions 1 and 2;
old caches simply have no newly advertised covers. Existing cached BMPs can render
regardless of that hint. No account/cache/data migration is destructive.

## Half-star rating

Detail and the rating picker use exact half steps (stored as integer halves, never floats):
No rating, 0.5/5, 1/5 ... 4.5/5, 5/5, eleven rows that page on the small X3 list with the
current value marked. Detail reads an odd half step from BookOrbit's `ratingExact` first
(its `rating` stays the whole-star integer for older clients), else a legal `rating`,
including a fractional one. Null/absent is unrated and an explicit 0 stays a distinct legacy
0; malformed values read as unrated. The PUT sends whole steps as integers and half steps
as `x.5`; only a legal echo, or an explicit `"rating":null`, is adopted, so a failed write or
a missing/illegal echo never changes the displayed rating. Stock BookOrbit 3.11.0 returns
only an integer `rating` on this GET and no `ratingExact`, so after a reload from stock a
half step is not shown; fractional values are parsed only when a server sends them.
Reading position code is unchanged.

## Acceptance

Run `uv run --with pillow python scripts/sim_bookorbit_library_smoke.py --no-build`
with `CROSSFADE_SIM_ZH_TW_FONTS` pointing at packaged fonts (`--only a,b` runs named
flows). This exercises the real firmware via the fixture-only bridge, never a live
BookOrbit service. It covers the three compositions, 0/1/6/7 books, long CJK/Latin
titles, tab/tools/side-page focus, status transitions, numeric series, all 60 facets,
drill/detail/page Retry, download/rating, missing/error/unsupported/bounded covers and
offline reuse, plus these regressions for the controls and timing above:

- `idle-redraw`, `idle-redraw-320ms`: six real-cover books, cold, fast and with 320 ms per
  response; between entering the library and a short Back to Home, no dashboard, detail or
  download request, each visible thumbnail fetched once and cached, and a bounded number of
  `displayBuffer` frames.
- `burst-320ms`: three Right presses 320 ms apart while 320 ms responses are in flight;
  the fourth title-sorted book stays focused and the one Confirm opens exactly it.
- `long-confirm`, `rail-tabs-back`, `search-back-up`, `p2-dashboard-idle`: long Confirm
  never activates a book, Back from the rail or a tab returns to the books, short Back
  goes up and then Home, and idle browsing never touches the dashboard.
- `search-cancel`: Back on the search keyboard only closes it. The keyboard is entered and
  exited once inside one library visit, nothing is searched, the same books return with
  the first cover focused, Home is not entered, and the next Confirm opens that first book.

`sim_bookorbit_library_geometry.py` measures actual pixels of both portraits (528 x 792
and 480 x 800) against `BookOrbitLibraryLayout.h`: the rules at y150 and y738, the tabs and
Tools button, framed thumbnails, titles and metadata in their own columns, a unique focus
outline, partly filled progress bars and no fabricated empty slots. Screenshots of the
earlier layout fail it.

The prior successful PUT + offline GET regression remains exact: author-sorted Reading
book208 is marked Finished, an old cached page is loaded after transport failure, and
Confirm must open remaining book224. Page commits only succeed after successful loads.
BookOrbit-only product routing and sleep-only sync remain unchanged.

Free heap, e-ink refresh behaviour, button feel and network timing on physical X3 and X4
Classic hardware are not covered by the simulator and remain hardware acceptance items.
