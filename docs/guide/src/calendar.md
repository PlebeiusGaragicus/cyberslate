# Calendar

Your calendars on the Kindle, by the day, the week and the month, with the to-dos that are due on them. It reads
calendars you already keep somewhere else (Google Calendar, or anything with an iCal address) and shows the copy it
last downloaded, so it works without Wi-Fi. It can add events to one Google calendar, once that is set up.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

[Apps](apps.md) › **Calendar**. **To-do** in the control center opens it on its To-do tab. **✕** closes it, back to Apps.

Every tab has the same top row: **+** (a new event; on To-do, a new to-do), the sync arrows, then the box that opens
the control center. Under it, the tabs: **To-do** (the [To-do](todo.md) list), **Day**, **Week** and **Month**. The
Calendar tile opens on the last of Day, Week and Month you chose: Month, the first time.

## Month

> app calendar
> wait 2
> shot month

- Five weeks, starting with this one. Today's number is in a black pill; the days already past are grey. Where a
  month begins, the day says so: **Dec 1**.
- An all-day event is a black bar across the days it covers. So is anything a day long or longer.
- A timed event is its name on the day it starts, without its time.
- A day shows four at most. **+1** beside its number: one more that didn't fit.
- A due [to-do](todo.md) is an all-day bar, **Due: …**, on its due date. Done ones and ones without a date aren't
  shown.
- Tap a day to open Week from that day. Nothing in Month opens an event.
- **‹ ›** move four weeks, so one week stays in view. A swipe left or up does the same as **›**, right or down as
  **‹**. Away from this week, **Today** appears beside them and comes back.

## Week

> tap 467 125
> wait 1
> shot week

- Five days: today and the next four, today's head in black.
- All-day events are bars along the top, three rows of them. **+1 more** under a day: tap it for that day's Day tab.
- Timed events are boxes on their hours, side by side where they overlap. A tall box also says when it starts. One
  that runs past midnight goes on in the next day's column.
- The hours shown are 7 AM to 10 PM, more when an event is earlier or later.
- The black line with a dot is now.
- Tap an event, or a bar, for its details.
- **‹ ›** and swipes move five days.
- Hold an empty place in the grid: the half hour under your finger is outlined, and New event opens on that day at
  that time when you lift. Hold a day's head, or the all-day rows, for an all-day event.

## Day

> tap 290 125
> wait 1
> shot day

One day: its all-day events listed, up to eight, over its hours. A box starts with its time; a tall one has the
time under the name. **‹ ›** and swipes move a day; a hold on the grid starts a new event, as in Week.

## An event

> tap 300 680
> wait 1
> shot event

Its name, the day, the times and how long, the calendar it's from, then **Location** and **Notes** if it has them.
**‹** goes back.

- A due to-do opens the same way: its name, its due date, **To-do** as its calendar, and its notes. It can't be
  ticked from here.
- **Edit** shows at the top right only on events this Kindle may change (below).

## A new event

> tap 40 44
> wait 1
> tap 465 44
> wait 1
> type Ferry to the lighthouse
> shot new

Tap **+**, or hold a place in Week or Day. From **+** it starts on today when today is in view, else on the first day
shown; at the next full hour today, at 9 AM on another day; an hour long.

- The first line is the name. Enter moves on to **Notes**.
- **Date**: tap for a month, then tap the day.
- **All day**: the switch. On, the times go away and the event is that one day.
- **Starts** and **Ends**: tap for the time. Moving the start moves the end with it, so the length stays. An end at
  or before the start counts as the next day and says so.
- **Save** sends it to Google and closes. The event is in Calendar at once.
- **‹** leaves without saving and doesn't ask.

> tap 300 251
> wait 1
> shot date

**‹ ›** or a swipe left or right change the month. **Cancel**, or a tap outside the card, leaves the date as it was.

> tap 30 44
> wait 1
> tap 300 382
> wait 1
> shot time

An hour, **AM** or **PM**, and minutes in fives, then **Done**.

What Save needs:

- **A name.** Without one it says "Give it a title first."
- **Wi-Fi, already on.** Save doesn't turn it on: it tells you to tap the Wi-Fi icon and Save again.
- **A script of your own in your Google account**, which this Kindle sends the event to. It writes to one calendar
  of yours and nothing else. Its address, its token and the name you gave that calendar here go in under
  **Utilities › Web Config**, in **Calendars**: the three **New event** lines. Until they're there, Save says adding
  events isn't set up yet.

## Changing or deleting an event

Events made here are coloured Basil in Google. Those, and any other event you colour Basil there, get **Edit** on
their details, unless they repeat. Every other event is read-only.

- **Edit** opens the same form, as **Edit event**, filled in. Tap a line to bring up the keyboard. **Save** sends
  only what you changed.
- **Delete this event** at the bottom opens a confirmation card in the opposite half of the screen; **Delete** removes
  it in Google, and **Cancel** or a tap outside leaves it.
- Which events are Basil is asked after each sync, so one you've just coloured gets Edit after the next sync.

The Mac can't reach Google, so Edit isn't pictured.

## Your calendars

> app apps:info:calendar
> tap 680 525
> wait 1
> shot settings

In Apps, hold the **Calendar** tile. Up to eight calendars, each a name and its secret iCal address.

- The switch shows or hides a calendar, here and on [Today](today.md). A hidden one still syncs. Garden-club is
  hidden in the picture.
- Tap a calendar to change its line; clear the line and **Save** to remove it.
- **Add a calendar**: a name without spaces, a space, then the address. In Google Calendar the address is under
  Settings › the calendar › Secret address in iCal format. Anyone who has it can read that calendar.
- **Utilities › Web Config** has the same list, to fill in from a phone's browser.

With no calendars it is a plain calendar: the grids, your due to-dos, and **+**. With calendars added and nothing
downloaded yet, it says **No data yet** and to tap the sync arrows.

## Syncing

Calendar downloads each calendar whole and keeps the copy. What you see is always the copy.

It downloads:

- when you tap the sync arrows, which also sync the To-do;
- when Calendar opens and its copy is over an hour old;
- with the CyberSlate's sync of everything (**Sync** in the control center).

The arrows tell you how it went: black and turning while it runs, grey with a **✓** when the calendars and the To-do
both worked, grey with a **!** when either failed. Plain grey: the To-do hasn't synced yet, or a to-do you changed
is waiting to be sent.

The arrows and the download on opening don't turn Wi-Fi on: they use Wi-Fi if it's on and fail if it isn't.

## Limits

- No reminders: nothing rings or pops up before an event.
- A new event has a name, a day, times and notes. No place, no repeat, no guests, and an all-day one is a single day.
- You can't choose which calendar a new event goes to: it is the one the script names.
- No search, and no list of what's coming: Day, Week and Month only.
- Emoji in an event's name aren't drawn. A name that is only emoji shows as **(emoji)**.
- Repeating events show, each time they fall; they can't be changed from here.
