---
name: pictures
description: Drawing a picture, pattern, chart, diagram, game board or generated art with shapes, especially one that fills the screen. Read this when what the app shows is mostly drawn rather than text and buttons.
---
# Drawing pictures with shapes

There are no pixels and no image library: a picture is a list of shapes drawn back to front. Later shapes cover
earlier ones; a white shape erases.

What looks good on e-ink:
- Strong contrast and bold shapes. Black, white, and two or three greys (DARK 0x44, GRAY 0x88, LIGHT 0xC4) read well;
  neighbouring greys (0x80 next to 0x90) look the same.
- Lines 2 units thick or more. Thinner ones break up.
- Big flat areas of grey are fine. There are no gradients: step through a few greys instead.

Building blocks (all in /docs/slate.md, class Draw):
- `d.polygon([x0, y0, x1, y1, …], g)`: any filled outline. A curve or a blob is a polygon of many short edges:
  `pts = []` then for each angle `pts += [cx + r * math.cos(a), cy + r * math.sin(a)]`.
- `d.disc`, `d.ring`, `d.arc`, `d.line`, `d.round_rect`, `d.round_frame`, `d.fill_rect`, `d.dashed_line`.
- `with d.clip(x, y, w, h):` keeps what is drawn inside a box.
- Keep a frame under about 2000 shapes. A loop of 50 000 tiny rectangles is not a picture, it is a stall.

Filling the whole screen: don't call `d.header`; start with `d.clear(WHITE)` and use 0..DW by 0..DH. With no header
there is no Back (no swipe goes back on the slate): use a tap for it, or draw a small ✕ (two lines, plus `d.hot`) in a
corner, and say which in your final answer.

Random pictures:
- Use `random.Random(seed)`, not the module's own functions, and keep the seed in the screen's state (make it in
  `enter()`: `self.seed = random.randrange(1 << 30)`). draw() is called again whenever the slate needs the screen
  (after a toast, when another screen closes): with a kept seed it draws the SAME picture again; without one the
  picture would change under the user for no reason.
- A new picture is a new seed and `self.app.redraw(RD_FULL)` (a clean refresh, for a whole new image).
- Vary the composition, not only the positions: pick one of several different styles per picture, so two openings
  don't look alike.

Check what you can't see: after `check`, read each screen's tones. A picture that is 95% black or one flat tone is a
mistake of order (a big shape drawn last covers the rest). An app with several styles or a new picture per tap: call
check with a few taps (`"taps": [[379, 500], [379, 500], [379, 500]]`) to have several of them drawn.

Charts: draw axes with `d.hline`/`d.line`, bars with `d.fill_rect`, a curve as a `d.polygon` closed along the bottom
(/examples/blockclock/main.py, `mountain`).
