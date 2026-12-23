# BookOrbit: when positions differ

Settings > System > BookOrbit Sync has two rows, saved on the device
(`crossfade-settings.json`, keys `bookOrbitWhenAhead` and `bookOrbitWhenBehind`):

| Row | Choices (Confirm steps through them) | Default |
|---|---|---|
| BookOrbit further ahead | Jump / Ask each time / Stay here | Jump |
| BookOrbit further behind | Jump / Ask each time / Stay here | Stay here |

A settings file without these keys, or with an invalid value, reads as the defaults.
zh-TW labels: 雲端讀得更遠時 / 雲端進度落後時; 跳轉 / 每次詢問 / 留在這裡. The list shows the
short "Jump" (跳轉) so it fits the value column; the question on screen offers "Jump to BookOrbit"
(跳到 BookOrbit 的位置). Both rows are about the place in the book, never the time: they apply only to
a BookOrbit event that is already newer than this device's (雲端較新紀錄讀得更遠 / 雲端較新紀錄進度落後).
Earlier builds labelled the rows BookOrbit 進度較前 / 較後, which reads as "earlier / later", so a reader
could have set Stay for the case that should follow BookOrbit.

## When a setting is used

Only when BookOrbit holds a **newer** reading event for the open book than this device
(the existing origin-time rules decide that, unchanged) and that event is at **another place**.
"Ahead" and "behind" are measured in this device's own layout: the chapter first, then the page
within the chapter once it is laid out. When the saved page count differs from the finished
layout (a count estimated while the chapter was still being laid out, or an older layout), the
local page is placed through the page start the reader recorded for that very event
(`page_start.bin`, layout-independent); only without one are the chapter fractions compared.
Percentages and times never decide the direction.

Not affected, as before:

- This device has no position for the book: BookOrbit's position is simply resumed.
- The local position is another known account's reading event (account switched on this
  device): it is held for that account and the configured account's position is applied, as
  before. Another account's place never keeps out or asks about this account's position.
- A BookOrbit web reset: always applied.
- The same event (equal time), our own push echoed back, the same page: the existing echo, tie
  and same-page rules apply.
- An older BookOrbit record: never pulled; a newer local event is pushed as before.
- Reading stats and bookmarks sync on every trigger regardless.

The 3.11.0 wire format is unchanged: no new request, field or endpoint.

## What each choice does

- **Jump**: the position is applied (progress.bin takes BookOrbit's event and time).
- **Stay here**: nothing changes on this device and nothing is uploaded for it. The event is
  remembered as kept (`bosync_kept_<account>_<document>.json` in the book cache), so later
  syncs neither stage it again nor push the older local event over it. The book's sync state
  shows "needs attention".
- **Ask each time**: nothing changes until the reader answers. When the book is on screen the
  reader shows "BookOrbit's newer place is further ahead/behind" with both places (percentage, with as many
  decimals as it takes to tell them apart in a long book, and chapter); Up/Down (or Left/Right)
  moves, Confirm chooses, "Stay here" is preselected. The question closes only once the button
  is released, so the answering press never opens the reader menu or closes the book.
  - Jump to BookOrbit: applied (after laying out its chapter when needed).
  - Stay here: kept, as above.
  - Back: no answer. Nothing changes and BookOrbit's position stays staged; the next open asks
    again. The reader asks at most once per open.
  - A page turned before the question appears or is answered is a newer local event: the
    question is withdrawn (an answer then changes nothing) and the page is pushed normally.

## Triggers

| Trigger | Jump | Stay | Ask |
|---|---|---|---|
| Opening a book (foreground, before the reader) | applied | kept | asked in the reader |
| Close, sleep, timer wake, boot resume | applied | kept | held, no UI; asked at the next open |
| Manual "Sync now" | applied | asked on the sync screen (see below) | asked on the sync screen |

No prompt is ever shown on close, sleep or timer wakes.

### Stay on a manual "Sync now"

The reader opened the sync screen to sync, so a Stay setting is put to them as the same question
instead of being kept without a word. It adds one line, "Set to Stay here; you can jump this time"
(設定是留在這裡，這次可選跳轉). "Stay here" is preselected.

- Jump to BookOrbit: applied through the same staged handoff, validation and account checks as
  any apply (after laying out its chapter when needed). The setting is not changed.
- Stay here: kept, as the setting would have kept it ("Kept your place" with the direction, plus
  "Set this case to Jump to follow it" / 此情況設為「跳轉」即可自動跟上 while that direction is Stay).
- Back: nothing changes. The screen says "Position not changed / Kept by your setting; it will not
  jump by itself" (位置未變更 / 依設定留在這裡，不會自動跳轉) and the next automatic sync keeps the place.

A question (and so its answer) belongs to the staged record it was asked about: its path, time,
anchor, account and document, and the current book file's document. Another record taking the slot,
even with the same path, time and anchor, withdraws it.

Opening the book, close, sleep, timer and boot resume syncs still keep under Stay: nothing ever jumps
past Stay by itself, and no setting is rewritten or upload forced. This also covers settings that
were reversed under the old labels: the reader sees the newer place on the next manual sync and can
jump to it, then change the row to Jump to follow BookOrbit automatically.

Manual "Sync now" reports what actually happened on this device:

- "Progress applied" only when progress.bin now holds BookOrbit's position.
- When BookOrbit's position is in the chapter this device is on but that chapter is not laid out
  here (incomplete or outdated layout), nothing can be compared or applied from the sync screen:
  it shows "Not applied yet / Decided when you open the book" (尚未套用 / 開啟這本書時再決定) and
  the position stays staged; the reader lays the chapter out on open and then follows the
  setting (Jump, Ask, Stay). After answering Jump in that state it shows "Not applied yet /
  Applied when you open the book" (開啟這本書時套用), and the open applies it without asking again.
- Already decided, only not laid out: BookOrbit's place is in another chapter and that side is set
  to Jump, or no setting governs the record (no local place, a web reset, another account's local
  place). The open lays the chapter out and applies it, so the screen says "Applied when you open the
  book" (開啟這本書時套用) whatever the other side's setting is (ProgressSyncDeferred::
  lastPendingLayout() WillApply, reset on every apply).
  A local place whose saved page count does not fit its page (page 3 of 0, which a footnote flush
  can save, or page 3 of 3) is not counted as "no local place" here. What the open does with it
  depends on more than the two settings (an earlier chapter under Behind = Stay is kept, a later one
  under Ahead = Jump is applied, the same chapter or another account's place is applied), so the
  screen says only "Decided when you open the book" (開啟這本書時再決定), unless both sides are Jump
  or Jump was answered.
- Such a local event is still this device's reading event with its own time
  (ProgressPullPolicy::unusableLocal()). Every sync, automatic or manual, checks it before staging:
  - An older BookOrbit record is not staged at all (no handoff, so no Quick Resume or sleep-frame
    reset and no settings write), and nothing is uploaded for it. Manual "Sync now" shows "Server
    kept another position / Local progress was kept; read on to sync again" (伺服器保留了另一個位置
    / 本機進度已保留；繼續閱讀後會再次同步). The apply keeps the same check as a second guard, as
    the reader does at open. The next page saved in the reader is a usable newer event and syncs
    normally.
  - A local event without a usable time (not legacy) stages nothing, and manual "Sync now" reports
    the timestamp as unavailable, as it does for any unknown chronology, with the short line "Time
    unknown, local progress kept" (時間不明，已保留本機進度). A record already staged before stays as
    it was.
  - A newer BookOrbit record, an equal time and a web reset are pulled as before.
- A newer BookOrbit record in ANOTHER chapter that can be applied right away (a chapter start, or its
  chapter laid out here) follows the setting for that side from the local chapter, as the open does:
  automatic syncs keep it under Stay, manual "Sync now" asks with Stay preselected. Later automatic
  syncs recognise that keep against the same saved event (its chapter, page and time, this
  account's by its recorded owner or claim) and do not stage the same BookOrbit record again. The
  event still never becomes uploadable, and another account's event, an unknown time, a different
  BookOrbit or local event and a web reset are decided afresh. The question shows
  this device's place by chapter only (its percentage is unknown). The same chapter is not estimated
  and keeps the earlier behaviour, and another account's place is held and replaced as before.
- Without an answer, BookOrbit's place in this device's own chapter has no known side yet, so
  nothing is asked on this screen. The second line says what the open will do with the two settings:
  - Jump on both sides: "Applied when you open the book" (開啟這本書時套用).
  - Stay on either side: the open may keep it without a word, so the screen says "Open the book,
    then Sync Now to choose" (開書後可再按立即同步選擇). After the book is open and the chapter laid
    out, a manual sync knows the side and asks as described under "Stay on a manual Sync now".
  - Otherwise: "Decided when you open the book" (開啟這本書時再決定), asked or applied by the setting.
- A Jump answer belongs to the staged record it answered. A newer BookOrbit record replacing it
  before it was applied starts without the answer and is decided again.
- An answer that cannot be saved is reported ("Could not save your choice" / 無法儲存你的選擇):
  Stay then changed nothing (still staged, asked again); Jump still applies if this session
  reaches the book, otherwise it is asked again.

## How a kept event is re-evaluated (no lock-out)

A kept record names one BookOrbit event and the local event it was compared with.

- Kept by the **Stay setting**: holds while that direction is still set to Stay. Change it to
  Jump and the next sync or open jumps; change it to Ask and it is asked.
- Kept by **answering Stay**: close, sleep and timer syncs leave it alone while the setting is
  still Ask; the next open of the book asks again if BookOrbit still differs. Set to Jump, the
  next sync or open jumps; set to Stay, it is kept.
- **Manual sync** ignores kept records and decides from the settings again, asking where the
  setting says Stay.
- A newer BookOrbit event is decided afresh. A page turned on this device is a newer local event:
  it is pushed normally (and wins over any question still waiting).

Account safety is unchanged: only the configured account's staged position is decided, kept
records are per account and document, and another account's event is held before any apply.
