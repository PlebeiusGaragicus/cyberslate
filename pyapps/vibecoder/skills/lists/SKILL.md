---
name: lists
description: A screen that shows a list of rows that scrolls (items, entries, records, a menu of many things), with or without headings. Read this when the app shows more things than fit on one screen.
---
# A list that scrolls

Subclass `kit.ListScreen`. It draws the header, scrolls under the finger, and tells you which row was tapped.

```python
import kit
from slate import BLACK, BOLD, DARK, DW, LEFT, LIGHT, MARGIN, RD_FAST, SANS, Draw

HOT_ADD = 1

class Notes(kit.ListScreen):
    name = "notes"
    title = "Notes"                                   # the header's title

    def buttons(self): return [("+", HOT_ADD)]         # header buttons, [(label, id)]; leave out for none
    def items(self) -> list: return self.app.notes     # the rows' things, in the order shown (any objects: dicts here)
    def row_h(self, note) -> float: return 96.0        # a row's height

    def draw_row(self, d: Draw, note, y: float, h: float) -> None:   # draw one row in the band y .. y + h
        d.text_box(BOLD, 12, MARGIN, y + 8, DW - 2 * MARGIN, 44, LEFT, BLACK, note["title"])
        d.text_box(SANS, 10, MARGIN, y + 50, DW - 2 * MARGIN, 36, LEFT, DARK, note["when"])
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def on_row(self, note) -> None: self.app.push(NoteScreen, note)   # a row was tapped
    def on_button(self, id: int) -> None:                             # a header button was tapped
        if id == HOT_ADD: self.app.push(NewNote)

    def draw_empty(self, d: Draw) -> None:                            # when items() is empty
        d.text_wrap(SANS, 11, MARGIN, 140, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "No notes yet. Tap + to write one.")
```

- Do not override `draw`, `event` or `tap`: override the methods above.
- If you write `enter()`, its first line must be `kit.ListScreen.enter(self)`.
- Headings between rows: `def section(self, item): return item["day"]` (a heading is drawn where the value changes) and
  `def section_label(self, section): return "…"` for its text.
- The list is read again at every draw: after changing `self.app.notes`, call `self.app.redraw(RD_FAST)`.
- Rows of different heights: `row_h` may return a different number for each item. If `row_h` or `draw_row` calls
  `text_lines` or `fit_text` on every row, override `def measure(self, items): self.app.text_lines_many(...)` (or
  `fit_text_many`) so all rows are measured in one round trip instead of one per row.
- A few fixed rows that fit on one screen need no ListScreen: draw them in a plain `kit.KitScreen`.

More: `kit.ListScreen` in /docs/kit.md. Used in /examples/quizme/main.py.
