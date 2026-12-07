# Today

One page for the day ahead: the next 24 hours of your calendars on the left, what to do today on the right. It is
made to be read at a glance on a sleeping Kindle, so nothing on it is tapped.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The page

<img src="img/today-page.png" width="268">

- **The top**: the day and the date. No clock: a sleeping Kindle couldn't keep one right.
- **NEXT 24 HOURS**: from the start of this hour to the same hour tomorrow.
  - All-day events are in a band at the top, every one of them. Tomorrow's start with **Tomorrow ·**.
  - Timed events are boxes on their hours, side by side where they overlap, with times on the 24-hour clock. One
    that has ended is grey.
  - The line with the **NOW** tab is the time the page was drawn.
  - 22 to 07 is a black **SLEEP** block, squeezed to a fifth of its height. An hour of the night with an event in it
    is drawn full size, so an early flight still shows.
  - With no timed events it says **NO EVENTS** under the line.
- **The starred cards**: the [to-dos](todo.md) you starred today, stacked just above SLEEP, clear of the events.
- **DO TODAY**: your open ASAP to-dos, in the To-do list's order, as many as fit. A star marks the starred ones, a
  square the rest. After the name comes its due date: **Due today**, **Overdue 3 days**. A long name is cut at three
  lines. With none left it says **ALL CLEAR**.
- **BATT** on the bottom edge is the battery.

What it leaves out: calendars you've hidden ([Calendar](calendar.md) › Your calendars), to-dos in Priority and Soon
unless starred, and the **Due: …** bars Calendar draws for to-dos.

## Late in the day

<img src="img/today-night.png" width="268">

The same day at eleven at night. The line is at the top with SLEEP right under it, and the hours below are
tomorrow's.

When the starred cards don't all fit between now and SLEEP they become one card: **TODO**, their names, and **×2**
for how many. After ten at night the cards sit on the SLEEP block, under the line. With no room at all they are a
line, **TODO ×2**.

## Opening it

- **As the sleep screen.** Choose Today in [Screensaver](screensaver.md) (**Utilities › Screensaver**, the **Today**
  card): the Kindle shows it while it sleeps. It stays the sleep screen until you pick another.
- **Awake.** Tap the box at the top right of any screen for the control center, then **Today**. It opens over what
  you were doing, with a **SWIPE UP TO CLOSE** tab at the bottom (the tab isn't on the sleep screen). Swipe up to go
  back. Taps do nothing, so a stray one can't close it.

## Limits

- The page doesn't move while it shows: the NOW line is where it was when the page was drawn.
- Opening Today doesn't sync. It shows what Calendar and To-do already have.
- Nothing opens from it: no event, no to-do. A star is set and cleared in the [To-do](todo.md) list.
- The sleeping hours are fixed at 22 to 07.
- It has no tile in Apps.
