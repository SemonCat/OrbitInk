# BookOrbit: when positions differ

Settings > System > BookOrbit Sync has two rows, saved on the device
(`crossfade-settings.json`, keys `bookOrbitWhenAhead` and `bookOrbitWhenBehind`):

| Row | Choices (Confirm steps through them) | Default |
|---|---|---|
| BookOrbit further ahead | Jump / Ask each time / Stay here | Jump |
| BookOrbit further behind | Jump / Ask each time / Stay here | Stay here |

A settings file without these keys, or with an invalid value, reads as the defaults.
zh-TW labels: BookOrbit 進度較前 / BookOrbit 進度較後; 跳轉 / 每次詢問 / 留在這裡. The list shows the
short "Jump" (跳轉) so it fits the value column; the question on screen offers "Jump to BookOrbit"
(跳到 BookOrbit 的位置).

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
  reader shows "BookOrbit is further ahead/behind" with both places (percentage, with as many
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
| Manual "Sync now" | applied | "Kept your place" + direction | asked on the sync screen |

No prompt is ever shown on close, sleep or timer wakes.

Manual "Sync now" reports what actually happened on this device:

- "Progress applied" only when progress.bin now holds BookOrbit's position.
- When BookOrbit's position is in the chapter this device is on but that chapter is not laid out
  here (incomplete or outdated layout), nothing can be compared or applied from the sync screen:
  it shows "Not applied yet / Decided when you open the book" (尚未套用 / 開啟這本書時再決定) and
  the position stays staged; the reader lays the chapter out on open and then follows the
  setting (Jump, Ask, Stay). After answering Jump in that state it shows "Not applied yet /
  Applied when you open the book" (開啟這本書時套用), and the open applies it without asking again.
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
- **Manual sync** ignores kept records and decides from the settings again.
- A newer BookOrbit event is decided afresh. A page turned on this device is a newer local event:
  it is pushed normally (and wins over any question still waiting).

Account safety is unchanged: only the configured account's staged position is decided, kept
records are per account and document, and another account's event is held before any apply.
