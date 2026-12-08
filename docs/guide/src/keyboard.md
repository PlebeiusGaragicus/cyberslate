# Keyboard

The keyboard that comes up wherever you type on the CyberSlate, and **Utilities › Keyboard**, where you choose how it
works: tap typing, a key for each touch, or swipe typing, a word for each slide across the letters.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Utilities › Keyboard

> app apps
> tap 292 852
> wait 1
> tap 292 500
> wait 1
> shot settings

Open **Utilities** in Apps, then **Keyboard**.

- **KEY STYLE** has two cards, each showing a few keys as they'll look. Tap one to use it:
  - **Tap typing**: outlined keys, and every touch is a key, so typing fast with two fingers never turns into a swipe.
  - **Swipe typing**: the letters bare and bigger, and a slide across them types a word.
- The line under the cards says what the chosen one does.
- **Try it here**: tap the box and type to try it.
- **‹** goes back to Settings.

The choice is kept, and every app's keyboard follows it. The keyboard has a key to switch too (below).

## Typing

> tap 380 507
> wait 1
> tap 342 678
> tap 192 678
> tap 454 774
> wait 1
> shot typing

- The keys always show capitals; the **shift** arrow shows when the next letter is one. Tap shift for one capital,
  tap it twice quickly for caps lock (a line under the arrow), once more to end it.
- A sentence starts with a capital by itself. Two spaces after a word make a full stop and a space.
- The strip above the keys shows what the next space will type, in bold: the word as you typed it, or the
  dictionary's correction of it. The word as typed is in quotes beside it, and another word or a completion on the
  other side. Tap one to take it.
- A space or punctuation takes the correction. A backspace straight after it undoes it and the keyboard learns your
  word; so does tapping your word in quotes.
- **Backspace** deletes as you touch it and keeps deleting while you hold it.
- Slide a finger along the **space** bar to move the cursor through the text, a letter at a time.
- **Return** starts a new line.

## Numbers and symbols

> tap 62 966
> wait 1
> shot numbers

**123** gives digits and common punctuation; **#+=** on it the rest, brackets, maths and currency signs; **ABC** goes
back to the letters.

> tap 62 870
> wait 1
> shot symbols

## Selecting, copying and pasting

> app apps
> tap 292 852
> wait 1
> tap 292 500
> wait 1
> tap 380 507
> wait 1
> tap 342 678
> tap 192 678
> tap 454 774
> tap 416 966
> tap 603 774
> tap 192 678
> tap 342 678
> tap 342 678
> tap 677 774
> tap 192 678
> tap 416 966
> hold 150 509 1.2
> wait 1
> shot select

- Double-tap or hold a word to select it. Drag the handles at its ends to select more or less.
- The strip then has **Cut**, **Copy** and **Paste** (Paste once something has been cut or copied). Typing, a swipe
  or backspace replaces the selection.
- With something cut or copied, tap a blank spot and the strip offers **Paste**.
- Tap a word, or slide the cursor onto it along the space bar, and the strip offers other words for it: ones a swipe
  could have meant and spellings near it. Tap one to put it in the word's place.

## Swipe typing

> app apps
> tap 292 852
> wait 1
> tap 292 500
> wait 1
> tap 565 230
> wait 1
> tap 380 507
> wait 1
> swipe 342 678 678 678
> wait 1
> shot swipe

- Slide across the letters of a word without lifting your finger; a trail follows it. Lift, and the word that path
  matches best is typed, with a space before it when one is needed.
- The strip offers the next best two; tap one to swap it in.
- A backspace straight after a swiped word deletes the whole word.
- Tapping still types letter by letter.
- The key left of the comma, a finger's path, switches between tap and swipe typing. It is black while swipe typing
  is on.

## Dictation

While headphones with a microphone are connected for calls, the keyboard has a **microphone** key, left of the comma,
in every place you type.

> app journal KAPPS_HEADSET="60 80 1 6" ROSSINI_MIC_CMD=$ROOT/tools/fake-mic.sh
> tap 534 44
> wait 1.5
> tap 230 965
> wait 2.5
> shot dictation

- Tap it: **Listening…** comes up over the screen, with dots that move with your voice. **One beep** in your
  headphones says the microphone is listening: talk after it.
- **Done**: your words are written out and typed where the cursor was.
- **Cancel**: nothing is typed.
- Nothing under the card can be tapped while it's up, so the words always go into the text you started in.
- It stops by itself after two minutes. What goes wrong ("No words came back") is said in a short note on the screen.

The words are written out by ABVStudio, so dictation needs Wi-Fi (or a phone linked with Piggyback). The recording
stays on the Kindle and is deleted once its words are in.

## A Bluetooth keyboard

With a Bluetooth keyboard connected, the on-screen keyboard steps aside and the keys type as they are, with no
corrections. **Tab** switches between typing and reading, where **Up** and **Down** scroll; any other key goes back
to typing. These pictures can't show one: a Mac build has no Bluetooth.

## Where it's plainer

A line of a setting, such as a server's address or a password on an app's page, uses the same keyboard with no
corrections, no capitals and no suggestions. A field an app asks numbers in (Math's typed answers) opens a **number pad** instead:
the digits three across as on a calculator (7 8 9 on top), − / , and . beside them, backspace and return at the
right, no strip of suggestions; **ABC** gives the letters, whose **123** comes back to the pad. An app may also turn
the suggestions off for a field of its own: the strip is then gone too.
