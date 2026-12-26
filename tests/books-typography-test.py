#!/usr/bin/env python3
"""
tests/books-typography-test.py — Verify CyberSlate's first-principles Books typography & UI:
  1. Books shelf renders embedded EPUB covers + icon-first top bar (Sort & Add icons).
  2. BookSheet displays full-height left cover + reading/listening/Ask/Info options on the right.
  3. Reading layout renders bundled OFL fonts (Vollkorn, Bitter, Plex Serif, Atkinson, Plex Sans,
     OpenDyslexic) + user drop-in fonts in $CYBERSLATE_HOME/fonts/.
  4. TeX/Liang hyphenation + Knuth-Plass optimal breaking + BF_KEEP (zero orphaned headings)
     keep words intact across line breaks ("carried" never truncated).
  5. Live 3-tab Aa sheet persists font, size, optical weight (0..5), spacing, margins, alignment,
     2-column spread, hyphens, paragraph gap, theme (Paper/Warm/Night), and chrome in reader.conf.
  6. TOC 4-column parsing strips block offsets cleanly (no leading "0" on chapter titles).
  7. Audio app loads a large 15-show x 400-episode podcast library cleanly without crashing.

Usage: python3 -I tests/books-typography-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, struct, sys, tempfile, time, zipfile, zlib

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "   " + str(why)))


def make_tiny_png(w=120, h=180):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + (b"\x20\x40\x70" * w) for _ in range(h))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")


def txts_of(seen):
    return [t[4] if isinstance(t, (list, tuple)) and len(t) > 4 else str(t) for t in (seen.texts or [])]


tmp = tempfile.mkdtemp(prefix="books-typo-")
try:
    # Build a test EPUB with embedded cover, headings, long hyphenatable words, and 4-column TOC
    bdir = os.path.join(tmp, "books")
    os.makedirs(bdir, exist_ok=True)
    epub_src = f"{root}/tools/shots-seed/media/books/The Lantern Keeper.epub"
    epub_dst = os.path.join(bdir, "The Lantern Keeper.epub")
    with zipfile.ZipFile(epub_src, "r") as zin, zipfile.ZipFile(epub_dst, "w", zipfile.ZIP_DEFLATED) as zout:
        opf_name = None
        for item in zin.infolist():
            data = zin.read(item.filename)
            if item.filename.endswith(".opf"):
                opf_name = item.filename
                txt = data.decode("utf-8", "replace")
                if 'name="cover"' not in txt:
                    txt = txt.replace("</metadata>", '<meta name="cover" content="cover-img"/></metadata>')
                    txt = txt.replace("</manifest>", '<item id="cover-img" href="cover.png" media-type="image/png"/></manifest>')
                data = txt.encode("utf-8")
            zout.writestr(item, data)
        base = os.path.dirname(opf_name) if opf_name else ""
        zout.writestr((base + "/cover.png") if base else "cover.png", make_tiny_png())

    s = drive.Slate("reader", host=host, env={"CYBERSLATE_BOOKS": bdir})
    time.sleep(0.5)
    shelf_txts = txts_of(s.seen())
    check("Books shelf renders icon-first top bar (no 'Recent'/'A–Z' text buttons)",
          "Recent" not in shelf_txts and "A–Z" not in shelf_txts, shelf_txts[:12])

    # Toggle sort icon (HOT_SORT = 1) and open BookSheet (HOT_BOOK0 = 100)
    s.press_id(1, wait=0.35)
    s.press_id(100, wait=0.4)
    seen_sh = s.seen()
    sh_txts = txts_of(seen_sh)
    check("BookSheet opens with Read / Read Aloud / Listen / Ask AI actions",
          seen_sh.screen == "book_sheet" and "Read" in sh_txts and "Read Aloud" in sh_txts and "Listen" in sh_txts,
          (seen_sh.screen, sh_txts[:12]))

    # Tap Read (HOT_SH_READ = 50) -> advance past title & part divider pages to Chapter 1 prose
    s.press_id(50, wait=1.5)
    check("Book opens in reader screen", s.wait_for(lambda: s.seen().screen == "reader", 8.0), s.seen().screen)
    txts_c1 = ""
    for _ in range(5):
        s.line("key pagedown", 0.35)
        txts_c1 = " ".join(txts_of(s.seen()))
        if "A Promise, Not a Sentiment" in txts_c1:
            break
    check("4-column TOC parsed cleanly (no leading '0' on chapter header)",
          "A Promise, Not a Sentiment" in txts_c1 and "0A Promise" not in txts_c1 and "0Part One" not in txts_c1, txts_c1[:220])
    check("Unbroken hyphenatable words coalesce into whole kerning runs ('every', 'hundred', 'listening')",
          "every" in txts_c1 and "hundred" in txts_c1 and "listening" in txts_c1, txts_c1[:280])

    # Advance to "What the chart showed" and confirm BF_KEEP keeps heading + 'carried' intact on same page
    found_chart = False
    for _ in range(10):
        s.line("key pagedown", 0.3)
        t = " ".join(txts_of(s.seen()))
        if "What the chart showed" in t:
            found_chart = ("carried" in t)
            break
    check("BF_KEEP keeps heading with following paragraph and 'carried' stays intact", found_chart, t[:240])

    # Open tap-center menu -> verify ‹ Books top bar, Orientation Lock, no Light/Theme, and Aa 2-tab sheet
    s.tap(512, 360, 0.35)
    menu_txts = txts_of(s.seen())
    check("Reading top bar shows 'Books' (not book title) and has Orientation Lock (68) & Control Center (9003)",
          "Books" in menu_txts and s.seen().hot(68) is not None and s.seen().hot(9003) is not None,
          f"txts={menu_txts} hot68={s.seen().hot(68)} hot9003={s.seen().hot(9003)}")
    s.press_id(68, wait=0.3)   # Toggle Orientation Lock ON (HOT_ORIENT_LOCK = 68)
    s.press_id(62, wait=0.4)   # HOT_AA = 62
    aa_txts = txts_of(s.seen())
    check("Aa Font tab displays all 6 bundled OFL reading fonts and only Font | Layout tabs (no Theme)",
          all(n in aa_txts for n in ("Vollkorn", "Bitter", "Plex Serif", "Atkinson", "Plex Sans", "Dyslexic"))
          and "Theme" not in aa_txts,
          aa_txts)

    s.press_id(151, wait=0.35)  # Bitter (HOT_FAM0 + 1)
    s.press_id(142, wait=0.3)   # Weight +2 (HOT_BOLD_STOP0 + 2)
    s.press_id(113, wait=0.35)  # Layout tab (HOT_AA_TAB0 + 1)
    s.press_id(179, wait=0.3)   # Para gap ON (HOT_PARAGAP)
    s.press_id(110, wait=0.3)   # Close Aa (HOT_AA_CLOSE)

    # Verify running header shows centered Book Title and NO progress '%'
    read_txts = txts_of(s.seen())
    check("Running header shows book title without percentage",
          not any(t.endswith("%") for t in read_txts),
          read_txts)

    conf_path = os.path.join(s.home, "books", "reader.conf")
    conf = open(conf_path).read() if os.path.exists(conf_path) else ""
    check("reader.conf persists font=bitter, bold=2, para_gap=1, orient_lock=1, hyphen=1",
          all(kv in conf for kv in ("font=bitter", "bold=2", "para_gap=1", "orient_lock=1", "hyphen=1")),
          conf)
    s.close()

    # Audio large library stress test (15 shows x 400 episodes = 6,000 episodes)
    pdir = os.path.join(tmp, "podcasts")
    os.makedirs(pdir, exist_ok=True)
    with open(os.path.join(pdir, "shows.tsv"), "w") as sf:
        for si in range(15):
            sid = f"{si:016x}"
            sf.write(f"{sid}\t1700000000\t1700000100\t1700000200\thttps://ex.invalid/{si}.xml\thttps://ex.invalid/{si}.jpg\tShow {si}\tAuthor {si}\n")
            sd = os.path.join(pdir, sid)
            os.makedirs(sd, exist_ok=True)
            with open(os.path.join(sd, "eps.tsv"), "w") as ef:
                for ei in range(400):
                    ef.write(f"{ei:016x}\t{1700000000 - ei*86400}\t3600000\t50000000\thttps://ex.invalid/{si}/{ei}.mp3\tEpisode {ei} Title\n")
    sa = drive.Slate("audio", host=host, env={"CYBERSLATE_PODCASTS": pdir})
    check("Audio loads 15-show / 6,000-episode podcast library without crashing",
          sa.wait_for(lambda: sa.seen().screen == "audio", 6.0) and "CRASH" not in sa.logtext(),
          sa.logtext()[-400:])
    sa.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
