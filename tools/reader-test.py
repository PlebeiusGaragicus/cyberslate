#!/usr/bin/env python3
"""
tools/reader-test.py — kit.ArticleScreen, the SDK's reader for long texts (2026-12-03; docs/proposal-article-reader.md),
on the Mac build by real taps, in a probe app of its own (a KAPPS_DIR of the test's: fonts, py, skills linked):
  pages: each page's words (app.rich_text) hold every paragraph once and in order; the right half / a swipe left the
    next, the left half / a swipe right the one before; the place kept under its key (.reader.json) and found again
    when it opens again; the last page marks it finished (ArticleScreen.progress)
  links: kit.keep_links leaves the site's own; their boxes (app.rich_links) tapped give follow(address)
  Aa: the Reader's sheet over the page: a bigger size from its slider (kept for the app, more pages, the same place:
    how far in, not the page's number); Sans from the Font pill; a tap above it closes it
  the foot's "N of M": the contents, each heading's page; a heading's row goes there; Go to page, a number typed
  Listen (the Agent's speaking head; the voice stood in for by tools/fake-tts.py): the page's sentences said one by
    one in the chosen voice ("at" for each: the one being said underlined), the next page turned when they are said;
    the ▾'s card (speed − +, kept as the Agent's); Stop
  Ask: the Agent opens over the app about the article (its whole text as a paper's, kind=article); ‹ comes back
  kit.sentences: words grouped at . ! ? and at a paragraph's end
Usage: python3 -I tools/reader-test.py [BUILD_DIR/rossini-host] [--shots DIR]
"""
import json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT, png_rows

a = sys.argv[1:]
shots = None
if "--shots" in a: i = a.index("--shots"); shots = a[i + 1]; del a[i:i + 2]
host = a[0] if a else None
ok = []
def check(n, g, why=""):
    ok.append(g)
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:900]))

TMP = tempfile.mkdtemp(prefix="reader-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/vibe/readprobe")
import drive as _dr; _dr.make_kapps_dir(KD, ROOT, skip=("vibe", "examples", "bin"))
paras = []
for s in range(1, 6):
    paras.append("## Section %d" % s)
    for p in range(6):
        paras.append("Paragraph %d.%d of the article, which goes on for a while so that each one wraps across several "
                     "lines of the page and the article runs to many pages in all, as a long essay does." % (s, p))
    paras.append("See [the next release](https://example.org/release/%d) and [elsewhere](https://elsewhere.example/x)." % (s + 1))
MD = "\n\n".join(paras)
open(f"{KD}/vibe/readprobe/app.json", "w").write(json.dumps({"name": "Readprobe", "net": 1}))
open(f"{KD}/vibe/readprobe/main.py", "w").write('''
import json, os
import kit
from slate import WHITE

MD = kit.keep_links(%r, lambda u: u.startswith("https://example.org/"))
_said = kit.ArticleScreen.said
def said(self, what, v):   # (the test reads what the reader heard)
    with open(os.path.join(self.app.data, "said.txt"), "a") as f: f.write("%%s %%s %%d\\n" %% (what, v, self.page))
    _said(self, what, v)
kit.ArticleScreen.said = said

class Home(kit.KitScreen):
    name = "home"
    def enter(self):
        art = self.app.push(kit.ArticleScreen, MD, "A long article", "art-1", self.follow)
        with open(os.path.join(self.app.data, "pages.json"), "w") as f:
            json.dump({"starts": art.starts, "texts": art.page_texts(), "links": art.links}, f)
    def follow(self, url):
        with open(os.path.join(self.app.data, "followed.txt"), "a") as f: f.write(url + "\\n")
    def resume(self):
        with open(os.path.join(self.app.data, "progress.json"), "w") as f: json.dump(kit.ArticleScreen.progress(self.app, "art-1"), f)
    def tap(self, hot, e):
        if hot == 2:   # (an essay of 100 KB: more than a string of an op held until 2026-12-03)
            big = "\\n\\n".join("Long paragraph %%d says the same thing again at length so that the essay grows past what one op once held." %% i for i in range(900))
            self.app.push(kit.ArticleScreen, big + "\\n\\nTHE VERY END.", "A huge essay", "big")
        else: self.app.push(kit.ArticleScreen, MD, "A long article", "art-1", self.follow)
    def draw(self, d):
        d.clear(WHITE)
        d.header("Readprobe")
        d.hot(1, 0, 100, 758, 400)
        d.hot(2, 0, 600, 758, 400)

class A(kit.App):
    id = "readprobe"
    home = Home

app = A()
''' % MD)
TTS_LOG = f"{TMP}/tts.log"
ENV = {"KAPPS_DIR": KD, "ROSSINI_TTS_CMD": f"{ROOT}/tools/fake-tts.py", "FAKE_TTS_LOG": TTS_LOG, "FAKE_TTS_WORD_S": "0.12", "FAKE_TTS_WORDS": "1"}
LISTEN, MORE, ASK, AA, FOOT = (122, 43), (174, 43), (426, 44), (525, 44), (379, 988)
ART_X, ART_TOP = 44.0, 88.0 + 56.0
sys.path.insert(0, f"{ROOT}/py")
import kit
SH_X = kit.MARGIN + 170.0
def stop_x(i, n):   # (Aa's sliders: the stop I of N)
    t0, t1 = SH_X + 66, kit.DW - kit.MARGIN - 66
    return t0 + (t1 - t0) * i / (n - 1)
def sheet_y(r): return kit.ART_SHEET_Y + 4 + r * kit.ART_SHEET_ROW + 30

def shot(s, name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")
def jload(p, d=None):
    try: return json.load(open(p))
    except (OSError, ValueError): return d
def at(s): return ((jload(f"{s.home}/readprobe/.reader.json", {}) or {}).get("at") or {}).get("art-1") or {}

s = Slate("readprobe", host=host, env=ENV, wait=3.0)
pj = jload(f"{s.home}/readprobe/pages.json", {})
words = " ".join(pj.get("texts", []))
nums = [w for w in words.replace(",", " ").split() if w.count(".") == 1 and w.replace(".", "").isdigit()]
check("each page's words (app.rich_text): every paragraph once, in order, over all the pages",
      nums == ["%d.%d" % (x, y) for x in range(1, 6) for y in range(6)] and len(pj.get("texts", [])) == len(pj.get("starts", [])) >= 4, (nums, len(pj.get("texts", []))))
links = pj.get("links", [])
check("keep_links: only the site's own links left; each a box (app.rich_links) with its address", [l[4] for l in links] == ["https://example.org/release/%d" % k for k in range(2, 7)]
      and "elsewhere" in words, links)
shot(s, "page-1")
check("opened: the place kept under its key, page 1", at(s).get("page") == 0 and at(s).get("pages") == len(pj.get("starts", [])), at(s))
s.tap(600, 500); s.tap(600, 500)
check("the right half twice: page 3", at(s).get("page") == 2, at(s))
s.tap(150, 500)
check("the left half: page 2", at(s).get("page") == 1, at(s))
s.swipe(600, 500, 150, 500)
check("a swipe left: page 3", at(s).get("page") == 2, at(s))
s.swipe(150, 500, 600, 500)
check("a swipe right: page 2 (not Back)", at(s).get("page") == 1 and s.logged("push article") is not None, at(s))

# a link: to its page, then a tap on its words
starts = pj.get("starts", [])
if links:
    x, y, w, h, url = links[0]
    page = max(k for k in range(len(starts)) if starts[k] <= y + 0.5)
    while at(s).get("page", 0) < page: s.tap(600, 300, wait=0.5)
    shot(s, "link-page")
    s.tap(ART_X + x + w / 2, ART_TOP + y - starts[page] + h / 2, wait=0.8)
    fl = open(f"{s.home}/readprobe/followed.txt").read() if os.path.exists(f"{s.home}/readprobe/followed.txt") else ""
    check("a link's words tapped: follow() with its address", fl == "https://example.org/release/2\n", (fl, page, at(s)))

# Aa: the sheet; bigger, more pages, the same place; Sans; closed by a tap above it
before = at(s)
s.tap(*AA, wait=1.0)
shot(s, "aa")
i = kit.ART_SIZES.index(12.5)
s.tap(stop_x(i + 2, len(kit.ART_SIZES)), sheet_y(0), wait=1.5)   # (two stops bigger: 15)
after = at(s)
r = (jload(f"{s.home}/readprobe/.reader.json", {}) or {}).get("type") or {}
check("Aa's size slider: kept for the app, more pages, the same place (how far in)", r.get("pt") == 15.0 and after.get("pages", 0) > before.get("pages", 0)
      and abs(after.get("frac", 0) - before.get("frac", 0)) < 0.08, (before, after, r))
s.tap(SH_X + (kit.DW - kit.MARGIN - SH_X) * 0.25, sheet_y(2), wait=1.2)   # (Font: Sans)
shot(s, "aa-sans")
r = (jload(f"{s.home}/readprobe/.reader.json", {}) or {}).get("type") or {}
check("Aa's Font: Sans kept (serif 0); the other choices as the Reader's defaults", r.get("serif") == 0 and r.get("justify") == 1 and r.get("spacing") == 1, r)
s.tap(379, 300, wait=1.0)   # (above the sheet: it closes)
s.tap(600, 500, wait=0.8)
check("a tap above the sheet closes it: the page turns again", at(s).get("page") == after.get("page", 0) + 1, (at(s), after))
s.tap(150, 500, wait=0.8)
after = at(s)
shot(s, "bigger")

# the contents: a heading's row
s.tap(*FOOT, wait=1.2)
shot(s, "contents")
s.tap(200, 88 + 8 + 84 * 3 + 42, wait=1.0)   # (the 4th row: Section 3)
p3 = at(s).get("page", -1)
pj2 = None
check("the foot: the contents; a heading's row: its page (Section 3's)", p3 > 0 and p3 != after.get("page"), (at(s), after))
# Go to page
s.tap(*FOOT, wait=1.0)
s.tap(471, 44, wait=1.0)   # (the contents' Go to page)
shot(s, "goto")
s.type("2", wait=0.5)
shot(s, "goto-2")
s._line("type enter"); s.wait(1.0)   # (Enter alone: type() adds a space after, which with no editor is a page down)
def pylog(s): return open(f"{s.home}/logs/pyapp-readprobe.txt").read() if os.path.exists(f"{s.home}/logs/pyapp-readprobe.txt") else ""
check("Go to page 2", at(s).get("page") == 1, (at(s), pylog(s)[-700:]))

# Listen: the page's sentences, one "at" each, the next page when they are said
p0 = at(s).get("page", 0)
s.tap(*LISTEN, wait=1.0)
for _ in range(20):
    if os.path.exists(f"{s.home}/readprobe/said.txt") and "at 1 " in open(f"{s.home}/readprobe/said.txt").read(): break
    s.wait(0.3)
shot(s, "listen")
said_lines = [l.split(" ", 2)[2] for l in open(TTS_LOG).read().splitlines() if l.startswith("say ")] if os.path.exists(TTS_LOG) else []
sd = open(f"{s.home}/readprobe/said.txt").read() if os.path.exists(f"{s.home}/readprobe/said.txt") else ""
check("Listen: the page said a sentence at a time (parts), each one's \"at\" heard", len(said_lines) >= 2 and all(l.endswith(".") or "Section" in l for l in said_lines[:-1])
      and "at 0 %d" % p0 in sd and "at 1 %d" % p0 in sd, (said_lines[:4], sd[-300:]))
s.tap(*MORE, wait=1.0)
shot(s, "listen-card")
s.tap(272, 176, wait=1.0)   # (the card's +: the card from x 20, its pill's right segment)
conf = open(f"{s.home}/config/bot-voice.conf").read() if os.path.exists(f"{s.home}/config/bot-voice.conf") else ""
check("the ▾'s card: + makes it faster, kept as the Agent's (bot-voice.conf)", "rate=3" in conf, conf)
s.wait(1.5)
tl = open(TTS_LOG).read().splitlines()
st = max([i for i, l in enumerate(tl) if l == "stop"], default=-1)
check("… heard at once: the sentence being said, said again from its start at the new speed (0.8 s after the last tap)",
      st >= 0 and "rate 1.20" in tl[st:] and any(l.startswith("say ") for l in tl[st:]), tl[-8:])
n_restart = len(tl)
s.tap(379, 700, wait=0.8)   # (beside the card: it closes)
for _ in range(80):
    if at(s).get("page") == p0 + 1: break
    s.wait(0.5)
s.wait(1.0)
sd = open(f"{s.home}/readprobe/said.txt").read()
tl = open(TTS_LOG).read().splitlines()[n_restart:]
check("the next page queued while this one was said (no stop, no end between), turned to at the word that starts it (\"mark\"), read on",
      at(s).get("page") == p0 + 1 and "stop" not in tl and "end " not in sd and "mark " in sd and sd.count("at ") >= 3, (at(s), sd[-400:], tl[-6:]))
pylog_s = pylog(s)
check("… the voice program started once (one text, then more appended)", pylog_s.count("speak: ") >= 2 and "sentences more" in pylog_s or "sentence more" in pylog_s, pylog_s[-500:])
s._line("hpbutton 0 0 0 0"); s.wait(1.2)
check("the headphones' Play: reading aloud pauses", open(TTS_LOG).read().splitlines()[-1] == "stop" and "the headphones' Play" in pylog(s), (open(TTS_LOG).read()[-120:], pylog(s)[-300:]))
n_say = sum(1 for l in open(TTS_LOG).read().splitlines() if l.startswith("say "))
s._line("hpbutton 0 0 0 0"); s.wait(1.5)
check("… and again: it reads on", sum(1 for l in open(TTS_LOG).read().splitlines() if l.startswith("say ")) > n_say, open(TTS_LOG).read()[-200:])
s.tap(*LISTEN, wait=1.0)
n_said = len(open(TTS_LOG).read().splitlines())
s.wait(1.5)
check("Stop: the voice stopped, nothing more said", open(TTS_LOG).read().splitlines()[-1] == "stop" or len(open(TTS_LOG).read().splitlines()) == n_said, open(TTS_LOG).read()[-200:])
s.tap(150, 500, wait=0.8)   # (back to the page before)

# Ask: the Agent over the app, about the article; ‹ back to it
s.tap(*ASK, wait=2.0)
shot(s, "ask")
lg = s.logtext() + pylog(s)
import glob
metas = glob.glob(f"{s.home}/cache/books/article-*/meta")
meta = open(metas[0]).read() if metas else ""
pmd = open(os.path.dirname(metas[0]) + "/paper.md").read() if metas else ""
check("Ask: the Agent's book chat opened about the article (kind=article, its whole text)", "kind=article" in meta and "title=A long article" in meta
      and "Paragraph 5.5" in pmd and "chat_about: A long article" in lg, (meta, lg[-400:]))
s.tap(40, 44, wait=1.2)   # (‹: back to the article)
check("‹ from the Agent: the article again", s.logtext().rstrip().splitlines()[-1:] != [] and at(s).get("page") == 1, at(s))

# kit.sentences
W = lambda t, y=0.0, sep=" ", h=30.0: (0.0, y, 10.0, h, sep, t)
g = kit.sentences([W("One"), W("two."), W("Three"), W("U.S."), W("goes"), W("on!"), W("A", 40), W("heading", 40), W("Body", 120, " ", 20.0), W("text", 120, " ", 20.0), W("x", 120, "", 20.0), W("y.", 120, " ", 20.0)])
check("kit.sentences: at . ! ?, not after U.S., at a heading's end", g == [[0, 1], [2, 3, 4, 5], [6, 7], [8, 9, 10, 11]], g)

# closed and opened again: the same place; the last page: finished
s.tap(40, 44, wait=1.0)   # (back from the article: Home)
s.tap(379, 300, wait=1.5)  # (Home opens it again)
check("opened again: the same place", at(s).get("page") == 1, at(s))
n = at(s).get("pages", 0)
for _ in range(n): s.tap(600, 500, wait=0.35)
s.wait(0.6)
check("the last page: finished", at(s).get("done") is True and at(s).get("page") == n - 1, at(s))
s.tap(40, 44, wait=1.0)
pr = jload(f"{s.home}/readprobe/progress.json", {})
check("ArticleScreen.progress for a list's row", pr == {"started": True, "page": n - 1, "pages": n, "done": True}, pr)

# an essay past 64 KB: its last page drawn (rossini held a string of an op to 64 KB until 2026-12-03)
s.tap(379, 800, wait=3.0)
big = ((jload(f"{s.home}/readprobe/.reader.json", {}) or {}).get("at") or {}).get("big") or {}
s.tap(*FOOT, wait=1.5); s.tap(471, 44, wait=1.0)
s.type(str(big.get("pages", 1)), wait=0.5); s._line("type enter"); s.wait(1.5)
p = f"{TMP}/last.png"; s.shot(p)
if shots: shutil.copy(p, f"{shots}/big-last.png")
rows = png_rows(p)
band = rows[int(len(rows) * (ART_TOP + 10) / 1024): int(len(rows) * 900 / 1024)]
ink = sum(sum(1 for v in r if v < 100) for r in band)
big2 = ((jload(f"{s.home}/readprobe/.reader.json", {}) or {}).get("at") or {}).get("big") or {}
check("an essay of 100 KB: its last page has its words (not cut away)", big2.get("page") == big.get("pages", 0) - 1 and big.get("pages", 0) > 40 and ink > 500,
      (big, big2, ink, pylog(s)[-300:]))
s.close()

shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
