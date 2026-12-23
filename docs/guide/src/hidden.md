# Hidden apps

Takes the apps and utilities you don't use off the grid, and brings them back. Nothing is deleted. Cashu starts out
hidden.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The list

> app apps
> tap 292 852
> wait 1
> tap 117 852
> wait 1
> shot list

Apps › Utilities › **Hidden apps**.

- Every app and utility that has a tile, in the grid's order: the apps first, then Utilities' tools.
- Each row has the tile, the name, the app's line (a utility just says Utilities) and a switch. Black, knob to the
  right: shown.
- Tap anywhere on a row to flip its switch. It takes effect at once and asks nothing.
- Seven rows a page. The arrows at the bottom, or a swipe left or right, turn the page; **‹** goes back.
- Kindle, Utilities and Hidden apps itself aren't in the list: they can't be hidden.

## Hiding one

> tap 300 365
> wait 1
> shot off

The row goes grey and says **Hidden**. Tap it again to show the app.

> tap 44 44
> wait 1
> tap 44 44
> wait 1
> shot grid

Its tile is gone from Apps, and the tiles after it move up. Here Quizme is hidden. A hidden utility leaves the
Utilities folder the same way.

## What hiding does

- The app has no tile, so no page of settings either.
- Its own background work stops, the work it does each second while something else is in front: a closed Podcasts no
  longer tries a failed download again.
- Everything it keeps stays on the Kindle. Switch it on and it is back as it was.
- A link from somewhere else still opens it: the control center's play row still opens a hidden Podcasts' player.
- The To-do isn't in the list: it has no tile of its own. It is Calendar's first tab and goes with Calendar.
- The sync doesn't look at this list. The calendars, White Noise and the podcast feeds are still fetched, hidden or
  not.

## Cashu

> app apps
> tap 292 852
> wait 1
> tap 117 852
> wait 1
> tap 641 980
> wait 1
> shot page2

Cashu is the one app that is hidden until you switch it on.

> tap 300 677
> wait 1
> tap 44 44
> wait 1
> tap 44 44
> wait 1
> tap 292 852
> wait 1
> shot cashu

Its tile is a stand-in. There is no wallet on the CyberSlate: the screen only says so.
