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

- **Ready, not thrifty.** A full day of intermediate use on a charge. Nothing is switched off early to save power;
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
| Finger | works | ignored | ignored |
| Pen | draws; elsewhere opens a quick note | opens a quick note | ignored |
| Front buttons | what the screen shows | what the standby face shows | nothing |
| Headset button | works | works | nothing |
| Wi-Fi, Bluetooth | on | on | off |
| Screen light | the owner's level | fades to 0 after 2 minutes | 0 |
| Bezel LED | as below | as below | off |
| Secrets | in memory | in memory | forgotten |

### What moves it

| From | What happens | To |
|---|---|---|
| Awake | a tap of the power button | Standby |
| Awake | 15 minutes untouched, playing or not (Settings changes the time) | Standby |
| Standby | a tap of the power button | Awake, with no lock |
| Standby | nothing has held it for 2 minutes | Sleep |
| Awake, Standby | Sleep in the power menu | Sleep |
| Sleep | the power button, then the lock | Awake |
| Sleep | the sleep face's schedule | its face is drawn again, then Sleep |

Standby is held by: a connected headset, audio playing, a recording, a job the system is running (an agent's task, a
sync, a download). The charger holds nothing: plugged in on a desk with the headset gone and no work running, the
slate sleeps. The headset going (switched off, out of range) is how the slate learns the owner has left. While only
a job holds it, the face says so ("Agent working, then sleeps").

A sleeping slate is off. The headset, the front buttons, a finger, the pen and the cover do nothing to it. On its
schedule (every 6 hours) it fetches public data that needs no key for its sleep face (the bitcoin price, the
mempool) and sleeps again; anything that needs a key, the Studio above all, waits for the unlock. Going to sleep
forgets every key and secret in memory, so that the lock at the wake is what gives them back. Until storage is
encrypted at rest, today's lock stands in.

### The faces

- **Standby face.** The app in front supplies one if it has one (a player, while it plays; a timer). Otherwise the
  system's, chosen in Settings (for now the blurred one). It shows what is happening, and a label above each front
  button that does something.
- **While recording in standby**: the live transcription and the recording mark, then the face it came from.
- **Sleep face.** Chosen in Settings; the Block Clock for now.

## The lock

Asked at the wake from sleep. Never between awake and standby.

## The screen light

- It always fades; it never snaps.
- Awake: the owner's level. Standby: it fades to 0 after 2 minutes. Back to awake: it fades to what it was.
- **Night Shift** (21:00 to 06:00, changed in Settings): awake, the level is never under 1; it sets its own warmth;
  in standby, moving the slate brings the light to 1.
- Warmth is the owner's, or Night Shift's in its hours. An app showing pictures in colour may ask for none while it
  is in front (Images).
- No app sets the level. A player has no dimming of its own: standby is how long audio is listened to.

## The bezel LED

Blinking: recording. Steady: something waits for the owner (Messages only, for now). Off in sleep. Never for charging.

## Buttons

### The power button

A tap moves between awake and standby. A hold opens the power menu: Sleep, Restart, Power off, Return to Kobo, with a
line that it is safe to let go. Held on, the menu counts down to the forced restart the hardware makes by itself
(20 to 40 seconds, below anything the software decides), so that one is never a surprise.

The cover's sensor does nothing. For an owner with a cover (a setting, not built): the cover gives standby and the
power button sleep.

### The front buttons (left, right)

A button that does something has a mark on the screen above it. For pages and lists (Books, Papers, Scratch) the mark
is minimal, on the edge, and is also where the page or the place in the list is shown. For recording, the Assistant
and a player it is a large label.

| Where | Left | Right |
|---|---|---|
| Awake: pages or a list | previous | next |
| Awake: a player's own screen (not its list) | pause | play |
| Awake: nothing marked | nothing | nothing |
| Standby: audio playing | pause | play |
| Standby: nothing playing | start recording | nothing |
| Recording | stop and save | send to the agent: it becomes a chat |
| Recording in Journal | continuous recording on or off | |
| No microphone connected | a short message saying so | |

### The headset's button

While a headset is connected, whatever is on screen: a press plays or pauses; a hold opens a recording at once.

## Touch

- A press inverts exactly the control drawn; the screen changes once; then the clean-up refresh. A tap made before
  the clean-up refresh is dropped (a Settings switch, to compare it with taking taps as soon as the screen is drawn).
- Two gestures belong to the system and to no app: a swipe down goes Home; a swipe down that starts over the control
  center opens it.
- No swipe goes back. Back is a button.
- A swipe turns a page or scrolls a list, where the app allows it (Scratch turns pages by button; a setting).
- Lifting the slate wakes nothing.

## The pen

The pen draws, and selects the controls of a drawing surface. It is not a finger anywhere else. Touched to the
standby face or to a screen that isn't for drawing, it opens a quick note: a fresh page.

## Quick entry

A recording begun from the headset and the pen's quick note are laid over the app in front, which is paused; ending
one returns to where it was begun. A recording pauses audio that was playing and the audio goes on after it. The
quick note ends by "‹ Save" or delete (pen or finger) or by a finger's swipe Home or to the control center; a finger
does nothing else on it.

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
- 15 minutes without finding a network: Wi-Fi off.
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
- **Sync.** An app syncs when it is opened. The system keeps four things current without being asked: Messages,
  recordings waiting to be transcribed and summarized (sent at the next Wi-Fi), the to-do list and calendar, the
  bitcoin price. The control center's Sync pulls everything for every app, and only when the owner taps it (before a
  trip). Nothing of the Studio's is synced while locked.
- **No place is restored.** An app opens at its start: its list has the latest thing first (Books, Storytime), or a
  Continue button plays the last thing in one tap (the Academy, Podcasts).
- **An app may ask for**: a job; the front buttons, while it shows them; no warmth; the network; the microphone,
  through the system's recorder; a bubble on its tile; its own standby face; a sleep face.
- **An app never**: sets the light, switches a radio, sleeps or wakes the slate, reads a key or another app's data.
- **A crash** shows a screen saying what happened, with a way to the Genie to diagnose it. A ticket is filed and the
  logs are kept for a coding agent.

## Still the owner's to decide

| What | Assumed here until said |
|---|---|
| After the right button sends a recording, is the answer spoken at once in the headset? | yes |
| When Wi-Fi tries again after giving up | plugged in, back to awake, or asked |
| A pen quick note begun in standby, saved: back to the standby face? | yes |
| Plugging in while asleep | nothing but the sleep face's own fetch |
| Night Shift today switches dark mode: does that stay beside its light and warmth? | |
| The power menu: today's Shortcuts (Light, Radios, Screenshot, Ticket, Sleep, Power) with more in it, or a small menu of its own? | |
| The front buttons' holds today (left: Shortcuts; right: a voice memo): kept? | |
| The pen's eraser end and side button: the system's, or each app's? | each app's |
| A limit on how long a job or a sync may hold standby | none |
| A minimum light of 1 whenever it is dark by an ambient light sensor (a Night Shift switch) | the hardware notes list no such sensor: to be looked for on the device |
| Lifting the slate to wake it | off; more ideas later |
