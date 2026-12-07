# Night Shift

Turns the Kindle's dark mode on at night and off in the morning by itself: from sunset to sunrise where you are, or
between two times you choose. Dark mode inverts the whole screen, Amazon's Kindle and the CyberSlate alike: white
on black.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Choosing when

> app apps
> tap 292 852
> wait 1
> tap 117 676
> wait 1
> shot off

Open **Utilities** in Apps, then **Night Shift**. Tap a card to choose:

- **Off**: dark mode only when you switch it yourself.
- **Sunset to sunrise**: dark from sunset to sunrise where you are.
- **Custom**: dark between two times you choose.

**‹** goes back to Settings. The choice takes effect at once: choose **Custom** at ten at night,
and the screen goes dark straight away.

## Sunset to sunrise

> tap 380 350
> wait 1
> shot sun

A map of the world, the side where it is night now shaded darker, a line for every hour of time zone. Tap where you
are; roughly is fine, as the sun's times move only a few minutes a degree. Or tap **Tap where you are … or type it**
to type a latitude and longitude, in degrees, south and west negative: **51.5, -0.13** is London. **Save** keeps it.

> tap 142 614
> wait 1
> shot here

The place shows as a dot, its latitude and longitude beside **Location** (tap the row to type it again), and under
it today's sunrise and sunset there, in the Kindle's own time zone. Where the sun doesn't set or rise that day, it
says so, and it is dark or light all day by the season.

## Custom

> app apps
> tap 292 852
> wait 1
> tap 117 676
> wait 1
> tap 380 470
> wait 1
> shot custom

**Dark from** and **Light from**, each with **−** and **+**: half an hour a tap. 9:00 PM and 7:00 AM until you
change them.

## What it does by itself

- It switches at the start and the end of the night, nothing in between. Switch dark mode by hand in the evening and
  it stays as you set it until the next start or end.
- It acts only while the CyberSlate is running. Started again after a start or an end it missed, it catches up at
  once.
