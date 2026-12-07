# Quizme

Study decks the AI writes for you. Type a subject, and it makes a deck of question cards about it; go through them by
tapping one of four answers or by answering in your own words. No points and no timer: what you missed comes back
until you know it.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The decks

> app quizme KAPPS_PREVIEW=1
> wait 1
> shot list

Your decks, the newest first, each with how many cards it has and the day it was made. Tap one to open it. If there are
more than fit, swipe or use the arrows at the foot.

While a deck's cards are being written, its line says so and counts them as they come: **Making cards…**, then
**Checking the cards…** while the AI goes over its own drafts for mistakes. If it fails, the line says why
(**No cards made: …**).

## A new deck

> tap 534 44
> wait 1
> type Tide pools of the Pacific coast: what lives where, and why
> tap 562 146
> wait 1
> shot new

Tap **+**. Choose **How many cards** (10, 20 or 40) and type what the cards should be about: a subject and what to
focus on. **Make** starts the AI writing and takes you back to the decks, where the new one counts its cards as they
come. The AI also gives the deck its title.

- One deck is made at a time: while one is being made, **Make** leaves a note to make this one after.
- The AI is the one the [Bot](bot.md) uses, with its model: it needs Wi-Fi and the AI key set up. The Mac these
  pictures come from has neither, so a deck being made isn't pictured here.
- How many cards a new deck starts with is in Quizme's settings: hold its tile on [Apps](apps.md), tap **Settings**,
  then **Cards to start with**.

## A deck

> app quizme KAPPS_PREVIEW=1
> wait 1
> tap 300 150
> wait 1
> shot deck

The deck's subject as you typed it, how many cards, and how you've done.

- **Study all N cards** goes through every card, shuffled.
- **Review the N I missed** (once you've missed some) goes through the cards whose last answer wasn't right.
- **Add 10 more cards** asks the AI for ten more, none repeating a question already in the deck. While another deck
  is being made it waits; a deck whose cards never came has **Make the cards** instead.
- **Delete this deck** opens a confirmation card (**Cancel** / **Delete**) in the opposite half of the screen.
- **‹** goes back to the decks.

## A card

> tap 380 752
> wait 1
> shot card

The question and four answers, **A** to **D**, in a new order each time. Tap the one you think is right. **End** stops
here and shows how you did; **‹** goes back to the deck.

> tap 380 290
> wait 1
> shot wrong

The right answer turns black with a tick. If yours was wrong, it stays, with a cross, and the line says **Not quite**.
Under it, why the answer is right. **Next card** goes on; on the last card it's **Finish**.

## Your own words

> app quizme KAPPS_PREVIEW=1
> wait 1
> tap 300 150
> wait 1
> tap 380 752
> wait 1
> tap 380 685
> wait 1
> type Mostly from wells and town pumps
> shot answer

**Or type your own answer** opens a page with the question above and the keyboard. Type, then **Check**: the AI reads
your answer and says **Right.**, **Partly right.** or **Not quite.**, with a few sentences on why, and the card's own
answer under it. While it checks, **Skip** goes on without waiting. If it can't check (no Wi-Fi), it says so and shows
the card's answer and why.

## The end

> app quizme KAPPS_PREVIEW=1
> wait 1
> tap 300 150
> wait 1
> tap 380 752
> wait 1
> tap 380 290
> wait 1
> tap 380 952
> wait 1
> tap 380 441
> wait 1
> tap 518 44
> wait 1
> shot done

After the last card, or **End**: how many you answered, how many right, partly right and wrong, and the ones to go
over again with their answers. **Review these N again** goes straight through those; **Back to the deck** returns.

> tap 380 952
> wait 1
> shot deck-after

The deck remembers each card's last answer, across sessions: here one right and one to go over again, so **Review the
1 I missed** has appeared. Answer a missed card right later and it drops out of the review.

## If it stops

Quizme is written in Python and runs as its own program (the CyberSlate's first app made that way). If a new version
of it fails, the CyberSlate goes back to the last version that worked and says so in a small note (**A new version
failed: the last one runs**). If there is no such version, the screen says **Quizme stopped**, what went wrong and
where, with **Open it again**; **✕** always leaves. What happened is written to `logs/pyapp-quizme.txt`.

## Not here

- No spaced repetition and no reminders: you choose when to study.
- Cards can't be edited or deleted one by one, only the whole deck.
- No sharing decks between Kindles.
