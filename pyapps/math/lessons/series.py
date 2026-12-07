# title: An infinite sum that ends
# line: A half, plus a quarter, plus an eighth … adds up to exactly one
self.add_subcaption("Can you add up infinitely many numbers and get a plain answer? Let's try.")
s = MathTex(r"\frac{1}{2} + \frac{1}{4} + \frac{1}{8} + \frac{1}{16} + \cdots").to_edge(UP, buff=0.4)
self.play(Write(s), run_time=2)
self.add_subcaption("Start with a square of area one.")
sq = Square(side_length=3.7).next_to(s, DOWN, buff=0.4)
self.play(Create(sq), run_time=1.5)
x0, y0, x1, y1 = sq.get_left()[0], sq.get_bottom()[1], sq.get_right()[0], sq.get_top()[1]
pieces = []
w, h, x, y = x1 - x0, y1 - y0, x0, y0
vertical = True
for i in range(7):
    if vertical:
        r = Rectangle(width=w / 2, height=h).move_to(RIGHT * (x + w / 4) + UP * (y + h / 2))
        x += w / 2; w /= 2
    else:
        r = Rectangle(width=w, height=h / 2).move_to(RIGHT * (x + w / 2) + UP * (y + h / 4))
        y += h / 2; h /= 2
    vertical = not vertical
    r.set_fill(GREY if i % 2 == 0 else LIGHT_GREY, opacity=0.8)
    pieces.append(r)
labels = [r"\frac{1}{2}", r"\frac{1}{4}", r"\frac{1}{8}", r"\frac{1}{16}"]
self.add_subcaption("Shade half of it. Then half of what is left: a quarter.")
for i in range(2):
    self.play(FadeIn(pieces[i]), Write(MathTex(labels[i], font_size=40).move_to(pieces[i])), run_time=1.2)
self.wait(1)
self.add_subcaption("Then an eighth, a sixteenth. Each step fills half of the gap that remains.")
for i in range(2, 4):
    self.play(FadeIn(pieces[i]), Write(MathTex(labels[i], font_size=30 if i == 2 else 22).move_to(pieces[i])), run_time=1)
self.play(LaggedStart(*[FadeIn(p) for p in pieces[4:]], lag_ratio=0.5), run_time=1.5)
self.wait(1)
self.add_subcaption("Keep going forever, and the gap shrinks to nothing. The pieces fill the square exactly.")
self.play(Circumscribe(sq), run_time=2)
ans = MathTex(r"\frac{1}{2} + \frac{1}{4} + \frac{1}{8} + \cdots", "=", "1", font_size=40).next_to(sq, DOWN, buff=0.3)
self.play(Write(ans), run_time=2)
self.add_subcaption("In general, a plus a r plus a r squared, and so on, adds up to a over one minus r, when r is between minus one and one.")
gen = MathTex(r"\sum_{n=0}^{\infty} a r^n = \frac{a}{1 - r}", font_size=44).move_to(s)
self.play(FadeOut(s), FadeIn(gen), run_time=2)
self.wait(3)
