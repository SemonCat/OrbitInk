"""Pixel composition gates over actual firmware BMPs of the BookOrbit library, independent of
source strings.

Geometry mirrors src/activities/browser/BookOrbitLibraryLayout.h for the two supported portraits,
X3 528 x 792 and X4 Classic 480 x 800: vertical bands are shared, horizontal values come from
forScreenWidth(). Positions the header does not define (text baselines inside a slot, the focus
outline's exact inset/thickness, the progress bar) are checked by what they mean instead: text
exists in its column and stays inside it, exactly one slot carries a frame clearly heavier than
any other, the progress bar is a framed, partly filled, left-anchored bar in the text column.
"""
from pathlib import Path
from types import SimpleNamespace
from typing import Optional

from PIL import Image

# ---- BookOrbitLibraryLayout.h (keep in sync) ------------------------------------------------------
DESIGN_WIDTH, MIN_WIDTH, DESIGN_HEIGHT, MARGIN = 528, 480, 792, 20
HEADING_Y, HEADING_SIZE = 12, 28
BATTERY_Y = 14
COUNT_Y, COUNT_SIZE = 44, 17
TAB_Y, TAB_HEIGHT = 66, 36
RAIL_Y, RAIL_HEIGHT = 110, 32
RULE_Y = 150
CONTENT_Y, CONTENT_BOTTOM = 156, 708
GRID_ROWS, GRID_PITCH_Y, GRID_CELL_HEIGHT = 3, 184, 176
GRID_COVER_X, GRID_COVER_Y, GRID_COVER_W, GRID_COVER_H, GRID_TEXT_X = 8, 21, 90, 134, 108
ROW_COUNT, ROW_PITCH, ROW_HEIGHT = 6, 92, 88
ROW_THUMB_X, ROW_THUMB_Y, ROW_THUMB_W, ROW_THUMB_H, ROW_TEXT_X = 8, 5, 52, 78, 72
CARD_COUNT, CARD_PITCH, CARD_HEIGHT = 2, 276, 262
CARD_COVER_X, CARD_COVER_Y, CARD_COVER_W, CARD_COVER_H, CARD_TEXT_X = 16, 48, 112, 166, 148
EMPTY_Y = 300
NOTICE_Y, NOTICE_SIZE = 714, 17
FOOTER_RULE_Y = 738
KEYS_Y, KEYS_SIZE = 746, 18
EXTRA_Y, EXTRA_SIZE = 770, 15
TAB_GAP, GRID_GAP = 8, 12
HEADER_RIGHT_RESERVE = 100
COUNT_WIDTH, TOOLS_WIDTH, RANGE_WIDTH = 160, 88, 132

# Exact supported portrait screenshots; anything else is a wrong viewport, never "close enough".
PORTRAITS = {(528, 792): "x3", (480, 800): "x4-classic"}

# ---- Semantic thresholds (not layout) -------------------------------------------------------------
TEXT_MIN_INK = 12     # a rendered label, not a stray pixel
RULE_MIN = .97        # a drawn rule / frame edge
FOCUS_MIN = 2         # the focus frame is at least 2 px thick ...
FOCUS_MARGIN = 2      # ... and at least 2 px heavier than any other book frame on screen


def layout(width: int) -> SimpleNamespace:
    """bookorbit_library_layout::forScreenWidth()."""
    w = min(DESIGN_WIDTH, max(MIN_WIDTH, width))
    right = w - MARGIN
    content = right - MARGIN
    tab_width = (content - 3 * TAB_GAP) // 4
    tools_x = right - TOOLS_WIDTH
    grid_cell = (content - GRID_GAP) // 2
    row_text = content - ROW_TEXT_X - 8
    row_author = row_text * 11 // 20
    return SimpleNamespace(
        width=w, right=right, content=content, headingWidth=content - HEADER_RIGHT_RESERVE,
        tabWidth=tab_width, tabPitch=tab_width + TAB_GAP, tabTextWidth=tab_width - 12,
        toolsX=tools_x, railTextWidth=tools_x - 12 - MARGIN,
        gridCellWidth=grid_cell, gridPitch=grid_cell + GRID_GAP, gridTextWidth=grid_cell - GRID_TEXT_X - 10,
        rowTextWidth=row_text, rowAuthorWidth=row_author, rowMetaWidth=row_text - row_author - 12,
        cardTextWidth=content - CARD_TEXT_X - 16, emptyWidth=content - 40,
        noticeWidth=content - RANGE_WIDTH - 12, keyCellWidth=content // 4)


def slot_geometry(mode: str, slot: int, L: SimpleNamespace) -> SimpleNamespace:
    """Cell, cover frame and text column of one visible book slot."""
    if mode == "covers":
        x, y = MARGIN + slot % 2 * L.gridPitch, CONTENT_Y + slot // 2 * GRID_PITCH_Y
        cell = (x, y, L.gridCellWidth, GRID_CELL_HEIGHT)
        cover = (x + GRID_COVER_X, y + GRID_COVER_Y, GRID_COVER_W, GRID_COVER_H)
        tx, tw = x + GRID_TEXT_X, L.gridTextWidth
    elif mode == "titles":
        x, y = MARGIN, CONTENT_Y + slot * ROW_PITCH
        cell = (x, y, L.content, ROW_HEIGHT)
        cover = (x + ROW_THUMB_X, y + ROW_THUMB_Y, ROW_THUMB_W, ROW_THUMB_H)
        tx, tw = x + ROW_TEXT_X, L.rowTextWidth
    elif mode == "reading":
        x, y = MARGIN, CONTENT_Y + slot * CARD_PITCH
        cell = (x, y, L.content, CARD_HEIGHT)
        cover = (x + CARD_COVER_X, y + CARD_COVER_Y, CARD_COVER_W, CARD_COVER_H)
        tx, tw = x + CARD_TEXT_X, L.cardTextWidth
    else:
        raise AssertionError(f"unknown composition {mode}")
    return SimpleNamespace(cell=cell, cover=cover, tx=tx, tw=tw)


CAPACITY = {"covers": GRID_ROWS * 2, "titles": ROW_COUNT, "reading": CARD_COUNT}


def assert_composition(path: Path, mode: str, count: int = 6, selected: Optional[int] = 0, *,
                       downloaded: bool = False) -> dict:
    """`selected` is the focused slot on this screen; None (or count 0) means no book is focused.

    `downloaded`: the 已下載 view (renderLibrary's localOnly) with every listed file present. There
    no status tab is active, no availability/status/progress is drawn for a book (only a missing
    file would be labeled), Reading cards never appear, and the footer notice is empty unless the
    library is offline or has a list notice. Titles, authors, covers, focus and the range remain.

    Front-button labels assume the default mapping: cells Back, Confirm, Left, Right (mapLabels()).
    With books focused, all four are labeled; on an empty list Confirm and Right are blank."""
    image = Image.open(path).convert("L")
    device = PORTRAITS.get(image.size)
    assert device, f"wrong viewport: {image.size}, expected one of {sorted(PORTRAITS)}"
    W, H = image.size
    L = layout(W)
    assert mode in CAPACITY, f"unknown composition {mode}"
    assert not (downloaded and mode == "reading"), "the downloaded view never shows Reading cards"
    capacity = CAPACITY[mode]
    assert 0 <= count <= capacity, f"{mode}: {count} books cannot fit {capacity} slots"
    focus = selected if count and selected is not None and selected >= 0 else None
    assert focus is None or focus < count, f"{mode}: selected slot {focus} is not one of {count} books"

    bw = image.point(lambda v: 255 if v < 128 else 0)
    px = bw.load()

    def ink(x, y):
        return 0 <= x < W and 0 <= y < H and px[x, y] == 255

    def clamp(x, y, w, h):
        return max(0, x), max(0, y), min(W, x + w), min(H, y + h)

    def inked(x, y, w, h):
        x0, y0, x1, y1 = clamp(x, y, w, h)
        return bw.crop((x0, y0, x1, y1)).histogram()[255] if x1 > x0 and y1 > y0 else 0

    def ratio(x, y, w, h):
        x0, y0, x1, y1 = clamp(x, y, w, h)
        area = (x1 - x0) * (y1 - y0)
        return inked(x, y, w, h) / area if area > 0 else 0.0

    def text(box, what):
        n = inked(*box)
        assert n >= TEXT_MIN_INK, f"{mode}: {what} missing in {box} (ink {n})"

    def label(box, what):
        # A label is visible either as ink on paper or as paper on a filled (active) control.
        x, y, w, h = box
        n = inked(*box)
        assert min(n, w * h - n) >= TEXT_MIN_INK, f"{mode}: {what} has no visible label in {box} (ink {n}/{w * h})"
        return n / (w * h)

    def blank(box, what):
        n = inked(*box)
        assert n == 0, f"{mode}: {what} must be empty {box} (ink {n})"

    def rule(x, y, w, what):
        r = max(ratio(x, y + d, w, 1) for d in (0, 1))
        assert r >= RULE_MIN, f"{mode}: missing {what} at y={y} ({x}+{w}), ink={r:.3f}"

    def edges(x, y, w, h):
        return (w >= 3 and h >= 3 and ratio(x, y, w, 1) >= RULE_MIN and ratio(x, y + h - 1, w, 1) >= RULE_MIN and
                ratio(x, y, 1, h) >= RULE_MIN and ratio(x + w - 1, y, 1, h) >= RULE_MIN)

    def frame(box, slack=0):
        """Thickness of the closed frame on `box`, allowing its outer edge to sit `slack` px off."""
        x, y, w, h = box
        best = 0
        for d in range(-slack, slack + 1):
            t = 0
            while t < 8 and edges(x + d + t, y + d + t, w - 2 * (d + t), h - 2 * (d + t)):
                t += 1
            best = max(best, t)
        return best

    # ---- Overall composition: header, tabs, tools rail, rule, book band, footer ------------------
    blank((0, 0, MARGIN - 4, H), "left margin")
    blank((L.right + 4, 0, W - L.right - 4, H), "right margin (layout wider than this portrait)")
    if H > DESIGN_HEIGHT:
        blank((0, DESIGN_HEIGHT, W, H - DESIGN_HEIGHT), "bottom margin below the shared 792 px bands")
    text((MARGIN, HEADING_Y, L.headingWidth, HEADING_SIZE), "heading")
    text((L.right - HEADER_RIGHT_RESERVE, BATTERY_Y, HEADER_RIGHT_RESERVE, COUNT_Y - BATTERY_Y - 2), "battery")
    text((L.right - COUNT_WIDTH, COUNT_Y, COUNT_WIDTH, COUNT_SIZE + 4), "book count")

    # Four fixed status tabs in their own band, at most one shown as active (filled).
    active = []
    for i in range(4):
        x = MARGIN + i * L.tabPitch
        fill = label((x + 4, TAB_Y + 4, L.tabWidth - 8, TAB_HEIGHT - 8), f"status tab {i}")
        if fill > .5:
            active.append(i)
    if downloaded:
        assert not active, f"{mode}: a status tab is drawn active in the downloaded view {active}"
    else:
        assert len(active) == 1, f"{mode}: expected exactly one active status tab, got {active}"

    # Tools rail: active sort/view on the left, a separate Tools button on the right.
    text((MARGIN, RAIL_Y, L.railTextWidth, RAIL_HEIGHT), "active sort/view in the tools rail")
    label((L.toolsX + 4, RAIL_Y + 4, TOOLS_WIDTH - 8, RAIL_HEIGHT - 8), "Tools button")
    blank((L.toolsX - 10, RAIL_Y + 2, 6, RAIL_HEIGHT - 4), "gap between rail text and Tools button")

    rule(MARGIN, RULE_Y, L.content, "rule under the tools rail")
    blank((MARGIN, RULE_Y + 2, L.content, CONTENT_Y - RULE_Y - 3), "band between rule and books")
    blank((MARGIN, CONTENT_BOTTOM + 2, L.content, NOTICE_Y - CONTENT_BOTTOM - 3), "band between books and footer")

    notice_box = (MARGIN, NOTICE_Y, L.noticeWidth, NOTICE_SIZE + 4)
    if downloaded:
        # Empty online (no local-count fallback in 已下載); text when offline or with a list notice.
        n = inked(*notice_box)
        assert n == 0 or n >= TEXT_MIN_INK, f"{mode}: stray ink in the downloaded footer notice (ink {n})"
    else:
        text(notice_box, "footer notice")
    text((L.right - RANGE_WIDTH, NOTICE_Y, RANGE_WIDTH, NOTICE_SIZE + 4), "footer range")
    rule(MARGIN, FOOTER_RULE_Y, L.content, "footer rule")
    # Short separator rules at the left edge of cells 1..3; labels are measured strictly between
    # them so a separator can never stand in for a label.
    for i in range(1, 4):
        x = MARGIN + i * L.keyCellWidth
        r = ratio(x, KEYS_Y + 3, 1, KEYS_SIZE - 5)
        assert r >= RULE_MIN, f"{mode}: missing front-button separator {i} at x={x} (ink {r:.3f})"
    labeled = (True, count > 0, True, count > 0)  # Back, Confirm, Left, Right with books focused
    names = ("Back", "Confirm", "Left", "Right")
    for i in range(4):
        box = (MARGIN + i * L.keyCellWidth + 2, KEYS_Y, L.keyCellWidth - 4, KEYS_SIZE + 4)
        if labeled[i]:
            text(box, f"front-button label {i} ({names[i]})")
        else:
            blank(box, f"front-button label {i} ({names[i]}) on an empty list")
    text((MARGIN, EXTRA_Y, L.content, EXTRA_SIZE + 4), "extra key line")

    # ---- Books ----------------------------------------------------------------------------------
    slots = [slot_geometry(mode, s, L) for s in range(capacity)]
    thickness = [frame(g.cell, slack=2) for g in slots]
    if focus is None:
        assert all(t < FOCUS_MIN for t in thickness), f"{mode}: a book looks focused, none expected {thickness}"
    else:
        sel = thickness[focus]
        others = [t for s, t in enumerate(thickness) if s != focus]
        assert sel >= FOCUS_MIN, f"{mode}: focused slot {focus} has no focus frame (thickness {thickness})"
        assert all(t <= sel - FOCUS_MARGIN for t in others), \
            f"{mode}: focus frame on slot {focus} is not unique/heavier (thickness {thickness})"
    clip_t = thickness[focus] if focus is not None else 4  # where a focus border would sit

    progress = []
    for s in range(count):
        g = slots[s]
        cx, cy, cw, ch = g.cell
        # Real thumbnail frame with something inside it (image or placeholder), never a solid block.
        assert frame(g.cover, slack=1) >= 1, f"{mode}: thumbnail frame missing in slot {s} {g.cover}"
        fx, fy, fw, fh = g.cover
        inner = (fx + 3, fy + 3, fw - 6, fh - 6)
        text(inner, f"thumbnail content in slot {s}")
        assert ratio(*inner) < RULE_MIN, f"{mode}: thumbnail in slot {s} is a solid block"
        # Text sits in its own column: clear of the cover, the cell's right edge and the focus border.
        blank((fx + fw + 2, cy + 10, g.tx - (fx + fw + 2) - 2, ch - 20), f"gap between cover and text in slot {s}")
        text_end = g.tx + g.tw
        blank((text_end + 1, cy + 10, cx + cw - 5 - (text_end + 1), ch - 20), f"text overflow right in slot {s}")
        if mode == "covers":
            text((g.tx, cy + 4, g.tw, 66), f"title outside cover in slot {s}")
            if downloaded:
                # Author follows the 1..3 title lines (y+44..y+113); availability (y+124), status
                # (y+143) and the progress bar (y+163) are not drawn for present local files.
                text((g.tx, cy + 40, g.tw, 78), f"author below the title in slot {s}")
                blank((g.tx, cy + 118, g.tw, ch - clip_t - 118),
                      f"availability/status/progress in downloaded slot {s}")
            else:
                text((g.tx, cy + 118, g.tw, 48), f"metadata (author/availability) in slot {s}")
            blank((g.tx, cy + ch - clip_t - 2, g.tw, 2), f"metadata clipped by focus border in slot {s}")
        elif mode == "titles":
            text((g.tx, cy + 3, g.tw, 34), f"title outside thumbnail in slot {s}")
            text((g.tx, cy + 60, L.rowAuthorWidth, 24), f"author in slot {s}")
            meta = (g.tx + L.rowAuthorWidth + 12, cy + 60, L.rowMetaWidth, 24)
            if downloaded:
                blank(meta, f"availability/status in downloaded slot {s}")
            else:
                text(meta, f"availability/status in slot {s}")
            blank((g.tx, cy + ch - clip_t - 2, g.tw, 2), f"metadata clipped by focus border in slot {s}")
        else:
            text((g.tx, cy + 8, g.tw, 92), f"title outside cover in slot {s}")
            bar = progress_bar(ink, ratio, g.tx, g.tw, cy + 30, cy + ch - 6)
            assert bar, f"{mode}: no framed progress bar in the text column of card {s}"
            top, bottom, a, b, fill = bar
            assert .03 <= fill <= .97, f"{mode}: progress bar in card {s} is not partly filled ({fill:.2f})"
            mid = (top + bottom) // 2
            assert ink(a + 2, mid) and not ink(b - 3, mid), f"{mode}: progress fill in card {s} is not left-anchored"
            meta = inked(g.tx, cy + 100, g.tw, max(0, top - 2 - (cy + 100))) + \
                inked(g.tx, bottom + 3, g.tw, cy + ch - 4 - (bottom + 3))
            assert meta >= TEXT_MIN_INK, f"{mode}: no metadata beside the progress bar in card {s}"
            progress.append({"slot": s, "y": top, "x": a, "width": b - a, "fill": round(fill, 3)})

    # No fabricated empty slots: no cover frame, no focus frame, no content where no book is.
    for s in range(count, capacity):
        g = slots[s]
        fx, fy, fw, fh = g.cover
        assert frame(g.cover, slack=1) == 0 and ratio(fx, fy, 1, fh) < .5, f"{mode}: manufactured empty slot {s}"
        assert thickness[s] == 0, f"{mode}: empty slot {s} is framed"
        if count:
            cx, cy, cw, ch = g.cell
            blank((cx + 2, cy + 2, cw - 4, ch - 4), f"empty slot {s}")
    if count == 0:
        text((MARGIN, EMPTY_Y, L.content, 80), "empty-state message")

    return {"path": str(path), "viewport": [W, H], "device": device, "mode": mode, "books": count,
            "downloaded": downloaded,
            "selected": focus, "frame_thickness": thickness, "active_tab": active[0] if active else None,
            "progress": progress, "rule": RULE_Y, "footer_rule": FOOTER_RULE_Y, "result": "pass"}


def progress_bar(ink, ratio, tx, tw, y0, y1):
    """First framed horizontal bar in [tx, tx + tw) x [y0, y1): two long edge rows 3..16 px apart with
    closed ends. Returns (top, bottom, left, right_exclusive, fill ratio of its middle row) or None."""
    def longest_run(y):
        best, start = (0, tx, tx), None
        for x in range(tx, tx + tw + 1):
            if x < tx + tw and ink(x, y):
                start = x if start is None else start
            elif start is not None:
                best = max(best, (x - start, start, x))
                start = None
        return best

    rows = {}
    for y in range(y0, y1):
        n, a, b = longest_run(y)
        if n >= tw * 6 // 10:
            rows[y] = (a, b)
    for top in sorted(rows):
        a, b = rows[top]
        for bottom in range(top + 3, top + 17):
            if bottom in rows and abs(rows[bottom][0] - a) <= 2 and abs(rows[bottom][1] - b) <= 2:
                h = bottom - top + 1
                if ratio(a, top, 1, h) >= RULE_MIN and ratio(b - 1, top, 1, h) >= RULE_MIN:
                    mid = (top + bottom) // 2
                    return top, bottom, a, b, ratio(a + 1, mid, b - a - 2, 1)
    return None
