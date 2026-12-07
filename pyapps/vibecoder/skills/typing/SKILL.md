---
name: typing
description: Letting the user type text with the on-screen keyboard (a name, a note, a number, a search). Read this when the app needs any typed input.
---
# Typing

The slate has one text editor with its own keyboard. A screen shows it with `d.editor(...)`; what is typed is in
`self.app.text` whenever the screen handles an input. Give the editor its own screen: a title, the field, Done.

One line (a name, a number):

```python
import kit
from slate import BLACK, DW, MARGIN, WHITE, Draw, Ev

HOT_DONE = 1
_fields = [0]                         # each editor opened needs an id never used before

class NameField(kit.KitScreen):
    name = "name_field"

    def enter(self) -> None:
        _fields[0] += 1
        self.ed = "name-%d" % _fields[0]

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Your name", "Done", HOT_DONE)
        d.round_frame(MARGIN - 10, 120, DW - 2 * MARGIN + 20, 76, 14, 2.5, BLACK)
        # editor(id, x, width, font size, top, bottom, bottom while the keyboard is up, …)
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 13, 134, 190, 190, kb=True, text=self.app.user_name, single=1)

    def finish(self, text: str) -> None:
        self.app.user_name = text.strip()
        self.app.save()
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_DONE: self.finish(self.app.text or "")

    def other(self, e: Ev) -> None:
        if e.type == "enter": self.finish(e.text or "")      # Enter on the keyboard (single=1)
```

Several lines (a note): the same screen, without `single=1`, the editor filling the screen:

```python
import slate
d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, HEADER_H + 20, DH - 30, slate.KB_TOP - 10, kb=True, text=self.note["text"])
```

- `text=` is what the editor starts with. It is read only when the editor opens (a new id), so make the id in
  `enter()`, never in `draw()`.
- One editor on a screen. The keyboard covers the screen below y = 600: keep the field above that.
- A number: read the text and convert it yourself (`int(text)` in a try/except ValueError; tell the user with
  `self.app.toast("Type a number")`).
- There is no dictation or voice call of yours to make: the keyboard has its own microphone key.

Used in /examples/quizme/main.py (grep for `d.editor`).
