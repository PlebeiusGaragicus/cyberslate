#!/usr/bin/env python3
"""
tools/build-site.py — generate site/data/showcase.json and copy optimized screenshot assets
from docs/guide/, pyapps/demo/assets/tours/, and .build/rossini/shots-now/ for the static
GitHub Pages 3D showcase site (site/).
"""
import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SITE = os.path.join(ROOT, "site")
GUIDE = os.path.join(ROOT, "docs", "guide")
TOUR = os.path.join(ROOT, "pyapps", "demo", "assets", "tours", "made-on-demand")
SHOTS = os.environ.get("SHOTS_DIR") or os.path.join(ROOT, ".build", "rossini", "shots-now")
# Fallback to parent workspace's .build/rossini/shots-now when building inside submodule
if not os.path.isdir(SHOTS):
    alt = os.path.join(os.path.dirname(ROOT), ".build", "rossini", "shots-now")
    if os.path.isdir(alt):
        SHOTS = alt

IMG_OUT = os.path.join(SITE, "assets", "img")
DEMO_OUT = os.path.join(SITE, "assets", "demo")
os.makedirs(IMG_OUT, exist_ok=True)
os.makedirs(DEMO_OUT, exist_ok=True)
os.makedirs(os.path.join(SITE, "data"), exist_ok=True)


def copy_img(src, dst_name, folder=IMG_OUT):
    if not src or not os.path.isfile(src):
        return None
    dst = os.path.join(folder, dst_name)
    if not os.path.exists(dst) or os.path.getmtime(src) > os.path.getmtime(dst) or os.path.getsize(src) != os.path.getsize(dst):
        shutil.copy2(src, dst)
    rel = os.path.relpath(dst, SITE).replace(os.sep, "/")
    return rel


def find_shot(*names):
    for n in names:
        for base in (os.path.join(GUIDE, "img"), SHOTS):
            p = os.path.join(base, n)
            if os.path.isfile(p):
                return p
    return None


def strip_md_inline(s):
    s = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", s)
    s = re.sub(r"`([^`]+)`", r"\1", s)
    s = re.sub(r"\*\*([^*]+)\*\*", r"\1", s)
    s = re.sub(r"\*([^*]+)\*", r"\1", s)
    return " ".join(s.split())


def parse_guide(slug):
    """Parse docs/guide/<slug>.md into [{title, image, summary, bullets}]."""
    path = os.path.join(GUIDE, f"{slug}.md")
    if not os.path.isfile(path):
        return None, []
    text = open(path, encoding="utf-8").read()
    lines = text.splitlines()
    doc_title = slug.title()
    intro = []
    sections = []
    cur = None
    for ln in lines:
        if ln.startswith("# "):
            doc_title = ln[2:].strip()
            continue
        if ln.startswith("## "):
            if cur:
                sections.append(cur)
            cur = {"title": ln[3:].strip(), "images": [], "paras": [], "bullets": []}
            continue
        if ln.strip().startswith("*Every screenshot here"):
            continue
        imgs = re.findall(r'<img\s+[^>]*src="([^"]+)"', ln) + re.findall(r'!\[[^\]]*\]\(([^)]+)\)', ln)
        if imgs:
            for img_rel in imgs:
                src = os.path.join(GUIDE, img_rel)
                out_name = os.path.basename(img_rel)
                copied = copy_img(src, out_name)
                if copied:
                    if cur is None:
                        cur = {"title": doc_title, "images": [copied], "paras": [], "bullets": []}
                    else:
                        cur["images"].append(copied)
            continue
        s = ln.strip()
        if not s or s.startswith("|") or s.startswith("---"):
            continue
        if s.startswith("- "):
            b = strip_md_inline(s[2:])
            if cur is not None:
                cur["bullets"].append(b)
            continue
        if cur is None:
            intro.append(strip_md_inline(s))
        else:
            cur["paras"].append(strip_md_inline(s))
    if cur:
        sections.append(cur)

    steps = []
    for sec in sections:
        if not sec["images"]:
            continue
        summary = " ".join(sec["paras"][:2])
        if len(summary) > 260:
            summary = summary[:257].rsplit(" ", 1)[0] + "…"
        bullets = sec["bullets"][:4]
        for idx, img in enumerate(sec["images"]):
            t = sec["title"] if idx == 0 else f"{sec['title']} ({idx + 1})"
            steps.append({
                "title": t,
                "image": img,
                "summary": summary if idx == 0 else "",
                "bullets": bullets if idx == 0 else [],
            })
    return (" ".join(intro[:2]) if intro else ""), steps


def shot_step(title, shot_names, summary, bullets=()):
    src = find_shot(*shot_names)
    if not src:
        return None
    img = copy_img(src, f"shot-{os.path.basename(src)}")
    return {"title": title, "image": img, "summary": summary, "bullets": list(bullets)}


# ---- 1. Home screen images (Page 1 & Page 2) ----
home1 = copy_img(find_shot("apps.png", "apps-grid.png"), "home-page-1.png")
home2 = copy_img(find_shot("apps-page2.png", "apps-page-2.png"), "home-page-2.png")

# Exact tile grid coordinates from src/system/app_apps.c (758 x 1024 design space)
DW, DH, MARGIN, GRID_Y, COLS, CELL_W, CELL_H = 758.0, 1024.0, 30.0, 92.0, 4, 174.5, 176.0


def tile_rect(slot):
    col, row = slot % COLS, slot // COLS
    x = MARGIN + col * CELL_W
    y = GRID_Y + row * CELL_H
    return {
        "x": round(x / DW * 100, 3),
        "y": round(y / DH * 100, 3),
        "w": round(CELL_W / DW * 100, 3),
        "h": round(CELL_H / DH * 100, 3),
    }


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

# ---- 2. Build per-app walkthroughs ----
apps = {}

def add_guide_app(app_id, name, tagline, category, slugs, extra_steps=()):
    steps = []
    intro = ""
    for sl in slugs:
        i, st = parse_guide(sl)
        if not intro and i:
            intro = i
        steps.extend(st)
    for st in extra_steps:
        if st:
            steps.append(st)
    apps[app_id] = {
        "id": app_id,
        "name": name,
        "tagline": tagline,
        "category": category,
        "intro": intro or tagline,
        "steps": steps,
    }


add_guide_app(
    "kindle", "Kindle", "Return to Amazon's Kindle UI anytime", "System", [],
    extra_steps=[
        shot_step("Always Reversible", ["apps.png"],
                  "CyberSlate runs as a full-screen X window over Amazon's UI without ever stopping it. Tap Kindle to drop right back into your stock Library; swipe up from the bottom edge to return to CyberSlate.",
                  ["Stock Kindle library & books stay untouched", "Swipe up from bottom edge reopens CyberSlate instantly", "Settings › Start up chooses whether power-on enters Apps or Kindle"]),
        shot_step("Apps Launcher & Wordmark", ["apps-grid.png", "apps.png"],
                  "Page 1 holds built-in first-party apps ending with Settings; Page 2 begins with Vibe code and your custom vibe-coded apps.",
                  ["Hold any tile to open its dedicated Settings page", "Tap the top-right status indicator box for the Control Center"]),
    ],
)

add_guide_app(
    "agent", "Agent", "Self-hosted AI chat, book/paper tools, and live Voice Mode", "AI & Voice",
    ["bot", "butler"],
    extra_steps=[
        shot_step("New Chat & Model Options", ["chat-bookchat.png", "apps-bookchat.png"],
                  "Start on your self-hosted Studio default model or pick Anthropic Claude per chat, toggle thinking effort, conversational mode skills, and attach books, arXiv papers, articles, or audio transcripts.",
                  ["Web search, Calendar/To-do tools, and generative data views", "Tap Talk beside the composer to continue the same chat hands-free over Bluetooth"]),
        shot_step("Voice Mode Call", ["butler.png"],
                  "Talk hands-free through Bluetooth headphones with barge-in, push-to-talk, live dot-waveform glyph, and transcript saved straight back into the chat.",
                  ["Full book search & calendar tools available while speaking", "Switch voice or playback speed mid-call from the header"]),
    ],
)

add_guide_app("calendar", "Calendar", "Day, Week, Month views, Google Calendar edits & To-do sync", "Daily", ["calendar", "todo", "today"])
add_guide_app("journal", "Journal", "Notes, quick notes, voice memos with live glyph & AI briefs", "Daily", ["journal"])
add_guide_app("reader", "Read Along", "Custom e-book reader (EPUB/AZW3/MOBI/KFX) with live read-aloud", "Reading", ["reader"])

add_guide_app(
    "storytime", "Storytime", "AI-authored stories and illustrated booklets from your books", "Reading", [],
    extra_steps=[
        shot_step("Your Story Shelf", ["storytime.png"],
                  "Commission new 30–90 minute stories inspired by any book on your Kindle, written in stages by your self-hosted model with e-ink toned covers.",
                  ["Stories open in Read Along or straight into Listen mode", "EPUBs stay neatly separated from your main Reader library"]),
        shot_step("Request a New Story", ["storytime-new.png"],
                  "Pick a source book, listening length, and writer model — or tap Surprise me.",
                  ["Progress syncs automatically over Wi-Fi while writing"]),
        shot_step("Story Details", ["storytime-story.png"],
                  "Read the teaser, author model, word count, and start listening or reading immediately.",
                  ["Popup confirmation protects against accidental deletion"]),
    ],
)

add_guide_app(
    "podcasts", "Podcasts", "Shows, offline downloads, Smart Speed & bookmark audio clips", "Listening", [],
    extra_steps=[
        shot_step("Episodes & Downloads", ["podcasts.png"],
                  "Clean episode queue with background downloads, playback progress, and a persistent mini-player.",
                  ["Smart Speed & Voice Boost built into the native audio player", "Hold any episode or show for actions"]),
        shot_step("Shows Grid", ["podcasts-shows.png"],
                  "Browse subscribed shows with dithered cover art, add new feeds by search, and manage per-show settings.",
                  ["Bookmarks save a 1-minute local audio clip + your note", "AI button transcribes an episode so you can discuss it with Agent"]),
        shot_step("Audio Player & Bookmarks", ["audiobooks-audiobook.png", "bookmark-card-delete.png"],
                  "Dedicated e-ink player with playback dimming, sleep timer, headphone controls, and popup-confirmed bookmark management.",
                  ["Press power button while listening to lock the screen with playback controls"]),
    ],
)

add_guide_app(
    "audiobooks", "Audiobooks", "Cassette shelf for MP3/M4B books + YouTube audio import", "Listening", [],
    extra_steps=[
        shot_step("Cassette Library", ["audiobooks.png"],
                  "Every folder or M4B audiobook appears as a custom e-ink cassette with progress and chapters.",
                  ["Upload books over Wi-Fi or the Kindle's own ad-hoc network", "Search YouTube from + to download talks & lectures as chaptered audiobooks"]),
        shot_step("Audiobook Player", ["audiobooks-audiobook.png"],
                  "Full-screen player with chapter list, bookmarks, Smart Speed, Voice Boost, and sleep timer.",
                  ["Playback resumes automatically across deploys and headset Play presses"]),
    ],
)

add_guide_app("papers", "Papers", "Daily arXiv papers in your topics, read & discussed with Agent", "Reading", ["papers"])
add_guide_app("messages", "Messages", "White Noise (MLS over Nostr) & Bitchat (offline BLE mesh)", "Messaging", ["messages"])
add_guide_app("photos", "Photos", "Self-hosted AI photo albums, full-screen viewer, votes & screenshots", "Media", ["photos"])

add_guide_app(
    "debate", "Debate", "Practise spoken arguments and tough interviews over Bluetooth", "AI & Voice", [],
    extra_steps=[
        shot_step("Debate Modes", ["debate.png"],
                  "Choose Job Interview, Tough Questions, or Street Epistemology to practise speaking out loud with your self-hosted AI.",
                  ["Uses the shared voice-call engine with live dot-waveform glyph", "Hint, Switch sides, and Wrap up controls right on screen", "Every session transcript is saved locally"]),
    ],
)

add_guide_app(
    "talk", "Talk", "Full-duplex real-time voice calls with self-hosted speech models", "AI & Voice", [],
    extra_steps=[
        shot_step("Full-Duplex Contacts", ["talk.png"],
                  "Call full-duplex conversational models (Haru, PersonaPlex, Moshi) that listen and speak simultaneously over your Bluetooth headset.",
                  ["Create custom characters by describing them in a single sentence", "Adaptive audio playout buffer handles Wi-Fi jitter cleanly", "Mute, contact editor, and popup-confirmed deletion"]),
    ],
)

add_guide_app(
    "settings", "Settings", "Wi-Fi, SSH, Bluetooth, Providers, Web Config, Power, Lock & Tickets", "System",
    ["providers", "webconfig", "power", "screensaver", "unlock", "nightshift", "keyboard", "vibecode"],
    extra_steps=[
        shot_step("Settings Folder", ["apps-utilities.png"],
                  "All system tools live inside Settings with dotted utility frames: Wi-Fi, SSH, Bluetooth, Screensaver, Sync, Start up, Button, Battery, Keyboard, Unlock, Night Shift, Tickets, Web Config, Providers, Piggyback, Demo, Wordmark, Hidden apps, Power, Cover, and About.",
                  ["Boondocking turns Wi-Fi off everywhere; No Emissions disables all radios", "Web Config lets you enter API keys and feeds from your phone"]),
    ],
)

# Page 2 apps
# Pull Vibe Code screenshots from the real Demo tour + shots!
vc_steps = []
tour_frames_for_vc = [
    ("Vibe Code Home", "002.png", "Build brand-new Python apps right on your Kindle, change existing vibe-coded apps, or browse the Vibe Store gallery.", ["Apps run in isolated Linux mount namespaces with dedicated UIDs", "First-party core apps stay read-only on Page 1"]),
    ("Describe an App", "016.png", "Type a name and what you want the app to do, pick your self-hosted or Claude model, and tap Build.", ["The agent writes Python using the typed slate.py & kit.py SDK", "Uses web search/assets tools for icons & data when needed"]),
    ("Sandboxed Visual Check", "038.png", "Before finishing, CyberSlate launches the generated app in an empty sandbox, taps its buttons, inspects rendered PNGs, and auto-repairs crashes.", ["Real user data is never exposed to the coding agent", "One-tap Put it back restores the previous version if a change breaks"]),
    ("Ready on Page 2", "075.png", "Finished apps appear immediately as outline tiles on Apps Page 2, ready to open, tweak, or use as a sleep screen.", ["Zero app store, zero compilation on device"]),
]
for title, fn, summary, bullets in tour_frames_for_vc:
    p = os.path.join(TOUR, fn)
    if os.path.isfile(p):
        vc_steps.append({"title": title, "image": copy_img(p, f"vibecoder-{fn}"), "summary": summary, "bullets": bullets})

add_guide_app(
    "vibecoder", "Vibe code", "Build & modify custom e-ink apps right on the Kindle", "Vibe Apps", [],
    extra_steps=vc_steps or [shot_step("Vibe Code", ["vibecoder.png"], "Build custom Python apps directly on the Kindle.")],
)

add_guide_app(
    "pinknoise", "Pink Noise", "Procedural soundscape mixer (16 synthesized sounds + sleep timer)", "Vibe Apps", [],
    extra_steps=[
        shot_step("Sound Mixer", ["pinknoise-mix.png", "pinknoise.png"],
                  "Mix up to five procedural sounds simultaneously — rain, fire, ocean, crickets, wind, cafe, brown/pink/white noise — synthesized live on the Kindle with zero audio files.",
                  ["Save custom mixes and set a fade-out sleep timer", "Dedicated low-power lock/sleep screen while playing"]),
        shot_step("Saved Mixes & Presets", ["pinknoise-mixes.png"],
                  "Switch instantly between built-in ambient presets and your own saved mixes.",
                  ["Popup confirmation before deleting saved mixes"]),
    ],
)

add_guide_app("eyeball", "Eyeball", "Seven e-ink geometry puzzles with real-time A2 drag layers", "Vibe Apps", ["eyeball"])
add_guide_app("quizme", "Quizme", "AI-generated study decks with multiple-choice & graded free-text answers", "Vibe Apps", ["quizme"])
add_guide_app("hotspot", "Hotspot Hunt", "Signal-strength compass to locate your Wi-Fi access point", "Vibe Apps", ["hotspot"])
add_guide_app("blockclock", "Bitcoin", "Live Block Clock, price chart & glanceable sleep screen", "Vibe Apps", ["blockclock"])

# Control center & sleep screens
add_guide_app(
    "control-center", "Control Center", "Front light, Wi-Fi, Bluetooth, SSH, Boondocking & quick shortcuts", "System", [],
    extra_steps=[
        shot_step("Control Center", ["apps-status.png"],
                  "Tap the top-right indicator box (or swipe down from the top-right corner) anywhere on CyberSlate to adjust the front light, toggle Bluetooth/Wi-Fi/SSH/Boondocking, check battery, file a Ticket, or jump to Today, To-do, and Dream Catcher.",
                  ["Live audio playback controls appear when listening", "Shows connected Bluetooth headset battery and volume"]),
        shot_step("Power Button Menu", ["apps-power_menu.png"],
                  "A short press of the power button pops a quick menu for Home, Screenshot (+ Markup), Sleep screen picker, and Restart/Power off.",
                  ["Double-press sleeps immediately"]),
    ],
)

# ---- 3. Scroll-choreographed 3D Kindle Demo chapters ----
def demo_img(src_path, out_name):
    return copy_img(src_path, out_name, folder=DEMO_OUT)

# Pick real Demo tour frames for the Vibe Code scroll chapter!
tour_reel = []
for fn in ("001.png", "006.png", "016.png", "029.png", "045.png", "061.png", "075.png"):
    p = os.path.join(TOUR, fn)
    if os.path.isfile(p):
        tour_reel.append(demo_img(p, f"tour-{fn}"))

demo_chapters = [
    {
        "id": "sleep",
        "eyebrow": "01 · ALWAYS GLANCEABLE",
        "title": "A calm e-ink slate that wakes in an instant.",
        "body": "Runs over Amazon's Kindle UI without ever erasing your library. Wake straight into Today's agenda, a Bitcoin Block Clock, your current book cover, or a custom sleep face written on the device.",
        "frames": [f for f in [
            demo_img(find_shot("today.png", "today-sleep.png"), "ch0-today.png"),
            demo_img(find_shot("blockclock.png", "blockclock-sleep.png"), "ch0-btc.png"),
        ] if f],
        "camera": {"rotY": -0.48, "rotX": 0.14, "rotZ": -0.04, "scale": 1.0},
    },
    {
        "id": "agent",
        "eyebrow": "02 · AGENT & VOICE MODE",
        "title": "Read, search, and talk with your own AI.",
        "body": "Point CyberSlate at your self-hosted OpenAI-compatible server (or opt in to Claude per chat). Discuss books chapter-by-chapter, pull arXiv papers, generate e-ink charts, or tap Talk for hands-free voice calls over Bluetooth.",
        "frames": [f for f in [
            demo_img(find_shot("chat-bookchat.png", "apps-bookchat.png"), "ch1-agent.png"),
            demo_img(find_shot("butler.png"), "ch1-voice.png"),
        ] if f],
        "camera": {"rotY": 0.42, "rotX": 0.08, "rotZ": 0.03, "scale": 1.04},
    },
    {
        "id": "read-listen",
        "eyebrow": "03 · READING & LISTENING",
        "title": "Read Along, Audiobooks, Podcasts & Storytime.",
        "body": "A custom EPUB/AZW3/KFX reader with synced word-by-word read-aloud, cassette audiobooks (+ YouTube audio import), podcasts with 1-minute bookmark clips, and AI-authored stories.",
        "frames": [f for f in [
            demo_img(find_shot("reader-read.png", "reader-listen.png"), "ch2-reader.png"),
            demo_img(find_shot("audiobooks.png"), "ch2-audio.png"),
            demo_img(find_shot("storytime.png"), "ch2-story.png"),
        ] if f],
        "camera": {"rotY": -0.36, "rotX": -0.06, "rotZ": -0.02, "scale": 1.02},
    },
    {
        "id": "journal",
        "eyebrow": "04 · JOURNAL & VOICE MEMOS",
        "title": "Speak a thought. Let the slate organize it.",
        "body": "Hold your Bluetooth headset button anywhere to capture a voice memo with a live A2 dot-waveform glyph. When you're back on Wi-Fi, CyberSlate transcribes it and drafts actionable summaries, to-dos, and events.",
        "frames": [f for f in [
            demo_img(find_shot("journal-voice.png", "journal.png"), "ch3-journal.png"),
            demo_img(find_shot("journal-memo.png", "calendar.png"), "ch3-memo.png"),
        ] if f],
        "camera": {"rotY": 0.34, "rotX": 0.05, "rotZ": 0.02, "scale": 1.04},
    },
    {
        "id": "vibecode",
        "eyebrow": "05 · VIBE CODE ON DEVICE",
        "title": "Ask for a new app. Watch your Kindle build it.",
        "body": "CyberSlate's built-in coding agent writes sandboxed Python apps right on the Kindle, verifies every screen visually with scripted taps, auto-repairs bugs, and drops the finished app onto Page 2.",
        "frames": tour_reel or [f for f in [demo_img(find_shot("apps-page2.png"), "ch4-page2.png")] if f],
        "camera": {"rotY": -0.22, "rotX": 0.04, "rotZ": 0.0, "scale": 1.06},
    },
    {
        "id": "privacy",
        "eyebrow": "06 · RADIO CONTROL & ZERO CLOUD LOCK-IN",
        "title": "Source-only. Local-first. Yours to inspect.",
        "body": "Smart Wi-Fi sleeps radios automatically, Boondocking locks Wi-Fi off while keeping Bluetooth audio, and No Emissions goes dark completely. Zero shipped binaries — clone with your coding agent and build from source.",
        "frames": [f for f in [
            demo_img(find_shot("apps-status.png"), "ch5-cc.png"),
            demo_img(find_shot("power.png", "power-power.png"), "ch5-power.png"),
        ] if f],
        "camera": {"rotY": 0.14, "rotX": 0.02, "rotZ": 0.0, "scale": 1.02},
    },
]

manifest = {
    "demo_chapters": demo_chapters,
    "home_pages": [
        {
            "page": 1,
            "label": "First-Party Apps",
            "image": home1,
            "tiles": [{"id": aid, "name": nm, **tile_rect(i)} for i, (aid, nm) in enumerate(PAGE1_ORDER)],
        },
        {
            "page": 2,
            "label": "Vibe Code & Vibe Apps",
            "image": home2,
            "tiles": [{"id": aid, "name": nm, **tile_rect(i)} for i, (aid, nm) in enumerate(PAGE2_ORDER)],
        },
    ],
    "apps": apps,
}

out_path = os.path.join(SITE, "data", "showcase.json")
with open(out_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2, ensure_ascii=False)

total_steps = sum(len(a["steps"]) for a in apps.values())
print(f"build-site: wrote {out_path} ({len(apps)} apps, {total_steps} walkthrough screens, {len(demo_chapters)} demo chapters)")
