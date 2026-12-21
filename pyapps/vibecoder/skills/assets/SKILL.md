---
name: assets
description: Real pictures or data from the web built into the app (photographs, paintings, old engravings, a deck of cards, flags, maps, a word list, a set of questions). Read this when the user asks for real images, or the app needs a data set you cannot write from memory.
---
# Pictures and data from the web, built into the app

Three tools: `web_search` finds, `web_fetch` reads a page or an API's JSON, `download` saves files into `/app/assets/`.
What `download` saved is part of the app: it works with no network, every time the app opens.

(An app that shows something NEW each day, a picture of the day, fetches it itself while it runs: skill "web".)

## The steps

1. **Find the files.** Never guess an address: a guessed one is almost always wrong.
   - A few pictures: `web_search` with `"kind": "images"`. Each result has the picture's address, its size, its licence.
   - A whole set (a deck of cards, an alphabet, a series of plates): it is usually ONE category on Wikimedia Commons,
     its files named in order. Find the category, then list its files (below). Use one set from one source: the same
     scan, the same style, for every picture.
2. **Download them, all in one call**: `download {"files": [{"url": …, "save": "assets/00-fool.jpg", "width": 250, "height": 430, "credit": "Public domain, Pamela Colman Smith"}, …]}`.
   - `width`, `height`: the biggest the picture will be DRAWN, in screen units (the screen is 1024 wide, 758 high). The file
     is shrunk to that, so a small card needs a small file. A picture also shown full screen: leave them out.
   - `save`: short plain names you choose, in an order your code can make ("assets/07-chariot.jpg"). A picture is
     always saved as `.jpg`.
   - `credit`: the licence and maker, as the search said them.
3. **Read the result.** Each file is "saved" or "FAILED" with why. If you can see pictures, look at the numbered
   sheet: is each the thing its name says? Fetch again only what failed or is wrong.
4. **Draw them** (below), then `check`: it says if a picture's file is not there.

## Which pictures may be used

Only pictures whose licence lets anyone use them: "Public domain", "CC0", "PDM", or a Creative Commons licence
("CC BY", "CC BY-SA"). Not "nc"/"nd" ones if another is to be had, and never a picture with no licence said. Old
works (before about 1930) scanned by a museum or a library are the safest and look best on this screen.

The screen has 16 greys and no colour: every picture is saved grey. Engravings, line drawings, woodcuts and
high-contrast photographs look good; a dark, soft photograph looks like mud. Prefer the first kind.

## Wikimedia Commons, by address (through web_fetch: the answers are JSON)

- Categories that match words:
  `https://commons.wikimedia.org/w/api.php?action=query&list=search&srnamespace=14&srlimit=20&format=json&srsearch=WORDS`
- The files of a category (their names, 200 at a time):
  `https://commons.wikimedia.org/w/api.php?action=query&list=categorymembers&cmtype=file&cmlimit=200&format=json&cmtitle=Category:NAME`
  (a category may hold subcategories instead: `cmtype=subcat` lists them)
- A file's own address, from its name: `https://commons.wikimedia.org/wiki/Special:FilePath/NAME` where NAME is the
  title without "File:", each space written `_` (other marks percent-encoded: `(` is `%28`). This is what `download` takes.
- Give `download` the file's own address as above: for a Wikimedia picture it fetches a ready-made smaller copy by
  itself (Wikimedia refuses programs that take many originals). You need not look for thumbnail addresses.
- A file's licence and size: `https://commons.wikimedia.org/w/api.php?action=query&prop=imageinfo&iiprop=size|extmetadata&iiextmetadatafilter=LicenseShortName|Artist&format=json&titles=File:NAME`
  (several titles at once: joined by `|`)

Words in an address: spaces as `%20` (or `_` in a title).

## Drawing a saved picture

```python
import os
from slate import Draw

def card_path(app, name: str) -> str:
    return os.path.join(app.folder, "assets", name)        # app.folder: the app's own folder (read-only)

# in a screen's draw(self, d: Draw):
d.image(card_path(self.app, "00-fool.jpg"), x, y, w, h, missing="The Fool")
```

- `d.image(path, x, y, w, h)` fits the whole picture inside the box (x, y, w, h), centred, keeping its shape: give
  the box the picture's shape (a tarot card is about 4 wide by 7 high) or there are white bands at two sides.
- `missing="words"`: what to show in a pale box if the file isn't there. Always give it.
- `turn=180` draws it upside down; `turn=90` / `270` on its side.
- A tap on a picture: `d.hot(id, x, y, w, h)` over the same box.
- Keep the list of files in the code (a list of names in order, or made from a number: `"%02d.jpg" % n`), with what
  each is. The code must not depend on a file that failed to download: check `os.path.exists` once in `setup()`
  if some may be missing, and draw something of your own for those.
- Data: `with open(os.path.join(self.app.folder, "assets", "words.json"), encoding="utf-8") as f: words = json.load(f)`
  in `setup()`. Look at the file with `read` first: write code for the shape it really has.
- What the app itself writes while it runs still goes in `self.app.data`, never in `self.app.folder`.

## What cannot be done

No code, fonts, sounds or video from the web: pictures (JPEG, PNG, GIF) and text data (.json .txt .csv .tsv .md)
only, 100 files a call, about 24 MB an app. No address inside the home network. If nothing usable is found, say so
to the user and draw the thing yourself with shapes (skill "pictures"): do not ship empty boxes.
