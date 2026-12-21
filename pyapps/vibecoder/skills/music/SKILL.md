---
name: music
description: Notes and beats made as they play, through the Bluetooth headphones, and every finger on the screen apart (two at once). Read this for an instrument, a piano, drum pads, a step sequencer or drum machine, a theremin, a metronome, sound effects, a musical game, or anything that reacts to two fingers.
---
# Music: notes, loops, and each finger

The app plays notes it makes itself (no sound files): `self.app.note_on`, `note`, `loop`. They are heard in the
Bluetooth headphones only (the slate has no loudspeaker), about a fifth of a second after the call: **play on the
finger's down, never on its up or on a tap** (a tap comes when the finger lifts: too late for an instrument).

## The calls

```python
from slate import WAVES, Note, note_hz, scale_hz, SCALES

a = self.app
a.tone_events(self.heard)            # in enter(): the instrument made ready (the first note isn't late) + its news
a.note_on(0, 440.0, 0.7, "saw")      # held voice 0 (0–9, yours: a finger, a key) sounds until…
a.note_on(0, 466.2, 0.6, "saw")      # …again while it sounds: it glides there (send each move: the note bends)
a.note_off(0)                        # …let go
a.note(note_hz("C4"), 300, 0.7, "pluck")           # a note that plays by itself, 300 ms
a.note(note_hz("E4"), 300, 0.7, "pluck", at=120)   # 120 ms after the one before it: notes sent together keep time
a.loop(steps, 125)                   # list[list[Note]] round and round, one step every 125 ms (16ths at 120 BPM)
a.loop_stop(); a.hush()              # the loop stops | everything stops

def heard(self, what: str, v: object) -> None:   # "step": v the loop's step heard now; "err": v why nothing is heard
    if what == "err": self.note_text = str(v)      # "No headphones connected", …: show it, small and grey
```

- Waves (`WAVES`): sine, triangle (soft), square, saw (buzzy: leads, basses), organ, pad (swells, lingers: chords),
  pluck (a string), bell; drums: kick, snare, hat, clap (their own pitch: `hz` 0). pluck, bell and drums die away by
  themselves; the others sound for the note's ms or until `note_off`.
- Pitches: `note_hz("A4")` 440.0, `note_hz("F#3")`, `note_hz(60)` (MIDI: middle C). `scale_hz("C4", "pentatonic", 10)`:
  ten notes of that scale going up from C4, across octaves. `SCALES`: major, minor, pentatonic, minor_pentatonic,
  blues, dorian, chromatic. A pentatonic scale has no wrong notes: the best choice for a surface anyone can play.
- A `Note` is `{"hz": 261.6, "vol": 0.6, "wave": "pluck", "ms": 200}`. A step is a list of them (`[]` a rest).
- `loop` again while it plays (a cell toggled, the tempo changed): it takes over at the next step, the beat kept. The
  beat is the instrument's own: never time notes with `app.after`.
- An unknown wave name raises ValueError: use the names above.
- Only the app in front sounds; leaving it stops everything. The first note stops a podcast that was playing.

## Every finger: `fingers = True`

```python
class Surface(kit.KitScreen):
    name = "surface"
    fingers = True        # each finger's down, move and up come to other(e), two at once

    def other(self, e: Ev) -> None:
        if e.type in ("finger_down", "finger_move") and SURF_TOP < e.y < SURF_BOTTOM:
            hz = self.pitch_at(e.x)                          # x: the pitch, snapped to the scale
            vol = 0.3 + 0.6 * (SURF_BOTTOM - e.y) / (SURF_BOTTOM - SURF_TOP)   # higher up: louder
            self.app.note_on(e.finger, hz, vol, self.wave)  # e.finger: 0 or 1, the same from its down to its up
        elif e.type == "finger_up":
            self.app.note_off(e.finger)
```

- `e.finger` says which finger (0 or 1: the slate tells two at most; three or four come as two). `e.x`, `e.y` in
  design units (1024 wide, 758 high).
- The first finger's taps still come to `tap(hot, e)`: buttons work as ever. A tap on the surface itself (hot -1)
  comes after the finger lifts: ignore it there.
- A finger that lands on a button area gets both: check `e.y` (or the area) in `other` so a button press makes no note.

## Drawing it on e-ink

The screen is slow (a redraw ~0.2 s, a full one flashes). Draw the instrument once: keys, pads, the grid, the scale's
names, clear outlines. Don't redraw on `finger_move`. On `finger_down`/`finger_up` a `redraw()` to show a pad pressed
is fine; for a mark that follows the finger use the layer (black on white only):

```python
    def draw(self, d: Draw) -> None:
        ...                                              # the whole surface
        with d.layer():                                  # what moves: drawn last, alone redrawn by app.layer
            for f, (x, y) in self.down.items(): d.ring(x, y, 34, 5, BLACK)
    # in other(): self.down[e.finger] = (e.x, e.y) (pop it on finger_up), then
    #             self.app.layer(lambda d: self.draw(d), e.cs)
```

A playhead for a loop: keep the current step from `heard("step", i)` and redraw only on a change you need; a step
every 125 ms is faster than the screen. Show it with the layer and `wait=False` (`self.app.layer(fn, wait=False)`),
or not at all: the ears know where the loop is.

## In `check`

Nothing is heard in a check (its notes go nowhere, and `heard` is never called): the screen must be right without
sound. On a `fingers` screen each `check` tap is a whole touch: `finger_down` (finger 0), the `tap`, `finger_up`, so
what a finger does on the surface can be checked by its picture.
