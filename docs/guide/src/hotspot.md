# Hotspot Hunt

Which way is the Wi-Fi base station? Stand up, hold the Kindle to your chest and turn around twice: your body blocks
the signal from behind, so the Kindle hears a base station best when you face it. Hotspot Hunt says which way that
was, as a clock hour.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

> app apps
> tap 292 852
> wait 1
> press 466 500 where

Apps › Utilities › **Hotspot Hunt**. **‹** goes back.

## Finding the base stations

> tap 466 500

It needs Wi-Fi switched on, not the internet. Opening it asks for Wi-Fi, then listens for base stations for a few
seconds.

- Connected to a network: that network's base stations, up to four. A base station's 2.4 GHz and 5 GHz radios count
  as one.
- Not connected: the three strongest it hears.

> wait 31
> shot nowifi

With no Wi-Fi after 30 seconds it says so. Turn Wi-Fi on in the control center, go back, and open Hotspot Hunt again.

The rest can't be drawn on the Mac, which has no Wi-Fi radio for it to hear, so it isn't pictured here.

## Ready

- How to hold it, in three steps: face a spot you'll remember (a door, a window), hold the Kindle flat in front of
  your chest, close to your body, then **Go**.
- **BASE STATIONS**: each one found, lettered A to D, strongest first: the network's name ("(hidden)" for one that
  hides it), how many radios it has, the end of its address, and how strong it is now, in dBm (closer to 0 is
  stronger).
- **Find again** looks again. With none found it says so, and there is no **Go**.

## The spin

**Go** counts down 3, 2, 1 with the arrow on your spot ("Get ready: face your spot"). Then the arrow turns, one turn
every 24 seconds, twice round. Turn to your right so that it stays pointing at your spot.

- The bar fills over the two turns, with **Turn 1 of 2** over it.
- Under the bar: each base station's strength now, and how many readings so far.
- The Kindle stays awake while it spins.

## The result

- **12 o'clock** is the spot you faced.
- Each base station gets a drawing of how strong it was in each direction, and a line:
  - **That way: N o'clock**, with an arrow, when one direction stood out: **Clear** when it was at least 6 dB
    stronger than the weakest, **Faint** at 4 to 6.
  - **Can't tell**: less than 4 dB between strongest and weakest.
  - **Turns disagree**: the two turns pointed more than 60° apart. Try again.
  - **No readings**: it heard nothing from it while you turned.
- Under it: how much stronger it was facing it, where each turn pointed, the 2.4 and 5 GHz radios each, and the
  readings counted.
- **Spin again** does it once more with the same base stations.

Leaving after a spin flashes the screen once, to clear what the turning arrow left on it.

## Limits

- It finds a direction, not a distance, and walls and furniture bend Wi-Fi: a second spin somewhere else helps.
- It hears only Wi-Fi base stations, not phones or other devices.
