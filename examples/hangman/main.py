"""
Hangman — guess the hidden word one letter at a time before the stick figure is drawn.

The first app made on the slate itself: written by the Vibe code app's agent (Claude Opus 5.5, 29 seconds, one check)
on the Kindle on 2026-11-30 from "The simple hangman children's game." and an icon described as "stick figure
drawing. Human." The code is as the model wrote it; the comments on the state and the constants were added when it
became an example.

What it shows: a whole game on one screen (kit.KitScreen); state kept on the screen and made in enter(); a drawing
that grows with the state; a grid of letters, each with its own touch area (d.hot, ids HOT_LETTER + 0…25); a header
button; nothing kept on disk (a new word each time it opens).
"""
import random

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DW, GRAY, LIGHT, MARGIN, PALE, RD_FAST, RD_FULL, SANS, WHITE,
                   Draw, Ev)

HOT_NEW: int = 1              # touch id: the header's "New word"
HOT_LETTER: int = 100         # touch ids of the letters: HOT_LETTER + 0 (A) … + 25 (Z)
MAX_WRONG: int = 6            # wrong guesses that lose the game: one a part of the figure
LETTERS: str = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"

WORDS = """apple banana cat dog house garden rabbit pencil school friend monkey turtle rocket pirate castle
dragon flower window yellow orange purple bread cheese pizza butter cookie candle summer winter spring
forest river ocean island planet button kitten puppy horse zebra tiger lion giraffe elephant penguin
dolphin spider basket bottle jacket mitten blanket pillow teacher doctor farmer circus balloon
rainbow sunshine thunder snowman bicycle train truck tractor sandwich carrot potato tomato pumpkin
crayon paper scissors puzzle robot unicorn wizard princess jungle desert mountain bridge ladder""".split()   # list[str]: the words to guess


class Home(kit.KitScreen):
    """The game: the gallows and the figure, the word as blanks, how it stands, the 26 letters."""
    name = "hangman"
    app: "Hangman"
    word: str                 # the word to guess, in capitals
    guessed: set[str]         # the letters tapped so far, right and wrong

    def enter(self) -> None:
        self.new_word()

    def new_word(self) -> None:
        """A new game: another word, nothing guessed."""
        self.word = random.choice(WORDS).upper()
        self.guessed = set()

    def wrong(self) -> int:
        """How many of the guessed letters are not in the word."""
        return sum(1 for c in self.guessed if c not in self.word)

    def won(self) -> bool:
        return all(c in self.guessed for c in self.word)

    def lost(self) -> bool:
        return self.wrong() >= MAX_WRONG

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Hangman", "New word", HOT_NEW)
        w = self.wrong()
        over = self.won() or self.lost()

        # gallows
        gx, top, base = 200, 130, 470
        d.fill_rect(gx - 90, base, 260, 8, BLACK)
        d.fill_rect(gx - 4, top, 8, base - top, BLACK)
        d.fill_rect(gx - 4, top, 200, 8, BLACK)
        d.line(gx, top + 60, gx + 60, top + 4, 6, BLACK)
        rx = gx + 190
        d.line(rx, top + 4, rx, top + 50, 4, DARK)
        # figure
        hy = top + 85
        if w >= 1:
            d.ring(rx, hy, 35, 6, BLACK)
        if w >= 2:
            d.line(rx, hy + 35, rx, hy + 160, 6, BLACK)
        if w >= 3:
            d.line(rx, hy + 65, rx - 55, hy + 115, 6, BLACK)
        if w >= 4:
            d.line(rx, hy + 65, rx + 55, hy + 115, 6, BLACK)
        if w >= 5:
            d.line(rx, hy + 160, rx - 50, hy + 240, 6, BLACK)
        if w >= 6:
            d.line(rx, hy + 160, rx + 50, hy + 240, 6, BLACK)
            for dx in (-14, 14):
                d.line(rx + dx - 7, hy - 12, rx + dx + 7, hy + 2, 3, BLACK)
                d.line(rx + dx + 7, hy - 12, rx + dx - 7, hy + 2, 3, BLACK)

        # word
        n = len(self.word)
        slot = min(70, (DW - 2 * MARGIN) // n)
        x0 = (DW - slot * n) // 2
        for i, c in enumerate(self.word):
            x = x0 + i * slot
            d.hline(x + 6, x + slot - 6, 590, 4, BLACK)
            if c in self.guessed:
                d.text_box(BOLD, 30, x, 520, slot, 66, CENTRE, BLACK, c)
            elif self.lost():
                d.text_box(BOLD, 30, x, 520, slot, 66, CENTRE, GRAY, c)

        # status
        if self.won():
            msg = "You won! Tap New word to play again."
        elif self.lost():
            msg = "Oh no! Tap New word to try again."
        else:
            msg = f"Wrong guesses left: {MAX_WRONG - w}"
        d.text_box(BOLD if over else SANS, 16, MARGIN, 605, DW - 2 * MARGIN, 44, CENTRE, BLACK if over else DARK, msg)

        # letters
        cols, kw, kh, gap = 7, 92, 80, 8
        lx0 = (DW - (cols * kw + (cols - 1) * gap)) // 2
        for i, c in enumerate(LETTERS):
            r, col = divmod(i, cols)
            if r == 3:
                col += 1          # centre the last row of five
            x, y = lx0 + col * (kw + gap), 665 + r * (kh + gap)
            if c in self.guessed:
                d.round_rect(x, y, kw, kh, 12, PALE if c in self.word else LIGHT)
                d.text_box(BOLD, 22, x, y, kw, kh, CENTRE, GRAY if c in self.word else DARK, c)
                if c not in self.word:
                    d.line(x + 20, y + kh - 20, x + kw - 20, y + 20, 3, DARK)
            else:
                d.round_frame(x, y, kw, kh, 12, 3, BLACK if not over else LIGHT)
                d.text_box(BOLD, 22, x, y, kw, kh, CENTRE, BLACK if not over else LIGHT, c)
                if not over:
                    d.hot(HOT_LETTER + i, x, y, kw, kh, 12)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_NEW:
            self.new_word()
            self.app.redraw(RD_FULL)
        elif HOT_LETTER <= hot < HOT_LETTER + 26:
            self.guessed.add(LETTERS[hot - HOT_LETTER])
            self.app.redraw(RD_FAST)


class Hangman(kit.App):
    id = "hangman"            # the folder's name
    home = Home               # the first (and only) screen


app = Hangman()
