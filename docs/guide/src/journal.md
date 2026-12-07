# Journal

A place for whatever is on your mind: notes, thoughts, a line about your day, and voice memos spoken into your
headphones. It all stays on the Kindle. Only what you write or say is here: a bookmark you make while listening or reading is kept by its own app (Podcasts' **Bookmarks** tab;
the **Bookmarks** list in the Audiobooks and Read Along players), with its note.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The list

> app journal
> wait 1
> shot list

Open **Journal** from Apps.

- Newest first, each day under its own heading: **Today**, **Yesterday**, then the date.
- Each entry shows its time and up to four lines of its text; tap it to read the rest or change it.
- Drag the list to scroll it.
- **+** writes a new one.

## An entry

> app journal
> tap 400 217
> wait 1
> shot entry

- Its date and time at the top, the text below. Tap the text to put the cursor there and type.
- **‹** closes it and saves what you changed; it says **Saved in Journal**. There is no Done
  button: closing it is saving it.
- Clear all the text and close it, and the entry is deleted.
- **Share with Agent** (an entry with words): a spoken call with the Agent through your headphones that begins with
  them (with no headphones for calls, the Agent's chat).
- The bin, at the right of the top bar (as on a voice memo), deletes it: a card asks first, with Delete away from
  where your finger was.

## Its date

> tap 380 145
> wait 1
> shot date

Tap the date for a month. Tap a day to move the entry there; the time stays. **‹** and **›** go to the month before
and after, **Cancel** or a tap outside leaves it as it was. Today has a ring.

## A new one

> app journal
> tap 534 44
> wait 1
> type Bought a second-hand kiln shelf. The crack is only cosmetic, apparently.
> shot new

Tap **+**: the keyboard is up at once, and the entry is dated now. Type, then **‹**. A new entry with nothing
written isn't kept. [Keyboard](keyboard.md) says how the keyboard corrects and suggests.

From any screen, **Dream catcher** in the control center opens a quick note like this one over whatever you were
doing; **‹** goes back there.

## Voice memos

A voice memo is a thought said out loud into your Bluetooth headphones' microphone: the recording is kept in Journal
as an entry, and its words are written out for you (over Wi-Fi, by ABVStudio).

What it needs:

- **Headphones that work for phone calls, connected to the Kindle.** The Kindle has no microphone of its own; the
  headphones' call microphone is used.
- **The headset mic switched on**: hold **Bluetooth** in Utilities, **Headset mic** (on by default). It runs the
  CyberSlate's own Bluetooth stack; switching it restarts Bluetooth, so the headphones drop for a few seconds.

There are two ways to start one.

**From your headphones, anywhere.** Hold the headphones' voice-assistant button (the one that would call up a phone's
assistant). Journal opens over whatever you were doing and starts recording at once. Press the button again to stop.
It does nothing while the Kindle is locked.

**From a note.** In a new note (**+**), **Voice memo** is at the right of the top bar while headphones with a microphone are
connected. What you typed goes first in the memo's entry.

> app journal KAPPS_HEADSET="60 80 1 6" ROSSINI_MIC_CMD=$ROOT/tools/fake-mic.sh
> tap 534 44
> wait 1.5
> type Ideas for the garden
> tap 460 44
> wait 2.5
> shot voice

Either way, **one beep** in your headphones says the microphone is listening: talk after it. The beep waits for the
headphones' microphone to really send, so nothing you say after it is lost; on most headphones it comes a second or
two after the press.

- The dots move with your voice while it records. Under your words, **Recording · 1:20** says how long it has been
  recording, in steps of ten seconds.
- **Stop**, the headphones' button or the power button ends it, and so does saying "stop recording" at a pause.
  **Two beeps** say it has stopped. Nothing else does: a tap beside the card, a swipe, or the swipe up to Apps does
  nothing while it records (the swipe up shows a note for a moment: **Recording in progress**, *Stop recording to
  return to the home screen*), so a memo is never cut off by accident.
- With Wi-Fi on (and **Auto-send for transcription**, below), the words appear under the dots as you go: a piece is
  written out at each pause.
- A memo can be up to an hour long. It is written to the Kindle as it records, so a flat battery or a closed app
  keeps what was said; Journal mends it the next time it opens.
- The power button, or the headphones' Play button, while a memo records: it stops and is saved first.

**After Stop** the card goes and a note says **Saved in Journal**: you're back where you were, with Wi-Fi or without.
With Wi-Fi on (and **Auto-send for transcription**), the last piece's words come a few seconds later, and then, with
**Agent brief** on, the Agent's brief of the memo (below). With no Wi-Fi its words are fetched once
Wi-Fi is back. To talk it over with the Agent, open the memo: **Continue with Agent** (or **Share with Agent**).

## A voice memo, opened

> app journal seed=$ROOT/tools/guide-seeds/memo
> shot memolist
> tap 400 382
> wait 2
> shot memo

A memo has the microphone beside its time in the list; once the agent has briefed it, its row starts with the brief's
kind and title, in bold until you open it. Open it for:

- The top bar: the brief's title (cut with … where it meets the bin; "Voice memo" until there is a brief) and the
  bin, which asks first.
- A player: the slider, with the time played and the time left under its ends and the speed (**−** and **+**)
  between them; beside it play and pause, large, with back 15 s and forward 15 s, smaller, either side.
- **Transcribe**, while it has no words yet: sends it to be written out now.
- Its words in a dotted bubble, four lines at a time. While it plays, the sentence being heard is underlined, and
  when the words reach the bubble's last line it turns the page to the next four. Tap the bubble (**Read along ›**)
  for all of the words on a page that scrolls; there, a tap on a sentence plays from it.
- **Agent synopsis** under the bubble, with **Continue with Agent ›** beside it: the memo's kind (an idea, a to-do,
  an event, a question, a ticket, a note) with its day and time, its points with your own words quoted, any to-do,
  event or ticket it holds as a draft, and for a question the answer and the pages it came from. Where the screen
  ends, **Continue reading ›** (or a tap on it) shows it all.
- **Continue with Agent**: the Agent's chat, begun with your memo and the brief as its first answer. Ask on from
  there: change a draft, add it ("add that to my to-dos": the Agent asks first), or a follow-up question.

Its words can't be typed over (they are what was said). With **Agent brief** off, its day and time are under the
bubble and **Share with Agent** at its foot.

On Journal's page in Apps (hold its tile):

- **Auto-send for transcription**: on, every memo is written out as soon as Wi-Fi is on; off, only when you tap
  **Transcribe**.
- **Agent brief** (on): each memo's words go to your own ABVStudio's model (Qwen4 MoE), never to a paid or outside
  one, for its brief. It runs by itself after the words come: when Wi-Fi comes up, when you plug the Kindle in
  (Wi-Fi comes on while it charges, asleep or awake, unless you or a mode such as Boondocking hold it off), and as
  Journal opens. It may search the web (a few searches a memo). It only drafts: nothing goes on your calendar or
  to-do list by itself. A memo of under eight words gets none; one older than three days gets one when you tap
  **Make a brief**. Off: no briefs, and **Share with Agent** at the memo's foot as before.

## Screenshots

With the power button set to take screenshots, a screenshot's **Journal** makes a new entry with the picture beside
the text. Tap the picture to see it whole, and tap again to go back. An entry with a picture stays even with no text;
deleting the entry deletes its picture.

## Limits

- No search, no tags, no sync: the journal is one file on the Kindle, and only this Kindle has it.
- A memo's words need Wi-Fi (or a phone linked with Piggyback) and the ABVStudio key; the recording itself never
  needs the internet.
- Only headphones that work for calls can record. One recording at a time on the whole Kindle: not during dictation
  or a voice call.
- The time of an entry can't be changed, only its day.

## If it stops

Journal is written in Python and runs as its own program. If a new version of it fails, the CyberSlate goes back to
the last version that worked (a small note says so); if there is none, the screen says **Journal stopped** and what
went wrong, with **Open it again**, and **✕** always leaves. The details go to `logs/pyapp-journal.txt`, and a
crash files a [Vibe code](vibecode.md) ticket by itself (what went wrong, where, and the screen as it was; a note says
its number), once while that ticket is open.
