# Read Along

Your own books, to read or to have read to you. Read Along opens DRM-free EPUB, AZW3, MOBI, AZW and KFX books in the
CyberSlate's own reader, and reads them aloud through Bluetooth headphones while the page follows the voice.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Your books

> app reader KAPPS_READER_TTS=tools/fake-tts.py FAKE_TTS_WORD_S=30
> shot list

**Apps › Read Along** opens on your books.

- Listed: the books you put on the Kindle yourself, sent with Send to Kindle or copied into its documents folder (or
  a books folder beside it). Books bought in Amazon's store, books still in the cloud and PDFs aren't listed.
- A book shows its cover where Amazon's library has one, else its title on a card. The bar under a book is how far
  you've read it.
- The button at the top says the order: **Recent** (the last opened first) or **A–Z**. Tap it to switch; it's
  remembered.
- A page holds twenty cards. With more books the last card is **›**, with the page it turns to; on later pages the
  first card is **‹**. A swipe turns the page too.
- **✕** goes back to Apps.

With no books it says "No books yet" and how to add some.

## Opening a book

> tap 100 250
> wait 1
> tap 205 950
> wait 1.5
> tap 380 500
> tap 40 44
> wait 1.5
> tap 100 250
> wait 1
> shot sheet

Tap a book and it lifts off the shelf. The ribbon says how far you are, once you've started it. Along the foot:

- **Read**: the page, silently.
- **Read and Listen**: the page, read aloud.
- **Listen**: the player, as for an audiobook.
- **Chat**: Bot's chat about this book.

A tap beside the book, or a swipe down, puts it back. A tap on the book itself does nothing.

The first time a book is opened it is made ready ("Preparing …" on a card over the cover), then opens by itself.
After that it opens at once. A book the reader can't open says why on the cover (DRM, a damaged file). A book in a
format the reader doesn't read, or one it couldn't open, has one tile if Amazon's library has it: **Read in Kindle**,
which opens it in Amazon's reader.

## Reading

> tap 117 950
> wait 1.5
> shot page

The page is the book and little else: its title and how far you are along the top, and a thin line across the top
edge that fills as you read.

- Tap the right third of the page for the next page, the left third for the one before. A swipe left or up goes on,
  right or down goes back. The next chapter follows the last page of a chapter.
- Tap the middle for the menu.
- **Read Along**, at the foot, starts reading aloud from this page.

Your place is kept at every page turn, and a book reopens where you left it. A book's pictures are shown. To leave the
book, open the menu and tap **‹**: you're back at your books.

## The menu

> tap 380 500
> tap 540 44
> wait 1
> tap 300 423
> wait 1.5
> tap 380 500
> wait 1
> shot menu

Along the top: **‹** leaves the book, then the title and four buttons.

- **Aa**: how the text looks.
- The list: Contents.
- The sun: the light.
- The speaking head: reading aloud, on and off. It's black while the book is being read to you.

Under them, where you are and a way through the book:

- **‹** and **›** step to the section before and after; between them is the section you're in. From the middle of a
  section **‹** goes to its start first.
- The slider is the whole book, with a tick at each section. Touch it or drag along it: the band names the section and
  page under your finger, and you go there when you lift it.
- The line under it says the page within this section (or chapter) and how far through the book you are.

After a jump (the slider, ‹ ›, Contents) **Back to N%** shows under the band, as here after a jump from 5%. It returns
to where you were; tap it again to go forward again. It stays until you close the book.

A tap on the page, or a swipe, closes the menu.

## Contents

The list button opens the book's table of contents, at the section you're in: that one is marked with a bar,
sub-sections are indented. Tap an entry to go there; **‹** goes back to the page without moving. A long list has pages:
**‹** and **›** at the foot, or swipe. A book without a table of contents lists its chapters' headings where it can
find them.

## Text style

> tap 617 280
> wait 1
> tap 462 44
> wait 1
> shot aa

**Aa** sets how every book looks:

- **Size**: ten steps. Drag the knob.
- **Bold**: off, or four weights.
- **Font**: Sans or Serif.
- **Spacing**: Tight, Normal or Loose, between the lines.
- **Margins**: Narrow, Normal or Wide.
- **Align**: Left or Justified.

The page behind changes as you choose, and stays at the same paragraph. Tap the page above the sheet to close it. The
style is one for all your books, and for the papers that Papers opens here.

## The light

The sun opens the Light card. **−** and **+** dim and brighten the front light; the number is its level (**Off** at
none). On the Kindle Basic the card also has a **Dark mode** switch, which turns the whole screen, Amazon's and the
CyberSlate's, white on black. Tap outside the card to close it.

## Being read to

> tap 380 200
> tap 380 500
> tap 696 44
> wait 2
> shot aloud

Read Along reads the book aloud in the Kindle's own voice. This Kindle plays only through Bluetooth headphones.

Start it with **Read and Listen** on the book, **Read Along** at the foot of the page, or the speaking head in the
menu. Then:

- What's being read is underlined, a sentence at a time. The page turns itself when the voice reaches the next one,
  and the next chapter follows. At the end of the book it stops.
- The foot of the page becomes three controls: the volume (**−**, ten bars, **+**), the speed (**−** 1× **+**) and
  **Pause** or **Play**.
- Turn a page yourself and the voice reads on from the top of the new page. Paused, it stays paused there until
  **Play**.
- The menu gains two buttons at its foot: **Audiobook**, the player, and **Voice**.
- Contents pauses the voice; it reads on from the section you choose. The slider and **Back to N%** move the voice
  with the page.
- The speaking head in the menu stops it. Started again on the same page, it picks up at the sentence it stopped at.
  Leaving the book stops it too.

The volume is Read Along's own; your headphones' volume is separate. The speed goes from 0.6× to 3.4× in steps of 0.2,
and a change re-reads from the sentence being heard. Both are remembered. Picture captions and footnote marks aren't
read.

The headphones' own buttons work: Play and Pause, and Next and Previous skip 30 seconds on and back.

With no headphones connected, a card says so: "No headphones connected", or "Headphones disconnected" if they dropped
out while it read, which pauses it. (No picture: the Mac that draws these has no Bluetooth.)

- **Connect** and the name of the headphones used last: turns Bluetooth on if it's off and connects them. The card
  says "Connecting to …", and after 25 seconds without them, that they didn't connect.
- **Bluetooth ›**: opens Bluetooth, which closes by itself once headphones connect.
- **Not now**, or a tap outside: closes the card.

After Connect or Bluetooth › the reading starts by itself once they connect. Headphones that dropped out and come back
on their own wait for **Play**.

## The player

**Listen** on a book, or **Audiobook** in the menu while it reads, opens the player: listening without the page.
Opening it starts the reading.

- The cover, with two buttons at its left: the three bars, Contents and Bookmarks; the ribbon with **+**, a bookmark
  here.
- **Read Along**, the open book at its right: the page being read, the voice going on.
- Under the title: the author where Amazon's library names one, the section being read, then a bar for this chapter
  with the time played and the time left (estimates from the number of words, to the nearest half minute) and how far
  through the book you are.
- **⏮** goes to the start of the section, or to the one before from its first page; **⏭** to the next section.
- The **30** arrows skip half a minute back and on, landing on the start of a sentence.
- The big button plays and pauses. It and the skips click in your headphones when tapped.
- Along the foot: the volume, the speed, and the waveform, which opens Voice.

The player also has a sleep timer and **Playback Dimming**, which dims the light while it plays.

**‹** goes back to your books if you came by **Listen**, which stops the reading; else to the page, the voice going
on.

While this book is the last thing you listened to, the control center's play row and the headphones' Play button
start it again in this player, from wherever you are in the CyberSlate. A book read to its end is forgotten there.

## The voice

> tap 380 500
> wait 1
> tap 570 888
> wait 1.5
> shot voice

**Voice** in the menu while it reads (here, under the card, beside **Audiobook**), or the waveform in the player:

- **Expressive**: ticked, what's said inside quotation marks is read apart from the narration, headings are read
  slower, and the pauses differ after a sentence, a paragraph, a heading and a scene. Unticked, everything is read
  alike, and Characters and Deep grey out.
- **Narrator**: the voice that reads the book. **Deep** lowers it.
- **Characters**: the voice for what's inside quotation marks. **Deep** lowers it. With the narrator's own voice and
  the same Deep, speech is read a little lower and slower than the narration.

Joanna is the Kindle Basic's own voice, and the only one in this picture. Where Salli's voice is on the Kindle too,
Narrator and Characters each offer **Joanna** or **Salli**. A change is heard from the sentence being read. Tap outside
the card to close it.

### The Studio's voices

With an ABVStudio key on the Kindle (Web Config › ABVStudio) the card has more. No pictures: it needs the key and
Wi-Fi.

- **Voices**: **Studio**, ABVStudio's voices over Wi-Fi, or **Kindle**, its own, which need no Wi-Fi.
- **Narrator** and **Characters** each open a full screen of voices: **Your voices** (the ones you cloned in the
  Studio) first, then British and American, men and women, and other languages on the next page. Tap a voice to choose
  it and hear a sentence in it. **Done** goes back, and the book reads on in the voice chosen.
- **Offline**: **Save this book** fetches the whole book's audio in the voices chosen, so it plays without Wi-Fi.
  Keep the book open while it saves; listening meanwhile is fine. **Pause saving** stops it and **Save the rest** goes
  on. If the book is closed before it's done, saving goes on by itself the next time you listen to it. **Delete**
  (**Delete saved audio** once it's all saved), then **Really delete?**, removes the book's saved audio, in every
  voice.

A book is saved in the voices it was asked in: another voice, or Expressive switched, is another saving. Read Along
doesn't turn Wi-Fi on. Whatever the Studio can't be reached for, the Kindle's own voice reads.

## Bookmarks

> tap 380 100
> wait 1
> tap 380 500
> wait 1
> tap 190 880
> wait 1.5
> tap 64 145
> wait 1
> tap 560 138
> wait 1
> shot marks

In the player, the ribbon with **+** bookmarks the sentence being read. A card confirms it, "Bookmarked at" and the
section:

- **Add a note**: type a note to keep with it. The reading pauses while you type and goes on after.
- **Done**, or a tap outside the card: nothing more.
- The bin: tap it, then **Delete?**, to take the bookmark back.

The three bars open **Contents** and **Bookmarks**. Contents is the book's sections, the one playing marked: tap one
to play from it. Bookmarks are newest first, each with its section, its day and its first words: tap one to play from
there. A bookmark with a note shows the note first, in bold, then its words. **×**, then **Delete?**, deletes it.

Bookmarks are kept here, with the book, and nowhere else (until 2026-11-29 each was also an entry in Journal).

If the power button is set to take screenshots, the screenshot's **Bookmark what's playing** bookmarks the sentence
too, while a book is being read to you.

## Asking Bot

**Chat** on a book opens Bot's chat about it, and Bot knows which page you're on. Once the chat has begun, the bar
with the book's name (**Read ›**) opens the book. See [Bot](bot.md).

Papers opens its papers in this same reader.

## What it doesn't do

- No dictionary, highlights, notes on the page or search. Holding a word does nothing, and links and footnote marks
  can't be tapped: a tap only turns the page or opens the menu.
- Bookmarks are made only while a book is read aloud (the player's ribbon, or a screenshot): the silent page has none.
- No store books, no books with DRM, no PDFs.
- One text style for every book, not one each.
- No sound without Bluetooth headphones.
- Your place here and your place in Amazon's reader are separate: neither follows the other.
