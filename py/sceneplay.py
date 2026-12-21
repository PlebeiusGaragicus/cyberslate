"""
sceneplay.py — a scene's frames (py/scene.py) played on the slate's panel. Each frame is drawn into the framebuffer
(redraw(RD_QUIET)) and only the box that moved is refreshed, in A2 (black and white, fast), ~scene.FPS frames a second;
when a play() ends its box is refreshed clean in GC16. When nothing more comes for SETTLE seconds, the whole screen
is drawn again through black (RD_FLASH) to clear the A2 frames' ghosts.

    pb = Playback(app, box, cap)   # box: where the screen draws the scene (design units); cap: its captions' box
    draw_caption(d, pb.current, cap)   # (in the screen's draw(): the frame's sentence, the slate's own font)
    pb.add(frames)                 # more frames (a tool's play()): queued after those still playing
    pb.current                     # the frame the screen's draw() shows: scene.draw_frame(d, pb.current, box)
"""
import time

import slate
from slate import DARK, LEFT, SANS

import scene

SETTLE = 1.2   # seconds with nothing playing before the deghosting flash
PAD_MAX = 20   # design units around a box refreshed (a play's closing GC16; A2 frames: 8)


class Playback:
    def __init__(self, app, box, cap=None, on_idle=None, on_pause=None, more=None, voice=None, ready=None):
        """ON_PAUSE(): a frame that waits for the reader (next_slide) is on screen: the screen offers Start or Next, and
        calls resume(). Without it, such a frame doesn't wait. MORE(): True while frames are still being made (the
        scene runs as it plays): an empty queue then waits for them instead of settling. VOICE(text, done): a
        caption said aloud as it appears (a voice-over); the next caption waits until done() (the narration sets the
        pace: what a sentence is about is drawn while it is said). READY(text): False while that caption's voice is
        still coming (fetched as the scene plays): the board waits for it."""
        self.app, self.box, self.cap, self.on_idle, self.on_pause, self.more = app, box, cap, on_idle, on_pause, more
        self.paused = False
        self.voice, self.voiced, self.speaking, self.ready = voice, "", False, ready
        self.only = None         # (scene units: the box this frame refreshes; the screen draws only what touches it)
        self.said = ""           # (the caption on the panel now)
        self.queue, self.current, self.playing, self.pbox = [], None, False, None
        self.gen = 0             # (a timer from before a stop() or a new add() does nothing)
        self.dirty_since_flash = False
        self.ms = []             # (the app side of each frame: draw ops made and sent)

    def add(self, frames):
        if not frames: return
        self.queue.extend(frames)
        if not self.playing:
            self.playing = True
            self.gen += 1
            self.app.after(0.05, lambda g=self.gen: self.step(g))

    def stop(self):
        self.queue, self.playing, self.said, self.paused = [], False, "", False
        self.voiced, self.speaking = "", False
        self.gen += 1

    def show(self, fr):   # (a still: shown with the screen's next ordinary redraw)
        self.current = fr

    def resume(self):
        if not self.paused: return
        self.paused, self.playing = False, True
        self.gen += 1
        self.app.after(0.05, lambda g=self.gen: self.step(g))

    def step(self, g):
        if g != self.gen: return
        if len(self.queue) < 2 and self.more and self.more() and len(self.queue) < 2:   # (the scene is still being made:
            # wait for the next frame, which tells whether this play ends here; without it, a maker slower than the
            # player triggers a mid-play GC16 refresh on the Kindle)
            self.app.after(0.15, lambda g=g: self.step(g))
            return
        if self.queue and self.voice and self.queue[0].caption != self.voiced:   # (a new sentence: said, once the last is)
            if self.speaking or (self.ready and not self.ready(self.queue[0].caption)):
                self.app.after(0.15, lambda g=g: self.step(g))
                return
            self.voiced = self.queue[0].caption
            if self.voiced:
                self.speaking = True
                self.voice(self.voiced, lambda g=g: self._spoken(g))
        if not self.queue:
            self.playing = False
            self.app.after(SETTLE, lambda g=self.gen: self.settle(g))
            return
        fr = self.queue.pop(0)
        self.current = fr
        t = time.monotonic()
        if fr.flash:   # (a new page: the whole screen through black, the last page's ghosts gone)
            self.app.redraw(slate.RD_FLASH)
            self.pbox, self.said = None, fr.caption
            self.app.after(0.9, lambda g=g: self.step(g))
            return
        self.app.redraw(slate.RD_QUIET)
        self.only = fr.dirty or (0.0, 0.0, 0.0, 0.0)   # (into the framebuffer: only what is in the box refreshed)
        if fr.dirty: self.app.update(*self.rect(fr.dirty), wf="A2")
        if self.cap and fr.caption != self.said:   # (a new sentence: its strip in greys, the letters clean)
            self.said = fr.caption
            self.app.update(*self.cap, wf="GL16")
            self.only = None   # (the strip is the screen's: everything drawn)
        self.pbox = scene._union(self.pbox, fr.dirty)
        end = not self.queue or self.queue[0].play != fr.play
        if end:   # (the play's whole box, clean via non-flashing REAGL)
            if self.pbox:
                self.app.update(*self.rect(self.pbox, pad=PAD_MAX), wf="REAGL")
                if self.only is not None: self.only = scene._union(self.only, self.pbox)
            self.pbox = None
        self.dirty_since_flash = True
        self.ms.append((time.monotonic() - t) * 1000)
        if fr.pause and self.on_pause:   # (the reader's turn: nothing more until resume())
            self.paused, self.playing, self.only = True, False, None   # (the screen redraws all of itself: Start)
            self.on_pause()
            return
        self.app.after(1.0 / scene.FPS + fr.hold + (0.35 if end else 0), lambda g=g: self.step(g))

    def _spoken(self, g):
        if g == self.gen: self.speaking = False

    def take_only(self):
        """For the screen's draw(): the box to draw the scene in alone (None: all of it), once. Grown by the widest pad
        a refresh of it gets (rect()'s, + strokes' width): a refresh must never show framebuffer left undrawn (a play's
        closing REAGL pads by PAD_MAX = 20, so a smaller draw margin clips adjacent glyphs)."""
        o, self.only = self.only, None
        if o is None: return None
        x, y, w, h = self.box
        u = max(1e-6, min(w / scene.FRAME_W, h / max(1e-6, scene.Scene.frame_h)))
        m = (PAD_MAX + 8) / u
        return (o[0] - m, o[1] - m, o[2] + m, o[3] + m)

    def settle(self, g):
        if g != self.gen or self.playing or not self.dirty_since_flash: return
        if not (self.app.visible and self.app.stack): return
        self.dirty_since_flash = False
        self.app.redraw(slate.RD_FLASH)   # (deghost: through black, the screen drawn again clean)
        if self.on_idle: self.on_idle()

    def rect(self, b, pad=8):
        x, y, w, h = self.box
        u = min(w / scene.FRAME_W, h / max(1e-6, scene.Scene.frame_h))
        cx, cy = x + w / 2, y + h / 2
        x0, y0 = max(x, cx + b[0] * u - pad), max(y, cy - b[3] * u - pad)
        x1, y1 = min(x + w, cx + b[2] * u + pad), min(y + h, cy - b[1] * u + pad)
        return x0, y0, max(1.0, x1 - x0), max(1.0, y1 - y0)


def draw_caption(d, fr, cap):
    """The frame's sentence in CAP (x, y, w, h): a bottom strip in portrait, or a right-hand sidebar in landscape."""
    if not cap or fr is None or not fr.caption: return
    x, y, w, h = cap
    if h > 240:
        d.line(x + 2, y + 24, x + 2, y + h - 24, 1.5, 0xC4)
        d.text_wrap(SANS, 12.0, x + 22, y + 36, w - 30, 10, 0, LEFT, DARK, fr.caption)
    else:
        d.hline(x + 30, x + w - 30, y + 6, 1, 0xC4)
        d.text_wrap(SANS, 12.5, x + 34, y + 20, w - 68, 3, 0, LEFT, DARK, fr.caption)
