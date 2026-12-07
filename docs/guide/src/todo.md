# To-do

A list of things to do, in the order they matter: what's due soonest and what you've starred comes first. It lives on
the Kindle and, if you set it up, syncs both ways with iPhone Reminders.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

The To-do is the first tab of [Calendar](calendar.md): [Apps](apps.md) › **Calendar** › **To-do**. **To-do** in the
control center opens it from anywhere. It has no tile of its own in Apps.

## The list

> app todo
> wait 2
> shot list

- Three bands: **ASAP**, **Priority** and **Soon**. An item that's overdue or due today says so under its name.
- Tap the **circle** to tick an item off.
- Tap the **star** to say "I'll do this today": the starred ones show on Today, the sleep screen. The star is this
  Kindle's alone and lapses the next day.
- Drag the list to scroll it.
- The tabs along the top go to Calendar's Day, Week and Month.

## Ticking one off

> tap 52 399
> wait 1
> shot ticked

The circle fills and the name is struck through; it moves to the end of its band. Tap it again to bring it back.

## One item

> app todo
> tap 320 318
> wait 1
> shot item

Tap an item's name to open it: its name, its band (ASAP, Priority or Soon), a due date and notes. **Done** saves.
**Delete this to-do** opens a confirmation card (**Cancel** / **Delete**) before it deletes.

## A new one

> app todo
> tap 465 44
> wait 1
> type Water the tomato seedlings
> shot new

Tap **+** and type. The keyboard corrects as you go and offers words above the keys; swipe across the letters to
write a word in one stroke.

## Syncing with Reminders

> app todo:settings
> wait 1
> shot settings

The list can sync both ways with a CalDAV list of reminders, such as a Radicale server that an iPhone's Reminders
also uses. Hold the **Calendar** tile in Apps and tap **To-do's sync**, then set:

- **Server**: the list's address (the collection), for example `https://example.org/radicale/me/todo/`.
- **Username** and **Password**: the server's login. The password is shown only while you type it, then as dots.
  It is kept readable by root only and is sent only to that server.

Once it's set up, the list syncs when it opens, a few seconds after each change, when it closes with something
still to send, and whenever the Kindle wakes to sync while asleep (Sync › Updates while asleep). The arrows in the
header show a sync running, then ✓ or !; tapping them syncs now. Without Wi-Fi, changes wait and go with the next sync.
If the same item was changed on both sides, the server's version wins. The star stays on this Kindle.

If the server refuses the login, the list says **Wrong CalDAV password** at the bottom and stops trying until you set
a new one (servers can lock an address out after a few wrong passwords).

