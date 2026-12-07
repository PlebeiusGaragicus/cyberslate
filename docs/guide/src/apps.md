# Apps

The CyberSlate's home screen: every app as a tile, the time, and the way back to Amazon's Kindle. Everything else on the
CyberSlate opens from here and closes back to here.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

From Amazon's Kindle, swipe up from the bottom edge of the screen. It works on Home and in the Library. On a book's
page the first swipe up brings Amazon's toolbars; swipe up once more from there. With [Start up](startup.md) set to
**Apps**, the Kindle turns on into this screen.

From any app, swipe up the whole screen, from the bottom edge to the top, to come back here, however deep in the app
you are: it does what the app's **✕** does. The swipe has to start at the very edge (within about 9 mm) and lift off
in the top fifth of the screen; a shorter one, or one that starts higher, is the app's own (a page turn, a scroll). It does nothing while the keyboard is up (the edge is the keyboard's), on the lock
screen, or while marking up a screenshot.

Inside an app, **‹** at the top left goes back a screen and **✕** closes the app. No swipe goes back: a swipe right
only turns a page back where there are pages.

## The grid

> app apps
> tap 292 852
> wait 1
> tap 44 44
> wait 1
> shot home

- Tap a tile to open its app.
- Hold a tile for the app's page: what it is, and its settings (below).
- **Kindle** closes Apps and shows Amazon's Kindle, your Library and books, at once. Swipe up to come back.
- **Utilities** is a folder of settings and tools (below).
- **Calendar** holds the To-do too: its first tab. There is no To-do tile; **To-do** in the control center opens
  Calendar on that tab.
- **Messages** opens the protocol you chose, and asks which while none is chosen. With White Noise chosen, its tile
  carries the number of unread messages (99+ past 99).
- The order is fixed and the grid is one screen: no pages, no scrolling, no moving tiles. To take a tile off:
  [Hidden apps](hidden.md).
- A new app comes as a folder. Copied to the Kindle (`/mnt/us/rossini/pyapps/`, over SSH), it has its tile here the
  next time this screen comes up: after the app its own `app.json` names, or as the last of the apps. Nothing is
  installed and nothing restarts ([how such an app is written](../writing-a-python-app.md)).

Each tile, with the line its page gives it (Kindle and Utilities have no page):

| Tile | |
|---|---|
| Kindle | Amazon's Kindle: your Library and books |
| [Bot](bot.md) | Ask anything |
| [Messages](messages.md) | White Noise or Bitchat |
| [Papers](papers.md) | the latest arXiv papers |
| [Quizme](quizme.md) | Study decks the AI writes |
| [Journal](journal.md) | The flow of your mind |
| [Calendar](calendar.md) | Plan the future |
| [Read Along](reader.md) | Books read to you |
| Audiobooks | Remember cassette tapes? |
| Podcasts | Listen to the world |
| Storytime | Endless new adventures |
| Pink Noise | Rain, fire, waves… mixed |
| [Photos](photos.md) | ABVStudio's pictures |
| [Bitcoin](blockclock.md) | tick tock, next block |
| [Eyeball](eyeball.md) | How good are your eyes? |
| Cashu | eCash, not here yet (a stand-in, hidden until you switch it on) |
| Utilities | The folder of settings and tools |

## Opening and closing

> press 292 148 pressed

The tile inverts under your finger, then the app opens over Apps.

- **✕** at the top left of an app's first screen closes it, back to Apps. Further in, **‹** goes back one screen.
- Apps itself has no ✕: the **Kindle** tile is its way out.
- Closing the Bot stops an answer that is still coming.
- Podcasts goes on downloading after it's closed.
- If an app freezes, press the power button: if it still hasn't answered five seconds later, it is closed and Amazon's
  Kindle shows. Swipe up for Apps again. The last resort is the Kindle's own: hold the power button for about 40
  seconds and it restarts.
- Holding the power button for about 4 seconds brings up Amazon's own restart menu, as on any Kindle. A press after it
  that doesn't reach the CyberSlate (it has happened once, in a pocket) hands the button to Amazon's side after 6
  seconds, until the next wake: the next press sleeps the Kindle. Three or more presses within a second of each other
  count as two (a bag or pocket), so the two-press sleep still works.

What opening does by itself:

- The Bot, Papers, Quizme, Storytime, Photos and Messages' White Noise live on the internet: opening one turns Wi-Fi
  on if it's off, and Wi-Fi goes off again a while after nothing needs it.
- Opening Apps, Podcasts, Calendar, White Noise or Bitcoin, or coming back to Apps, starts a sync when the last
  one is over six hours old: the calendars, White Noise (while it is the chosen protocol) and the podcast feeds.
- If you turned Wi-Fi off yourself, it stays off: neither of these turns it on.

## The top bar

- The time at the left, 24-hour with no colon: 1030 is half past ten. It turns over with the minute.
- **CYBERSLATE** in the middle: the wordmark (below).
- The box at the right: Bluetooth over the battery, Wi-Fi (over a key while SSH is on) and the light's level as a bar.
  Bluetooth's rune is grey when it's off and black when it's on, with a dot either side while headphones are
  connected, for music or for calls. It changes the moment they connect or drop.
  Tap it for the control center: the light, the radios and a few shortcuts.

Other screens with a top bar have ✕ or ‹ and the screen's name where the time and the wordmark are here, and the same
box at the right.

## The wordmark

- Tap **CYBERSLATE** twice, quickly, for the next lettering.
- The lettering showing stays until you change it: through sleep, closed apps and restarts.
- **Utilities › Wordmark** shows every lettering as a card, eight to a page, the one in use with a heavy frame and a
  filled dot. Tap a card to use it. The arrows at the bottom turn the page, and so does a swipe left; **‹** leaves
  Wordmark.
- Wordmark's own tile shows **CS** in the lettering in use, and About's heading is set in it.

The letterings are font files put on the Kindle, up to 64; they don't come with the app. With none there, CYBERSLATE
is in Audiowide, as in these pictures, a double tap changes nothing and Wordmark says there are none. That is why its
cards aren't pictured here.

## Utilities

> tap 292 852
> wait 1
> shot utilities

The folder's tiles are white, in a ring of dots. Tap one to open it; **‹** goes back to Apps, and
whatever you open here comes back here.

| Tile | |
|---|---|
| Wi-Fi | Networks, on and off |
| SSH | Log in remotely |
| Bluetooth | Headphones or keyboards |
| [Screensaver](screensaver.md) | Kindle's sleep mode |
| Sync | Updates while asleep |
| [Start up](startup.md) | Turn on into Apps or Kindle |
| Button | What the power button does |
| [Power](power.md) | Sleep, Boondocking, radios |
| Battery | Track use over time |
| [Keyboard](keyboard.md) | Key style, swipe typing |
| [Hotspot Hunt](hotspot.md) | Which way is the router? |
| [Unlock](unlock.md) | Slide, pattern or none |
| [Night Shift](nightshift.md) | Dark mode at night |
| [Vibe code](vibecode.md) | Tell the agent what to change |
| [Web Config](webconfig.md) | direct-connect to config |
| [Wordmark](#the-wordmark) | CYBERSLATE's lettering |
| [Hidden apps](hidden.md) | Apps you don't use, off |
| [About](about.md) | This build and this Kindle |
| [Cover](cover.md) | A sleep cover, or none |

## An app's page

> app apps
> hold 466 324
> wait 1
> shot page-calendar

Hold any tile but Kindle and Utilities, in the grid or in the folder. The page has the tile, the app's name and its
line, the app's own settings if it has any, and **Open** at the bottom. ✕ (‹ on a utility's page) goes
back.

- **Bot**: **Model**, the model for the next chat only (every chat starts on the Studio's default, Qwen4 MoE), and **Chat settings**
  (thinking, short replies).
- **Messages**: the **Bitchat** switch. Off until you turn it on.
- **Papers**: the arXiv topics you follow, 24 at most.
- **Quizme** and **Bitcoin**: a **Settings** row that opens the app's own settings (Quizme: how many cards a new deck
  starts with; Bitcoin: how many years the price chart shows).
- **Calendar**: **To-do's sync** opens the [To-do](todo.md)'s settings (the sync with Reminders). Then your calendars. Each has a switch: off hides it in Calendar and on the Today page, and it still
  syncs. Tap a calendar's name to change its line; clear the line to remove it. **Add a calendar** adds one, eight at
  most: a name, a space, then the calendar's secret iCal address.
- **Audiobooks** and **Podcasts**, each its own: how far **Back** and **Forward** skip, 10, 15, 30, 45 or 60 seconds.
- **Storytime**: the length a new story starts with: 30, 60 or 90 minutes.
- Journal, Read Along, Pink Noise, Photos, Eyeball, Cashu and every utility: **Open** only.

> app apps
> hold 292 500
> wait 1
> shot page-podcasts

A choice or a switch is kept as you tap it: there is no Save on the page.

> app apps
> hold 117 324
> wait 1
> shot page-quizme

A row with **›** opens another screen: here Quizme's own settings. On Calendar's page a calendar's row is a one-line
editor:

> app apps
> hold 466 324
> wait 1
> tap 300 450
> wait 1
> shot field

Type, then **Save**; **‹** leaves without saving. This keyboard doesn't correct or suggest. A password shows while
you type it, and only as dots afterwards.

## Not here

- No search, no folders of your own, no notification badges but Messages'.
- A News app isn't built: it has no tile.
