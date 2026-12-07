# Cover

Tells the CyberSlate whether the Kindle has a sleep cover. The Kindle finds its cover with a magnet sensor. Without a
cover, that sensor only answers to things like a phone or a magnetic wallet in the same pocket, waking the Kindle
again and again. So it is off unless you say there is a cover.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

<img src="img/cover-where.png" width="268">

Apps › Utilities › **Cover**.

## The two choices

<img src="img/cover-choices.png" width="268">

Tap a card to choose it. There is no Save: it is kept as you tap, and it takes effect at once. **No cover** is the
choice until you make one. **‹** goes back.

## No cover

- The magnet sensor is off. Only the power button wakes the Kindle; a magnet near it does nothing, asleep or awake.
- If something still wakes the Kindle through the sensor, it goes straight back to sleep, without showing the lock.
- The sensor is turned off again at every power-on (the Kindle turns it on when it starts).

## Cover

<img src="img/cover-cover.png" width="268">

- Opening the cover wakes the Kindle where you left off, with no slide, pattern or PIN, even when
  [Unlock](unlock.md) asks for one.
- Closing the cover puts the Kindle to sleep.
- A wake by the power button still asks for what Unlock is set to.

Opening the cover skips the lock only with [Start up](startup.md) set to **Apps**: with **Kindle**, the wake is
Amazon's.
