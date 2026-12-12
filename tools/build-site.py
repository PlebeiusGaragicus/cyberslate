#!/usr/bin/env python3
"""
tools/build-site.py — make what the showcase site (site/, GitHub Pages) shows: site/data/showcase.json and the
screenshots it names, copied into site/assets/img (walkthroughs) and site/assets/demo (the scroll demo).

  python3 -I tools/build-site.py            build; a picture nothing names any more is removed
  python3 -I tools/build-site.py --refresh  … and draw again the screens only this script draws (EXTRA_SHOTS)

Where the pictures come from, in this order: docs/guide/img (the guide's own), the shots of every screen
(SHOTS_DIR, default .build/rossini/shots-now: tools/shots-rossini.sh), the Demo app's tour frames
(pyapps/demo/assets/tours/made-on-demand), and the picture the site already has (so a build without the host
program keeps what is there). Three screens are in neither the guide nor the shots (the control center, Debate,
Talk): this script asks tools/shots-rossini.sh for them once and keeps them in site/assets/img.
A walkthrough's text is the guide page's own (docs/guide/APP.md): every picture with the text beside it.
Anything asked for and not found is listed at the end; the site then leaves that screen out.
"""
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SITE = os.path.join(ROOT, "site")
GUIDE = os.path.join(ROOT, "docs", "guide")
TOUR = os.path.join(ROOT, "pyapps", "demo", "assets", "tours", "made-on-demand")
SHOTS = os.environ.get("SHOTS_DIR") or os.path.join(ROOT, ".build", "rossini", "shots-now")
# (when checked out inside a parent workspace, the build folder may live one level up)
if not os.path.isdir(SHOTS):
    alt = os.path.join(os.path.dirname(ROOT), ".build", "rossini", "shots-now")
    if os.path.isdir(alt):
        SHOTS = alt
BUILD = os.path.dirname(SHOTS)
EXTRA = os.path.join(BUILD, "site-shots")
EXTRA_SHOTS = ["apps:status", "debate", "talk"]   # (shots-rossini.sh names; their files: `:` as `-`)
REFRESH = "--refresh" in sys.argv[1:]

IMG_OUT = os.path.join(SITE, "assets", "img")
DEMO_OUT = os.path.join(SITE, "assets", "demo")
os.makedirs(IMG_OUT, exist_ok=True)
os.makedirs(DEMO_OUT, exist_ok=True)
os.makedirs(os.path.join(SITE, "data"), exist_ok=True)

used = set()      # every picture the manifest names (site-relative): the rest is removed at the end
missing = []      # what was asked for and not found


def same_file(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as fa, open(b, "rb") as fb:
        return fa.read() == fb.read()


def copy_img(src, dst_name, folder=IMG_OUT):
    """SRC into the site as DST_NAME; its site-relative path, None when there is no SRC."""
    if not src or not os.path.isfile(src):
        return None
    dst = os.path.join(folder, dst_name)
    if os.path.abspath(src) != os.path.abspath(dst) and not (os.path.isfile(dst) and same_file(src, dst)):
        shutil.copyfile(src, dst)
    rel = os.path.relpath(dst, SITE).replace(os.sep, "/")
    used.add(rel)
    return rel


def draw_extra_shots():
    """The screens only the site shows, drawn by tools/shots-rossini.sh when the site has none yet (or --refresh)."""
    want = [n for n in EXTRA_SHOTS
            if REFRESH or not os.path.isfile(os.path.join(IMG_OUT, "shot-" + n.replace(":", "-") + ".png"))]
    if not want:
        return
    if not os.path.isfile(os.path.join(BUILD, "rossini-host")):
        print(f"build-site: no {BUILD}/rossini-host, so not drawn: {' '.join(want)}", file=sys.stderr)
        return
    subprocess.run([os.path.join(ROOT, "tools", "shots-rossini.sh"), EXTRA] + want,
                   env={**os.environ, "BUILD_DIR": BUILD}, stdout=subprocess.DEVNULL, check=False)


def find_shot(*names):
    """The first of NAMES there is: the guide's picture, a shot, one drawn for the site, the site's own copy."""
    for n in names:
        for base in (os.path.join(GUIDE, "img"), SHOTS, EXTRA):
            p = os.path.join(base, n)
            if os.path.isfile(p):
                return p
    for n in names:
        p = os.path.join(IMG_OUT, "shot-" + n)
        if os.path.isfile(p):
            return p
    missing.append(" | ".join(names))
    return None


# ---- The guide's pages, as walkthrough steps ----

IMG_RE = re.compile(r'<img\s+[^>]*?src="([^"]+)"[^>]*>|!\[[^\]]*\]\(([^)]+)\)')


def clean_inline(s):
    """Markdown's inline marks off, but **bold** kept (the site draws it: the guide's names of buttons)."""
    s = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", s)
    s = re.sub(r"`([^`]+)`", r"\1", s)
    s = re.sub(r"<[^>]+>", "", s)
    s = re.sub(r"(?<!\*)\*(?!\*)([^*]+)\*(?!\*)", r"\1", s)
    return " ".join(s.split())


def clip(s, limit):
    """S whole, or cut at the end of a sentence (else a word) under LIMIT, bold marks left balanced."""
    if len(s) <= limit:
        return s
    cut = s[:limit]
    end = max(cut.rfind(". "), cut.rfind(": "))
    cut = cut[:end + 1] if end > limit * 0.5 else cut.rsplit(" ", 1)[0].rstrip(",;:") + "…"
    if cut.count("**") % 2:
        cut = cut[:cut.rfind("**")].rstrip() + "…"
    return cut


def guide_blocks(lines):
    """LINES of a guide page's section as blocks: ("img", [paths]) | ("p", text) | ("ul", [items])."""
    blocks, para, items = [], [], None

    def flush():
        nonlocal para, items
        if para:
            blocks.append(("p", clean_inline(" ".join(para))))
        if items:
            blocks.append(("ul", [clean_inline(i) for i in items]))
        para, items = [], None

    for ln in lines:
        s = ln.strip()
        if not s:
            flush()
            continue
        if s.startswith("*Every screenshot here") or s.startswith("|") or s.startswith("---"):
            continue
        imgs = [a or b for a, b in IMG_RE.findall(s)]
        if imgs:
            flush()
            blocks.append(("img", imgs))
            rest = clean_inline(IMG_RE.sub("", s))
            if rest:
                para.append(rest)
            continue
        if s.startswith("<br"):
            continue
        if s.startswith("- "):
            if para:
                blocks.append(("p", clean_inline(" ".join(para))))
                para = []
            if items is None:
                items = []
            items.append(s[2:])
        elif items is not None and ln[:1] in " \t":
            items[-1] += " " + s
        else:
            if items:
                blocks.append(("ul", [clean_inline(i) for i in items]))
                items = None
            para.append(s)
    flush()
    return blocks


def parse_guide(slug):
    """docs/guide/SLUG.md → (its title, its opening paragraph, [{title, group, image, summary, bullets, more}]): a step for
    every picture, with the text that goes with it (after the picture where a section starts with one, before it
    otherwise): the paragraphs before its list, the list, what is said after the list."""
    path = os.path.join(GUIDE, f"{slug}.md")
    if not os.path.isfile(path):
        missing.append(f"docs/guide/{slug}.md")
        return slug.title(), "", []
    doc_title, head, sections, cur = slug.title(), [], [], None
    for ln in open(path, encoding="utf-8").read().splitlines():
        if ln.startswith("# "):
            doc_title = ln[2:].strip()
        elif ln.startswith("## "):
            cur = {"title": clean_inline(ln[3:]), "lines": []}
            sections.append(cur)
        elif cur is None:
            head.append(ln)
        else:
            cur["lines"].append(ln)
    intro = next((b[1] for b in guide_blocks(head) if b[0] == "p"), "")

    steps = []
    for sec in sections:
        blocks = guide_blocks(sec["lines"])
        if not any(b[0] == "img" for b in blocks):
            continue
        text_after = blocks[0][0] == "img"
        groups, loose = [], []          # a group: {"imgs", "text"}; loose: text met before any picture
        for kind, val in blocks:
            if kind == "img":
                groups.append({"imgs": val, "text": [] if text_after else loose})
                if not text_after:
                    loose = []
            elif text_after:
                groups[-1]["text"].append((kind, val))
            else:
                loose.append((kind, val))
        if loose and groups:            # (text after the last picture of a text-first section)
            groups[-1]["text"] = groups[-1]["text"] + loose
        n = 0
        for g in groups:
            kinds = [k for k, _ in g["text"]]
            first_ul = kinds.index("ul") if "ul" in kinds else len(kinds)
            bullets = [i for k, v in g["text"] if k == "ul" for i in v]
            summary = clip(" ".join(v for k, v in g["text"][:first_ul] if k == "p"), 360)
            more = clip(" ".join(v for k, v in g["text"][first_ul:] if k == "p"), 260)   # (what a page says after its list)
            bullets = [clip(b, 230) for b in bullets[:4 if summary else 6]]
            for img_rel in g["imgs"]:
                img = copy_img(os.path.join(GUIDE, img_rel), os.path.basename(img_rel))
                if not img:
                    missing.append(f"docs/guide/{img_rel}")
                    continue
                n += 1
                steps.append({
                    "title": sec["title"] if n == 1 else f"{sec['title']} ({n})",
                    "group": doc_title,
                    "image": img,
                    "summary": summary,
                    "bullets": bullets,
                    "more": more,
                })
    return doc_title, intro, steps


def shot_step(title, shot_names, summary, bullets=()):
    src = find_shot(*shot_names)
    if not src:
        return None
    name = os.path.basename(src)
    img = copy_img(src, name if name.startswith("shot-") else f"shot-{name}")
    return {"title": title, "group": "", "image": img, "summary": summary, "bullets": list(bullets), "more": ""}


def tour_step(title, frame, summary, bullets=()):
    p = os.path.join(TOUR, frame)
    if not os.path.isfile(p):
        p = os.path.join(IMG_OUT, f"vibecoder-{frame}")
    if not os.path.isfile(p):
        missing.append(f"tour frame {frame}")
        return None
    return {"title": title, "group": "", "image": copy_img(p, f"vibecoder-{frame}"), "summary": summary,
            "bullets": list(bullets), "more": ""}


draw_extra_shots()

# ---- 1. The home screen: its two pages and where their tiles are ----
home1 = copy_img(find_shot("apps.png", "apps-grid.png"), "home-page-1.png")
home2 = copy_img(find_shot("apps-page2.png", "apps-page-2.png"), "home-page-2.png")

# src/toolkit/ui.h and src/system/app_apps.c's grid(), in design units (758 x 1024); the site wants percentages
DW, DH, MARGIN, HEADER_H, COLS, CELL_H, TILE, STATUS_W = 758.0, 1024.0, 30.0, 88.0, 4, 176.0, 88.0, 150.0
GRID_Y = HEADER_H + 4
CELL_W = (DW - 2 * MARGIN) / COLS


def pct(x, y, w, h):
    return {"x": round(x / DW * 100, 3), "y": round(y / DH * 100, 3),
            "w": round(w / DW * 100, 3), "h": round(h / DH * 100, 3)}


def tile_rects(slot):
    """A tile's touch area and its drawn icon (what a press inverts), as app_apps.c's hot_shape has them."""
    col, row = slot % COLS, slot // COLS
    x = MARGIN + col * CELL_W
    cx, cy = x + CELL_W / 2, GRID_Y + row * CELL_H + 12 + TILE / 2
    return {**pct(x + 4, cy - TILE / 2 - 8, CELL_W - 8, CELL_H - 12),
            "icon": pct(cx - TILE / 2, cy - TILE / 2, TILE, TILE)}


HOME_STATUS = pct(DW - MARGIN - STATUS_W, 4, MARGIN + STATUS_W - 3, HEADER_H - 14)   # the control center's box
HOME_DOTS = pct(DW / 2 - 60, DH - 62, 120, 52)                                       # the page dots

PAGE1_ORDER = [
    ("kindle", "Kindle"), ("agent", "Agent"), ("calendar", "Calendar"), ("journal", "Journal"),
    ("reader", "Read Along"), ("storytime", "Storytime"), ("podcasts", "Podcasts"), ("audiobooks", "Audiobooks"),
    ("papers", "Papers"), ("messages", "Messages"), ("photos", "Photos"), ("debate", "Debate"),
    ("talk", "Talk"), ("settings", "Settings"),
]
PAGE2_ORDER = [
    ("vibecoder", "Vibe code"), ("pinknoise", "Pink Noise"), ("eyeball", "Eyeball"), ("quizme", "Quizme"),
    ("hotspot", "Hotspot Hunt"), ("blockclock", "Bitcoin"),
]

# ---- 2. Every app's walkthrough ----
apps = {}


def add_app(app_id, name, tagline, category, slugs=(), before=(), after=()):
    """An app: steps written here (BEFORE), then its guide pages' (SLUGS), then more written here (AFTER)."""
    steps = [s for s in before if s]
    intro = ""
    for sl in slugs:
        _, i, st = parse_guide(sl)
        intro = intro or i
        steps.extend(st)
    steps.extend(s for s in after if s)
    if len({s["group"] for s in steps}) < 2:     # (a group's name only where an app has several)
        for s in steps:
            s["group"] = ""
    if not steps:
        missing.append(f"every screen of {name}")
    apps[app_id] = {"id": app_id, "name": name, "tagline": tagline, "category": category,
                    "intro": clip(intro, 420) or tagline, "steps": steps}


add_app(
    "kindle", "Kindle", "Return to Amazon's Kindle UI anytime", "System",
    after=[
        shot_step("Always Reversible", ["apps.png"],
                  "CyberSlate runs as a full-screen X window over Amazon's UI without ever stopping it. Tap **Kindle** to drop right back into your stock Library; swipe up from the bottom edge to return to CyberSlate.",
                  ["Stock Kindle library & books stay untouched", "Swipe up from bottom edge reopens CyberSlate instantly", "Settings › Start up chooses whether power-on enters Apps or Kindle"]),
        shot_step("Apps Launcher & Wordmark", ["apps-page2.png"],
                  "Page 1 holds built-in first-party apps ending with Settings; Page 2 begins with Vibe code and your custom vibe-coded apps.",
                  ["Hold any tile to open its dedicated Settings page", "Tap the top-right status indicator box for the Control Center"]),
    ],
)

add_app(
    "agent", "Agent", "Self-hosted AI chat, book/paper tools, and live Voice Mode", "AI & Voice",
    before=[
        shot_step("Agent Home", ["chat.png"],
                  "Start on your self-hosted Studio default model or pick Anthropic Claude per chat, toggle thinking effort, conversational mode skills, and attach books, arXiv papers, articles, or audio transcripts.",
                  ["Web search, Calendar/To-do tools, and generative data views", "Tap Talk beside the composer to continue the same chat hands-free over Bluetooth"]),
        shot_step("Talking About a Book", ["apps-bookchat.png"],
                  "A book chat keeps the book at the top of the conversation: ask about the chapter you're reading, a phrase, a character.",
                  ["**Read ›** opens the book in Read Along where you left it"]),
        shot_step("Voice Mode Call", ["butler.png"],
                  "Talk hands-free through Bluetooth headphones with barge-in, push-to-talk, live dot-waveform glyph, and transcript saved straight back into the chat.",
                  ["Full book search & calendar tools available while speaking", "Switch voice or playback speed mid-call from the header"]),
    ],
    slugs=["bot", "butler"],
)

add_app("calendar", "Calendar", "Day, Week, Month views, Google Calendar edits & To-do sync", "Daily", ["calendar", "todo", "today"])
add_app("journal", "Journal", "Notes, quick notes, voice memos with live glyph & AI briefs", "Daily", ["journal"])
add_app("reader", "Read Along", "Custom e-book reader (EPUB/AZW3/MOBI/KFX) with live read-aloud", "Reading", ["reader"])

add_app(
    "storytime", "Storytime", "AI-authored stories and illustrated booklets from your books", "Reading",
    after=[
        shot_step("Your Story Shelf", ["storytime.png"],
                  "Commission new 30–90 minute stories inspired by any book on your Kindle, written in stages by your self-hosted model with e-ink toned covers.",
                  ["Stories open in Read Along or straight into Listen mode", "EPUBs stay neatly separated from your main Reader library"]),
        shot_step("Request a New Story", ["storytime-new.png"],
                  "Pick a source book, listening length, and writer model — or tap Surprise me.",
                  ["Progress syncs automatically over Wi-Fi while writing"]),
        shot_step("Story Details", ["storytime-story-st03.png", "storytime-story.png"],
                  "Read the teaser, author model, word count, and start listening or reading immediately.",
                  ["Popup confirmation protects against accidental deletion"]),
    ],
)

add_app(
    "podcasts", "Podcasts", "Shows, offline downloads, Smart Speed & bookmark audio clips", "Listening",
    after=[
        shot_step("Episodes & Downloads", ["podcasts.png"],
                  "Clean episode queue with background downloads, playback progress, and a persistent mini-player.",
                  ["Smart Speed & Voice Boost built into the native audio player", "Hold any episode or show for actions"]),
        shot_step("Shows Grid", ["podcasts-shows.png"],
                  "Browse subscribed shows with dithered cover art, add new feeds by search, and manage per-show settings.",
                  ["Bookmarks save a 1-minute local audio clip + your note", "AI button transcribes an episode so you can discuss it with Agent"]),
        shot_step("Audio Player & Bookmarks", ["podcasts-audiobook.png", "audiobooks-audiobook.png"],
                  "Dedicated e-ink player with playback dimming, sleep timer, headphone controls, and popup-confirmed bookmark management.",
                  ["Press power button while listening to lock the screen with playback controls"]),
    ],
)

add_app(
    "audiobooks", "Audiobooks", "Cassette shelf for MP3/M4B books + YouTube audio import", "Listening",
    after=[
        shot_step("Cassette Library", ["audiobooks.png"],
                  "Every folder or M4B audiobook appears as a custom e-ink cassette with progress and chapters.",
                  ["Upload books over Wi-Fi or the Kindle's own ad-hoc network", "Search YouTube from + to download talks & lectures as chaptered audiobooks"]),
        shot_step("Audiobook Player", ["audiobooks-audiobook.png"],
                  "Full-screen player with chapter list, bookmarks, Smart Speed, Voice Boost, and sleep timer.",
                  ["Playback resumes automatically across deploys and headset Play presses"]),
    ],
)

add_app("papers", "Papers", "Daily arXiv papers in your topics, read & discussed with Agent", "Reading", ["papers"])
add_app("messages", "Messages", "White Noise (MLS over Nostr) & Bitchat (offline BLE mesh)", "Messaging", ["messages"])
add_app("photos", "Photos", "Self-hosted AI photo albums, full-screen viewer, votes & screenshots", "Media", ["photos"])

add_app(
    "debate", "Debate", "Practise spoken arguments and tough interviews over Bluetooth", "AI & Voice",
    after=[
        shot_step("Debate Modes", ["debate.png"],
                  "Choose Job Interview, Tough Questions, or Street Epistemology to practise speaking out loud with your self-hosted AI.",
                  ["Uses the shared voice-call engine with live dot-waveform glyph", "Hint, Switch sides, and Wrap up controls right on screen", "Every session transcript is saved locally"]),
    ],
)

add_app(
    "talk", "Talk", "Full-duplex real-time voice calls with self-hosted speech models", "AI & Voice",
    after=[
        shot_step("Full-Duplex Contacts", ["talk.png"],
                  "Call full-duplex conversational models (Haru, PersonaPlex, Moshi) that listen and speak simultaneously over your Bluetooth headset.",
                  ["Create custom characters by describing them in a single sentence", "Adaptive audio playout buffer handles Wi-Fi jitter cleanly", "Mute, contact editor, and popup-confirmed deletion"]),
    ],
)

add_app(
    "settings", "Settings", "Wi-Fi, SSH, Bluetooth, Providers, Web Config, Power, Lock & Tickets", "System",
    before=[
        shot_step("Settings Folder", ["apps-utilities.png"],
                  "All system tools live inside Settings with dotted utility frames: Wi-Fi, SSH, Bluetooth, Screensaver, Sync, Start up, Button, Battery, Keyboard, Unlock, Night Shift, Tickets, Web Config, Providers, Piggyback, Demo, Wordmark, Hidden apps, Power, Cover, and About.",
                  ["Boondocking turns Wi-Fi off everywhere; No Emissions disables all radios", "Web Config lets you enter API keys and feeds from your phone"]),
    ],
    slugs=["providers", "webconfig", "power", "screensaver", "unlock", "nightshift", "keyboard", "vibecode"],
)

# Page 2. Vibe code's screens are the Demo app's own tour of it ("Made on demand": an app asked for, written, checked)
add_app(
    "vibecoder", "Vibe code", "Build & modify custom e-ink apps right on the Kindle", "Vibe Apps",
    after=[
        tour_step("Vibe Code Home", "024.png",
                  "Build brand-new Python apps right on your Kindle, change existing vibe-coded apps, or browse the Vibe Store gallery.",
                  ["Apps run in isolated Linux mount namespaces with dedicated UIDs", "First-party core apps stay read-only on Page 1"]),
        tour_step("Describe an App", "057.png",
                  "Type a name and what you want the app to do, pick your self-hosted or Claude model, and tap **Build**.",
                  ["The agent writes Python using the typed slate.py & kit.py SDK", "Uses web search/assets tools for icons & data when needed"]),
        tour_step("Being Written", "063.png",
                  "Every step the agent takes is listed as it happens: the skills it reads, the files it writes, each check — and the errors it finds and fixes by itself.",
                  ["**Stop** ends the build; what was written so far is kept"]),
        tour_step("Sandboxed Visual Check", "066.png",
                  "Before finishing, CyberSlate launches the generated app in an empty sandbox, taps its buttons, inspects rendered PNGs, and auto-repairs crashes.",
                  ["Real user data is never exposed to the coding agent", "One-tap Put it back restores the previous version if a change breaks"]),
        tour_step("Ready", "078.png",
                  "When the checks pass, the agent says what it made. **Open** runs it; **Change** asks for something different.",
                  ["Zero app store, zero compilation on device"]),
        tour_step("The Finished App", "079.png",
                  "Finished apps appear immediately as outline tiles on Apps Page 2, ready to open, tweak, or use as a sleep screen.",
                  []),
    ],
)

add_app(
    "pinknoise", "Pink Noise", "Procedural soundscape mixer (16 synthesized sounds + sleep timer)", "Vibe Apps",
    after=[
        shot_step("Sound Mixer", ["pinknoise-mix.png", "pinknoise.png"],
                  "Mix up to five procedural sounds simultaneously — rain, fire, ocean, crickets, wind, cafe, brown/pink/white noise — synthesized live on the Kindle with zero audio files.",
                  ["Save custom mixes and set a fade-out sleep timer", "Dedicated low-power lock/sleep screen while playing"]),
        shot_step("Saved Mixes & Presets", ["pinknoise-mixes.png"],
                  "Switch instantly between built-in ambient presets and your own saved mixes.",
                  ["Popup confirmation before deleting saved mixes"]),
    ],
)

add_app("eyeball", "Eyeball", "Seven e-ink geometry puzzles with real-time A2 drag layers", "Vibe Apps", ["eyeball"])
add_app("quizme", "Quizme", "AI-generated study decks with multiple-choice & graded free-text answers", "Vibe Apps", ["quizme"])
add_app("hotspot", "Hotspot Hunt", "Signal-strength compass to locate your Wi-Fi access point", "Vibe Apps", ["hotspot"])
add_app("blockclock", "Bitcoin", "Live Block Clock, price chart & glanceable sleep screen", "Vibe Apps", ["blockclock"])

add_app(
    "control-center", "Control Center", "Front light, Wi-Fi, Bluetooth, SSH, Boondocking & quick shortcuts", "System",
    after=[
        shot_step("Control Center", ["apps-status.png"],
                  "Tap the top-right indicator box (or swipe down from the top-right corner) anywhere on CyberSlate to adjust the front light, toggle Bluetooth/Wi-Fi/SSH/Boondocking, check battery, file a Ticket, or jump to Today, To-do, and Dream Catcher.",
                  ["Live audio playback controls appear when listening", "Shows connected Bluetooth headset battery and volume"]),
        shot_step("Power Button Menu", ["apps-power_menu.png"],
                  "A short press of the power button pops a quick menu for Home, Screenshot (+ Markup), Sleep screen picker, and Restart/Power off.",
                  ["Double-press sleeps immediately"]),
    ],
)


# ---- 3. The scroll demo: the hero's screen, then a chapter for each part of the slate ----
def frame(label, *names, tour=None, how=None, tap=None, swipe=None, press=None):
    """A screen of the demo: {src, label}, None when there is no such picture. What leads from it to the chapter's next
    screen, when one thing does (the site shows it on the slate and plays it): HOW in a few words, and where, in % of
    the screen: TAP (x, y), SWIPE (x, y, to x, to y), or PRESS (x, y) for the power button (below the screen: y > 100)."""
    f = _frame(label, *names, tour=tour)
    if f and how:
        f["next"] = {"how": how, **({"tap": list(tap)} if tap else {}), **({"swipe": list(swipe)} if swipe else {}),
                     **({"press": list(press)} if press else {})}
    return f


def _frame(label, *names, tour=None):
    if tour:
        p = os.path.join(TOUR, tour)
        if not os.path.isfile(p):
            p = os.path.join(DEMO_OUT, f"tour-{tour}")
        if not os.path.isfile(p):
            missing.append(f"tour frame {tour}")
            return None
        return {"src": copy_img(p, f"tour-{tour}", folder=DEMO_OUT), "label": label}
    src = find_shot(*names)
    if not src:
        return None
    name = os.path.basename(src)
    return {"src": copy_img(src, name[5:] if name.startswith("shot-") else name, folder=DEMO_OUT), "label": label}


def frames(*fs):
    return [f for f in fs if f]


hero = frame("Software, made on demand", tour="112.png") or frame("Apps", "apps.png")

POWER = (64, 120.5)                 # the Basic's power button, on the bottom edge (in % of the screen, so below it)
SWIPE_HOME = (50, 99, 50, 5)        # from any app, the bottom edge to the top: Apps

# a chapter's pose: how the slate is turned beside it, in degrees (ry < 0: the slate on the right, its screen toward
# the copy on its left; ry > 0: the slate flies to the left of the copy)
demo_chapters = [
    {
        "id": "sleep",
        "eyebrow": "ALWAYS GLANCEABLE",
        "title": "A calm e-ink slate that wakes in an instant.",
        "body": "Runs over Amazon's Kindle UI without ever erasing your library. Wake straight into Today's agenda, a Bitcoin Block Clock, your current book cover, or a custom sleep face written on the device.",
        "frames": frames(
            frame("Today, asleep", "sleep-today.png", "today.png"),
            frame("Block Clock, asleep", "sleep-blockclock.png", "blockclock.png", how="Press the power button", press=POWER),
            frame("Slide to unlock", "lock-today.png", how="Slide to unlock", swipe=(11, 85.5, 89, 85.5)),
            frame("Apps", "apps.png", how="Tap an app: Agent", tap=(38.5, 16)),
            frame("Agent", "chat.png", how="Swipe up from the bottom edge: Apps", swipe=SWIPE_HOME),
            frame("Apps again", "apps.png"),
        ),
        "pose": {"ry": -20, "rx": 5, "rz": 1.5, "scale": 1.0},
    },
    {
        "id": "agent",
        "eyebrow": "AGENT & VOICE MODE",
        "title": "Read, search, and talk with your own AI.",
        "body": "Point CyberSlate at your self-hosted OpenAI-compatible server (or opt in to Claude per chat). Discuss books chapter-by-chapter, pull arXiv papers, generate e-ink charts, or tap Talk for hands-free voice calls over Bluetooth.",
        "frames": frames(
            frame("Agent", "chat.png", how="Tap a chat about your book", tap=(50, 46.5)),
            frame("Book chat", "apps-bookchat.png"),
            frame("Voice mode", "butler.png"),
            frame("Your AI server", "providers.png"),
        ),
        "pose": {"ry": 14, "rx": 4, "rz": -1.2, "scale": 1.0},
    },
    {
        "id": "read-listen",
        "eyebrow": "READING & LISTENING",
        "title": "Read Along, Audiobooks, Podcasts & Storytime.",
        "body": "A custom EPUB/AZW3/KFX reader with synced word-by-word read-aloud, cassette audiobooks (+ YouTube audio import), podcasts with 1-minute bookmark clips, and AI-authored stories.",
        "frames": frames(
            frame("Read Along", "reader-listen.png", "reader-read.png"),
            frame("Listening", "reader-player.png"),
            frame("Audiobooks", "audiobooks.png"),
            frame("Podcasts", "podcasts.png"),
            frame("Storytime", "storytime.png"),
        ),
        "pose": {"ry": -18, "rx": -3, "rz": 1, "scale": 1.0},
    },
    {
        "id": "journal",
        "eyebrow": "JOURNAL & VOICE MEMOS",
        "title": "Speak a thought. Let the slate organize it.",
        "body": "Hold your Bluetooth headset button anywhere to capture a voice memo with a live A2 dot-waveform glyph. When you're back on Wi-Fi, CyberSlate transcribes it and drafts actionable summaries, to-dos, and events.",
        "frames": frames(
            frame("Journal", "journal-list.png", "journal.png", how="Tap + for a new entry", tap=(69.5, 5)),
            frame("New entry", "journal-new.png", how="Headset on: tap the mic key", tap=(21, 95.5)),
            frame("Dictation", "keyboard-dictation.png", how="Talk, then tap Done", tap=(50, 79.5)),
            frame("Voice memo", "journal-voice.png", how="Tap Stop", tap=(18, 19.5)),
            frame("Agent synopsis", "journal-memo.png"),
            frame("To-do", "todo.png", how="Tap Week", tap=(62, 12.5)),
            frame("Calendar", "calendar-week.png", "calendar.png"),
        ),
        "pose": {"ry": 12, "rx": 3, "rz": -1, "scale": 1.0},
    },
    {
        "id": "vibecode",
        "eyebrow": "VIBE CODE ON DEVICE",
        "title": "Ask for a new app. Watch your Kindle build it.",
        "body": "CyberSlate's built-in coding agent writes sandboxed Python apps right on the Kindle, verifies every screen visually with scripted taps, auto-repairs bugs, and drops the finished app onto Page 2.",
        "frames": frames(
            frame("Vibe code", tour="024.png", how="Tap New app", tap=(27, 16)),
            frame("Describe it", tour="057.png", how="Describe it, then tap Build", tap=(67, 5)),
            frame("Being written", tour="063.png"),
            frame("What the agent saw", tour="066.png"),
            frame("Ready", tour="078.png", how="Tap Open", tap=(27, 94.5)),
            frame("The new app", tour="079.png", how="Swipe up from the bottom edge: Apps", swipe=SWIPE_HOME),
            frame("On page 2", tour="004.png"),
        ),
        "pose": {"ry": -12, "rx": 2, "rz": 0, "scale": 1.02},
    },
    {
        "id": "privacy",
        "eyebrow": "RADIO CONTROL & ZERO CLOUD LOCK-IN",
        "title": "Source-only. Local-first. Yours to inspect.",
        "body": "Smart Wi-Fi sleeps radios automatically, Boondocking locks Wi-Fi off while keeping Bluetooth audio, and No Emissions goes dark completely. Zero shipped binaries — clone with your coding agent and build from source.",
        "frames": frames(
            frame("Apps", "apps.png", how="Tap the status box", tap=(87.5, 4)),
            frame("Control center", "apps-status.png", how="Tap Boondocking", tap=(84, 16)),
            frame("Boondocking", "power-boondocking.png", "power-page.png"),
            frame("Wi-Fi", "wifi.png"),
            frame("SSH", "ssh.png"),
        ),
        "pose": {"ry": 7, "rx": 2, "rz": 0, "scale": 1.0},
    },
]
for ch in demo_chapters:
    if not ch["frames"]:
        missing.append(f"every screen of the chapter '{ch['id']}'")

manifest = {
    "hero": hero,
    "demo_chapters": demo_chapters,
    "home": {"status": HOME_STATUS, "dots": HOME_DOTS},
    "home_pages": [
        {"page": 1, "label": "Built-in apps", "image": home1,
         "tiles": [{"id": aid, "name": nm, **tile_rects(i)} for i, (aid, nm) in enumerate(PAGE1_ORDER)]},
        {"page": 2, "label": "Vibe code & vibe-coded apps", "image": home2,
         "tiles": [{"id": aid, "name": nm, **tile_rects(i)} for i, (aid, nm) in enumerate(PAGE2_ORDER)]},
    ],
    "apps": apps,
}

out_path = os.path.join(SITE, "data", "showcase.json")
with open(out_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2, ensure_ascii=False)
    f.write("\n")

# a picture nothing names any more leaves the site
removed = 0
for folder in (IMG_OUT, DEMO_OUT):
    for fn in sorted(os.listdir(folder)):
        rel = os.path.relpath(os.path.join(folder, fn), SITE).replace(os.sep, "/")
        if fn.endswith(".png") and rel not in used:
            os.remove(os.path.join(folder, fn))
            removed += 1

total_steps = sum(len(a["steps"]) for a in apps.values())
print(f"build-site: wrote {out_path} ({len(apps)} apps, {total_steps} walkthrough screens, "
      f"{len(demo_chapters)} demo chapters, {len(used)} pictures, {removed} removed)")
if missing:
    print("build-site: NOT FOUND (left out of the site):", file=sys.stderr)
    for m in dict.fromkeys(missing):
        print(f"  {m}", file=sys.stderr)
    sys.exit(1)
