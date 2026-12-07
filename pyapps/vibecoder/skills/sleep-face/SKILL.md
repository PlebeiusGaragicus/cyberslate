---
name: sleep-face
description: An app that can be the Kindle's sleep screen (the picture shown while it sleeps), or that is mainly that. Read this when the user mentions a sleep screen, screensaver, lock screen picture or "while it sleeps".
---
# A sleep face

An app may offer a **sleep face**: a screen the slate draws once as the Kindle goes to sleep and leaves on the panel.
The user picks it in Settings › Screensaver, where every app that offers one is listed. The app does not turn it on.

```python
import kit
from slate import BLACK, WHITE, DW, DH, Draw, Screen

def picture(d: Draw, sleeping: bool) -> None:
    """The picture both screens show: the whole 758 x 1024 screen."""
    d.clear(WHITE)
    d.disc(DW / 2, DH / 2, 200, BLACK)

class Home(kit.KitScreen):
    """What opening the app shows: the same picture. No header, so: a tap closes it."""
    name = "moon"
    def draw(self, d: Draw) -> None: picture(d, False)
    def tap(self, hot: int, e) -> None: self.app.pop()

class Face(Screen):
    """The sleep face: drawn once, never touched."""
    name = "moon_face"
    def draw(self, d: Draw) -> None: picture(d, True)

class Moon(kit.App):
    id = "moon"
    home = Home
    sleep = Face          # this line is what offers the sleep face
app = Moon()
```

Rules for the face's draw():
- It is one still frame. No `d.header`, no button, no `d.hot`, no editor: nobody can touch it. Use the whole screen.
- Each time the Kindle sleeps the app is started fresh (its `setup()` runs), the face is drawn once, and the app ends. So a
  face that should differ every sleep can simply use `random` when it is made; one that should show what the app last
  showed must read it from a file in `self.app.data` that the app wrote earlier.
- No network in it: draw from what the app keeps on disk. (An app that fetches numbers for its face: `sleep_sync`, see
  /examples/blockclock/main.py, the last 20 lines.)
- `self.app.sleeping` is True while the face is drawn, if one screen class serves as both.
- `check` draws the sleep face too and reports it separately: both must be OK.

The app still has a normal home screen (`home`): opening its tile should show the picture too, and say in a small line
how to make it the sleep screen ("Settings › Screensaver") if there is room.
