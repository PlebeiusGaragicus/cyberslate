# Eyeball

A game of judging shapes by eye: seven geometry puzzles, three rounds each, scored by how far off you are. After
woodgears.ca/eyeball, made for e-ink.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Starting

<img src="img/eyeball-intro.png" width="268">

The first screen says how it works and lists the seven puzzles, with your best score on this Kindle once you have one.
**Start** begins a game; **✕** closes Eyeball.

## A puzzle

The header counts the turns (**Eyeball 1 / 21**); under it, the puzzle's name, the round, and what to do:

1. **Parallelogram**: move the square to the fourth corner.
2. **Midpoint**: slide the square to the middle of the line.
3. **Bisect angle**: move the square so its line cuts the angle in half.
4. **Triangle centre**: move the square to the centre of the biggest circle that fits inside the triangle.
5. **Circle centre**: move the square to the centre of the circle.
6. **Right angle**: move the square so the two lines make a right angle.
7. **Convergence**: move the square to where the three lines would meet.

Drag anywhere between the header and the button to move the square. It follows your finger's movement, not your
finger, so your finger never covers it: move slowly for fine steps, quickly to go far. Whatever moved in the moment
before you lift is undone, so the finger rolling off the glass doesn't spoil your aim. Each drag ends with a flash that
clears the screen.

**Done** shows the exact answer in grey and how far off you were: in pixels, or for the two angle puzzles in degrees
(counted double, as in the original). **Next** goes on to the next puzzle; after the last, **Results**.

The line above the button tells how fast the last drag drew on the screen: frames, frames a second and milliseconds.

## Results

A table of your error on each puzzle in each round, with their averages, then your **Average error**, the time the
game took, and **New best on this Kindle!** if it is. Lower is better. **Play again** starts another game.

The puzzles are made at random, so they can't be pictured the same twice: only the first screen is pictured here.

## If it stops

Eyeball is written in Python and runs as its own program. If a new version of it fails, the CyberSlate goes back to
the last version that worked (a small note says so); if there is none, the screen says **Eyeball stopped** and what
went wrong, with **Open it again**, and **✕** always leaves. The details go to `logs/pyapp-eyeball.txt`.

## Not here

- No pause: **✕** in the middle of a game ends it.
- Only the best score is kept, not a history of games.
