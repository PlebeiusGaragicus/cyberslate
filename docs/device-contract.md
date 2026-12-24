# How the slate behaves

What the slate does as an object: its three states, its light, its buttons, touch and pen, its radios and sound, and
what an app may ask of the system. A change to any of these is held to this page. Where the code does otherwise, the
difference is a row in the outer repo's `docs/open-work.md`; what is still the owner's to decide is the last section
here.

The owner's words, on which it rests: "Instead of a flashy screen with bright colors, it's a slow, intentional and
calming device." "Instead of always being overly focused on power-efficiency, it will stay on standby for you."
"Unlock.. use for hours.. sleep it to lock it." "The system should be low level and very fast.. the app layer should
be sandboxed."

## What follows from them

- **Ready, not thrifty.** A full day of intermediate use on a charge. Nothing in use is switched off early to save power;
  Boondocking is the owner's choice for two or three days away from one.
- **Unlock once.** The lock is asked after a sleep and at no other time.
- **Clean, not fast.** Ghosting is avoided, on colour above all. A half beat for the screen to settle is right.
- **A button does what the screen shows.** A hardware button with nothing on screen for it does nothing.
- **Requests, not commands.** An app asks the system for a thing and the system drops the request when the app
  leaves. No app restores anything.
- **One owner each.** The power state, the light, what a button means, each radio: one place decides, the rest ask or
  listen.

## The three states

| | Awake | Standby | Sleep |
|---|---|---|---|
| For | using it | in a pocket, a bag or on the desk, still with the owner | the owner has left |
| Screen | the full UI | a standby face, never the full UI | the sleep face |
| Finger | works | lights the screen; nothing else | ignored |
| Lifted, moved | nothing | lights the screen | nothing |
| Pen | draws; elsewhere opens a quick note | opens a quick note | ignored |
| Front buttons | what the screen shows | what the standby face shows | nothing |
| Headset button | works | works | nothing |
| Wi-Fi, Bluetooth | on | on | off |
| Screen light | the owner's level | the owner's level | 0 |
| Bezel LED | as below | as below | off |
| Secrets | in memory | in memory | forgotten |

### What moves it

| From | What happens | To |
|---|---|---|
| Awake | a tap of the power button | Standby |
| Awake | 15 minutes untouched, playing or not (Settings changes the time) | Standby |
| Standby | a tap of the power button | Awake, with no lock |
| Standby | nothing has held it for 2 minutes | Sleep |
| Awake, Standby | Sleep in the power pop-up | Sleep |
| Sleep | the power button, then the lock, and nothing else | Awake |
| Sleep | the sleep face's schedule | its face is drawn again, then Sleep |

Standby is held by: a connected headset, audio playing, a recording, a job the system is running (an agent's task, a
sync, a download). The charger holds nothing: plugged in on a desk with the headset gone and no work running, the
slate sleeps. The headset going (switched off, out of range) is how the slate learns the owner has left. While only
a job holds it, the face says so ("Agent working, then sleeps").

SSH is the developer's mode: while a developer or a coding agent is logged in, the slate stays awake. It doesn't go to
standby by itself and it doesn't sleep.

A sleeping slate is off. The headset, the front buttons, a finger, the pen, the cover, and lifting or carrying it
do nothing to it: the power button alone wakes it. On its
schedule (every 6 hours) it fetches public data that needs no key for its sleep face (the bitcoin price, the
mempool) and sleeps again.

Going to sleep forgets every key and secret in memory: the slate is as it was before its first unlock, safe at rest,
and the lock at the wake is what gives the keys back. So nothing that needs a key happens asleep: the core sync
(Apps, below) is skipped, and waits for the unlock. An owner who is lax about this has a Settings switch that keeps
the keys through a sleep; with it on, plugging the sleeping slate in runs the core sync. Until storage is encrypted
at rest, today's lock stands in for all of it.

### The faces

- **Standby face.** The app in front supplies one if it has one (a player, while it plays; a timer). Otherwise the
  system's, chosen in Settings (for now the blurred one). It shows what is happening, and at its foot the dock of
  the two front buttons (Buttons, below).
- **While recording in standby**: the live transcription and the recording mark; then the memo as it was saved,
  with the agent's brief of it, until it is put away; then the face it came from.
- **Sleep face.** Chosen in Settings; the Block Clock for now.

## The lock

Asked at the wake from sleep. Never between awake and standby.

## The screen light

- It always fades; it never snaps.
- Awake and in standby: the owner's level. It is off only in a sleep: a slate in standby is in use, by its buttons
  and by voice, and in the dark its screen has to be seen.
- **Handled in standby**: a slate that is lifted or carried, whose screen is touched by a finger or the pen, or
  whose front button is pressed, is in its owner's hand. If its light is at 0 it is lit at 1, until half a minute
  after the last of these, so that the screen can be seen in the dark. Nothing else changes: it stays in standby,
  and the screen answers no finger. Awake the level is the owner's and none of this lights it; asleep nothing does.
- **Night Shift** (21:00 to 06:00, changed in Settings): the level is never under 1, awake and in standby; it sets
  its own warmth. It switches dark mode only if its own switch for that is on.
- Warmth is the owner's, or Night Shift's in its hours. An app showing pictures in colour may ask for none while it
  is in front (Images).
- No app sets the level. A player has no dimming of its own: standby is how long audio is listened to.

## The bezel LED

Blinking: recording. Steady: something waits for the owner (Messages only, for now). Off in sleep. Never for charging.

## Buttons

### The power button

A tap moves between awake and standby, and stops nothing: a recording or a conversation in front goes on through
the standby, shown as it is. A hold opens the power pop-up, a card of its own in the middle of the screen
(not the control center): Sleep, Restart, Power off, Return to Kobo. While the button is still held it warns that it
is safe to let go, and counts down to the forced restart the hardware makes by itself (20 to 40 seconds, below
anything the software decides), so that one is never a surprise.

In standby the button's place is marked on the screen beside it, in the top right corner: a grey disc with the power
sign. It is the way back to awake, on a face and on a session alike.

The cover's sensor does nothing. For an owner with a cover (a setting, not built): the cover gives standby and the
power button sleep.

### The front buttons (left, right)

A button that does something has a mark on the screen above it: the dock, at the foot of the screen. Over each
button, from the middle of the screen out: what a press does and beside it, in the same outline, what two
quick presses do; and at the edge, in an outline of its own since it is another matter, what a hold does. Each has
its mark (a dot, two dots, a bar). A place is drawn only where the button does that now, so the dock changes with
what is going on: Save is there only while there is a turn to end, and Mute becomes Unmute.
Grey is a press that has nothing to do at this moment (Pause, with nothing playing). While a button is held, its
hold's place fills from the edge towards the button, and the hold is done when it is full. No sentence explains a
button: what the dock shows is what the button does.

The dock has two sizes.

- Whole, where the buttons run something: standby's face and its sessions, a player's own screen, and a screen that
  gives a place a use of its own. It is the same awake and in standby and in the same place, so that a tap of the
  power button moves nothing of it. A player's: Pause and Play, and its skips pressed twice. An app's own: on a
  Journal entry, written or spoken, the right button held is Share, which gives it to the Agent. Awake a place
  also answers a finger, doing what the button does; in standby it is drawn and never touched.
- Marks, where the buttons turn pages (Apps, every list, Books' shelf, a book's page): the same places at half the
  size, low on the edge of the screen. They say what the buttons would do and are not buttons: no finger is
  answered, and the screen above keeps its room. ‹ Page and Page ›, and between them where it is of how many (dots
  up to four pages, the number beyond). A list of one page has them too, Page grey, since the hold is still the
  button's. Under a page that is read they are grey, as its title and its percent are, and say no place: that is
  at the top.

At the left edge always the hold, Record: a voice memo, awake as in standby. In Journal it reads "+ New", since
there it makes an entry, and so it does over an exchange in standby, where it begins another. At the right edge
on a standby face, Note: a quick note, for the pen. Upright, where the buttons are at the screen's side and not under it, there are no places: only where a
screen is in its pages.

The buttons are read one way everywhere. Let go within a second it is a press; still down at a second it is a
hold, done then and not when it is let go. Where two presses mean something (a player's skips), a press waits
a third of a second after it is let go, and a button that goes down again in that time is the second of two: so a
skip never pauses, and the pair need not be hurried. A press that changes what a player does is heard in the
headset (the player's click, as for a tap on its screen), so that it is known to have taken effect; one that
changes nothing (Play while it plays, Pause while it is paused) is silent. A page turned on a screen whose dock
shows its pages is heard too, a tick, and so is a screenshot, two notes. Nothing about them is set but
which side turns to the next page (Settings › Buttons, which otherwise only shows these rules).

| Where | Left | Right |
|---|---|---|
| Awake: pages or a list | previous | next |
| Awake: a player's own screen (not its list) | pause; twice: skip back | play; twice: skip forward |
| Awake: nothing marked | nothing | nothing |
| Awake, over any app: held | a recording starts | a quick note; held again: put away |
| Awake or standby: both held 2 seconds | a screenshot; in standby, where no card can be answered, it is kept in Images at once | |
| Standby: something in a player | pause; twice: skip back; held: a recording starts | play; twice: skip forward; held: a quick note |
| Standby: nothing in a player | held: a recording starts | held: a quick note |
| Standby: a quick note | the page before; held: a recording starts | the next page, and after the last a new one, once something is drawn on that one; held: saved and put away |
| Standby: recording | a press mutes; held: a new recording | a press ends the turn (Save, Send); held: put away |
| Standby: muted | a press unmutes; held: a new recording | a press ends the turn (Save, Send); held: put away |
| Standby: a memo saved, or the agent has answered | a press speaks on (a saved memo with no words yet: a new recording); held: a new recording | held: put away |
| Standby: the agent answering | a press interrupts it and speaks; held: a new recording | held: put away |
| Standby: a chat whose call has ended, or a microphone that did not open | a press tries again: the same chat goes on | held: put away |
| No microphone connected | a short message saying so | |

In standby each button keeps one job, so that it can be worked without a look at the screen. The left one is the
microphone: held, a new recording, always, and the exchange that was in front is closed and kept; pressed, it opens
and shuts (Mute, Unmute, and Interrupt while the agent answers). The right one is what becomes of what was said:
pressed, the turn ends (a memo is saved, a turn of a conversation is sent); held, the exchange is put away (Close)
and the face is standby's own again, with what was playing and its buttons. Nothing is lost by putting it away:
what was recorded is saved, and the chat is kept in the agent's history.

A call ends when its headset goes: it has no voice and no microphone without it. A chat that is typed, with no
headset, is a screen like any other: standby puts its face over it.

Awake, two holds are the system's, the same over every app: the left button held starts a voice memo (the dock's
Record, where a screen draws the dock), the right button held opens a quick note, which has no mark, and held again
puts it away. An app that gives the right one's hold a use of its own (Journal's Share) keeps it.

### The headset's button

While a headset is connected, whatever is on screen: a press plays or pauses; a hold opens a recording at once.

## Touch

- A press inverts exactly the control drawn; the screen changes once; then the clean-up refresh. A tap made before
  the clean-up refresh is dropped (a Settings switch, to compare it with taking taps as soon as the screen is drawn).
- Two gestures belong to the system and to no app: a swipe down goes Home; a swipe down that starts over the control
  center opens it.
- No swipe goes back. Back is a button.
- A swipe turns a page or scrolls a list, where the app allows it (Scratch turns pages by button; a setting).
- Lifting the slate wakes nothing. In standby it lights the screen, as a finger on it does (The screen light).

## The pen

The pen draws, and selects the controls of a drawing surface. It is not a finger anywhere else. Touched to the
standby face or to a screen that isn't for drawing, it opens a quick note: a fresh page. Its eraser end and its side
button are each app's to use.

## Quick entry

A recording begun from the headset (a quick voice recording) and the pen's quick note are laid over the app in front,
which is paused. In standby both stay in standby: nothing on the screen answers a finger, in a pocket or in the rain.
For a recording the front buttons are all there is, and nothing drawn is a button to touch (a quick note has the
pen as well: below): the screen shows the whole exchange as
it happens, the owner's words as they are transcribed, a mark for whose turn it is, the agent's answer, and at its
foot the dock of what the two buttons do now. Left is the microphone; right ends the turn. The microphone shut in
the middle of a turn is said so that it can't be missed: MUTED, white on black, across the screen.

A recording is the first turn of an exchange. The right button ends it: the memo is saved as a Journal entry, and
stays on the face with the agent's turn under it, its brief of what was said, as it comes. From there it is the
owner's turn again: the left button speaks on, in a chat with the Agent that begins with the memo and the brief, its
answers spoken in the headset; or, held, begins a new recording. An exchange stays on the face, to be glanced at or
shown, until the right button is held, a new recording is begun, the power button is tapped (awake, on the memo's
own screen or in that chat), it has been left for two minutes with its microphone shut and nothing being answered
(it is put away, a muted memo saved as it goes; one whose microphone is open is never put away), or the slate
sleeps because the headset has gone: it ends with that standby, and the wake finds what was under it. Ending one returns to where it was begun, the standby face included. A recording pauses audio that was
playing and the audio goes on after it. Awake, a recording's Send asks which agent: the Assistant, which is
personal and whose settings stay as they are, or a one-off question that is thrown away when it is answered.

A quick note is a fresh page for the pen. The right button held opens one. Awake it is laid over the app in front:
the pen draws, a finger works its tools, and the button held again, or ✕, puts it away with the app in front as it
was; a control center or a card that was up closes first. On a standby face (the dock's Note) it is the same: a
page of Scratch, in the notebook it keeps for them, laid over what is in front and shown in place of the face. The
slate stays in standby: the pen draws and picks the page's tools, and a finger does nothing. A press of a button
turns its pages: after the last, a new one, once something is drawn on that one; a press with no page to turn to
is grey. The right button held again saves it (the hold that opened it shuts it) and the face is back, with what
was playing and its buttons, over the app that was in front as it was: a Scratch that was open is on its own page
again. Every stroke is kept as it is made, so nothing is lost however it ends: by that hold, by five minutes with
nothing drawn (put away), or by the slate's sleep, which the pen puts off while it draws. The power button on a
note: awake, on that page, which is then Scratch's own: a finger works its tools and ✕ closes it. The next quick
note is a new page, or the last one if nothing was drawn on it.

## The screen

- Landscape only, the buttons at the bottom.
- Text and controls are black and white. A picture is always in colour (covers, artwork, screenshots, thumbnails,
  what a model drew). A control is in colour only where the colour means something (delete, the battery).
- The full flash: on entering and on leaving an app, and after a count of redraws that Settings changes.
- Animation is not for the UI. It is for a few things: a lesson, the Genie arriving, drawing, Eyeball.

## Radios

- Awake and standby: Wi-Fi and Bluetooth on. Sleep: off.
- **Boondocking**: Wi-Fi stays off and nothing turns it on.
- Plugged in, and not Boondocking: Wi-Fi comes on to join and sync.
- 15 minutes without finding a network: Wi-Fi off, until the slate is plugged in, comes back to awake, or is asked.
- 15 minutes with nothing connected: Bluetooth off, until it is switched on (Settings › Bluetooth can switch this off).
- A saved network can be marked as a phone's hotspot: the slate then keeps the link busy, so that the phone doesn't
  stop serving it while the slate sits in standby.

## Sound

Nothing makes a sound by itself. There is no microphone without a headset. Audio stops when its app is left, and
goes on through standby.

## What waits for the owner

A bubble on an app's tile says work finished while the owner was elsewhere (a picture drawn, an answer ready).
Only Messages lights the LED, for now.

## Apps

- Every app is Python on the SDK; C is the system. The SDK is the line between them.
- An app that isn't in front does nothing. What goes on without it is the system's: a job, a sync.
- **Sync.** An app syncs when it is opened. The **core sync** is the system's, and the owner never thinks of it:
  the sleep face's data, Messages, the to-do list and calendar, recordings waiting to be transcribed and summarized
  (sent at the next Wi-Fi). The control center's Sync pulls everything for every app, and only when the owner taps it
  (before a trip). A job or a sync holds standby for as long as it runs: there is no limit.
- **No place is restored.** An app opens at its start: its list has the latest thing first (Books, Storytime), or a
  Continue button plays the last thing in one tap (the Academy, Podcasts).
- **An app may ask for**: a job; the front buttons, while it shows them; no warmth; the network; the microphone,
  through the system's recorder; a bubble on its tile; its own standby face; a sleep face.
- **An app never**: sets the light, switches a radio, sleeps or wakes the slate, reads a key or another app's data.
- **A crash** shows a screen saying what happened, with a way to the Genie to diagnose it. A ticket is filed and the
  logs are kept for a coding agent.

## How the system is built to keep this

| Layer | What it is | What it decides | Where |
|---|---|---|---|
| Apps | Python on the SDK | what to show, what to ask for | `pyapps/`, `vibe/`; the C apps in `src/apps/` until each is ported |
| What an app may ask | the SDK | nothing: it carries the asking | `py/`; `src/shell/os.h` for the C apps that remain |
| Policy | what an event means now: a press, a time untouched, the headset going | the meaning, in one place a kind of event | the shell, `src/shell/` |
| Services | one owner a thing | that thing's state | the power state, the light and the LED: `cyberslate-powerd`; Wi-Fi: `cyberslate-netd`; Bluetooth and the headset: `cyberslate-btd`; the screen, touch, the pen, what is in front: the shell |
| Drivers | "set the light to N", "here is a key" | nothing | inside each service: the only code that names the hardware |
| The device | the Kobo Libra Colour's kernel | | `docs/kobo-libra-colour.md`, `docs/own-stack.md` |

- A service owns its state. Nothing else keeps a copy to decide by: it asks, or it is told.
- An app's request lasts while the app is in front, or alive. The system drops it; the app restores nothing.
- The power daemon decides by itself only when no shell is listening: a shell that has crashed never leaves the slate
  unable to sleep or wake (the way back, `docs/own-stack.md`).
- It is cyberslate, built for one device. The device is named only below the services' line and in its two documents.
  Bringing it to another e-ink device is a rework of the drivers by that owner's coding agent, not a second path
  through this tree.
- What is rebuilt gets a check that runs on the slate: `tools/check.sh` runs against stand-ins for the daemons.

## Still the owner's to decide

| What | Assumed here until said |
|---|---|
| Pictures waiting to be drawn (a quick note's scribble and its spoken prompt, sent to the server) as part of the core sync | not yet |
| A minimum light of 1 whenever it is dark by an ambient light sensor (a Night Shift switch) | the hardware notes list no such sensor: to be looked for on the device |
| Wi-Fi switched off by the owner (the control center, Settings › Wi-Fi) | it stays off until the owner switches it on: the charger, the retry and the sync leave it |
| A second radio mode beside Boondocking: No emissions (Settings › Bluetooth) | kept: Wi-Fi and Bluetooth off and held, the charger included |
| The control center's Wi-Fi switch while the slate hosts a network of its own (Web Config, Audiobooks' hotspot, Cashu's receive, Piggyback) | the tile names the host; the switch asks before ending the network, and for Piggyback opens its screen, where its Stop is; a radio mode's off does not ask |
| Swipe Home while a keyboard is up | the swipe is the screen's; Home is the header's, or the keyboard put away first |
| Where the Home swipe starts | within the top edge of the screen (78 units), running 200 or more; any other swipe down is the app's |
| Swipes that close: a book's sheet and the audiobook's AI screen (down), Calendar's Today (up), a confirm card (any) | kept, as the only swipes that close something |
| A book turned upright (Books' Aa sheet: Landscape, Right hand, Left hand) | kept: a book's page alone may be turned |
| Home's tile icons in colour (three of them) | kept; Home's pages turn without the full flash |
| The headset's button pressed again while a memo records | it pauses the memo; the notebook stays up and nothing is saved until Save |
| How long standby's light stays lit after the slate is handled, and whether it should be out when the slate lies still | 30 seconds; no: the owner's level throughout |
