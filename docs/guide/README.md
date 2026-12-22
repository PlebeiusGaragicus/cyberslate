# The CyberSlate guide

The CyberSlate is a set of apps for a jailbroken Kindle Basic: a window over Amazon's Kindle, opened with a swipe up
from the bottom edge, for listening, reading, planning, writing and talking, with the radios, the light and the sleep
screen under your hand. Amazon's Kindle stays as it is underneath: the **Kindle** tile goes back to it.

This guide is the inventory of every feature, below, with its page where one is written. The pictures are drawn on a Mac by the CyberSlate's
own code, on invented data and a fixed clock: `python3 -I tools/guide.py APP` runs a page's source
(`docs/guide/src/APP.md`) and writes the page and its pictures.

## Apps

| Name | What it is for | Page |
|---|---|---|
| Apps | The home screen: every app as a tile, the time, the way back to Amazon's Kindle | [Apps](apps.md) |
| Kindle | Back to Amazon's Kindle: your Library and books | [Apps](apps.md#the-grid) |
| Settings | The folder of settings and tools (formerly Utilities) | [Apps](apps.md#utilities) |
| An app's page | Hold a tile: what the app is, its settings, Open | [Apps](apps.md#an-apps-page) |
| Agent | Ask anything, talk about a book, paper, article, or recording, or start a live Voice mode call | [Agent](bot.md), [Voice mode](butler.md) |
| Vibe code | Build and change vibe-coded apps right on the Kindle (Apps' second page), or add from the Vibe store | no page yet |
| Bitcoin | A Block Clock: the newest block, the price, sats per dollar, the price's past years | [Bitcoin](blockclock.md) |
| Eyeball | A game of judging shapes by eye: seven geometry puzzles, scored by how far off you are | [Eyeball](eyeball.md) |
| Math | Practice by level (17 skills, middle school to college) answered by choices, typing or voice, with Hint and Show me how (each step's sentence beside its line); animated lessons read aloud in Micah v1's voice; Ask: any question made into an explainer | [Math](math.md) |
| Debate | Practise out loud with Claude through the headset: a job interview, tough questions, Street Epistemology; Hint, Switch sides, Wrap up | no page yet |
| Talk | Call one of ABVStudio's voices through the headset: speech models that listen and talk at once (Grandma June, Tony's Pizza, your own contacts); each contact's page (who they are, which model answers); make a contact by saying who it is in a line, or fill it in, change it, delete it; Mute; a busy tone when the Studio is busy | no page yet |
| Images | Voice-first AI image studio & gallery on ABVStudio: templates (Character Sheet, Location, Prop, Compose Scene), Qwen4 model-family prompt rewriter, visual styles, 6-step Drafts → 40-step Finish, 2× SeedVR2 upscale, ★ Favorites & tag search, lineage, and screenshots | [Images](photos.md) |
| Cashu | Hardware-isolated Cashu eCash purse, offline Wi-Fi receive, mint manager (NIP-87), and Bitcoin seed / watch-only tools; hidden until you switch it on | [Cashu](cashu.md) |
| Academy | Where Plato teaches: lessons read aloud from the sources, pauses to think, a teacher to ask | no page yet |
| Pray | Sit with a contemplative guide, walk the timeline of traditions, or pause in a meditation hall | no page yet |
| Beta | The folder of apps still being tried: Cashu, Talk, Pray, Math, Storytime | no page yet |
| The Vibe store | Finished apps to add from Vibe code: Dario, Hangman, Life left, NSA Press, Phone Pics | no page yet |

## Listening

| Name | What it is for | Page |
|---|---|---|
| Read Along | A book read to you aloud, the page following the voice | [Read Along](reader.md) |
| Podcasts | Shows you follow: new episodes downloaded and played | page coming with the power work |
| Audiobooks | Audiobooks you put on the Kindle, a folder of chapters each | page coming with the power work |
| YouTube | Audiobooks › + › Search YouTube: a video's sound downloaded and kept as a book (its picture, channel, chapters); + also adds books over Wi-Fi or over the Kindle's own network | no page yet |
| Storytime | New stories written for you from a book you have, to read or hear | page coming with the power work |
| Pink Noise | Rain, fire, waves and more, mixed at your own levels | page coming with the power work |
| Music | Your own songs through the headphones: every song by artist, Shuffle, Now Playing | no page yet |
| Illustrated | In Storytime: a book's most picturable passages, drawn as a booklet | no page yet |
| Voice memos | Thoughts spoken into your Bluetooth headphones, started from their voice button anywhere; kept in Journal, played back and written out by ABVStudio | [Journal](journal.md#voice-memos) |
| Off the record | Say "off the record" while a voice memo records: from those words on nothing is kept, in the recording or its words, though it still listens; "on the record" said by itself, a pause or the button brings it back. A black bar with the times marks the gap. "Can you hear me?" is answered in the headphones | [Journal](journal.md#voice-memos) |
| Memo briefs | The agent's brief of each voice memo (summary, drafts, a quick search) on your own ABVStudio model, made by itself when Wi-Fi comes up or the Kindle is plugged in; Continue with Agent | [Journal](journal.md#a-voice-memo-opened) |

## Reading and study

| Name | What it is for | Page |
|---|---|---|
| Read Along | Your books in the CyberSlate's own reader | [Read Along](reader.md) |
| Papers | The newest arXiv papers in the topics you follow: abstracts, a reading list, the Bot on a paper | [Papers](papers.md) |
| Quizme | Study decks the AI writes on any subject, answered by picking or in your own words | [Quizme](quizme.md) |

## Calendar, To-do, Journal

| Name | What it is for | Page |
|---|---|---|
| Calendar | Your calendars by day, week and month, and events of your own | [Calendar](calendar.md) |
| To-do | A list of things to do, synced with Reminders if you set it up | [To-do](todo.md) |
| Journal | Notes, thoughts and voice memos, kept on the Kindle | [Journal](journal.md) |
| Bookmarks | A place kept while listening or reading, with a note; in its own app's Bookmarks list. A podcast's keeps the minute around it as a clip, playable after the episode is gone | no page yet (Read Along's: [Read Along](reader.md)) |
| Today | The day ahead on one page: the next 24 hours of your calendars, what to do today | [Today](today.md) |

## Messages

| Name | What it is for | Page |
|---|---|---|
| Messages | White Noise or Bitchat, the protocol you choose | [Messages](messages.md) |
| White Noise | Encrypted chats over the internet | [Messages](messages.md) |
| Bitchat | Chats with people nearby on Bitchat, over Bluetooth, no internet | [Messages](messages.md) |

## Settings

| Name | What it is for | Page |
|---|---|---|
| Wi-Fi | Networks, on and off | page coming with the power work |
| SSH | Log in to the Kindle from a computer | page coming with the power work |
| Bluetooth | Headphones and keyboards | page coming with the power work |
| Screensaver | Choose what the sleeping Kindle shows | [Screensaver](screensaver.md) |
| Sync | Updates while asleep | page coming with the power work |
| Start up | Turn on into Apps or Amazon's Kindle | [Start up](startup.md) |
| Button | What the power button does | page coming with the power work |
| Battery | The battery's use over time | page coming with the power work |
| Keyboard | Tap or swipe typing for every keyboard | [Keyboard](keyboard.md) |
| Hotspot Hunt | Which way is the Wi-Fi base station: turn around twice, get a clock hour | [Hotspot Hunt](hotspot.md) |
| Unlock | What a wake asks for: nothing, a slide, a pattern or a PIN | [Unlock](unlock.md) |
| Night Shift | Dark mode by itself at night: sunset to sunrise, or between two times | [Night Shift](nightshift.md) |
| Tickets | Tickets for the agent that builds the CyberSlate: what should change, with a screenshot | [Tickets](vibecode.md) |
| Web Config | The Kindle's settings in your phone's browser, over your Wi-Fi or the Kindle's own network | [Web Config](webconfig.md) |
| Providers | Your AI server (ABVStudio): its address, key, whether it answers, the default model, its models; Anthropic and web search | [Providers](providers.md) |
| Studio | The Studio's queue, load, memory and heat | no page yet |
| Piggyback | With no Wi-Fi about, your phone's mobile data carries the Kindle's requests, no hotspot | no page yet |
| LocalSend | Files from your phone, no cable | no page yet |
| Demo | The CyberSlate shows itself: tours of it, a recording of the slate in use told by a voice, through a speaker or headphones (silent without); a tap or the power button stops one | no page yet |
| Wordmark | CYBERSLATE's lettering | [Apps](apps.md#the-wordmark) |
| Hidden apps | Take the tiles of apps you don't use off | [Hidden apps](hidden.md) |
| About | This build and this Kindle | [About](about.md) |
| Power | One page for the power settings: sleep, the radios' switches, No emissions | [Power](power.md) |
| Cover | A sleep cover or none: no cover turns the magnet sensor off (a pocket can't wake the Kindle); a cover wakes it with no unlock | [Cover](cover.md) |

## The system

| Name | What it is for | Page |
|---|---|---|
| The header | The time or the screen's name, and the box of indicators at the right | [Apps](apps.md#the-top-bar) |
| The control center | The light, the radios and shortcuts, from the box at the top right | page coming with the power work |
| The lock | What shows at a wake in Apps mode until you slide, draw your pattern or type your PIN | [Unlock](unlock.md#the-lock) |
| The sleep screens | Today, the Block Clock, a photo, the book's cover, the screen you left (blurred), or an app's own | [Screensaver](screensaver.md), [Today](today.md), [Bitcoin](blockclock.md#as-the-sleep-screen) |
| The power button | What a press of the power button does | page coming with the power work |
| The light | The front light's level, from the control center | no page yet |
| The keyboard | Typing everywhere: corrections, suggestions, swipe typing, copy and paste | [Keyboard](keyboard.md#typing) |
| Dictation | The keyboard's microphone key: talk, and your words are typed | [Keyboard](keyboard.md#dictation) |
| Views | The Agent's reply as a small page: a chart, headline numbers, a table beside its words | no page yet |
| The headphones' voice button | A voice memo over whatever is in front; again to stop | [Journal](journal.md#voice-memos) |
| Gestures | A swipe up from the bottom edge for Apps (from Amazon's Kindle; from any app, the whole way to the top); a swipe down from the control center's box opens it; no swipe goes back (the header's ‹ or ✕ does); drag to scroll | [Apps](apps.md#getting-here) |
| Boondocking | Wi-Fi off no matter what; Bluetooth still usable | [Boondocking](power.md#boondocking) |
| No emissions | No radio at all | [No emissions](power.md#no-emissions) |
| Apps in Python | Quizme, Eyeball, Photos, Journal and Bitcoin: if a new version fails, the last one that worked runs; else a screen says what failed | [Quizme](quizme.md#if-it-stops) |
| A new app as a folder | A Python app's folder copied to the Kindle is a tile in Apps the next time Apps comes up: no install, no restart | [Apps](apps.md#the-grid) |
