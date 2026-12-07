#!/usr/bin/env python3
"""make-dict.py — build rossini/dict/en.txt, the keyboard's English word list with frequencies.

    PY=<python with wordfreq>; $PY -I tools/make-dict.py CACHE_DIR
    (make the venv in the scratchpad: python3 -m venv V; V/bin/pip install wordfreq)

Words (what counts as correctly spelled): SCOWL 2020.12.07 (Kevin Atkinson; permissive licence),
the english/american words, contractions, upper-case words and proper names of size levels
10–50, plus levels 55–95 for words that wordfreq shows in real use (≥ MODERN_MIN per million:
"podcast"), plus ADD (modern words SCOWL lacks). Possessives ("cat's") and non-ASCII words are
left out; contractions stay ("it's": SCOWL lists the 's ones among the words, so S_CONTRACTIONS).
Of two spellings that differ only in capitals the more standard SCOWL level wins ("the" over
"The", "Monday" over level-95 "monday"); "I" is in and "i" out. A word that is a contraction without its apostrophe is dropped when the contraction is
more than twice as common ("dont", "cant", "lets"; "its", "well", "were" stay), so it gets
corrected; so are typos that aren't in SCOWL at all ("im", "teh"). SCOWL's archive is downloaded into CACHE_DIR and checked
against its SHA-256.

Frequencies: wordfreq 3.x's "large" English list (Robyn Speer; data frozen 2024, from
subtitles, Wikipedia, news, books, web text, Reddit and Twitter; CC BY-SA 4.0), looked up in
lower case. A word without data gets FLOOR.

Output: one "word<TAB>frequency" per line, most frequent first; the frequency is per 100
million words, at least 1. Case: as SCOWL spells it ("I", "Monday", "don't").
Licences: rossini/dict/LICENSE.txt (SCOWL's notice; the file as a whole is CC BY-SA 4.0).
(Before 2026-10-14 ~17:05 the frequencies were counted over Project Gutenberg books: too old.)
"""
import hashlib, os, re, sys, tarfile, urllib.request

import wordfreq

SCOWL_URL = "https://downloads.sourceforge.net/project/wordlist/SCOWL/2020.12.07/scowl-2020.12.07.tar.gz"
SCOWL_SHA256 = "5587667caa20c4891390c2d42dbb4d5c4c3f41bee77af1457ece3ba23fb859cc"
CORE = (10, 20, 35, 40, 50)        # always in
RARE = (55, 60, 70, 80, 95)        # in if used: wordfreq ≥ MODERN_MIN per million
MODERN_MIN = 2.0
FLOOR = 0.05                       # per million, for a word wordfreq doesn't know
S_CONTRACTIONS = {"it", "that", "let", "he", "she", "what", "there", "here", "who", "where", "how", "when", "why",
                  "everyone", "everybody", "someone", "somebody", "nobody", "nothing", "something", "everything"}
ADD = ["ok", "OK", "lol", "covid", "emoji", "wifi", "app", "apps", "online", "smartphone", "selfie",
       "email", "emails", "emailed", "hashtag", "podcast", "podcasts", "blog", "blogs", "vlog", "texting",
       "Bitcoin", "bitcoin", "Nostr", "Kindle", "ebook", "ebooks", "YouTube", "Google", "iPhone", "Android"]


def fetch(url, path):
    if not os.path.exists(path):
        print("fetching", url, file=sys.stderr)
        req = urllib.request.Request(url, headers={"User-Agent": "kindle-hacking make-dict (one-off)"})
        with urllib.request.urlopen(req, timeout=120) as r, open(path + ".part", "wb") as f:
            f.write(r.read())
        os.rename(path + ".part", path)
    return path


def scowl_words(cache):
    tgz = fetch(SCOWL_URL, os.path.join(cache, "scowl-2020.12.07.tar.gz"))
    if hashlib.sha256(open(tgz, "rb").read()).hexdigest() != SCOWL_SHA256:
        sys.exit("SCOWL archive: SHA-256 mismatch")
    level = {}
    with tarfile.open(tgz) as t:
        for m in t.getmembers():
            g = re.fullmatch(r"(english|american)-(words|contractions|upper|proper-names)\.(\d+)", os.path.basename(m.name))
            if not g or "/final/" not in m.name or int(g.group(3)) not in CORE + RARE:
                continue
            kind, lv = g.group(2), int(g.group(3))
            for w in t.extractfile(m).read().decode("latin-1").split("\n"):
                w = w.strip()
                if not w or not w.isascii() or not re.fullmatch(r"[A-Za-z][A-Za-z']*", w):
                    continue
                if w.endswith("'s") and kind != "contractions" and w[:-2].lower() not in S_CONTRACTIONS:
                    continue   # a possessive
                if lv < level.get(w, 99):
                    level[w] = lv
    return level


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    cache = sys.argv[1]
    os.makedirs(cache, exist_ok=True)
    level = scowl_words(cache)
    freq = wordfreq.get_frequency_dict("en", wordlist="large")   # word → share of all words
    pm = lambda w: freq.get(w.lower(), 0) * 1e6
    words = {w for w, lv in level.items() if lv in CORE or pm(w) >= MODERN_MIN} | set(ADD)
    # two spellings that differ only in capitals: keep SCOWL's more standard one ("Monday" at 35 beats
    # "monday" at 95; "the" beats "The"), the lower-case one on a tie
    best = {}
    for w in words:
        k, rank = w.lower(), (level.get(w, 0), w != w.lower())
        if k not in best or rank < best[k][0]:
            best[k] = (rank, w)
    words = {w for _, w in best.values()} - {"i"} | {"I"}
    apostrophes = {w.replace("'", "").lower(): w for w in words if "'" in w}
    words = {w for w in words if "'" in w or w.lower() not in apostrophes or pm(w) * 2 >= pm(apostrophes[w.lower()])}
    out = sorted(((max(1, round(max(pm(w), FLOOR) * 100)), w) for w in words), key=lambda x: (-x[0], x[1]))
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    dst = os.path.join(root, "rossini", "dict", "en.txt")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "w") as f:
        for n, w in out:
            f.write(f"{w}\t{n}\n")
    print(f"{len(out)} words (SCOWL + {len(ADD)} added), frequencies from wordfreq → {dst}", file=sys.stderr)


if __name__ == "__main__":
    main()
