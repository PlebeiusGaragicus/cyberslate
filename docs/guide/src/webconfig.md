# Web Config

The Kindle's settings in your phone's browser: AI keys, calendars, Wi-Fi networks. Long addresses
and keys are easier to paste on a phone than to type on the Kindle.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

Apps › Utilities › **Web Config**. **‹** closes it, and closing it ends the page: it works only while this screen is
open. The Kindle stays awake while it's open.

## On your Wi-Fi

> app apps KAPPS_PREVIEW=1
> tap 292 852
> wait 1
> tap 466 676
> wait 1
> shot home

When the Kindle is on Wi-Fi, the page is served there. Scan the code with your phone's camera, on the same Wi-Fi, and
the settings open in its browser. The address is under the code, for a computer.

The address has a long random part, new each time you open Web Config: only someone who can see this screen can open
the page.

**Connect directly instead** is for a network that keeps its devices apart (many cafés and hotels do), or a phone
somewhere else.

## Directly

> app apps KAPPS_PREVIEW=1 KAPPS_WEBCONFIG_DIRECT=1
> tap 292 852
> wait 1
> tap 466 676
> wait 1
> shot direct

With no Wi-Fi, or after **Connect directly instead**, the Kindle makes a Wi-Fi network of its own, with a password,
and leaves yours meanwhile. "Making the Kindle's own Wi-Fi network…" shows while it starts.

1. Scan **1. Join** with the phone's camera: the phone joins the Kindle's network. Its name and password are under
   the code.
2. Scan **2. Open**: the settings open in the browser. Any address typed in the browser leads there too.

The Kindle's network stops by itself when the Kindle sleeps or after 30 minutes. The screen says so, with **Start the
Kindle's network again**. Closing Web Config puts the Kindle back on your Wi-Fi.

The addresses and passwords in these pictures are invented: the Mac has no Wi-Fi for the page to be served on.

## The page

On the phone, **CyberSlate settings**, a box a part, each with its own **Save**:

- **AI endpoint**, for the Bot, Quizme and Papers: the URL, the API key, the model, its context in tokens and
  **Thinking**.
- **ABVStudio**, for Storytime, Photos and Read Along's voices: each one's URL and key. Blank keys use the AI
  endpoint's.
- **Calendars**: one a line, a name, a space, then the calendar's secret iCal address; and the three settings New
  event uses to add an event.
- **SSH from a computer**: **Make the key** makes a key that logs a computer in to the Kindle, then the page has it
  to download, with the steps. Anyone with the key can log in: forget it on the Kindle (SSH › Add a computer) when
  you're done.
- **Add a Wi-Fi network**: a name and a password, 8 to 63 characters (none for an open network). It's added when you
  close Web Config.

A key is never shown: the field says the last four characters of the one set. A blank field keeps what's there; a
single **-** clears it. Each **Save** says what it saved, and it's in use at once.

The Kindle's screen lists what was saved, under **Saved from the phone**.

The page itself is the phone's, not the Kindle's, so it isn't pictured here.
