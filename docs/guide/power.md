# Power

How long the Kindle stays awake, and what its radios may do. The Kindle sleeps by itself when nothing has touched it
for the time you choose and nothing is playing; anything else that keeps it awake is named here, and ends by itself.
Open it from **Apps › Utilities › Power**.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The page

<img src="img/power-page.png" width="268">

- **Sleep after, untouched**: 2, 5, 10 or 30 minutes. One time for everything: whatever app is open, a paused player,
  and the wait before a playing player's sleep screen. The time counts from your last touch, or from the moment the
  sound stopped if that was later.
- **Auto Sleep while listening**: while something plays and you haven't touched the Kindle for that long, the player's
  sleep screen comes up by itself (the light goes out, the sound goes on). It never really sleeps while sound plays.
  When the sound stops under the sleep screen (you pause, the sleep timer ends, the episode ends), the Kindle sleeps
  after the same time. The same switch is **Auto Sleep** at the top of every player.
- **Bluetooth off when unused**: Bluetooth turns itself off after 15 minutes on with nothing connected. Headphones
  connected for calls count as connected, even when nothing has played for a while, so their voice button and
  dictation keep working for as long as they're on. Turn it on again from its tile in the control center, or
  Bluetooth in Utilities.
- **Keeping it awake now**: what holds it awake at this moment, each with its end: a podcast playing, a download (30
  minutes untouched at most), SSH, the lock screen. With nothing there, when it will sleep.

## Boondocking

<img src="img/power-boondocking.png" width="268">

For days away from Wi-Fi. **Wi-Fi stays off, whatever asks**: no app turns it on, no sync, no download, no sleep-screen
update, no SSH. Bluetooth works as always, so you can still listen. Apps open on what they have saved (saved articles,
downloaded episodes, past conversations) and say "Boondocking: Wi-Fi is off" where they would fetch. Your sync
schedule is kept and runs again once Boondocking is off.

It holds through sleeps and restarts until you turn the same switch off. If anything turns Wi-Fi on anyway, the Kindle
turns it straight off again and notes what did it.

## No emissions

No radio at all: Wi-Fi as in Boondocking, and Bluetooth off and held off. The Kindle's sound goes through Bluetooth, so
nothing plays: if something is playing, the switch asks for a second tap first ("Tap again: the sound stops with
Bluetooth"). It holds until you turn the switch off.

## In the control center

Open it from the box at the top right of any screen. Its third column holds **Boondocking** (a tent) over **SSH**, each half
as tall as the tiles beside them: tap Boondocking's round switch to turn it on or off, its name for this page. (No
picture yet: the control center blurs the screen behind it, and that isn't drawn the same twice on the Mac.)

The Wi-Fi tile says the network's name while connected, Connecting… while it joins, No internet when the network has
none, and Off. While a mode is on, the tiles it holds go grey and say so; tapping one opens this page rather than turning the radio
on; Sync says it's paused. In No emissions, Bluetooth and Boondocking's tiles say "No emissions" too.

## SSH and Stay on

SSH (for working on the Kindle from a computer) keeps the Kindle awake while it runs and stops by itself after 2 hours.
Its **Stay on** switch keeps SSH running through sleeps, but holds the Kindle awake only while someone is logged in or
was in the last 30 minutes, and turns itself off (SSH too) after a day with no login. After a sleep, SSH comes back only
if it was running when the Kindle went to sleep.
