# Photos

The pictures made on ABVStudio, the image studio, on the Kindle: each canvas an album, each picture full screen, with a
thumbs up or down you can give it. Your screenshots are here too, in an album of their own.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The albums

<img src="img/photos-albums.png" width="268">

The albums' covers, the newest first, fitted together like a puzzle: nothing cropped, no names. Tap a cover to open the
album.

- **Tests** shows the picture tests; **All** every canvas. The tab you chose stays chosen.
- **Screenshots** appears as a third tab once you've taken a screenshot with the power button, and opens that album.
- At the right, what Photos is doing: how many albums, **Saving albums 3/12** while it keeps them on the Kindle,
  **Syncing…**, **Waiting for Wi-Fi…**, or what went wrong (ABVStudio can't be reached, refused the key, or no key is
  set up). Tap it to sync now.
- Swipe left or use the arrows for more covers; **✕** closes Photos.

## An album

<img src="img/photos-album.png" width="268">

The album's name in the header, how many pictures, and how many you've given a thumbs up and down. A black disc on a
picture's corner shows your vote. Tap a picture to see it whole. A grey box with **…** is a picture still coming.

## A picture

<img src="img/photos-picture.png" width="268">

The picture fills the screen, with the bar at the foot:

- **‹** and **›**, or a tap on the left or right third, or a swipe, turn to the previous and next picture. A swipe
  right on the first one goes back to the album.
- The number is where you are in the album.
- **👎** and **👍** vote; the one you chose turns black, and tapping it again takes the vote back. Votes are sent to
  ABVStudio at the next sync, so they work without Wi-Fi too.
- A tap in the middle hides the bar and **✕**, for the picture alone; another brings them back.
- **✕** goes back to the album.

While the full picture loads, its small version shows enlarged, with **Loading the full picture…** at the top.

## Info

<img src="img/photos-info.png" width="268">

**Info** opens a card over the picture: its caption, its details (style, engine, seed, how long it took, the day), and
the prompt it was made from. A long prompt has pages: tap the card for the next. **Hide**, or a tap anywhere else,
closes it.

**Use as sleep screen** makes this picture what the sleeping Kindle shows: it sets [Screensaver](screensaver.md) to
**Photo**, and the button then reads **✓ The sleep screen**. It's grey until the full picture is on the Kindle.

## Screenshots

A screenshot from the power button lands in the **Screenshots** album, the newest first. It has no votes: where they
are, **Delete** opens a confirmation card (**Cancel** / **Delete**) in the opposite half of the screen. Info and **Use as sleep screen** work as for
any picture. There's no screenshot on the invented home these pictures come from, so the album isn't pictured.

## By itself

Photos needs ABVStudio's key, set up over SSH or Web Config, and Wi-Fi. While it's open and online, it fetches the list
of albums (then every ten minutes), the pictures on the page you're looking at and the next, and, in the background,
every album of the tab you're on, so they open without waiting and without Wi-Fi later. The newest 150 full-size
pictures are kept.

## If it stops

Photos is written in Python and runs as its own program. If a new version of it fails, the CyberSlate goes back to
the last version that worked (a small note says so); if there is none, the screen says **Photos stopped** and what
went wrong, with **Open it again**, and **✕** always leaves. The details go to `logs/pyapp-photos.txt`.

## Not here

- Nothing is made, edited or deleted on ABVStudio from here: Photos looks and votes.
- No zoom and no slideshow.
