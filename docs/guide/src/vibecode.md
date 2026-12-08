# Tickets

Tickets for the agent that builds the CyberSlate: write down what should change, with a picture of the screen if you
like. The agent collects them from the Kindle over SSH and starts on them.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The list

> app vibecode
> wait 1
> shot list

Apps › Settings › **Tickets**.

- Newest first, seven a page. With more, arrows at the bottom turn the page.
- The tabs filter: **Open**, **Done**, **Ignored** and **All**, each with its count. It opens on **Open** every time.
- A row: the ticket's first line, then its number, its state and when it was written, and "screenshot" when one goes
  with it.
- **✓** in a black disc: the agent has a copy. **New** instead of Open: it hasn't yet.
- Tickets are numbered from #1, the oldest. A deleted ticket's number isn't given again.
- **+** writes a new one. **‹** goes back.
- When an app crashes, a ticket is written by itself ("journal crashed: …", with where it went wrong, what it was
  doing and the screen as it was), and a note says its number. The same crash isn't filed again while its ticket is
  open.

## One ticket

> tap 300 304
> wait 1
> shot ticket

Tap a row for the whole ticket: its state, when it was written, whether the agent has it yet, the text and, under
it, the screenshot. **‹** goes back.

> tap 532 45
> wait 1
> tap 379 460
> wait 1
> shot more

**…** opens its menu:

- **Mark as done** and **Mark as ignored**. On a ticket that's done (or ignored) already, that button says **Mark as
  open** instead.
- **Mark up the screenshot** (a ticket with one): draw on it, as below, to point the agent at something. Its marks
  so far are on it, and Undo takes those off too.
- **Delete** opens a confirmation card in the opposite half of the screen so a stray double-tap cannot delete by
  mistake; tap **Delete** on the card to remove the ticket and its screenshot, or **Cancel** / outside to keep it.
- A tap outside the menu closes it.

## A new one

> tap 379 960
> wait 1
> tap 379 960
> wait 1
> tap 44 44
> wait 1
> tap 532 45
> wait 1
> type The tide table should say high or low next to each time
> shot new

Tap **+**, type, then **Save**. The keyboard corrects as you go and offers words above the keys; lines are kept.
**‹** leaves without saving, and an empty ticket isn't saved.

## With a picture of the screen

> app apps
> tap 690 44
> wait 1
> tap 617 346
> wait 2
> type Make the clock bigger
> shot newshot

On the screen in question, open the control center and tap **Tickets**. The control center closes, the screen
under it is saved, and a new ticket opens with it at the right, small. The app you were in is noted on the ticket.

- Tap the small picture to see it whole; tap again to go back to the text.
- **Include** is ticked: untick it to file the text alone. The picture is then thrown away.
- **Markup** draws on the picture, below.
- **Save** files it and goes back to where you were, with "Ticket #N filed" for two seconds (a tap closes it sooner).

The power button's **Screenshot** shortcut offers **Ticket** too, with its picture (and its **Markup**, if you drew on
it there).

## Pointing at something: Markup

> tap 653 467
> wait 1
> swipe 60 30 330 30
> swipe 330 30 330 110
> swipe 330 110 60 110
> swipe 60 110 60 30
> wait 1
> shot markup

**Markup** shows the picture a little smaller than the screen, framed, with **Cancel**, **Undo** and **Done** under
it, so nothing covers it and a circle can go round something at its very edge (only what lands on the picture is
kept). Draw with a finger: the marker is a broad, see-through grey, so what's under it still reads. **Undo** takes
the last stroke off; **Cancel** leaves the picture as it was; **Done** keeps the marks.

> tap 549 972
> wait 1
> tap 650 230
> wait 1
> shot marked
> tap 379 500

The ticket's picture then carries the marks (tap it to see it whole), and the ticket says it was marked up. The agent sees the picture in
colour: the screen in grey, your marks in a faint red, so it can tell what you mean ("this", "here") from what the
screen showed. The picture as taken and the strokes are kept beside it, so you can mark it up again later from the
ticket's **…** menu.
