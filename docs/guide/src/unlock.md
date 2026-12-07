# Unlock

What a wake asks for before it shows your app: nothing, a slide, a pattern or a PIN. The slide is there so that a
power button pressed in a bag doesn't open apps or keep the Kindle awake.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Choosing

> app apps
> tap 292 852
> wait 1
> tap 292 324
> wait 1
> tap 380 480
> wait 1
> tap 44 44
> wait 1
> tap 641 500
> wait 1
> shot modes

Apps › Utilities › **Unlock**. Tap a card to choose it; the filled dot is the one in use. **Slide** is the choice
until you make one. **‹** goes back.

The lock is the CyberSlate's, so it works only with [Start up](startup.md) set to **Apps**, as here. With **Kindle**,
Unlock says so in grey, and a wake is Amazon's.

- **None**: a wake shows what was open, at once.
- **Slide**: slide the knob across.
- **Pattern**: join at least 4 of the 9 dots.
- **PIN**: 4 to 8 digits.

## A PIN

> tap 379 715
> wait 1
> tap 227 394
> tap 379 394
> tap 531 394
> tap 227 506
> shot pin

Choosing **PIN** asks for a new one: "Choose a PIN: 4 to 8 digits". Each digit shows as a dot, never the digit.
**Delete** takes the last one back, and **OK** is black once there are four. Then "Enter it again", the same: it's
saved and PIN is in use. If the two differ it says so, and you start again. **‹** leaves with nothing changed.

> tap 531 730
> wait 1
> tap 227 394
> tap 379 394
> tap 531 394
> tap 227 506
> tap 531 730
> wait 1
> shot pin-set

With a PIN or a pattern in use, a button under the cards changes it: **Change the PIN** asks for the one you have,
then a new one twice.

## Leaving a PIN or a pattern

> tap 379 559
> wait 1
> shot check

Choosing anything else asks for the PIN (or the pattern) in use first. Then it's deleted, so a forgotten one can't
lock you out later. Choosing **Pattern** from **PIN**, as here, goes on to a new pattern; the PIN is deleted once the
pattern is saved. Only one of the two is ever kept.

Wrong five times in a row, here or on the lock: "Wait 30 seconds".

## A pattern

> app unlock
> tap 379 559
> wait 1
> swipe 214 300 544 300
> wait 1
> shot pattern

Draw with one finger, from dot to dot, and lift. Each dot you reach fills black, and passing straight over a dot
takes it too. At least four dots: three, as here, isn't enough. Draw it once, then again the same ("Draw it again"),
and it's saved.

The pattern and the PIN are kept only as a scrambled check, never as themselves. Forgot it? Over SSH, delete the
file the bottom of Unlock names, and the lock is a slide again.

## The lock

> app apps ROSSINI_LOCK=1 KAPPS_LOCK_MODE=slide
> wait 1
> shot lock

As the Kindle goes to sleep, the lock goes over whatever was open, so the wake shows the lock and never the app
under it. Turning the Kindle on asks for nothing.

- **Slide**: put your finger on the black knob and drag it to the far end of the track, then lift. The knob stays
  where it is while you drag: it opens when you lift.
- Behind the lock is the sleep screen, blurred. With **Book cover** as the sleep screen it is the time and date, as
  here.
- Not unlocked within 10 seconds of the wake, the Kindle goes back to sleep. Every touch gives it 10 seconds more.
- On the slide, a touch anywhere but the knob draws the lock again, in case the screen didn't show it.

> app apps ROSSINI_LOCK=1 KAPPS_LOCK_MODE=pattern
> wait 1
> shot lock-pattern

**Pattern**: draw it on the dots. A wrong one clears them: "Wrong pattern: try again".

> app apps ROSSINI_LOCK=1 KAPPS_LOCK_MODE=pin
> wait 1
> shot lock-pin

**PIN**: type it, then **OK**. A wrong one: "Wrong PIN: try again".
