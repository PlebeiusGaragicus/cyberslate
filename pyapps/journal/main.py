"""
Journal — the CyberSlate's journal (docs/guide/journal.md): written entries, voice memos, and quick notes (the control
center's Dream catcher, over whatever is in front; a screenshot's "Journal entry", with its picture).

Voice memos are entries too: a new entry's Voice memo button records through the Bluetooth headset's microphone (slate's
App.record: a beep in the headset says it listens; Stop ends it), the recording is kept in audio/ and its words, by
ABVStudio's transcription over Wi-Fi, become the entry's text (what was typed before stays above them). In the list a
voice entry has a microphone under its time; opened, its player sits over the first lines of its words (a tap opens all
of them on a scrolling page). A voice memo's text is not editable.

The file: journal.jsonl in the app's data folder (app.data: CYBERSLATE_HOME/journal/), a line each:
{"date":"YYYY-MM-DD","time":"HH:MM","text":…[,"image":…][,"audio":NAME,"secs":S[,"heard":1][,"rec":1][,"blank":1]]}
(heard: its words are in the text; rec: being recorded; blank: the transcriber heard no words in it, so it isn't sent
again automatically). A voice memo is an entry from its first second so a power loss mid-recording never loses it:
cyberslate-mic writes its WAV as it records, and an entry left "rec" with no active recording (a power cut or crash) is
mended when Journal next runs using the file's length (all but the last 2 s). Its words are fetched automatically when
Wi-Fi is up (configurable on Journal's page in Apps via "Auto-send for transcription", app.json's switch "auto"; the
app's sync runs when Wi-Fi comes up, at sleep wakes and from the control center's Sync). Only this app writes the file;
every change still re-reads it, updates its own line and writes it back whole (another process, e.g. a sleep sync, does
the same). Unreadable lines and legacy bookmark lines (those with "app") are ignored and preserved untouched.

Voice capture: the headset's button records over whatever is in front, showing a sheet with a voice-reactive dot glyph,
‹ Stop at the top (bold, in a pill), live transcript words in dotted bubbles that grow with each piece (a long pause
starts a new bubble; "stop recording" stops it), the glyph at the foot, and "Recording · 1:20" under the words (updated
in tens of seconds). After Stop it is saved, the sheet closes and a toast confirms, with Wi-Fi or without (on Wi-Fi its
words and agent brief follow automatically). A voice entry plays with the audio players' controls.

Off the record: "off the record" said while it records (the recorder hears it: App.record's offrecord) and from those
words on nothing is kept, in the recording or in the words, while it goes on listening; "on the record" said alone,
a pause or the On the record button brings it back. Where it happened the words have a black bar with the times
(GAP_LINE), as a redacted page has; the gaps are kept beside the recording (NAME.gaps.json: where in the recording,
from when to when), so words fetched again from the recording get their bars back (weave_gaps).

Journal is an inbox to the Agent: an entry with words has Share on the front buttons' dock at its foot, the right
button held or a finger on it (a new Agent chat or voice call seeded with its words), and a voice memo with a brief has Chat › to continue from the transcript and synopsis.

List: newest first, each day under a small centred heading; each entry shows its time on the left (a picture: a small
framed one) and up to 4 lines, scrolling in pops (cyberslate's scroll view). An entry shows its day and time (tap: month
picker), its text, the dock at its foot (+ New, Share) and a small trash icon in the header that confirms via kit.Confirm
before deleting; emptying a written entry deletes it (a voice entry is deleted only via the trash icon, removing its
recording too).

Its inbox (slate's App(inbox=)): {"kind":"entry","text":…[,"date","time"]} files an entry without opening the app (a
way in for the system, or an agent's tool, that reads nothing of the journal).
"""
import json
import os
import re
import struct
import time

import brief
import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RD_FLASH,
                   SANS, SEMI, WHITE, Screen, log)

HOT_NEW = 1
TEXT_PT, ENTRY_LINES, ROW_PAD, TIME_W = 11.0, 4, 22.0, 136.0
TEXT_X = MARGIN + TIME_W


def journal_dir(): return app.data
def journal_path(): return os.path.join(journal_dir(), "journal.jsonl")
def last_num_path(): return os.path.join(journal_dir(), "last")
def image_path(name): return os.path.join(journal_dir(), "images", name)
def audio_path(name): return os.path.join(journal_dir(), "audio", name)


# A voice memo's files: audio/NAME.wav as recorded (uncleaned, which the transcriber hears best),
# NAME.kindle.wav cleaned on the slate as it recorded (RNNoise, used for playback), and
# NAME.words.json holding its sentences with per-word timestamps (slate.Spoken) for tap-to-seek and follow-along.
def copy_name(name, kind): return name[:-4] + "." + kind + ".wav"
def words_path(name): return audio_path(name[:-4] + ".words.json")
def gaps_path(name): return audio_path(name[:-4] + ".gaps.json")
def brief_path(name): return brief.path_of(audio_path(name))   # (its brief by the agent: brief.py)
def memo_files(name): return [audio_path(name), audio_path(copy_name(name, "kindle")), words_path(name), gaps_path(name), brief_path(name)]


def play_path(name):   # the RNNoise-cleaned copy when present, else the original WAV (older memos stored only one file)
    p = audio_path(copy_name(name, "kindle"))
    return p if os.path.exists(p) else audio_path(name)


def load_words(name):
    try:
        with open(words_path(name)) as f: d = json.load(f)
        return d if isinstance(d, list) else None
    except (OSError, ValueError): return None


def save_words(name, sents):
    p = words_path(name)
    with open(p + ".tmp", "w") as f: json.dump(sents, f, ensure_ascii=False, separators=(",", ":"))
    os.replace(p + ".tmp", p)


# ---- off the record: a memo's gaps, [{"at": ms into the recording, "from": "HH:MM", "to": "HH:MM" or ""}] ----------------
def load_gaps(name):
    try:
        with open(gaps_path(name)) as f: d = json.load(f)
        return [g for g in d if isinstance(g, dict) and isinstance(g.get("at"), int)] if isinstance(d, list) else []
    except (OSError, ValueError): return []


def save_gaps(name, gaps):
    p = gaps_path(name)
    with open(p + ".tmp", "w") as f: json.dump(gaps, f, separators=(",", ":"))
    os.replace(p + ".tmp", p)


def gap_label(g):   # "2:14–2:21 PM", "11:58 AM–12:03 PM", "2:14 PM" (within the minute, or never ended)
    a, b = time_label(g.get("from") or ""), time_label(g.get("to") or "")
    if not b or a == b: return a
    return (a[:-3] if a[-2:] == b[-2:] else a) + "–" + b


GAP_END = "■■"   # what a gap's line begins and ends with (a glyph the text font has)


def gap_line(g):
    """A gap as a line of the memo's text, whoever reads it (the list, the agent's brief, a chat seeded with it):
    "■■ OFF THE RECORD · 2:14–2:21 PM ■■". Where the memo's words are drawn it becomes a black bar (draw_gaps)."""
    return "%s OFF THE RECORD · %s %s" % (GAP_END, gap_label(g), GAP_END)


def draw_gaps(d, a, x, top, w, md, pt, y0=0.0, y1=1e7):
    """MD's gap lines blacked out where d.rich(x, top, w, md, pt, y0, y1) has just drawn them: each line of one a
    black bar under its words, the words white on it, as a redacted page has."""
    if GAP_END not in md: return
    run = None   # (the gap line being read: {a line's y: [(x, w, h, word)]}, from its first ■■ to its last)
    for bx, by, bw, bh, _, t in a.rich_words(w, md, pt, 0.0, 1e7):
        if run is None:
            if t == GAP_END: run = {by: [(bx, bw, bh, t)]}
            continue
        run.setdefault(by, []).append((bx, bw, bh, t))
        if t != GAP_END: continue
        for ly, bs in run.items():
            if not (y0 - 0.5 <= ly < y1 - 0.5): continue
            x0, x1, lh = bs[0][0], bs[-1][0] + bs[-1][1], max(b[2] for b in bs)
            d.fill_rect(x + x0 - 8, top + ly - y0, x1 - x0 + 16, lh, BLACK)
            for wx, _, _, wt in bs:
                if wt != GAP_END: d.text(SANS, pt, x + wx, top + ly - y0, WHITE, wt)
        run = None


def weave_gaps(name, text, sents):
    """Memo NAME's words TEXT, transcribed from its recording (SENTS: with their times, or None), with its gaps off the
    record marked where they are in it: the recording is cut there, so its transcript runs on as if nothing happened."""
    gaps = load_gaps(name)
    if not gaps: return text
    words = [(w[0], w[1]) for se in (sents or []) for w in se.get("words") or []]
    if not words: return "\n---\n".join(([text] if text else []) + [gap_line(g) for g in gaps])   # (no times: at its end)
    parts, cur, k = [], [], 0
    for w, at in words:
        while k < len(gaps) and at >= gaps[k]["at"] - 60:
            if cur: parts.append(" ".join(cur)); cur = []
            parts.append(gap_line(gaps[k])); k += 1
        cur.append(w)
    if cur: parts.append(" ".join(cur))
    return "\n---\n".join(parts + [gap_line(g) for g in gaps[k:]])


def voice_rows(vo):
    """The recording's finished pieces in the order they were said: ("seg", its stream segment) and ("gap", a gap off
    the record). Both have their place in the recording; a gap is before the words that begin where it was cut."""
    rows = [((seg[0], 1), "seg", seg) for seg in vo.get("stream_segs") or []] + [((g["at"], 0), "gap", g) for g in vo.get("gaps") or []]
    return [(kind, x) for _, kind, x in sorted(rows, key=lambda r: r[0])]


class Entry:
    def __init__(self):
        self.num = 0                      # monotonic entry number (#1, #2, …; kept in journal/last like Tickets)
        self.date, self.time, self.text, self.image = "", "", "", ""
        self.audio, self.secs = "", 0.0   # a voice memo: its recording (in audio/), its length
        self.heard = False                # … its words are in the text (the transcript came)
        self.rec = False                  # … being recorded (or cut short: mend())
        self.redo = False                 # … its words to be fetched again (live-stream draft or legacy 4,095-byte cap)
        self.head = -1                    # … length of typed prefix before redo words (-1: legacy heuristic)
        self.blank = False                # … the transcriber heard no words in it (not sent again unless asked)
        self.seen = False                 # … opened since its brief came (until then its row is bold)
        self.orig = None   # its line as read (how a change finds it again)
        self.h = 0.0

    def line(self):
        d = {}
        if self.num > 0: d["n"] = self.num
        d["date"], d["time"], d["text"] = self.date, self.time, self.text
        if self.image: d["image"] = self.image
        if self.audio: d["audio"], d["secs"] = self.audio, round(self.secs, 1)
        if self.audio and self.heard: d["heard"] = 1
        if self.audio and self.rec: d["rec"] = 1
        if self.audio and self.redo: d["redo"] = 1
        if self.audio and self.redo and self.head >= 0: d["head"] = self.head
        if self.audio and self.blank and not self.heard: d["blank"] = 1
        if self.audio and self.seen: d["seen"] = 1
        return json.dumps(d, ensure_ascii=False, separators=(",", ":"))


def parse(line):
    try:
        d = json.loads(line)
    except ValueError:
        return None
    if not isinstance(d, dict) or not isinstance(d.get("date"), str) or not isinstance(d.get("text"), str): return None
    if isinstance(d.get("app"), str) and d["app"]: return None   # (legacy player bookmark line: not Journal's, kept in the file)
    e = Entry()
    e.num = int(d["n"]) if isinstance(d.get("n"), int) and d["n"] > 0 else 0
    e.date, e.text = d["date"][:10], d["text"]
    e.time = d.get("time")[:5] if isinstance(d.get("time"), str) else ""
    e.image = d.get("image") if isinstance(d.get("image"), str) else ""
    e.audio = os.path.basename(d["audio"]) if isinstance(d.get("audio"), str) else ""
    e.secs = float(d["secs"]) if isinstance(d.get("secs"), (int, float)) else 0.0
    e.heard = bool(d.get("heard"))
    e.rec = bool(d.get("rec"))
    e.redo = bool(d.get("redo"))
    e.head = int(d["head"]) if isinstance(d.get("head"), int) and d["head"] >= 0 else -1
    e.blank = bool(d.get("blank"))
    e.seen = bool(d.get("seen"))
    e.orig = line
    return e


def read_lines():
    try:
        with open(journal_path(), encoding="utf-8", errors="replace") as f: return [l.rstrip("\n") for l in f if l.strip()]
    except OSError:
        return []


def write_lines(lines):
    os.makedirs(journal_dir(), exist_ok=True)
    p = journal_path()
    with open(p + ".tmp", "w", encoding="utf-8") as f: f.write("".join(l + "\n" for l in lines))
    os.replace(p + ".tmp", p)


def read_last_num():
    try:
        with open(last_num_path()) as f: return max(0, int(f.read().strip() or 0))
    except (OSError, ValueError): return 0


def write_last_num(n):
    os.makedirs(journal_dir(), exist_ok=True)
    p = last_num_path()
    with open(p + ".tmp", "w") as f: f.write("%d\n" % max(0, int(n)))
    os.replace(p + ".tmp", p)


def ensure_numbers(raw=None, parsed=None):
    """Assign monotonic numbers chronologically to any journal entries that lack 'n' yet, and keep journal/last in sync."""
    if raw is None: raw = read_lines()
    if parsed is None: parsed = [(i, parse(l)) for i, l in enumerate(raw)]
    un = [(i, e) for i, e in parsed if e is not None and e.num <= 0 and not e.rec]
    last_n = read_last_num()
    hi = max([last_n] + [e.num for _, e in parsed if e is not None])
    if not un:
        if hi > last_n: write_last_num(hi)
        return False
    un.sort(key=lambda pair: (pair[1].date, pair[1].time, pair[0]))
    for i, e in un:
        hi += 1
        e.num = hi
        raw[i] = e.line()
    write_lines(raw)
    write_last_num(hi)
    return True


def next_num():
    """Next monotonic journal entry number (persisted in journal/last so deleted entries never reuse numbers)."""
    ensure_numbers()
    hi = max([read_last_num()] + [e.num for e in load()])
    n = hi + 1
    write_last_num(n)
    return n


def entry_header(e, fallback="Journal"):
    """Entry page top-bar title: 'Journal · #N' so it never clips, unlike multi-word brief titles."""
    return "Journal · #%d" % e.num if e and e.num else fallback


def load():
    out = []
    for l in read_lines():
        e = parse(l)
        if e: out.append(e)
        elif '"app":"' not in l: log("journal: a line not read (kept as it is):", l[:60])
    return out


def change(e, new_line):
    """E's line (as it was read) replaced by NEW_LINE (None: removed), in the file as it is now; a new E appended."""
    lines = read_lines()
    if e.orig is None:
        if new_line is not None: lines.append(new_line)
    else:
        for i in range(len(lines) - 1, -1, -1):
            if lines[i] == e.orig:
                if new_line is None: del lines[i]
                else: lines[i] = new_line
                break
        else:
            if new_line is not None: lines.append(new_line)   # (changed by another meanwhile: kept as a new one)
    write_lines(lines)
    e.orig = new_line


def with_words(e, text):
    """E's text with its recording's words TEXT after what was typed; for one fetched again (redo), what was typed is
    preserved via e.head (or where the new words begin in e.text) and the old words are replaced."""
    if e.redo:
        if e.head >= 0:
            prefix = e.text[:e.head].strip()
            return (prefix + "\n" + text).strip() if prefix else text.strip()
        k = e.text.find(text[:40]) if len(text) >= 40 else -1
        return ((e.text[:k] if k >= 0 else "") + text).strip()
    return (e.text + "\n" + text).strip()


def time_label(hm):   # "9:14 PM"
    try: h, m = (int(x) for x in hm.split(":"))
    except ValueError: return ""
    return "%d:%02d %s" % (h % 12 or 12, m, "AM" if h < 12 else "PM")


def now_stamp(): return time.strftime("%Y-%m-%d"), time.strftime("%H:%M")


def auto_transcribe():   # (app.json's switch "auto", on Journal's page in Apps: hold its tile)
    return app.setting("auto", True)


def brief_on():   # (app.json's switch "brief": each memo's words to the Studio's own model for a brief; on unless turned off)
    return app.setting("brief", True)


def voice_continuous_get():
    """Remembered Continuous/PTT preference for manual voice-entry opens (default False = Push to talk)."""
    p = os.path.join(journal_dir(), "voice-dock.conf")
    try:
        for ln in open(p, encoding="utf-8"):
            k, eq, v = ln.strip().partition("=")
            if eq and k == "continuous":
                return v == "1"
    except OSError:
        pass
    return False


def voice_continuous_set(on):
    os.makedirs(journal_dir(), exist_ok=True)
    p = os.path.join(journal_dir(), "voice-dock.conf")
    with open(p + ".tmp", "w", encoding="utf-8") as f:
        f.write("continuous=%d\n" % (1 if on else 0))
    os.replace(p + ".tmp", p)


BRIEF_BACKOFF_S = 600      # after a brief failed, none for this long unless asked
BRIEF_AUTO_S = 3 * 86400   # a memo older than this gets its brief only when asked (Make a brief): not the whole backlog at once


def brief_failed_at(t=None):
    """When a brief last failed (epoch; kept in .brief-failed: a sync with no screen is a process of its own), or set it."""
    p = os.path.join(journal_dir(), ".brief-failed")
    if t is not None:
        with open(p, "w") as f: f.write("%d\n" % t)
        return t
    try:
        with open(p) as f: return float(f.read().strip() or 0)
    except (OSError, ValueError): return 0.0


def load_brief(name):
    """Memo NAME's brief (brief.Brief), or None; read again only when its file changed."""
    p = brief_path(name)
    try: m = os.path.getmtime(p)
    except OSError: BRIEFS.pop(name, None); return None
    c = BRIEFS.get(name)
    if not c or c[0] != m: c = BRIEFS[name] = (m, brief.load(p))
    return c[1]


BRIEFS = {}   # name → (its file's mtime, the brief)


def memo_label(e):   # when it was recorded, for the model: "Thursday, December 5, 2026 at 2:20 PM"
    try: d = time.strftime("%A, %B %-d, %Y", time.strptime(e.date, "%Y-%m-%d"))
    except ValueError: d = e.date
    return "%s at %s" % (d, time_label(e.time))


def recent(e):
    try: return time.time() - time.mktime(time.strptime(e.date + " " + (e.time or "00:00"), "%Y-%m-%d %H:%M")) < BRIEF_AUTO_S
    except ValueError: return False


def brief_pending(a, asked=None, J=None):
    """Memos whose brief should be made now (oldest first): words in, recent (or ASKED: that one), none made yet. J: the
    entries as read already (else the file is read)."""
    if not brief_on(): return []
    out = [e for e in (load() if J is None else J) if e.audio and e.heard and not e.rec and e.audio != a.briefing and (recent(e) or e.audio == asked)
           and brief.wants(e.text, load_brief(e.audio))]
    return sorted(out, key=lambda e: (e.date, e.time))


def wav_secs(path, fix=False):
    """A 16-bit mono WAV's seconds from its size (the header can be up to 2 s behind after a cut); FIX: the header made
    to say so. 0 when there is no audio in it."""
    try:
        size = os.path.getsize(path)
        if size <= 44: return 0.0
        with open(path, "r+b" if fix else "rb") as f:
            h = f.read(44)
            if len(h) < 44 or h[:4] != b"RIFF" or h[36:40] != b"data": return 0.0
            rate = struct.unpack("<I", h[24:28])[0] or 16000
            n = (size - 44) // 2 * 2
            if fix and struct.unpack("<I", h[40:44])[0] != n:
                f.seek(4); f.write(struct.pack("<I", 36 + n))
                f.seek(40); f.write(struct.pack("<I", n))
        return n / 2.0 / rate
    except (OSError, struct.error):
        return 0.0


def mend(a, entries=None):
    """Voice memos left "rec" with nothing recording them (the slate died, the app crashed): their length from the
    file, its header put right; one with no audio loses it (and goes, if it has no words either). A file still
    growing (written to in the last 10 s: another process of Journal records it) is left alone. Transcripts saved
    truncated at 4,095 bytes by an older editor buffer limit are flagged to be fetched again (redo)."""
    live = a.rec_voice["name"] if a.rec_voice else ""
    changed = False
    for e in (load() if entries is None else entries):
        if e.audio and e.heard and not e.redo and len(e.text.encode("utf-8")) == 4095:
            e.redo, e.heard = True, False
            a.logm("journal: %s's words were cut at 4 KB: fetched again" % e.audio)
            change(e, e.line())
            changed = True
            continue
        if not e.rec or e.audio == live: continue
        p = audio_path(e.audio)
        try:
            if time.time() - os.path.getmtime(p) < 10: continue
        except OSError: pass
        secs = wav_secs(p, fix=True)
        e.rec, e.secs = False, secs
        if secs <= 0:
            try: os.unlink(p)
            except OSError: pass
            e.audio = ""
            a.logm("journal: a voice memo cut short with nothing in it (%s %s)" % (e.date, e.time))
            change(e, e.line() if e.text or e.image else None)
        else:
            if e.num <= 0: e.num = next_num()
            a.logm("journal: a voice memo cut short, mended (%s, %s)" % (os.path.basename(p), kit.clock(secs)))
            change(e, e.line())
        changed = True
    return changed


def mic_glyph(d, cx, cy, s, g):   # a microphone: the capsule, its cradle, the stand (a voice memo)
    d.round_rect(cx - s * 0.14, cy - s * 0.38, s * 0.28, s * 0.50, s * 0.14, g)
    d.arc(cx, cy - s * 0.02, s * 0.24, s * 0.06, 0, 180, g)
    d.line(cx, cy + s * 0.22, cx, cy + s * 0.36, s * 0.06, g)
    d.line(cx - s * 0.14, cy + s * 0.38, cx + s * 0.14, cy + s * 0.38, s * 0.06, g)


def picture_glyph(d, x, y, w, h, g):   # a framed picture: a sun, a hill
    d.round_frame(x, y, w, h, 4, 2.5, g)
    d.disc(x + w * 0.68, y + h * 0.3, w * 0.1, g)
    d.polygon([x + 4, y + h - 4, x + w * 0.38, y + h * 0.45, x + w * 0.62, y + h * 0.72, x + w - 4, y + h * 0.5, x + w - 4, y + h - 4], g)


# ---- the list (kit.ListScreen: the scroll view, the days' headings, a row's touch area are the base's) --------------------
ROW_CHARS = 480   # a row shows at most ENTRY_LINES lines (~45 characters each): the text's start is all it measures and draws


def row_text(e):
    """What a row of the list measures and draws: the text's first ROW_CHARS (long memos are ~10,000 chars, so
    measuring every row's full text at open would stall), cut at a word boundary for a clean "…"."""
    t = re.sub(r"\n---\n", " ", e.text or "") or " "
    if len(t) <= ROW_CHARS: return t
    k = t.rfind(" ", 0, ROW_CHARS)
    return t[:k if k > 0 else ROW_CHARS] + " …"


class List(kit.ListScreen):
    dock_hold = "+ New"   # (the left button held makes an entry here)
    name = "journal"
    swipe_back = False   # (a swipe right on the list does nothing: the header's ✕ closes Journal)

    def enter(self):
        kit.ListScreen.enter(self)
        os.makedirs(journal_dir(), exist_ok=True)
        self.msg = ""
        raw = read_lines()
        parsed = []
        entries = []
        for i, l in enumerate(raw):
            e = parse(l)
            parsed.append((i, e))
            if e is not None: entries.append(e)
            elif '"app":"' not in l: log("journal: a line not read (kept as it is):", l[:60])
        mended = mend(self.app, entries)
        numbered = ensure_numbers() if mended else ensure_numbers(raw, parsed)
        self.app.J = load() if (mended or numbered) else entries
        self.app.after(0.4, self.sync_waiting)   # (after the first frame: draw the list first, then start background work)
        pv = os.environ.get("CYBERSLATE_JOURNAL_OPEN") if self.app.preview else None   # (previews: entry N of the file open)
        if pv and pv.isdigit() and int(pv) < len(self.app.J): open_entry(self.app, self.app.J[int(pv)])

    def sync_waiting(self):
        """What waited for Wi-Fi (its words, its brief), sent now if it's up: the app's sync, as the list opens."""
        a = self.app
        if (auto_transcribe() and pending(a, a.J)) or brief_pending(a, J=a.J): a.run_sync()

    def resume(self): self.app.J = load()

    title = "Journal"

    def buttons(self): return [("+", HOT_NEW)]

    def items(self):   # newest first
        J = self.app.J
        return [J[i] for i in sorted(range(len(J)), key=lambda i: (J[i].date, J[i].time, i), reverse=True)]

    def measure(self, items):   # (batch-measure every row's preview text at once)
        self.app.text_lines_many([(SANS, TEXT_PT, DW - MARGIN - TEXT_X, row_text(j)) for j in items])

    def section(self, j): return j.date   # each day under its heading
    def section_label(self, date): return self.app.date_label(date)

    def row_h(self, e):
        if e.h <= 0:
            a, w = self.app, DW - MARGIN - TEXT_X
            lh = a.line_h(SANS, TEXT_PT)
            n = ENTRY_LINES - 1 if e.audio and brief.ready(load_brief(e.audio)) else ENTRY_LINES   # (a brief: its title first)
            e.h = ROW_PAD + (min(n, max(1, a.text_lines(SANS, TEXT_PT, w, row_text(e)))) + ENTRY_LINES - n) * lh
            if e.image or e.audio: e.h = max(e.h, ROW_PAD + lh + 56)   # (room for the picture, the microphone)
            elif e.num: e.h = max(e.h, ROW_PAD + lh + 32)              # (room for #N under the time on 1-line entries)
        return e.h

    def draw_row(self, d, j, y, h):
        a = self.app
        lh = a.line_h(SANS, TEXT_PT)
        d.fill_rect(0, y, DW, h, WHITE)
        ty = y + ROW_PAD / 2
        d.text(SANS, 9, MARGIN, ty + (lh - a.line_h(SANS, 9)) / 2 + 1, GRAY, time_label(j.time))
        w = DW - MARGIN - TEXT_X
        b = load_brief(j.audio) if j.audio else None
        if brief.ready(b):   # (the agent's brief: its kind and title first, bold until the memo is opened; its words under)
            d.text_wrap(BOLD if not j.seen else SEMI, TEXT_PT, TEXT_X, ty, w, 1, 0, LEFT, BLACK,
                        "%s · %s" % (brief.KIND_LABEL.get(b.get("kind", ""), "Note"), b.get("title", "")))
            d.text_wrap(SANS, TEXT_PT, TEXT_X, ty + lh, w, ENTRY_LINES - 1, 0, LEFT, DARK, row_text(j))
        elif j.text or not (j.image or j.audio): d.text_wrap(SANS, TEXT_PT, TEXT_X, ty, w, ENTRY_LINES, 0, LEFT, BLACK, row_text(j))
        elif j.audio:   # (no words yet: what it is, and whether they are on their way)
            d.text(SANS, TEXT_PT, TEXT_X, ty, GRAY, "Recording…" if j.rec else "Voice memo · %s%s" % (kit.clock(j.secs), " · transcribing…" if j.audio in a.transcribing else " · no words heard" if j.blank else ""))
        else: d.text(SANS, TEXT_PT, TEXT_X, ty, BLACK, "A screenshot")
        if j.audio:
            mic_glyph(d, MARGIN + 18, ty + lh + 26, 42, DARK)   # (a voice memo)
            if j.num: d.text(SANS, 8, MARGIN + 42, ty + lh + 13, GRAY, "#%d" % j.num)
        elif j.image:
            picture_glyph(d, MARGIN + 2, ty + lh + 8, 36, 42, DARK)   # (a picture with it)
            if j.num: d.text(SANS, 8, MARGIN + 46, ty + lh + 13, GRAY, "#%d" % j.num)
        elif j.num:
            d.text(SANS, 8, MARGIN, ty + lh + 4, GRAY, "#%d" % j.num)

    def draw_empty(self, d):
        d.text_box(SEMI, 15, MARGIN, 240, DW - 2 * MARGIN, 56, CENTRE, BLACK, "No entries yet")
        d.text_wrap(SANS, 11, MARGIN + 40, 310, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                    "Tap + to write or record one, or hold the Right button from anywhere for a voice memo.")

    def draw_over(self, d):
        if self.msg:   # (a black band at the foot)
            h = 84
            y = DH - h - 24
            d.round_rect(MARGIN, y, DW - 2 * MARGIN, h, 20, BLACK)
            d.text_box(SEMI, 10.5, MARGIN + 20, y, DW - 2 * MARGIN - 40, h, CENTRE, WHITE, self.msg)

    def other(self, e):
        if e.type == "down" and self.msg: self.msg = ""; self.app.redraw(RD_FAST)

    def on_button(self, id):
        if id == HOT_NEW: self.app.push(EntryScreen, None)

    def on_row(self, j): open_entry(self.app, j)


# ---- an entry: its day and time, its text; at its foot the dock (+ New, Share) ---------------------------------------
DATE_H, PIC_W, PIC_H = 60.0, 200.0, 250.0
VOICE_H = kit.Player.H   # a voice memo's player (the audio players' controls: kit.Player), over its words
HOT_DATE, HOT_DEL, HOT_VOICE, HOT_TRANS, HOT_WORDS, HOT_PIC = 2, 3, 4, 6, 7, 20
FOOT_Y = DH - 86.0       # an open entry's foot: the front buttons' dock (+ New, Share)
WORDS_LINES = 6          # a voice memo's words on its own screen: this many lines (a tap: all of them)
_eds = [0]


def open_entry(a, e):   # (a voice memo has a screen of its own: its player, its words to read, nothing to type)
    a.push(VoiceEntryScreen if e.audio else EntryScreen, e)


def first_words(t, n=8):
    w = [x for x in (t or "").split() if x != "---"]
    return " ".join(w[:n]) + ("…" if len(w) > n else "")


def draw_date(d, a, y, date, tm):   # the day (a tap: the month) and the time, a rule under them
    d.text_box(SEMI, 10, MARGIN, y, 170, DATE_H, LEFT, DARK, "Date")
    d.text_box(SEMI, 11, MARGIN + 170, y, DW - 2 * MARGIN - 170, DATE_H, LEFT, BLACK, "%s · %s" % (a.date_label(date), time_label(tm)))
    d.hot(HOT_DATE, MARGIN, y + 4, DW - MARGIN - MARGIN, DATE_H - 8, 14)
    d.hline(MARGIN, DW - MARGIN, y + DATE_H + 4, 1.5, LIGHT)


def talk(a, e, ev=None):
    """Share with Agent: a new Blank Slate chat about the entry (its whole text told to the model, as an article's
    is)."""
    title = "Journal · %s %s" % (a.date_label(e.date), time_label(e.time))
    md = "# %s\n\n%s\n" % (title, e.text.strip())
    key = "journal:" + (e.audio or "%s %s" % (e.date, e.time))

    a.logm("journal: shared with Blank Slate (%s)" % (e.audio or e.time))
    a.chat_about(title, md, key, start="chat")


def ask_delete(scr, ev):
    """The bin on SCR (an open entry's screen): a card asks (kit.Confirm, clear of where the finger is). Its Delete:
    the entry gone, its picture and its recording with it, the screen closed."""
    a, e = scr.app, scr.e

    def gone():
        a.logm("journal: deleted (%s%s %s)" % ("#%d " % e.num if e.num else "", e.date, e.time))
        for p in ([image_path(e.image)] if e.image else []) + (memo_files(e.audio) if e.audio else []):
            try: os.unlink(p)   # (its picture, its recording (and its copies, its words' times) go with it)
            except OSError: pass
        change(e, None)
        scr.skip = True
        a.pop()
        a.toast("Deleted")
    kit.Confirm.ask(a, ev, "Delete this voice memo?" if e.audio else "Delete this entry?",
                    "Its recording goes with it." if e.audio else "Its picture goes with it." if e.image else "“%s”" % first_words(e.text), gone)


class EntryScreen(Screen):
    """An entry that is written (a new one, a quick note, one from the list): the system's editor."""
    name, moves = "journal_entry", True

    def __init__(self, app, entry=None, quick=False, image=""):
        Screen.__init__(self, app)
        self.e, self.quick, self.pend_image = entry, quick, image

    def enter(self):
        self.pic_view = self.skip = False
        self.saved = False
        self.can_voice = not self.e and self.app.mic() > 0   # (a new entry, a headset's microphone to be had)
        if self.e: self.date, self.time = self.e.date, self.e.time
        else: self.date, self.time = now_stamp()   # (a new one: when it was begun)
        self.fresh()
        if self.quick: log("journal: a quick note" + (" with a picture (%s)" % self.pend_image if self.pend_image else ""))

    def fresh(self):   # a new editor, holding the entry's text as it is kept
        _eds[0] += 1
        self.ed = "entry-%d" % _eds[0]
        self.app.text = self.e.text if self.e else ""

    def resume(self):   # (the card that asks before a delete closed, by Cancel: what was typed was kept before it opened)
        if self.e: self.fresh()

    def image(self): return self.e.image if self.e else self.pend_image
    def text_now(self): return (self.app.text or "").strip() if not self.e else ""
    def date_top(self): return HEADER_H + 8
    def text_top(self): return self.date_top() + DATE_H + 20
    def text_right(self): return DW - MARGIN - PIC_W - 20 if self.image() else DW - MARGIN
    def text_bottom(self): return FOOT_Y - 24 if self.e else DH - 30

    def commit(self):
        """What was typed, kept: a new entry written (or nothing, if empty), an entry emptied deleted."""
        s = (self.app.text or "").rstrip(" \n\t")
        e = self.e
        if e is None:
            if not s and not self.pend_image: return
            e = self.e = Entry()
            e.num = next_num()
            e.image, self.pend_image = self.pend_image, ""
        elif not s and not e.image and not e.audio:
            self.app.logm("journal: emptied, deleted (%s%s %s)" % ("#%d " % e.num if e.num else "", e.date, e.time))
            change(e, None)
            self.e = None
            return
        if len(e.text) > slate.LINE_MAX - 2000 and s.endswith("…") and e.text.startswith(s[:-1]): s = e.text   # (longer
        # than the editor can hold, shown cut: kept whole unless it was changed)
        if e.orig is not None and e.text == s and e.date == self.date and e.time == self.time and e.date: return   # (no change)
        e.text, e.date, e.time, e.h = s, self.date, self.time, 0
        change(e, e.line())
        self.saved = True
        lst = self.app.stack[0] if self.app.stack and isinstance(self.app.stack[0], List) else None
        if lst: lst.reveal = e

    def close(self):   # closed, the text kept: said, if it wrote anything
        self.commit()
        self.skip = True
        saved = self.saved
        self.app.pop()
        if saved: self.app.toast("Saved in Journal")

    def draw(self, d):
        a = self.app
        d.clear(WHITE)
        img = image_path(self.image()) if self.image() else ""
        if self.pic_view and img:   # the picture, whole; a tap: back
            d.header("Screenshot")
            bw, bh, y = DW - 2 * MARGIN, DH - HEADER_H - 40, HEADER_H + 20
            fit = a.image_fit(img, bw, bh)
            if fit:
                d.image(img, MARGIN, y, bw, bh, 2, None)
                d.round_frame((DW - fit[0]) / 2 - 1, y - 1, fit[0] + 2, fit[1] + 2, 2, 1.5, GRAY)
            d.hot_plain(HOT_PIC, 0, HEADER_H, DW, DH - HEADER_H)
            return
        title = entry_header(self.e, "Journal") if self.e else "Quick note" if self.quick else "New journal entry"
        # (no Done button: ‹ keeps what was typed; the trash icon sits in the header for consistency with memos)
        if self.e: d.header_n(title, [("trash", HOT_DEL)])
        elif self.can_voice: d.header_n("Note", [("Voice memo", HOT_VOICE)])
        else: d.header(title)
        draw_date(d, a, self.date_top(), self.date, self.time)
        d.editor(self.ed, MARGIN, self.text_right() - MARGIN, TEXT_PT, self.text_top(), self.text_bottom(), slate.KB_TOP - 10,
                 kb=not self.e, text=self.e.text if self.e else "", fw=self.text_right() + 10 if self.image() else DW)
        if img:   # the picture, small, at the right of the text (a tap: whole)
            x, ty = DW - MARGIN - PIC_W, self.text_top()
            fit = a.image_fit(img, PIC_W, PIC_H)
            if fit:
                w, h = fit
                d.image(img, x, ty, PIC_W, PIC_H, 2, None)
                d.round_frame(x + (PIC_W - w) / 2 - 1, ty - 1, w + 2, h + 2, 2, 1.5, GRAY)
                d.hot_shape(HOT_PIC, x, ty, PIC_W, h, x + (PIC_W - w) / 2, ty, w, h, 2)
            else: picture_glyph(d, x + PIC_W / 2 - 30, ty, 60, 70, GRAY)
        with d.when("empty_kb_off"):
            d.text(SANS, TEXT_PT, MARGIN, self.text_top(), GRAY, "Write about it" if self.image() else "Write something")
        if self.e:
            with d.when("kb_off"):   # (the front buttons' dock: held, the left one a new entry, the right one Share)
                d.dock((None, None, ("+ New", "", 1, None)),
                       (None, None, ("Share", "u", 1, "dock_share") if self.e.text.strip() else None))

    def event(self, e):
        a = self.app
        if self.pic_view:   # the picture whole: a tap back
            if e.type == "tap": self.pic_view = False; a.redraw(RD_FAST)
            return
        if e.type == "date": self.date = e.data.get("ymd") or self.date; a.redraw(RD_FAST); return
        if e.type == "tap" and e.hot == HOT_PIC and self.image(): self.pic_view = True; a.redraw(RD_FAST); return
        share = e.type == "key" and e.key == "dock_share"   # (the right button held, or a finger on its place)
        if e.type != "tap" and not share: return
        if e.hot == HOT_BACK: self.close(); return
        if e.hot == HOT_DATE: a.datepick(self.date); return
        if e.hot == HOT_VOICE and self.can_voice: a.push(NotebookScreen, self); return
        if (share or e.hot == HOT_DEL) and self.e:
            self.commit()   # (what was typed is kept first: it is what goes to the Agent, and what Cancel comes back to)
            if not self.e: self.skip = True; a.pop(); return   # (it was emptied: gone already)
            if not share: ask_delete(self, e)
            elif self.e.text.strip(): talk(a, self.e, e)

    def leave(self):
        if not self.skip: self.commit()   # (closed some other way: Apps opened, the slate asleep)


def timed_words(a, e, w, pt, dividers=True):
    """Memo E's words as d.rich draws them at width W, size PT, matched to their times (NAME.words.json): ([(word boxes
    [(x, y, w, h)], its time ms or None, its sentence or -1)], [each sentence's start ms]), [] when it has no times.
    Built once a text (difflib: what was typed with it, or words told apart, just have no time of their own)."""
    md = memo_md(e, dividers=dividers)
    key = (e.audio, w, pt, dividers, md, os.path.getmtime(words_path(e.audio)) if os.path.exists(words_path(e.audio)) else 0)
    c = TIMED.get((e.audio, w, pt, dividers))
    if c and c[0] == key: return c[1], c[2]
    out, starts = [], []
    sents = load_words(e.audio) or []
    if sents and md:
        h = a.rich_cuts(w, md, pt, 150.0)[0]
        disp = []   # [[boxes], text]: rich_words' pieces glued into words
        for x, y, ww, hh, sep, t in a.rich_words(w, md, pt, 0, h + 1):
            if sep or not disp: disp.append([[(x, y, ww, hh)], t])
            else: disp[-1][0].append((x, y, ww, hh)); disp[-1][1] += t
        tw = [(wd, at, k) for k, se in enumerate(sents) for (wd, at, _) in se["words"]]
        nm = lambda t: re.sub(r"[^0-9a-z]+", "", t.lower())
        import difflib
        sm = difflib.SequenceMatcher(None, [nm(t) for _, t in disp], [nm(x) for x, _, _ in tw], autojunk=False)
        at = [None] * len(disp)
        for i, j, n in sm.get_matching_blocks():
            for q in range(n): at[i + q] = j + q
        sent = [tw[j][2] if j is not None else -1 for j in at]   # (a word told apart: the sentence either side, when they agree)
        for i in range(len(sent)):
            if sent[i] < 0:
                b = next((sent[q] for q in range(i - 1, -1, -1) if at[q] is not None), -1)
                f = next((sent[q] for q in range(i + 1, len(sent)) if at[q] is not None), -1)
                if b == f: sent[i] = b
        out = [(boxes, tw[at[i]][1] if at[i] is not None else None, sent[i]) for i, (boxes, _) in enumerate(disp)]
        starts = [se["start"] for se in sents]
    TIMED[(e.audio, w, pt, dividers)] = (key, out, starts)
    return out, starts


def line_tops(a, w, md, pt):   # the lines' tops of MD as d.rich draws it at width W
    c = a.rich_cuts(w, md, pt, 1.0)
    t = [t for t in c[1:] if t < c[0] - 0.5]
    return (t if t and t[0] < 0.5 else [0.0] + t), c[0]


TIMED = {}   # (audio, width, size, dividers) → (what it was built from, the words' map, the sentences' starts)


def memo_md(e, dividers=True):
    """Memo E's text as Markdown for d.rich(): standalone '---' lines render as horizontal rules between PTT segments
    in WordsScreen; with dividers=False (compact VoiceEntryScreen box) they collapse to spaces."""
    t = (e.text or "").strip()
    if not dividers:
        t = re.sub(r"\n---\n", " ", t)
    return t.replace("\n", "\n\n")


def sentence_at(starts, ms): return max([i for i, st in enumerate(starts) if st <= ms + 200] or [0])


def underline(d, m, k, x, top, y0, y1):
    """Sentence K of the words' map M underlined where it is drawn: the text's lines Y0…Y1 shown from TOP, at X."""
    lines = {}
    for boxes, _, sk in m:
        if sk != k: continue
        for bx, by, bw, bh in boxes:
            if y0 - 0.5 <= by < y1 - 0.5:
                l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
    for by, (lx0, lx1, bh) in lines.items(): d.hline(x + lx0, x + lx1, top + by - y0 + bh * 0.93, 2.5, BLACK)


# the memo's screen: its words in a box of BOX_LINES lines that reads along; the brief under it
BOX_PT, BOX_LINES, BRIEF_PT = 10.0, 3, 9.5
TAIL_H = 16.0            # (the words' bubble's tail, under it: d.bubble, the chats')
HOT_BRIEF, HOT_MORE, HOT_CONT, HOT_MAKE, HOT_READ = 8, 9, 10, 11, 12


class VoiceEntryScreen(Screen):
    """A voice memo, opened. Top down: the header (‹, Journal · #N, trash icon that confirms via a card), compact
    playback controls (kit.Player compact: slider with play/skip on the same row), its words in a dotted bubble
    (BOX_LINES lines; while playing the spoken sentence is underlined and the box flips pages to follow; tapping the
    bubble opens WordsScreen for the full text and tap-to-seek), then the agent synopsis (brief.py: Read button,
    Chat › to continue with the Agent, and "Continue reading ›" when longer than the room). With "Agent brief" off:
    date/time and Share with Agent at the foot. Nothing here is typed: a memo's words are read-only."""
    name = "journal_memo"

    def __init__(self, app, entry):
        Screen.__init__(self, app)
        self.e, self.skip, self.cur, self.i0, self.box = entry, False, -1, 0, (0.0, 0.0, 0.0, 0.0)
        self.shown: "tuple | None" = None   # (what the words' box shows now: view())

    def enter(self):
        a = self.app
        self.player = kit.Player(a, play_path(self.e.audio), self.e.secs, busy=lambda: "A recording is on" if a.rec_voice else None,
                                 compact=True, docked=True)
        self.player.on_pos = self.heard_at
        if brief.ready(load_brief(self.e.audio)) and not self.e.seen:   # (its brief read: its row isn't bold any more)
            self.e.seen = True
            change(self.e, self.e.line())

    def resume(self): self.player.shown = True; self.player.on_pos = self.heard_at   # (back from its words: its bar drawn again)
    def leave(self): self.player.stop()

    def box_w(self): return DW - 2 * MARGIN - 48

    def heard_at(self, ms):   # (the player's position: the box shows what is heard, at once)
        a = self.app
        if a.top() is not self: return
        m, starts = timed_words(a, self.e, self.box_w(), BOX_PT, dividers=False)
        if not m: return
        self.cur = -1 if ms < 0 else sentence_at(starts, ms)
        v = self.view()
        if v == self.shown: return
        x, y, w, h = self.box
        a.redraw(slate.RD_QUIET)   # (the box alone)
        a.update(x, y, w, h, "GL16")

    def tops(self): return line_tops(self.app, self.box_w(), memo_md(self.e, dividers=False), BOX_PT)[0]

    def view(self):
        """What the words' box shows: (markdown, its first line's top, the bottom, underline, the sentence heard).
        The box shows fixed pages of BOX_LINES lines each, underlining the sentence being spoken and flipping to the
        page containing the current word so it turns like a page rather than scrolling line by line."""
        a, e, bw = self.app, self.e, self.box_w()
        md = memo_md(e, dividers=False)
        tops, total = line_tops(a, bw, md, BOX_PT)
        if self.cur >= 0:
            m, _ = timed_words(a, e, bw, BOX_PT, dividers=False)
            sw = [(boxes, at) for boxes, at, sk in m if sk == self.cur and boxes]
            if sw:
                line_of = lambda y: max([i for i, t in enumerate(tops) if t <= y + 0.5] or [0])
                first = line_of(sw[0][0][0][1])
                heard = [boxes for boxes, at in sw if at is not None and at <= self.player.ms + 200]
                now = line_of(heard[-1][-1][1]) if heard and self.player.playing else first
                self.i0 = now - now % BOX_LINES   # (fixed pages: a page turn, never a line scrolled)
        if self.i0 >= len(tops): self.i0 = 0
        y1 = tops[self.i0 + BOX_LINES] if self.i0 + BOX_LINES < len(tops) else total
        return (md, tops[self.i0], y1, self.cur >= 0 and self.player.playing, self.cur)   # (the sentence too: a new one
        # on the same page is drawn again, its underline moved)

    def draw(self, d):
        # Header shows Journal · #N and the trash icon; the words sit in a dotted bubble, with the synopsis below.
        a, e = self.app, self.e
        d.clear(WHITE)
        d.header_n(entry_header(e, "Voice memo"), [("trash", HOT_DEL)])
        y = HEADER_H + 10
        self.player.draw(d, y)
        y += kit.Player.H_COMPACT
        y = self.draw_words(d, y) + 18
        if not brief_on():
            d.text_box(SEMI, 9.5, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "%s · %s" % (a.date_label(e.date), time_label(e.time)))
        else: self.draw_brief(d, y)
        # The front buttons' dock: the memo's Pause, Play and skips; the left one held makes a new entry (the system's
        # voice memo), the right one held gives this one to the Agent.
        self.player.dock(d, "+ New", ("Share", "dock_share") if e.text.strip() else None)

    def draw_words(self, d, y):
        """The words' box from Y (or why there are none, and Transcribe); the y under it."""
        a, e = self.app, self.e
        x, w, text = MARGIN, DW - 2 * MARGIN, e.text.strip()
        busy = e.audio in a.transcribing or a.live_busy(e.audio)
        if not text:
            d.text_box(SANS, TEXT_PT, x, y, w - 240, 64, LEFT, GRAY, "Its words are on their way" if busy else "No words were heard in it" if e.blank
                       else "No words yet")
            if not busy and not e.heard: d.small_button(HOT_TRANS, DW - MARGIN - 220, y, 220, 64, "Transcribe")
            self.box = (x, y, w, 64)
            return y + 64
        bw, lh = self.box_w(), a.line_h(SANS, BOX_PT)
        tops = self.tops()
        self.shown = v = self.view()
        md, y0, y1, ul, _ = v
        m, _ = timed_words(a, e, bw, BOX_PT, dividers=False)
        more = len(tops) > BOX_LINES
        h = min(len(tops), BOX_LINES) * lh * 1.18 + 28 + (30 if more or m else 0)
        self.box = (x - 4, y - 4, w + 8, h + TAIL_H + 8)
        d.fill_rect(*self.box, WHITE)
        d.bubble(x, y, w, h, 20)
        d.rich(x + 24, y + 14, bw, md, BOX_PT, y0, y1)
        draw_gaps(d, a, x + 24, y + 14, bw, md, BOX_PT, y0, y1)
        if m and ul: underline(d, m, self.cur, x + 24, y + 14, y0, y1)
        if more or m: d.text_box(SEMI, 8, x + 24, y + h - 38, bw, 30, slate.RIGHT, DARK, "Read along  ›" if m else "Read it all  ›")
        d.hot(HOT_WORDS, x, y, w, h, 20)
        return y + h + TAIL_H

    def draw_brief(self, d, y):
        """The agent's brief from Y down to the foot: its text (Read it all › when it doesn't fit), Continue with Agent."""
        a, e = self.app, self.e
        x, w, foot = MARGIN, DW - 2 * MARGIN, FOOT_Y
        b = load_brief(e.audio)
        # Under a rule: "Agent synopsis" with Read and Chat › beside it, then the brief full-width (not boxed),
        # clipped at the bottom of the screen with "Continue reading ›" in the bottom-right corner.
        d.hline(x, x + w, y - 6, 1.5, LIGHT)
        if brief.ready(b):
            cw, rw, gap, by = 180, 152, 12, y + 6
            cx = DW - MARGIN - cw
            rx = cx - gap - rw
            d.text_box(BOLD, 11, x, by, rx - x - 10, 60, LEFT, BLACK, "Agent synopsis")
            d.round_rect(rx, by, rw, 60, 30, WHITE)
            d.round_frame(rx, by, rw, 60, 30, 3, BLACK)
            d.glyph("speaking_head", rx + 38, by + 30, 34, BLACK)
            d.text_box(SEMI, 10, rx + 62, by, rw - 76, 60, LEFT, BLACK, "Read")
            d.hot(HOT_READ, rx, by, rw, 60, 30)
            d.small_button(HOT_CONT, cx, by, cw, 60, "Chat  ›", 1)
            y += 72
            md = brief.markdown(b, "%s · %s" % (a.date_label(e.date), time_label(e.time)))
            c = a.rich_cuts(w, md, BRIEF_PT, 1.0)
            room = DH - kit.SB_DOCK_H - 6 - y   # (to the dock: "Continue reading ›" the last line's own height under it)
            if c[0] <= room: d.rich(x, y, w, md, BRIEF_PT); d.hot_plain(HOT_MORE, x, y, w, c[0])
            else:   # (what fits, cut at a line; the rest a tap away)
                cut = max([t for t in c[1:] if t <= room - 30] or [room - 30])
                d.rich(x, y, w, md, BRIEF_PT, 0, cut)
                d.text_box(SEMI, 8, x, y + cut - 4, w, 30, slate.RIGHT, DARK, "Continue reading  ›")
                d.hot_plain(HOT_MORE, x, y, w, cut + 30)
            return
        d.text_box(BOLD, 11, x, y + 6, w, 48, LEFT, BLACK, "Agent synopsis")
        y += 58
        why = ""
        if a.briefing == e.audio: why = "The agent is reading it…"
        elif e.redo and e.audio in a.transcribing: why = "Refining transcript… Its brief comes right after."
        elif not e.heard or not e.text.strip(): why = "Its brief comes after its words." if not e.blank else ""
        elif len(e.text.split()) < brief.MIN_WORDS: why = "Too short for a brief."
        elif b and b.get("err") and b.get("tries", 0) >= brief.MAX_TRIES: why = "No brief came (%s)." % b["err"][:80]
        elif not recent(e): why = "An older memo: its brief is made when you ask."
        elif not a.wifi()[1]: why = "Its brief comes when Wi-Fi is on."
        else: why = "Its brief is on its way."
        d.text_box(SEMI, 9.5, x, y, w, 40, LEFT, DARK, "%s · %s" % (a.date_label(e.date), time_label(e.time)))
        y += 44
        if why: d.text_wrap(SANS, 10, x, y + 4, w, 2, 0, LEFT, GRAY, why)
        if a.briefing != e.audio and e.heard and len(e.text.split()) >= brief.MIN_WORDS and (not recent(e) or (b and b.get("tries", 0) >= brief.MAX_TRIES)):
            d.small_button(HOT_MAKE, x, y + 92, 260, 64, "Make a brief")

    def event(self, e):
        a = self.app
        if e.type == "date" and e.data.get("ymd"):   # (moved to another day: kept at once)
            self.e.date, self.e.h = e.data["ymd"], 0
            change(self.e, self.e.line())
            lst = a.stack[0] if a.stack and isinstance(a.stack[0], List) else None
            if lst: lst.reveal = self.e
            a.redraw(RD_FAST); return
        if e.type == "key" and e.key == "dock_share":   # (the right button held, or a finger on its place)
            if self.e.text.strip(): self.player.stop(); talk(a, self.e, None)
            return
        if self.player.key(e): a.redraw(RD_FAST); return
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.pop(); return
        if e.hot == HOT_DATE: a.datepick(self.e.date); return
        if self.player.tap(e): a.redraw(RD_FAST); return
        if e.hot == HOT_TRANS: a.transcribe_entry(self.e, say=True); a.redraw(RD_FAST); return
        if e.hot == HOT_WORDS and self.e.text.strip():   # (it plays on under them)
            self.player.shown = False; self.player.on_pos = None; a.push(WordsScreen, self.e, self.player); return
        if e.hot == HOT_MORE: self.player.stop(); a.push(BriefScreen, self.e, False); return
        if e.hot == HOT_READ: self.player.stop(); a.push(BriefScreen, self.e, True); return
        if e.hot == HOT_CONT: self.player.stop(); open_memo_chats(a, self.e); return
        if e.hot == HOT_MAKE:
            if not a.wifi()[1]: a.toast("A brief needs Wi-Fi"); return
            p = brief_path(self.e.audio)
            if os.path.exists(p): os.unlink(p)   # (given up on: tried again from nothing)
            BRIEFS.pop(self.e.audio, None)
            a.brief_all(asked=self.e.audio); a.redraw(RD_FAST); return
        if e.hot == HOT_DEL: self.player.stop(); ask_delete(self, e)


def continue_chat(a, e):
    """Continue with Agent: Blank Slate opened on a chat that begins with the memo's words (and what to do with a
    memo) and its brief as the reply, ready for the next question."""
    b = load_brief(e.audio)
    if not brief.ready(b): return
    a.logm("journal: continued with the Agent (%s)" % e.audio)
    sent, shown = brief.chat_question(e.text, memo_label(e))
    a.chat_seeded(sent, brief.markdown(b), key=e.audio, shown=shown)


def open_memo_chats(a, e):
    """Chat › on a voice memo's synopsis: first chat jumps straight in; if ≥1 linked chat exists, opens ChatsCard."""
    b = load_brief(e.audio)
    if not brief.ready(b): return
    chats = a.chat_seeded_list(e.audio)
    if not chats:
        continue_chat(a, e)
        return
    a.backdrop()
    a.push(ChatsCard, e, chats)


def chat_when_label(ts):
    """Compact timestamp for a chat fork in ChatsCard (e.g. 'Today · 10:15 AM' or 'Dec 9 · 11:42 PM')."""
    if not ts: return ""
    lt = time.localtime(ts)
    now = time.localtime()
    hm = "%d:%02d %s" % (lt.tm_hour % 12 or 12, lt.tm_min, "AM" if lt.tm_hour < 12 else "PM")
    if (lt.tm_year, lt.tm_mon, lt.tm_mday) == (now.tm_year, now.tm_mon, now.tm_mday):
        return "Today · %s" % hm
    return "%s %d · %s" % (time.strftime("%b", lt), lt.tm_mday, hm)


class ChatsCard(Screen):
    """Popup card listing all Agent chats forked from a voice memo + New chat button."""
    name = "journal_chats"
    HOT_OUT, HOT_CARD, HOT_NEW, HOT_PREV, HOT_NEXT, HOT_ROW0 = 1, 2, 3, 4, 5, 100
    PER = 4

    def __init__(self, app, entry, chats):
        Screen.__init__(self, app)
        self.e = entry
        self.chats = chats
        self.page = 0

    def draw(self, d):
        a = self.app
        d.backdrop()
        d.hot_plain(self.HOT_OUT, 0, 0, DW, DH)
        n = len(self.chats)
        pages = max(1, (n + self.PER - 1) // self.PER)
        self.page = max(0, min(self.page, pages - 1))
        chunk = self.chats[self.page * self.PER:(self.page + 1) * self.PER]
        row_h, head_h, foot_h = 98.0, 96.0, (70.0 if pages > 1 else 20.0)
        cw = 644.0
        ch = head_h + len(chunk) * row_h + foot_h
        cx, cy = (DW - cw) / 2, max(HEADER_H + 24, (DH - ch) / 2)
        d.round_rect(cx, cy, cw, ch, 30, WHITE)
        d.round_frame(cx, cy, cw, ch, 30, 3, BLACK)
        d.hot_plain(self.HOT_CARD, cx, cy, cw, ch)
        nw = 196.0
        d.text_box(BOLD, 13, cx + 28, cy + 18, cw - nw - 68, 60, LEFT, BLACK, "Agent chats")
        d.small_button(self.HOT_NEW, cx + cw - 28 - nw, cy + 18, nw, 60, "+ New chat", 1)
        d.hline(cx + 24, cx + cw - 24, cy + head_h - 4, 1.5, LIGHT)
        y = cy + head_h
        for i, c in enumerate(chunk):
            if i: d.hline(cx + 28, cx + cw - 28, y, 1, LIGHT)
            title = c["title"].strip() if c.get("title") else ("Voice mode" if c.get("voice") else "Synopsis only")
            parts = [chat_when_label(c.get("when", 0))]
            if c.get("voice") and c.get("title", "").strip(): parts.append("Voice")
            turns = c.get("turns", 0)
            if turns > 2: parts.append("%d msgs" % turns)
            if c.get("name", "") == "": parts.append("Current")
            sub = " · ".join(p for p in parts if p)
            d.text_box(SEMI, 10.5, cx + 30, y + 12, cw - 92, 42, LEFT, BLACK, title)
            d.text_box(SANS, 8.5, cx + 30, y + 54, cw - 92, 32, LEFT, GRAY, sub)
            d.text_box(SEMI, 12, cx + cw - 54, y, 32, row_h, CENTRE, GRAY, "›")
            d.hot(self.HOT_ROW0 + i, cx + 14, y + 4, cw - 28, row_h - 8, 16)
            y += row_h
        if pages > 1:
            d.hline(cx + 24, cx + cw - 24, y, 1, LIGHT)
            fy = y + 8
            if self.page > 0: d.small_button(self.HOT_PREV, cx + 28, fy, 136, 52, "‹ Prev", 0)
            d.text_box(SANS, 9, cx + 170, fy, cw - 340, 52, CENTRE, GRAY, "%d / %d" % (self.page + 1, pages))
            if self.page + 1 < pages: d.small_button(self.HOT_NEXT, cx + cw - 28 - 136, fy, 136, 52, "Next ›", 0)

    def event(self, e):
        a = self.app
        if e.type == "key" and e.key in ("pageup", "pagedown"):
            if e.key == "pageup":
                self.player.pause_only()
            else:
                self.player.play_only()
            a.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if e.hot in (HOT_BACK, self.HOT_OUT): a.pop(); return
        if e.hot == self.HOT_CARD: return
        if e.hot == self.HOT_NEW:
            a.pop()
            continue_chat(a, self.e)
            return
        if e.hot == self.HOT_PREV and self.page > 0: self.page -= 1; a.redraw(RD_FAST); return
        if e.hot == self.HOT_NEXT: self.page += 1; a.redraw(RD_FAST); return
        if self.HOT_ROW0 <= e.hot < self.HOT_ROW0 + self.PER:
            idx = self.page * self.PER + (e.hot - self.HOT_ROW0)
            if 0 <= idx < len(self.chats):
                name = self.chats[idx]["name"]
                a.pop()
                a.chat_resume(self.e.audio, name=name)


HOT_BRIEF_CHAT = 9600


class BriefScreen(kit.ArticleScreen):
    """A memo's Agent synopsis in full-screen paginated reading mode (kit.ArticleScreen): sentence-by-sentence Read
    Aloud with live underlining, always-visible [🔊 | ▾] voice & speed dropdown, Aa type controls, and Chat ›."""
    name = "journal_brief"
    default_type: "kit.ReaderType" = {"pt": 10.5, "bold": 0, "serif": 0, "spacing": 1, "margin": 1, "justify": 0}

    def __init__(self, app, entry, auto_read=False):
        b = load_brief(entry.audio) or {}
        base_title = b.get("title") or ("Brief · %s" % time_label(entry.time))
        title = "#%d · %s" % (entry.num, base_title) if entry.num else base_title
        md = brief.markdown(b, "%s · %s" % (app.date_label(entry.date), time_label(entry.time)))
        kit.ArticleScreen.__init__(self, app, md, title=title, key="brief:" + entry.audio, ask=False, header="")
        self.e = entry
        self.auto_read = auto_read

    def enter(self):
        kit.ArticleScreen.enter(self)
        if self.auto_read:
            self.auto_read = False
            self.page = 0
            self.keep()
            self.say(fresh=True)

    def header_buttons(self):
        return [("Chat  ›", HOT_BRIEF_CHAT), ("Aa", kit.HOT_ART_AA)]

    def draw_tts(self, d):
        """Agent-style speaking head + always-visible ▾ dropdown so speed and voice can be changed anytime."""
        x, y, on = self.tts_x(), (HEADER_H - kit.TTS_S) / 2 - 1, self.listening
        w = kit.TTS_S + kit.TTS_CARET
        if on: d.round_rect(x, y, w, kit.TTS_S, 16, BLACK)
        else: d.round_frame(x, y, w, kit.TTS_S, 16, 2.5, BLACK)
        d.line(x + kit.TTS_S, y + 14, x + kit.TTS_S, y + kit.TTS_S - 14, 1.5, GRAY)
        cx, cy = x + kit.TTS_S + kit.TTS_CARET / 2 - 2, y + kit.TTS_S / 2 + 3
        d.polygon([cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6], WHITE if on else BLACK)
        d.glyph("speaking_head", x + kit.TTS_S / 2, y + kit.TTS_S / 2, kit.TTS_S * 0.66, WHITE if on else BLACK)
        d.hot(kit.HOT_ART_LISTEN, x, y, kit.TTS_S, kit.TTS_S, 16)
        d.hot(kit.HOT_ART_TTS_MORE, x + kit.TTS_S, y, kit.TTS_CARET, kit.TTS_S, 16)

    def tap(self, hot, e):
        if not self.card and not self.sheet and hot == HOT_BRIEF_CHAT:
            self.hush()
            open_memo_chats(self.app, self.e)
            return
        kit.ArticleScreen.tap(self, hot, e)


class WordsScreen(kit.ListScreen):
    """All of a voice memo's words, a page that scrolls under the finger (the rows: the text cut at its lines'
    tops, app.rich_cuts). ‹ or a swipe right: back to the memo, which plays on meanwhile.
    With word timestamps (NAME.words.json): tapping a word jumps playback to that time, while playing the active
    sentence is underlined and kept in view, and the header offers Pause / Play. Displayed words come from the
    entry's text matched to timed words via difflib (typed prefixes or mismatched words simply have no timestamp)."""
    name, row_hot = "journal_words", False
    PT, STEP = 12.0, 150.0
    HOT_PLAY, HOT_TEXT0 = 9, 100

    def __init__(self, app, entry, player=None):
        kit.ListScreen.__init__(self, app)
        self.e, self.player, self.cur, self.key = entry, player, -1, None

    def enter(self):
        kit.ListScreen.enter(self)
        if self.player: self.player.on_pos = self.heard_at
        if self.player and self.player.playing and not self.player.paused: self.heard_at(self.player.ms)   # (opened while it plays: there at once)
        self.app.logm("journal: its words, %s" % ("to read along" if load_words(self.e.audio) else "to read"))

    def leave(self):
        if self.player: self.player.on_pos = None

    def header_title(self):
        return entry_header(self.e, "%s · %s" % (self.app.date_label(self.e.date), time_label(self.e.time)))
    def words(self): return memo_md(self.e)

    def buttons(self):
        p = self.player
        if not p or not self.timed(): return []
        return [("Pause" if p.playing and not p.paused else "Play", self.HOT_PLAY)]

    # ---- the words where they are drawn, and their times ----
    def timed(self):
        """[(display word boxes [(x, y, w, h)], its time ms or None, its sentence or -1)] (timed_words)."""
        self.map, self.starts = timed_words(self.app, self.e, DW - 2 * MARGIN, self.PT)
        return self.map

    def heard_at(self, ms):   # (the player's position: the sentence underlined, and kept in view)
        if not self.timed() or self.app.top() is not self: return
        if ms < 0: self.cur = -1; self.app.redraw(RD_FAST); return   # (it stopped: no sentence underlined, Play again)
        k = max([i for i, st in enumerate(self.starts) if st <= ms + 200] or [0])
        if k == self.cur: return
        self.cur = k
        ys = [b[1] for boxes, _, sk in self.map if sk == k for b in boxes]
        if ys:
            vh = self.view_h()
            if min(ys) < self.off or max(ys) > self.off + vh - 80: self.off = self.stop(max(0.0, min(ys) - 90), 0)
        self.app.redraw(RD_FAST)

    def items(self):
        c = self.app.rich_cuts(DW - 2 * MARGIN, self.words(), self.PT, self.STEP)
        tops = [t for t in c[1:] if t < c[0] - 0.5] or [0.0]
        if tops[0] > 0.5: tops.insert(0, 0.0)
        return [(t, tops[i + 1] if i + 1 < len(tops) else c[0]) for i, t in enumerate(tops)]

    def row_h(self, it): return it[1] - it[0]

    def draw_row(self, d, it, y, h):
        d.rich(MARGIN, y, DW - 2 * MARGIN, self.words(), self.PT, it[0], it[1])
        draw_gaps(d, self.app, MARGIN, y, DW - 2 * MARGIN, self.words(), self.PT, it[0], it[1])
        m = self.timed()
        if not m: return
        d.hot_plain(self.HOT_TEXT0 + self.drawing, 0, y, DW, h)   # (a word tapped: found by where the finger was)
        p = self.player
        if self.cur < 0 or not p or not p.playing: return
        lines: "dict[float, list[float]]" = {}   # (the sentence being heard: underlined, a line at a time)
        for boxes, _, sk in m:
            if sk != self.cur: continue
            for bx, by, bw, bh in boxes:
                if it[0] - 0.5 <= by < it[1] - 0.5:
                    l = lines.setdefault(round(by, 1), [bx, bx + bw, bh])
                    l[0], l[1], l[2] = min(l[0], bx), max(l[1], bx + bw), max(l[2], bh)
        for by, (lx0, lx1, bh) in lines.items(): d.hline(MARGIN + lx0, MARGIN + lx1, y + by - it[0] + bh * 0.93, 2.5, BLACK)

    def tap(self, hot, e):
        a, p = self.app, self.player
        if hot == self.HOT_PLAY and p:
            if p.playing and not p.paused: a.play_pause(); p.paused = True
            elif p.paused: a.play_resume(); p.paused = False
            else: p.play(p.ms)
            a.redraw(RD_FAST); return
        if hot < self.HOT_TEXT0 or not p: return
        n = hot - self.HOT_TEXT0
        if not (0 <= n < len(self.ents)) or self.ents[n][0] != "row": return
        it = self.ents[n][1]
        cy, cx = it[0] + (e.y - (self.list_y + self.ents[n][2] - self.off)), e.x - MARGIN   # (where in the text)
        best, bd = None, 1e9
        for i, (boxes, ms, _) in enumerate(self.timed()):
            for bx, by, bw, bh in boxes:
                if by - 6 <= cy <= by + bh + 6:   # (on that line: the nearest word to the finger)
                    dd = 0 if bx <= cx <= bx + bw else min(abs(cx - bx), abs(cx - bx - bw))
                    if dd < bd: best, bd = i, dd
        if best is None: return
        ms = next((m_ for _, m_, _ in self.map[best:] if m_ is not None), None)   # (a word with no time: the next one's)
        if ms is None: return
        a.logm("journal: played from a word at %.1f s" % (ms / 1000))
        self.cur = self.map[best][2]
        p.play(max(0.0, ms - 150))
        a.redraw(RD_FAST)


# ---- full-screen Voice Notebook (replaces modal VoiceScreen; uses shared kit.VoiceDock) ------------------------------
HOT_REC, HOT_CANCEL, HOT_STOP = 1, 2, 3
HOT_ONREC = 197   # "On the record": the way back by a tap
HOT_PLAY_BG, HOT_PLAY_STOP = 198, 199   # tap whitespace or ■ stop pill to stop live SCO replay
HOT_BUB0 = 200   # tappable live transcript bubbles while paused (tap a word/sentence to play back over SCO)
# Live transcript words appear in full-width dotted speech bubbles (matching agent chat), newest at the foot above the
# dock: each completed capture segment is its own finished bubble, and live speech starts in a fresh bubble.
LONG_PAUSE = 3000
BUB_PT, BUB_PX, BUB_PY, BUB_TAIL, BUB_GAP = 10.5, 18.0, 12.0, 16.0, 16.0
# A gap off the record among the bubbles: a black bar the page's width, its times in white, as on a redacted page.
# While it is still on, the bar says since when, and under it what brings the recording back and the button that does.
GAP_H, GAP_BTN_W, GAP_BTN_H = 48.0, 280.0, 64.0


def _synth_sents(txt, start_ms, end_ms):
    """Build proportional sentence/word timestamps when exact Parakeet word timings are unavailable."""
    raw = [s.strip() for s in re.split(r"(?<=[.!?])\s+", (txt or "").strip()) if s.strip()]
    if not raw:
        return []
    total_c = max(1, sum(len(s) for s in raw))
    dur = max(200, int(end_ms) - int(start_ms))
    out, cur_c = [], 0
    for s in raw:
        s0 = int(start_ms + dur * cur_c / total_c)
        e0 = int(start_ms + dur * (cur_c + len(s)) / total_c)
        cur_c += len(s)
        ws_txt = s.split()
        w_tot = max(1, sum(len(w) for w in ws_txt))
        words, wc = [], 0
        for w in ws_txt:
            wa = int(s0 + (e0 - s0) * wc / w_tot)
            wb = int(s0 + (e0 - s0) * (wc + len(w)) / w_tot)
            wc += len(w)
            words.append((w, wa, wb))
        if words:
            out.append({"text": s, "start": words[0][1], "end": words[-1][2], "words": words})
    return out


def _bubble_word_lines(app, sents, tw):
    """Wrap bubble SENTS into visual lines with exact word boxes:
    returns [(line_words: [(word_str, x_px, w_px, start_ms, sent_idx), ...]), ...]."""
    toks = []
    for si, se in enumerate(sents or []):
        ws = se.get("words") or []
        if ws:
            for w_ in ws:
                wt = str(w_[0]).strip()
                if wt:
                    toks.append((wt, int(w_[1]), si))
        else:
            st = str(se.get("text") or "").strip()
            s0 = int(se.get("start") or 0)
            for wt in st.split():
                toks.append((wt, s0, si))
    if not toks:
        return []
    uniq = list(dict.fromkeys([" ", *(t[0] for t in toks)]))
    widths = app.text_w_many([(SANS, BUB_PT, s) for s in uniq])
    wm = dict(zip(uniq, widths))
    sp_w = float(wm.get(" ", 6.0))
    lines = []
    cur = []
    cur_w = 0.0
    for wt, w_ms, si in toks:
        ww = float(wm.get(wt, 10.0))
        need = (sp_w + ww) if cur else ww
        if cur and cur_w + need > tw:
            lines.append(cur)
            cur = [(wt, 0.0, ww, w_ms, si)]
            cur_w = ww
        else:
            x0 = (cur_w + sp_w) if cur else 0.0
            cur.append((wt, x0, ww, w_ms, si))
            cur_w = x0 + ww
    if cur:
        lines.append(cur)
    return lines


def rec_label(secs):   # "Recording · 1:20"
    return "Recording · %s" % kit.clock(int(secs) // 5 * 5)


class NotebookScreen(Screen):
    """Full-screen voice capture notebook with live streaming transcription and the unified kit.VoiceDock.

    - Header: `‹ Save` pill (left, HOT_BACK), `Voice note` (title), Trash icon (right, HOT_DEL -> blurred kit.Confirm).
    - Body: scrollable full-width `d.bubble()` live streaming bubbles (auto-following newest text).
    - Bottom dock (`kit.VoiceDock`):
        Row 1: `[ Continuous: On/Off ]` (left) · `~M:SS` 5 s timer (center) · status (right)
        Row 2: State A `[ Push to talk ] [ Send to Assistant / Currently offline ]`,
               State B full-width 52-col framed living `d.vglyph`,
               State C `[ 41-col framed d.vglyph ] [ Done ]`
    - `‹ Save` saves Entry #N in Journal (with automatic transcription & brief); `Send to Assistant` hands the words
      straight to Personal Assistant as Turn 1 without saving to Journal or running a brief.
    - Off the record ("off the record" said): a black bar among the bubbles with since when, the dock's status
      "Off the record", and under the bar `[ On the record ]`; said alone, "on the record" does the same.
    - Headset press enters in State C (`Continuous: On`); 2nd headset press pauses to State A without closing.
    - Manual `+` voice entry restores the remembered Continuous/PTT preference (`voice-dock.conf`).
    - In standby the two front buttons run it (docs/device-contract.md, "Quick entry"): left is the microphone (mute,
      unmute), right ends the turn: the memo is saved and stays on the screen (`saved`), the agent's first turn, its
      brief, shown under its words as it comes. From there left speaks on (a chat with the Agent that begins with
      the memo and the brief); the holds are the system's (left a new recording, right puts it away)."""
    name, ticks, moves, voice = "journal_voice", True, True, True

    def __init__(self, app, under=None, force_continuous=None, preview_state=""):
        Screen.__init__(self, app)
        self.under = under
        self.force_continuous = force_continuous
        self.preview_state = preview_state
        start_cont = force_continuous if force_continuous is not None else voice_continuous_get()
        self.dock = kit.VoiceDock(
            app,
            continuous=bool(start_cont),
            on_hold_start=self._on_hold_start,
            on_hold_end=self._on_hold_end,
            on_continuous_change=self._on_continuous_change,
            on_action=self._on_right_action,
        )
        self.scroll_off = 0.0
        self.scroll_max = 0.0
        self.follow = True
        self.tx_top = HEADER_H + 10.0
        self.tx_bot = kit.DOCK_TOP
        self.closing = False
        self.saved = None       # standby, the turn ended: the entry kept, shown with its brief (draw_saved)
        self.preview_bubs = []
        self.preview_partial = ""
        self.bub_rects = []     # [(bi, ly, bh, binfo, word_lines)] visible bubbles for paused tap-to-play hit-testing
        self.all_bubs = []      # [(bi, cy_top, bh, binfo, word_lines)] all bubbles in scroll-content coords for play_pos tracking
        self.play_ms = -1       # >= 0 while live SCO playback is active
        self.play_bub = -1      # index of bubble currently playing
        self.play_sent = -1     # index of sentence within play_bub currently underlined
        self.play_sec_shown = -1

    def enter(self):
        a = self.app
        if a.preview or self.preview_state:
            self._seed_preview(self.preview_state or "continuous")
            return
        u = self.under
        start_paused = not self.dock.continuous
        if u:
            a.voice_start((a.text or "").strip(), u.date, u.time, u.pend_image, paused=start_paused)
        else:
            a.voice_start("", *now_stamp(), paused=start_paused)
        if not start_paused:
            self.dock.timer_start()
        self.dock.sync_capturing(enabled=self._dock_enabled())

    def _seed_preview(self, mode):
        self.preview_bubs = [
            "Walking back along the ridge trail. The unified push-to-talk dock should feel identical in Journal, Assistant, and Agent voice.",
            "When I press the headset button on a walk, open straight into continuous mode with live streaming words, and let a second press pause so I can send it to my Assistant or tap Save.",
        ]
        self.dock.timer_set(35.0)
        if mode == "paused":
            self.dock.continuous = False
            self.dock.holding = False
            self.preview_partial = ""
        elif mode == "playing":
            self.dock.continuous = False
            self.dock.holding = False
            self.preview_partial = ""
            self.play_ms = 2400
            self.play_bub = 0
            self.play_sent = 1
            self.play_sec_shown = 2
        elif mode == "offrecord":
            self.dock.continuous = True
            self.dock.holding = False
            self.preview_partial = ""
            self.preview_bubs = [self.preview_bubs[0], {"gap": "2:14–2:21 PM"}, self.preview_bubs[1], {"gap": "since 2:26 PM", "open": True}]
        elif mode == "held":
            self.dock.continuous = False
            self.dock.holding = True
            self.preview_partial = "Also make sure the power button stops capture without\topening shortcuts"
        else:
            self.dock.continuous = True
            self.dock.holding = False
            self.preview_partial = "And let the timer update quietly every\tfive seconds"

    def _dock_enabled(self):
        if self.app.preview or self.preview_state:
            return True
        vo = self.app.rec_voice
        return bool(vo and vo["state"] in ("opening", "rec", "paused"))

    def stop_live_play(self, redraw=False):
        if self.play_ms >= 0 or self.play_bub >= 0 or self.play_sent >= 0:
            self.play_ms = -1
            self.play_bub = -1
            self.play_sent = -1
            self.play_sec_shown = -1
            self.app.record_play_stop()
            if redraw:
                self.app.redraw(RD_FAST)

    def _on_hold_start(self):
        a = self.app
        self.stop_live_play()
        self.follow = True
        a.voice_resume()
        a.redraw(RD_FAST)

    def _on_hold_end(self):
        a = self.app
        a.voice_pause()
        a.redraw(RD_FAST)

    def _on_continuous_change(self, on):
        a = self.app
        voice_continuous_set(on)
        if on:
            self.stop_live_play()
            self.follow = True
            a.voice_resume()
        else:
            a.voice_pause()
        a.redraw(RD_FAST)

    def _on_done_continuous(self):
        a = self.app
        a.voice_pause()
        a.redraw(RD_FAST)

    def _on_right_action(self):
        if self.app.standby:   # (the right button there: the turn ends, and what was said is kept)
            self.end_turn()
            return
        online = True if (self.app.preview or self.preview_state) else bool(can_hear(self.app))
        if online:
            self.send_to_assistant()
        elif self.dock.elapsed() >= 1.0 or bool(self._current_text()):
            self.save_and_close()

    def pause_capture(self):
        """Transition State B or State C cleanly into State A (Paused) without closing."""
        if self.dock.stop_capture(enabled=self._dock_enabled()):
            return True
        vo = self.app.rec_voice
        if vo and vo["state"] == "opening" and not vo.get("want_paused"):
            self.dock.continuous = False
            self.dock.holding = False
            self.dock.timer_pause()
            self.dock.sync_capturing(enabled=self._dock_enabled())
            self.app.voice_pause()
            self.app.redraw(RD_FAST)
            return True
        return False

    def save_and_close(self):
        """‹ Save: flush audio & live words, save Entry #N, return to previous screen/app."""
        a = self.app
        if self.closing:
            a.redraw(RD_FAST)   # answer repeat ‹ Save taps while saving so pyapp's Back watchdog never fires
            return
        self.stop_live_play()
        self.closing = True
        self.dock.holding = False
        self.dock.continuous = False
        self.dock.timer_pause()
        self.dock.sync_capturing(False)
        vo = a.rec_voice
        if vo and vo["state"] in ("opening", "rec", "paused"):
            a.voice_stop(after="save")
            return
        if vo and vo["state"] == "saving":
            a.redraw(RD_FAST)
            return
        a.rec_voice = None
        a.pop()

    def end_turn(self):
        """Standby's right button: the turn ends. The memo is saved as ‹ Save saves it, and its screen stays (voice_on's
        "done": `saved`), since no finger can open it from the list there."""
        a = self.app
        vo = a.rec_voice
        if self.closing or self.saved or not vo or vo["state"] not in ("opening", "rec", "paused"):
            a.redraw(RD_FAST)
            return
        self.stop_live_play()
        self.closing = True
        self.dock.holding = False
        self.dock.continuous = False
        self.dock.timer_pause()
        self.dock.sync_capturing(False)
        a.voice_stop(after="keep")

    def speak_on(self):
        """The saved memo's left button: the exchange goes on with the Agent, in a chat that begins with the memo's
        words and, if it has come, the brief as the reply to them."""
        a, e = self.app, self.saved
        if not e.text.strip():   # (no words to begin a chat with, with no Wi-Fi or before they have come: the
            a.replace_top(NotebookScreen, None, True)   # microphone opens all the same, on a new recording)
            return
        if brief.ready(load_brief(e.audio)): continue_chat(a, e)
        else: talk(a, e)

    def show_entry(self):
        """Awake again on a saved memo: its own screen in this one's place (its player, its words, its brief)."""
        a, e, u = self.app, self.saved, self.under
        if a.top() is not self: return
        a.replace_top(VoiceEntryScreen, e)
        if u and u in a.stack:   # (the new entry it was begun from goes too, as after ‹ Save: the memo is its entry now)
            u.skip = True
            a.stack.remove(u)
            u.leave()

    def draw_saved(self, d):
        """The turn has ended: the memo's first words, and under a rule the agent's turn, the brief as it comes (or
        why none does). The dock: left speaks on, held a new recording; right held puts it away."""
        a, e = self.app, self.saved
        x, w = MARGIN, DW - 2 * MARGIN
        d.clear(WHITE)
        d.header_n(entry_header(e, "Voice memo"), [])
        y = HEADER_H + 14.0
        text = e.text.strip()
        busy = e.audio in a.transcribing or a.live_busy(e.audio)
        if text:
            n = min(3, a.text_lines(SANS, 10.0, w, text))
            d.text_wrap(SANS, 10.0, x, y, w, 3, 0, LEFT, DARK, text)
            y += n * a.line_h(SANS, 10.0) + 14.0
        else:
            d.text_box(SANS, 10.0, x, y, w, 40.0, LEFT, GRAY, "Its words are on their way" if busy else "No words were heard in it" if e.blank or e.heard
                       else "Its words come when Wi-Fi is on")
            y += 54.0
        d.hline(x, x + w, y, 1.5, LIGHT)
        y += 12.0
        foot = kit.DOCK_TOP
        b = load_brief(e.audio) if brief_on() else None
        # (the agent's turn only while something is being made: this memo's words, or a brief with this one's to follow)
        working = busy or (a.briefing is not None and brief_on() and e.heard and brief.wants(text, b))
        why = ""
        if brief.ready(b):
            md = brief.markdown(b)
            c = a.rich_cuts(w, md, BRIEF_PT, 1.0)
            room = foot - 8.0 - y
            cut = c[0] if c[0] <= room else max([t for t in c[1:] if t <= room] or [room])
            d.rich(x, y, w, md, BRIEF_PT, 0, cut)
        elif not brief_on(): why = ""
        elif a.briefing == e.audio: why = "The agent is reading it…"
        elif busy or (e.redo and e.audio in a.transcribing) or (not e.heard and not e.blank and can_hear(a)): why = "Its brief comes after its words."
        elif e.blank or not text: why = ""
        elif len(text.split()) < brief.MIN_WORDS: why = "Too short for a brief."
        elif b and b.get("err"): why = "No brief came (%s)." % b["err"][:80]
        elif not a.wifi()[1]: why = "Its brief comes when Wi-Fi is on."
        else: why = "Its brief is on its way."
        if why: d.text_wrap(SANS, 10.0, x, y + 4.0, w, 2, 0, LEFT, GRAY, why)
        d.text_box(SEMI, 9.5, x, foot, w, DH - kit.SB_DOCK_H - foot, LEFT, BLACK, "Saved in Journal")
        d.standby_dock("ans" if working else "idle", "")

    def send_to_assistant(self):
        """State A right button: hand the live words straight to Personal Assistant (Turn 1); Journal keeps the entry."""
        a = self.app
        if self.closing or not can_hear(a):
            if self.closing: a.redraw(RD_FAST)
            return
        text = self._current_text()
        if not text:
            return
        self.stop_live_play()
        self.closing = True
        self.dock.holding = False
        self.dock.continuous = False
        self.dock.timer_pause()
        self.dock.sync_capturing(False)
        vo = a.rec_voice
        if vo and vo["state"] in ("opening", "rec", "paused"):
            a.voice_stop(after="assistant")
            return
        # Fallback if recorder already exited with recovered entry
        if vo and vo.get("e"):
            e = vo["e"]
            a.rec_voice = None
            a._handoff_to_assistant(text, e, self.under)

    def discard_and_close(self):
        """Confirmed Trash card: stop recorder and delete Entry #N + WAV files."""
        a = self.app
        if self.closing:
            a.redraw(RD_FAST)
            return
        self.stop_live_play()
        self.closing = True
        self.dock.holding = False
        self.dock.continuous = False
        self.dock.timer_pause()
        self.dock.sync_capturing(False)
        vo = a.rec_voice
        if vo and vo["state"] in ("opening", "rec", "paused"):
            a.voice_stop(after="discard")
            return
        if vo and vo.get("e"):
            e = vo["e"]
            for p in memo_files(e.audio):
                try:
                    os.unlink(p)
                except OSError:
                    pass
            change(e, None)
        a.rec_voice = None
        a.pop()
        a.toast("Discarded")

    def _current_timed_bubbles(self):
        if self.app.preview or self.preview_state:
            bubs = [
                dict(b, text="", sents=[]) if isinstance(b, dict) else
                {"text": b, "start": i * 4000, "end": (i + 1) * 4000, "sents": _synth_sents(b, i * 4000, (i + 1) * 4000)}
                for i, b in enumerate(self.preview_bubs)
            ]
            lk, tl = kit.split_live_partial(self.preview_partial)
            return bubs, lk, tl, False
        return self.app.notebook_bubbles_timed()

    def _current_bubbles(self):
        bubs, p_lk, p_tl, pending = self._current_timed_bubbles()
        partial = " ".join(p for p in (p_lk, p_tl) if p)
        return [b["text"] for b in bubs], partial, pending

    def _tap_bubble(self, bi, ex, ey):
        """While paused, jump SCO playback directly to the tapped word, underline its sentence, and stop when this bubble ends."""
        hit = next((r for r in self.bub_rects if r[0] == bi), None)
        if not hit:
            return
        _, ly, bh, binfo, wlines = hit
        sents = binfo.get("sents") or []
        if not sents or not wlines:
            return
        a = self.app
        lh = max(12.0, a.line_h(SANS, BUB_PT))
        row_i = max(0, min(len(wlines) - 1, int((ey - (ly + BUB_PY)) / lh)))
        lwords = wlines[row_i]
        cx = ex - (MARGIN + BUB_PX)
        # Measure exact rendered word spans on the tapped line so hit-testing matches d.text kerning pixel-for-pixel.
        qs = []
        for idx, (wt, _, _, _, _) in enumerate(lwords):
            pre = " ".join(lwords[k][0] for k in range(idx))
            qs.append((SANS, BUB_PT, pre + " ") if pre else (SANS, BUB_PT, ""))
            qs.append((SANS, BUB_PT, wt))
        meas = a.text_w_many(qs) if qs else []
        best = None
        bd = 1e9
        for idx, (wt, wx_est, ww_est, w_ms, w_si) in enumerate(lwords):
            wx = float(meas[2 * idx]) if (2 * idx < len(meas) and idx > 0) else (0.0 if idx == 0 else wx_est)
            ww = float(meas[2 * idx + 1]) if (2 * idx + 1 < len(meas)) else ww_est
            dd = 0.0 if wx <= cx <= wx + ww else min(abs(cx - wx), abs(cx - (wx + ww)))
            if dd < bd:
                bd = dd
                best = (w_ms, w_si)
        if best is None:
            best = (int(sents[0].get("start") or 0), 0)
        chosen_ms, chosen_si = best
        seg_start = max(0, int(binfo.get("start") or 0))
        start_ms = max(seg_start, int(chosen_ms) - 150)
        seg_end = int(binfo.get("end") or 0)
        sent_end = int(sents[-1].get("end") or 0)
        if seg_end > start_ms and sent_end > start_ms:
            end_ms = min(seg_end, sent_end + 350)
        else:
            end_ms = max(seg_end, sent_end)
        self.play_ms = start_ms
        self.play_bub = bi
        self.play_sent = chosen_si
        self.play_sec_shown = start_ms // 1000
        a.logm("journal: live play bubble %d sent %d at %.1f s..%.1f s" % (bi, chosen_si, start_ms / 1000.0, end_ms / 1000.0))
        a.record_play(start_ms, end_ms)
        a.redraw(RD_FAST)

    def sync_play_pos(self, pms):
        """Track SCO playback position within the tapped bubble (never auto-advances into the next bubble)."""
        if self.play_ms < 0:
            return
        self.play_ms = pms
        ns = self.play_sent
        hit_bub = next((entry for entry in self.all_bubs if entry[0] == self.play_bub), None)
        if hit_bub is not None:
            for si, se in enumerate(hit_bub[3].get("sents") or []):
                if int(se.get("start") or 0) <= pms + 200:
                    ns = si
        sec = pms // 1000
        moved = False
        if hit_bub is not None and self.scroll_max > 4 and ns != self.play_sent:
            _, cy_top, _, _, wlines = hit_bub
            lh = max(12.0, self.app.line_h(SANS, BUB_PT))
            ris = [ri for ri, lw in enumerate(wlines) if any(si == ns for _, _, _, _, si in lw)]
            if ris:
                view_h = max(40.0, self.tx_bot - self.tx_top)
                s_top = cy_top + BUB_PY + min(ris) * lh
                s_bot = cy_top + BUB_PY + (max(ris) + 1) * lh
                if s_top < self.scroll_off + 12.0 or s_bot > self.scroll_off + view_h - 12.0:
                    self.scroll_off = max(0.0, min(self.scroll_max, s_top - 48.0))
                    self.follow = self.scroll_off >= self.scroll_max - 4.0
                    moved = True
        if ns != self.play_sent or sec != self.play_sec_shown or moved:
            self.play_sent = ns
            self.play_sec_shown = sec
            self.app.redraw(RD_FAST)

    def _current_text(self):
        bubs, partial, _ = self._current_bubbles()
        parts = [b.strip() for b in bubs if b and b.strip()]
        if partial and partial.strip():
            parts.append(partial.strip())
        if self.under and self.under.text_now():
            parts.insert(0, self.under.text_now())
        return "\n".join(parts).strip()

    def tick(self):
        a = self.app
        if a.preview or self.preview_state:
            return
        a.live_step()
        vo = a.rec_voice
        active = bool(vo and vo["state"] == "rec" and not vo.get("off"))   # (off the record: the recording's length stands still)
        self.dock.tick_timer(active=active)

    def draw(self, d):
        a = self.app
        if self.saved and not a.standby:   # (awake with no word of it, come back to from a chat: the memo's own screen)
            d.clear(WHITE)
            if not self.closing:
                self.closing = True
                a.after(0, self.show_entry)
            return
        if self.saved:
            self.draw_saved(d)
            return
        vo = a.rec_voice
        st = "rec" if (a.preview or self.preview_state) else (vo["state"] if vo else "idle")
        title = "Voice note"

        d.clear(WHITE)
        d.header_end("Save")
        if self.dock.holding:
            d.header(title)
        else:
            d.header_n(title, [("trash", HOT_DEL)])

        w = DW - 2 * MARGIN
        y = HEADER_H + 10.0

        if self.under and self.under.text_now():
            d.text_wrap(SANS, 9.5, MARGIN, y, w, 2, 0, LEFT, GRAY, "Note: " + self.under.text_now())
            y += 44.0

        self.tx_top = y
        self.tx_bot = kit.DOCK_TOP
        view_h = max(40.0, self.tx_bot - self.tx_top)

        if st == "err":
            msg = (vo or {}).get("msg") or "Couldn't open the headset microphone."
            d.text_wrap(SEMI, 11.5, MARGIN + 20, y + 80, w - 40, 3, 0, CENTRE, BLACK, msg)
            if not a.standby:   # (in standby nothing is a button to touch: the dock's Speak is the way to try again)
                d.button(HOT_REC, (DW - 280) / 2, y + 210, 280, 84, "Try again", 1)
            self.dock.draw(d, enabled=False, status="Mic unavailable", action_label="Send to\nAssistant", action_enabled=False)
            return

        timed_bubs, p_locked, p_tail, pending_piece = self._current_timed_bubbles()
        rows = [dict(b) for b in timed_bubs]
        if p_locked or p_tail:
            tail_disp = (p_tail + "…") if p_tail else ""
            rows.append({"text": p_locked, "tail": tail_disp, "sents": []})
        elif pending_piece:
            if rows:
                rows[-1]["tail"] = "…"
            else:
                rows.append({"text": "", "tail": "…", "sents": []})
        elif vo and vo.get("no_words") and not vo.get("off"):
            rows.append({"text": "(no words heard)", "tail": "", "sents": [], "placeholder": True})
        if vo and vo.get("off"):   # (off the record now: the bar that is still open, under everything said so far)
            rows.append({"text": "", "sents": [], "gap": "since " + time_label(vo["off"]["from"]), "open": True})
        off_now = any(r.get("open") for r in rows)

        self.bub_rects = []
        self.all_bubs = []
        can_tap_play = (not self.dock.holding and not self.dock.continuous and (st == "paused" or self.preview_state in ("paused", "playing")))
        if not rows:
            self.scroll_max = 0.0
            self.scroll_off = 0.0
            if st == "opening":
                hint = "Opening headset microphone…"
            elif self.dock.continuous or self.dock.holding:
                hint = "Listening — speak naturally. Live words appear here as you talk."
            else:
                hint = "Hold Push to talk below, or switch Continuous On for hands-free recording."
            d.text_wrap(SANS, 10.5, MARGIN + 30, y + 80, w - 60, 4, 0, CENTRE, DARK, hint)
        else:
            tw = w - 2 * BUB_PX
            lh = a.line_h(SANS, BUB_PT)
            layouts = []
            heights = []
            for binfo in rows:
                btail = binfo.get("tail", "")
                bsents = binfo.get("sents") or []
                if binfo.get("gap"):
                    layouts.append(None)
                    heights.append(GAP_H + (12.0 + GAP_BTN_H if binfo.get("open") else 0.0) + BUB_GAP)
                    continue
                if not btail and bsents:
                    wlines = _bubble_word_lines(a, bsents, tw)
                    layouts.append(wlines)
                    n = max(1, len(wlines))
                else:
                    layouts.append(None)
                    if btail and binfo["text"]:
                        n = max(1, len(kit.live_text_lines(a, SANS, BUB_PT, tw, binfo["text"], btail)))
                    elif btail:
                        n = a.text_lines(SANS, BUB_PT, tw, btail)
                    else:
                        n = a.text_lines(SANS, BUB_PT, tw, binfo["text"])
                heights.append(n * lh + 2 * BUB_PY + BUB_TAIL + BUB_GAP)
            total = sum(heights) + 8.0
            self.scroll_max = max(0.0, total - view_h)
            if self.follow:
                self.scroll_off = self.scroll_max
            else:
                self.scroll_off = max(0.0, min(self.scroll_off, self.scroll_max))
            ly = y + 4.0 - self.scroll_off
            cy_top = 4.0
            if can_tap_play and self.play_ms >= 0:
                d.hot_plain(HOT_PLAY_BG, 0, y, DW, view_h)
            with d.clip(0, y, DW, view_h):
                for bi, (binfo, h, wlines) in enumerate(zip(rows, heights, layouts)):
                    bh = h - BUB_GAP - BUB_TAIL
                    if wlines:
                        self.all_bubs.append((bi, cy_top, bh, binfo, wlines))
                    if binfo.get("gap"):
                        if ly + h > y - 4 and ly < self.tx_bot:
                            d.fill_rect(MARGIN, ly, w, GAP_H, BLACK)
                            d.text_box(BOLD, 9.0, MARGIN + 16, ly, w - 32, GAP_H, CENTRE, WHITE, "OFF THE RECORD  ·  " + binfo["gap"])
                            if binfo.get("open"):
                                gy = ly + GAP_H + 12.0
                                d.text_wrap(SANS, 8.5, MARGIN + 4, gy + 6, w - GAP_BTN_W - 28, 2, 0, LEFT, DARK,
                                            "Listening, keeping nothing. Say “on the record” by itself, or tap.")
                                if gy >= y and gy + GAP_BTN_H <= self.tx_bot:
                                    d.small_button(HOT_ONREC, DW - MARGIN - GAP_BTN_W, gy, GAP_BTN_W, GAP_BTN_H, "On the record")
                        ly += h
                        cy_top += h
                        continue
                    if ly + h > y - 4 and ly < self.tx_bot:
                        d.bubble(MARGIN, ly, w, bh, 20)
                        if wlines:
                            active_si = self.play_sent if (self.play_ms >= 0 and self.play_bub == bi) else -1
                            for ri, lwords in enumerate(wlines):
                                row_y = ly + BUB_PY + ri * lh
                                line_txt = " ".join(wt for wt, _, _, _, _ in lwords)
                                d.text(SANS, BUB_PT, MARGIN + BUB_PX, row_y, BLACK, line_txt)
                                if active_si >= 0:
                                    # Exact sentence underline on every wrapped line containing active_si (matches WordsScreen)
                                    idxs = [idx for idx, (_, _, _, _, si) in enumerate(lwords) if si == active_si]
                                    if idxs:
                                        i0, i1 = idxs[0], idxs[-1]
                                        pre = " ".join(lwords[k][0] for k in range(i0))
                                        seg = " ".join(lwords[k][0] for k in range(i0, i1 + 1))
                                        lx0 = a.text_w(SANS, BUB_PT, pre + " ") if pre else 0.0
                                        lx1 = lx0 + a.text_w(SANS, BUB_PT, seg)
                                        d.hline(MARGIN + BUB_PX + lx0, MARGIN + BUB_PX + lx1, row_y + lh * 0.90, 2.5, BLACK)
                        else:
                            if binfo.get("placeholder"):
                                d.text_wrap(SANS, BUB_PT, MARGIN + BUB_PX, ly + BUB_PY, tw + 2, 0, 0, LEFT, GRAY, binfo["text"])
                            else:
                                kit.draw_live_text(d, a, SANS, BUB_PT, MARGIN + BUB_PX, ly + BUB_PY, tw, lh, binfo["text"], binfo.get("tail", ""))
                        if can_tap_play and wlines and bi < 120 and ly + bh > y and ly < self.tx_bot:
                            self.bub_rects.append((bi, ly, bh, binfo, wlines))
                            cy0 = max(y, ly)
                            cy1 = min(self.tx_bot, ly + bh)
                            if cy1 - cy0 > 12:
                                d.hot_plain(HOT_BUB0 + bi, MARGIN, cy0, w, cy1 - cy0)
                    ly += h
                    cy_top += h
            if self.scroll_max > 4 and view_h > 40:
                sh = max(28.0, view_h * view_h / total)
                sby = y + (view_h - sh) * (self.scroll_off / self.scroll_max)
                d.round_rect(DW - 12, y, 4, view_h, 2, LIGHT)
                d.round_rect(DW - 12, sby, 4, sh, 2, GRAY)

        # Dock status + action button (offline -> muted "Currently offline")
        online = True if (a.preview or self.preview_state) else bool(can_hear(a))
        has_words = bool(self._current_text())
        if st == "opening":
            status = "Opening mic…"
        elif st == "saving":
            after = vo.get("after_save") if vo else ""
            status = "Discarding…" if after == "discard" else "Sending…" if after == "assistant" else "Saving…"
        elif self.play_ms >= 0:
            status = ""   # drawn as a crisp tappable ■ M:SS stop pill on Row 1 right below
        elif off_now:
            status = "Off the record"
        elif self.dock.holding or self.dock.continuous:
            status = "Recording" if online else "Recording (offline)"
        else:
            status = "Paused" if online else "Currently offline"

        action_label = "Send to Assistant" if online else "Save note"
        action_enabled = (has_words if online else (self.dock.elapsed() >= 1.0 or has_words)) and st != "saving"
        if a.standby:   # (the right button there ends the turn: saved, with Wi-Fi or without)
            action_label, action_enabled = "Save", st in ("opening", "rec", "paused")
        dock_en = self._dock_enabled()
        self.dock.draw(
            d,
            enabled=dock_en,
            status=status,
            action_label=action_label,
            action_enabled=action_enabled,
            action_primary=True,
            done_label="",
            ptt_sub="" if has_words else "Hold anywhere or press Left",
        )
        if self.play_ms >= 0:
            ps = max(0, int(self.play_ms) // 1000)
            plbl = "Stop  %d:%02d" % (ps // 60, ps % 60)
            pw = max(140.0, a.text_w(SEMI, 8.5, plbl) + 52.0)
            px, py, ph = DW - MARGIN - pw, kit.DOCK_R1_Y + 2.0, 38.0
            d.round_rect(px, py, pw, ph, ph / 2, BLACK)
            d.fill_rect(px + 16.0, py + (ph - 11.0) / 2.0, 11.0, 11.0, WHITE)
            d.text_box(SEMI, 8.5, px + 36.0, py, pw - 48.0, ph, LEFT, WHITE, plbl)
            d.hot(HOT_PLAY_STOP, px, py, pw, ph, ph / 2)

    def event(self, e):
        a = self.app
        dock_en = self._dock_enabled()

        if self.saved:   # (the turn has ended: left speaks on with the Agent; the headset's button, a new recording)
            if e.type == "key" and e.key == "sb_left": self.speak_on()
            elif e.type == "key" and e.key == "sb_off": self.show_entry()
            elif e.type == "headset_press": a.replace_top(NotebookScreen, None, True)
            elif e.type == "key" and e.key == "sb_on": a.redraw(RD_FAST)
            return

        # Headset 2nd press on New Entry toggles State C <-> State A without closing!
        if e.type == "headset_press":
            if self.play_ms >= 0:
                self.stop_live_play(redraw=True)
                return
            if self.dock.holding or self.dock.continuous:
                self.pause_capture()
            elif dock_en:
                self.dock.continuous = True
                self.dock.timer_start()
                self.dock.sync_capturing(enabled=dock_en)
                self.follow = True
                a.voice_resume()
                a.redraw(RD_FAST)
            return

        if self.dock.event(e, enabled=dock_en):
            return
        if e.type == "key" and e.key == "sb_left":   # (standby's Speak with no recording to go on with: tried again)
            vo = a.rec_voice
            if not vo or vo["state"] in ("idle", "err"):
                a.rec_voice = None
                self.enter()
                a.redraw(RD_FAST)
            return

        if e.type == "swipe" and e.dir in ("u", "d") and self.scroll_max > 4 and self.tx_top <= e.y0 <= self.tx_bot:
            step = (self.tx_bot - self.tx_top) * 0.78
            self.scroll_off = max(0.0, min(self.scroll_max, self.scroll_off + (step if e.dir == "u" else -step)))
            self.follow = self.scroll_off >= self.scroll_max - 4
            a.redraw(RD_FAST)
            return

        if e.type == "key" and e.key in ("pageup", "pagedown") and self.scroll_max > 4:
            step = (self.tx_bot - self.tx_top) * 0.85
            self.scroll_off = max(0.0, min(self.scroll_max, self.scroll_off + (-step if e.key == "pageup" else step)))
            self.follow = self.scroll_off >= self.scroll_max - 4
            a.redraw(RD_FAST)
            return

        if e.type != "tap":
            return

        if e.hot == HOT_BACK:
            self.save_and_close()
            return

        if e.hot == HOT_DEL:
            self.pause_capture()
            kit.Confirm.ask(
                a, e,
                "Discard this entry?",
                "Its recording will be deleted.",
                self.discard_and_close,
                yes="Discard",
            )
            return

        if e.hot in (HOT_PLAY_STOP, HOT_PLAY_BG):
            self.stop_live_play(redraw=True)
            return

        if e.hot == HOT_ONREC:
            a.logm("journal: On the record tapped")
            a.record_on_the_record()   # (the recorder answers "on": voice_on closes the gap)
            return

        if e.hot >= HOT_BUB0 and e.hot < HOT_BUB0 + 120:
            self._tap_bubble(e.hot - HOT_BUB0, e.x, e.y)
            return

        if e.hot == HOT_REC:
            vo = a.rec_voice
            if not vo or vo["state"] in ("idle", "err"):
                a.rec_voice = None
                self.enter()
                a.redraw(RD_FAST)
            return

    def leave(self):
        self.dock.sync_capturing(False)
        v = self.app.rec_voice
        if not self.closing and v and v["state"] in ("opening", "rec", "paused", "saving"):
            if self.under:
                self.under.skip = True
            self.app.voice_stop(after="save")


VoiceScreen = NotebookScreen   # alias kept for compatibility


# ---- after Stop: back where it began ---------------------------------------------------------------------------------
def back_from(a, e, under=None, gone=False):
    """The recording's screen (the top screen) closed: back where the recording began (the new entry it was
    started from, UNDER, goes too: the memo is its entry now); in the list, the memo E in view unless it is GONE."""
    a.pop()
    if under and a.top() is under: under.skip = True; a.pop()
    lst = a.stack[0] if a.stack and isinstance(a.stack[0], List) else None
    if lst:
        a.J = load()
        if not gone: lst.reveal = e


def can_hear(a):
    """A recording's words can be fetched now: Wi-Fi with the internet, or a phone's page linked (Piggyback)."""
    return a.wifi()[1] or a.piggyback()


def pending(a, J=None):
    """Voice memos whose words haven't come (and aren't on their way), or whose word timestamps are still missing
    (older memos transcribed without word times are re-sent once for timestamps while keeping their text): only
    checks existence of the times file rather than reading it (~45 KB JSON per memo would stall opening). J: entries
    already loaded."""
    return [e for e in (load() if J is None else J) if e.audio and not e.blank and not e.rec and e.audio not in a.transcribing
            and not a.live_busy(e.audio) and (not e.heard or not os.path.exists(words_path(e.audio)))]


def sync(a, done):
    """The app's sync (slate's App(sync=)): what waited for Wi-Fi sent for its words, then the memos with words and no
    brief given to the agent (brief.py), one at a time. cyberslate runs it when Wi-Fi comes up (app.json "online": 1), on
    the charger, at the sleep's wakes and from the control center's Sync; the list runs it as it opens. A sync stopped
    part way (its time is up: 2 minutes with no screen, more on the charger) leaves the rest for the next."""
    mend(a)
    then = lambda r: a.brief_all(lambda: done(r))
    todo = pending(a) if auto_transcribe() else []
    if not todo: then(True if auto_transcribe() else None); return
    if not can_hear(a): done(-1); return
    a.logm("journal: %d voice memo%s to transcribe" % (len(todo), "" if len(todo) == 1 else "s"))
    a.sync_wait = [len(todo), True, then]
    for e in todo: a.transcribe_entry(e)


class JournalApp(kit.App):
    id = "journal"
    home = List
    sync = sync                             # (what waited for Wi-Fi sent for its words: above)
    inbox = lambda a: file_inbox(a)         # (an entry handed by the system: below)

    def setup(self):
        self.J = []
        self.rec_voice = None      # the voice memo being recorded: {"state": opening|rec|saving|err, "msg", "name", "e"}
        self.transcribing = set()  # the recordings (audio names) whose words are being fetched
        self.sync_wait = None      # the sync's transcripts: [how many still out, all came, its done]
        self.live = None           # the recording's words at each pause: {"name", "e", "cut", "pieces": [text|None], "ok", "fin"}
        self.asked = set()         # the recordings whose Transcribe was tapped (what goes wrong with those is said)
        self.briefing = None       # the recording whose brief the agent is making (brief.py), one at a time
        self.brief_wait = []       # what waits for the briefs to be made (the sync's done)
        self.brief_failed = set()  # the recordings whose brief failed in this round (tried again at the next)

    # ---- a voice memo: recorded here, not on a screen, so one left while it records is still kept ----
    def voice_start(self, text, date, tm, image="", paused=False):
        if self.rec_voice and self.rec_voice.get("e"): return   # (one is on)
        st = self.mic()
        if st == 0:
            self.rec_voice = {"state": "err", "msg": "The headset's microphone is off (Settings: hold Bluetooth, Headset mic)."}
            return
        os.makedirs(os.path.join(journal_dir(), "audio"), exist_ok=True)
        name = time.strftime("V-%Y%m%d-%H%M%S.wav")
        e = Entry()   # (in the file from the start: a power cut still leaves it, and the recording, mended later; #N allocated on Save)
        e.date, e.time, e.text, e.image, e.audio, e.rec = date, tm, text, image, name, True
        change(e, e.line())
        self.rec_voice = {
            "state": "opening",
            "msg": "",
            "name": name,
            "e": e,
            "want_paused": bool(paused),
            "started_paused": bool(paused),
            "after_save": "save",
            "stream_on": False,
            "stream_had": False,
            "stream_miss": False,
            "stream_words_ok": True,
            "stream_segs": [],
            "stream_sents": [],
            "pending_sents": None,
            "stream_break": False,
            "partial": "",
            "partial_locked": "",
            "partial_tail": "",
            "user_captured": not bool(paused),
            "no_words": False,
            "secs": 0.0,
            "off": None,   # off the record now: {"from": "HH:MM", "at": ms into the recording once it is cut, else None}
            "gaps": [],    # … and the stretches that are over (load_gaps)
        }
        self.live = {"name": name, "e": e, "cut": 0, "pieces": [], "ok": bool(auto_transcribe()), "fin": False, "t": 0.0}
        self.logm("journal: a voice memo: opening the microphone")
        # (the headset's button has started the recorder already, with these same wishes: cyberslate.c's
        # journal_voice_press; change them there too, or its early start is thrown away and this one begins again)
        self.record(
            audio_path(name),
            self.voice_on,
            wave=True,
            copy=audio_path(copy_name(name, "kindle")),
            stream=True,
            paused=bool(paused),
            offrecord=True,
        )

    def voice_pause(self):
        vo = self.rec_voice
        if not vo or vo["state"] not in ("opening", "rec", "paused"):
            return
        vo["want_paused"] = True
        vo["stream_break"] = True
        if vo["state"] == "rec":
            vo["state"] = "paused"
            self.record_pause()

    def voice_resume(self):
        vo = self.rec_voice
        if not vo or vo["state"] not in ("opening", "rec", "paused"):
            return
        vo["want_paused"] = False
        vo["user_captured"] = True
        if vo["state"] == "paused":
            vo["state"] = "rec"
            self.record_resume()

    def voice_stop(self, after="save"):
        if self.rec_voice and self.rec_voice["state"] in ("opening", "rec", "paused"):
            self.rec_voice["after_save"] = after
            self.rec_voice["state"], self.rec_voice["msg"] = "saving", ""
            self.record_stop(discard=(after == "discard"), sent=(after == "assistant"))
            if isinstance(self.top(), NotebookScreen) and self.visible:
                self.redraw(RD_FAST if after == "discard" else RD_FLASH)

    def _handoff_to_assistant(self, text, e, under=None):
        """Hand the captured words straight to Personal Assistant as Turn 1; the capture stays in Journal as its entry."""
        text = (text or "").strip()
        self.logm("journal: sent to Assistant (%d chars)" % len(text))
        self.hand(
            "assistant",
            {"kind": "seed", "text": text},
            open="seed",
            keep=False,
        )
        # What was said is kept as its own entry, with its audio: sent to an agent or not, nothing said is lost
        # (docs/device-contract.md).
        if len(self.stack) > 1:
            back_from(self, e, under, gone=not e)
        else:
            self.J = load()

    def notebook_bubbles_timed(self):
        """Live bubbles with sentence/word timestamps for paused tap-to-play and sentence underlining in NotebookScreen."""
        vo = self.rec_voice
        if vo and (vo.get("stream_segs") or vo.get("gaps") or vo.get("partial") or vo.get("partial_locked") or vo.get("partial_tail")):
            bubs = []
            for kind, seg in voice_rows(vo):
                if kind == "gap":
                    bubs.append({"text": "", "start": seg["at"], "end": seg["at"], "sents": [], "gap": gap_label(seg)})
                    continue
                start_ms, end_ms, txt = seg[0], seg[1], seg[2]
                sents = seg[4] if len(seg) > 4 and seg[4] else _synth_sents(txt, start_ms, end_ms)
                if not txt:
                    continue
                bubs.append({"text": txt, "start": start_ms, "end": end_ms, "sents": list(sents)})
            return bubs, vo.get("partial_locked", ""), vo.get("partial_tail", ""), False
        L = self.live
        if not L:
            return [], "", "", False
        bubs, end, ss = [], None, L.get("sents", {})
        for k, t in enumerate(L["pieces"]):
            if not t:
                continue
            sn = ss.get(k) or []
            s0 = sn[0]["start"] if sn else (end or 0)
            e0 = sn[-1]["end"] if sn else (s0 + 2000)
            sents = list(sn) if sn else _synth_sents(t, s0, e0)
            if not bubs or (sn and end is not None and s0 - end >= LONG_PAUSE):
                bubs.append({"text": t, "start": s0, "end": e0, "sents": sents})
            else:
                bubs[-1]["text"] += " " + t
                bubs[-1]["end"] = max(bubs[-1]["end"], e0)
                bubs[-1]["sents"].extend(sents)
            if sn:
                end = sn[-1]["end"]
        return bubs, "", "", any(t is None for t in L["pieces"])

    def notebook_bubbles(self):
        """Live bubbles for NotebookScreen: prefers instant WebSocket stream segments, falls back to WAV pieces."""
        bubs, p_lk, p_tl, pending = self.notebook_bubbles_timed()
        return [b["text"] for b in bubs], " ".join(p for p in (p_lk, p_tl) if p), pending

    def voice_on(self, what, v):
        vo = self.rec_voice
        if not vo: return
        top = self.top()
        if what == "wave": return
        if what == "rec":
            vo["t0"] = vo.get("t0") or time.monotonic()
            if vo.get("want_paused"):
                vo["state"] = "paused"
                if not vo.get("started_paused"):
                    self.record_pause()
            else:
                vo["state"] = "rec"
                if vo.get("started_paused"):
                    self.record_resume()
            if isinstance(top, NotebookScreen):
                if vo["state"] == "rec":
                    top.dock.timer_start()
                else:
                    top.dock.timer_pause()
                top.dock.sync_capturing(enabled=top._dock_enabled())
        elif what == "paused":
            if vo["state"] != "saving":
                vo["state"] = "paused"
            if isinstance(top, NotebookScreen):
                top.dock.timer_pause()
                top.dock.sync_capturing(enabled=top._dock_enabled())
        elif what == "resumed":
            if vo["state"] != "saving":
                vo["state"] = "rec"
            if isinstance(top, NotebookScreen):
                top.dock.timer_start()
                top.dock.sync_capturing(enabled=top._dock_enabled())
        elif what == "play_pos":
            try:
                pms = int(v)
            except (ValueError, TypeError):
                return
            if isinstance(top, NotebookScreen) and top.play_ms >= 0:
                top.sync_play_pos(pms)
            return
        elif what == "play_done":
            if isinstance(top, NotebookScreen) and (top.play_ms >= 0 or top.play_bub >= 0 or top.play_sent >= 0):
                top.play_ms = -1
                top.play_bub = -1
                top.play_sent = -1
                top.play_sec_shown = -1
                self.redraw(RD_FAST)
            return
        elif what == "time":
            try:
                secs = float(v)
                vo["secs"] = secs
                if isinstance(top, NotebookScreen):
                    top.dock.timer_set(secs)
            except (ValueError, TypeError):
                pass
            return
        elif what == "stream_on":
            vo["stream_on"] = True
            return
        elif what == "off":   # ("off the record" was said: nothing is kept from those words on; it still listens)
            vo["off"] = {"from": time.strftime("%H:%M"), "at": None}
            self.logm("journal: off the record")
            if isinstance(top, NotebookScreen):
                top.follow = True
                top.dock.timer_pause()
        elif what == "cut":   # (the recording now ends where those words began: V ms; the words before them have come)
            try: at = int(v)
            except (ValueError, TypeError): return
            vo["partial"] = vo["partial_locked"] = vo["partial_tail"] = ""
            vo["secs"] = at / 1000.0
            if vo.get("off"):
                vo["off"]["at"] = at
                save_gaps(vo["name"], vo["gaps"] + [{"at": at, "from": vo["off"]["from"], "to": ""}])
            if isinstance(top, NotebookScreen):
                top.dock.timer_set(vo["secs"])
        elif what == "on":   # (back on the record: said, a pause, or the button)
            g = vo.get("off")
            vo["off"] = None
            if g:
                vo["gaps"].append({"at": g["at"] if g["at"] is not None else int(vo.get("secs", 0) * 1000), "from": g["from"], "to": time.strftime("%H:%M")})
                save_gaps(vo["name"], vo["gaps"])
                vo["stream_break"] = True
                self.logm("journal: on the record (%s)" % gap_label(vo["gaps"][-1]))
            if isinstance(top, NotebookScreen):
                top.follow = True
                if vo["state"] == "rec": top.dock.timer_start()
        elif what == "stream_miss":
            vo["stream_miss"] = True
            vo["stream_words_ok"] = False
            return
        elif what == "final_words":
            parts = str(v).split(" ", 1)
            if len(parts) == 2:
                try:
                    off_ms = int(parts[0])
                except ValueError:
                    off_ms = 0
                _, sents = slate.spoken_from(parts[1], off_ms)
                vo["pending_sents"] = sents or None
            return
        elif what == "partial":
            vo["stream_had"] = True
            lk, tl = kit.split_live_partial(str(v))
            if lk == vo.get("partial_locked") and tl == vo.get("partial_tail"):
                return
            vo["partial_locked"] = lk
            vo["partial_tail"] = tl
            vo["partial"] = " ".join(p for p in (lk, tl) if p)
            if vo["partial"]:
                vo["no_words"] = False
            if isinstance(top, NotebookScreen):
                top.follow = True
        elif what == "final":
            vo["stream_had"] = True
            vo["partial"] = ""
            vo["partial_locked"] = ""
            vo["partial_tail"] = ""
            pending_sents = vo.pop("pending_sents", None)
            parts = str(v).split(" ", 2)
            if len(parts) == 3:
                try:
                    s_ms, e_ms = int(parts[0]), int(parts[1])
                except ValueError:
                    s_ms, e_ms = 0, 0
                txt = parts[2].strip()
            else:
                s_ms, e_ms, txt = 0, 0, str(v).strip()
            m = STOP_SAID.search(txt)
            stop_spoken = False
            if m:
                txt = txt[:m.start()].rstrip(" ,")
                stop_spoken = True
            if txt:
                vo["no_words"] = False
                brk = bool(vo.get("stream_break"))
                vo["stream_break"] = False
                bub_sents = None
                if pending_sents:
                    if stop_spoken:
                        want = len(txt.split())
                        trimmed, seen = [], 0
                        for se in pending_sents:
                            ws = se["words"][:max(0, want - seen)]
                            seen += len(ws)
                            if ws:
                                trimmed.append({"text": " ".join(w[0] for w in ws), "start": ws[0][1], "end": ws[-1][2], "words": ws})
                            if seen >= want:
                                break
                        pending_sents = trimmed
                    if pending_sents:
                        vo["stream_sents"].extend(pending_sents)
                        bub_sents = list(pending_sents)
                    else:
                        vo["stream_words_ok"] = False
                else:
                    vo["stream_words_ok"] = False
                vo["stream_segs"].append((s_ms, e_ms, txt, brk, bub_sents or _synth_sents(txt, s_ms, e_ms)))
                if isinstance(top, NotebookScreen):
                    top.follow = True
            elif vo.get("user_captured"):
                vo["no_words"] = True
                if isinstance(top, NotebookScreen):
                    top.follow = True
            if stop_spoken and isinstance(top, NotebookScreen):
                self.logm("journal: \"stop recording\" said: paused")
                top.pause_capture()
        elif what == "err" and wav_secs(audio_path(vo["name"])) > 0:   # (it stopped, but what it had is there: kept)
            self.logm("journal: the voice memo: %s (what was recorded is kept)" % v)
            self.voice_on("done", wav_secs(audio_path(vo["name"]), fix=True))
            return
        elif what == "err":
            vo["state"], vo["msg"] = "err", str(v)
            self.logm("journal: the voice memo: %s" % v)
            e = vo.pop("e", None)
            if e: change(e, None)   # (nothing was recorded: its entry goes; what was typed is still on the screen under)
            if isinstance(top, NotebookScreen):
                top.dock.holding = False
                top.dock.continuous = False
                top.dock.timer_pause()
                top.dock.sync_capturing(False)
            elif self.visible:
                self.toast(str(v))
        elif what == "done":
            e = vo["e"]
            after = vo.get("after_save", "save")
            secs = float(v or 0)
            stream_segs = vo.get("stream_segs") or []
            stream_sents = vo.get("stream_sents") or []
            stream_tail = (vo.get("partial") or "").strip()
            stream_complete = (
                bool(stream_segs)
                and not stream_tail
                and not vo.get("stream_miss")
                and bool(vo.get("stream_words_ok"))
                and bool(stream_sents)
            )
            if after == "assistant":
                bubs, p_lk, p_tl, _ = self.notebook_bubbles_timed()
                spoken_parts = [b["text"].strip() for b in bubs if b.get("text") and b["text"].strip()]
                tail = " ".join(p for p in (p_lk, p_tl) if p).strip()
                if tail:
                    spoken_parts.append(tail)
                typed = e.text.strip()
                spoken = "\n".join(spoken_parts).strip()
                hand_text = (typed + "\n" + spoken).strip() if (typed and spoken) else (spoken or typed)
                self.rec_voice = None
                self.live = None
                u = top.under if isinstance(top, NotebookScreen) else None
                if u:
                    u.pend_image, self.text = "", ""
                if hand_text:
                    # (kept whole before it is handed on: its number, its length and the words that were sent, so that
                    # the entry is not left for the next opening of Journal to mend)
                    if e.num <= 0:
                        e.num = next_num()
                    e.secs, e.rec, e.text, e.heard = secs, False, hand_text, True
                    change(e, e.line())
                    self.logm("journal: a voice memo saved (%s, %s), its words sent on" % (e.audio, kit.clock(e.secs)))
                    self._handoff_to_assistant(hand_text, e, u)
                    return
                after = "discard"
            if vo.get("off"):   # (it ended off the record with no word from the recorder: the gap runs to the end)
                g = vo["off"]
                vo["gaps"].append({"at": g["at"] if g["at"] is not None else int(secs * 1000), "from": g["from"], "to": time.strftime("%H:%M")})
                vo["off"] = None
            if vo["gaps"] and after != "discard": save_gaps(e.audio, vo["gaps"])
            stream_parts = [gap_line(x) if kind == "gap" else x[2] for kind, x in voice_rows(vo) if kind == "gap" or x[2]]
            if stream_tail:
                stream_parts.append(stream_tail)
            stream_text = "\n---\n".join(stream_parts).strip()
            online_silent = bool(
                vo.get("stream_on")
                and not vo.get("stream_miss")
                and not stream_text
                and not e.text.strip()
                and not e.image
            )
            self.rec_voice = None
            if after == "discard" or online_silent or (secs <= 0 and not e.text.strip() and not stream_text and not e.image):
                self.live = None
                for p in memo_files(e.audio):
                    try:
                        os.unlink(p)
                    except OSError:
                        pass
                change(e, None)
                if isinstance(top, NotebookScreen):
                    u = top.under
                    top.closing = True
                    self.J = load()
                    back_from(self, e, u, gone=True)
                    if after == "discard":
                        self.toast("Discarded")
                if self.visible:
                    self.redraw(RD_FAST)
                return

            if e.num <= 0:
                e.num = next_num()
            e.secs, e.rec = secs, False
            if stream_complete:
                # Single-pass WebSocket transcription returned both final text and word timestamps:
                # write .words.json directly and skip any second HTTP transcription upload.
                save_words(e.audio, stream_sents)
                e.text = with_words(e, stream_text)
                e.heard = True
                self.live = None
            elif stream_text:
                typed = e.text.strip()
                e.text = (typed + "\n" + stream_text).strip() if typed else stream_text
                if auto_transcribe():
                    # Show streamed words immediately; whole-WAV pass upgrades e.text and attaches
                    # word timestamps before /synopsis runs (used when WS lacked sentences or dropped).
                    e.heard = False
                    e.redo = True
                    e.head = len(typed)
                else:
                    e.heard = True
                self.live = None
            change(e, e.line())
            if stream_complete:
                self.logm("journal: a voice memo saved (%s, %s, single-pass %d sentences)" % (e.audio, kit.clock(e.secs), len(stream_sents)))
            else:
                self.logm("journal: a voice memo saved (%s, %s)" % (e.audio, kit.clock(e.secs)))
            if not stream_text:
                self.live_finish(e)
            elif stream_complete:
                self.brief_all()
            else:
                if auto_transcribe() and can_hear(self):
                    self.transcribe_entry(e)
                if e.heard:
                    self.brief_all()

            if isinstance(top, NotebookScreen) and after == "keep" and self.standby:
                # (standby's right button: the turn ended. The memo stays on the screen, the agent's brief of it shown
                # as it comes: draw_saved)
                if top.under: top.under.pend_image, self.text = "", ""
                self.J = load()
                top.saved, top.closing = e, False
            elif isinstance(top, NotebookScreen):
                u = top.under
                if u: u.pend_image, self.text = "", ""
                self.J = load()
                back_from(self, e, u)   # (Wi-Fi or not, the same: its words and brief come by themselves)
                self.toast("Saved in Journal")
            else:   # (its screen was closed under it: another app opened; still saved, and said)
                self.toast("Voice memo saved in Journal")
                if self.visible and self.stack: self.J = load(); self.top().resume()
        if self.visible: self.redraw(RD_FAST)

    # ---- the agent's brief of a memo (brief.py): after its words, over Wi-Fi, on the Studio's own model --------------------
    def brief_all(self, then=None, asked=None):
        """The memos waiting for a brief made, one after another; THEN() once none waits (or they can't be made now).
        ASKED: that memo's too, however old (its Make a brief)."""
        if then: self.brief_wait.append(then)
        if self.briefing: return
        # (a failed run stops the round, and none starts for BRIEF_BACKOFF_S unless one is asked for: a refused key
        # must not be sent again and again (ABVStudio bans an address after five 401s in five minutes))
        cool = not asked and time.time() - brief_failed_at() < BRIEF_BACKOFF_S
        todo = [e for e in brief_pending(self, asked) if e.audio not in self.brief_failed] if self.wifi()[1] and not cool else []
        if asked: todo = [e for e in todo if e.audio == asked] + [e for e in todo if e.audio != asked]
        if not todo:
            self.brief_failed = set()   # (the next sync tries those again)
            w, self.brief_wait = self.brief_wait, []
            for f in w: f()
            return
        e = todo[0]
        name, p = e.audio, brief_path(e.audio)
        old = load_brief(name) or {}
        self.briefing = name
        self.logm("journal: the agent's brief of %s (%d words)%s" % (name, len(e.text.split()), ", again" if old.get("tries") else ""))
        if self.visible: self.redraw(RD_FAST)
        t0 = time.monotonic()

        def done(b, why):
            self.briefing = None
            if b:
                brief.save(p, b)
                self.logm("journal: %s's brief: %s, \"%s\" (%.0f s)" % (name, b.get("kind"), b.get("title"), time.monotonic() - t0))
            else:
                brief.save(p, {"err": why[:200], "tries": old.get("tries", 0) + 1})
                self.brief_failed.add(name)
                brief_failed_at(time.time())
                self.logm("journal: no brief of %s (%s): the rest wait %d min" % (name, why[:120], BRIEF_BACKOFF_S // 60))
                BRIEFS.pop(name, None)
                self.after_change(name)
                self.brief_all(asked="")   # (the round ends: what waited for it is told)
                return
            BRIEFS.pop(name, None)
            self.after_change(name)
            self.brief_all()
        brief.make(self, e.text, memo_label(e), os.path.join(journal_dir(), ".brief.jsonl"), done)

    def transcribe_entry(self, e, say=False):
        """E's recording sent for its words (over Wi-Fi; nothing when it is off, but SAY says so)."""
        if not e.audio or e.audio in self.transcribing: return
        if not can_hear(self):
            if say: self.toast("Transcripts need Wi-Fi")
            return
        name = e.audio
        if say: self.asked.add(name)
        self.transcribing.add(name)
        self.transcribe(audio_path(name), lambda ok, text, sents: self.transcribed(name, ok, text, sents), times=True)

    def transcribed(self, name, ok, text, sents=None):
        self.transcribing.discard(name)
        text = (text or "").strip()
        w = self.sync_wait
        if w:   # (one of the sync's: when the last is back, it's over)
            w[0] -= 1
            w[1] = w[1] and ok   # (heard, with no words in it: done too)
            if w[0] <= 0: self.sync_wait = None; self.after_transcribed(name, ok, text, sents); w[2](w[1]); return
        self.after_transcribed(name, ok, text, sents)

    def after_transcribed(self, name, ok, text, sents=None):
        if ok and sents: save_words(name, sents)   # (each word's time: a tap plays from it, the sentence heard is underlined)
        old = next((e for e in load() if e.audio == name and e.heard and not e.redo), None)
        if ok and old:   # (a memo that had its words: only their times were asked for; its words stay as they are)
            self.logm("journal: the times of %s's words: %d sentences" % (name, len(sents or [])))
            if not sents and not text: save_words(name, [])   # (no words in it at all: not asked again; words with no
            # timestamps—e.g. a plain JSON response without word times—are asked for again at the next sync)
            self.after_change(name)
            return
        asked = name in self.asked
        self.asked.discard(name)
        if ok and not text:   # (it was heard, and there are no words in it: noise, a breath. Not sent again by itself)
            self.logm("journal: no words were heard in %s" % name)
            kept = False
            for e in load():
                if e.audio == name and not e.heard:
                    if e.redo and e.text.strip():
                        e.heard, e.redo, e.head = True, False, -1
                        kept = True
                    else:
                        e.blank = True
                    change(e, e.line())
                    break
            if asked and self.visible and not kept: self.toast("No words were heard in it")
            self.after_change(name)
            if kept and not self.sync_wait: self.brief_all()
            return
        if not ok:   # (said only when it was asked for by a tap: the sync tries again by itself)
            self.logm("journal: no words came back for %s (%s)" % (name, text[:80] or "nothing"))
            if asked and self.visible: self.toast(text if text and len(text) < 60 else "The transcript didn't come back")
            if self.visible: self.redraw(RD_FAST)
            return
        self.logm("journal: the words of %s: %d characters" % (name, len(text)))
        text = weave_gaps(name, text, sents)
        for e in load():
            if e.audio == name:
                e.text, e.heard = with_words(e, text), True
                e.redo = e.blank = False
                e.head = -1
                change(e, e.line())
                break
        self.after_change(name)
        if not self.sync_wait: self.brief_all()   # (the agent's brief of it, now: a sync's own wait does it after its last)

    def after_change(self, name):
        """Recording NAME's entry changed (its words came, or none were heard): the screens showing it drawn again."""
        if self.visible and self.stack:
            self.J = load()
            for x in self.J:   # (the memo's own screens, open: the entry as the file has it now)
                if x.audio != name: continue
                for s in self.stack:
                    if isinstance(s, (VoiceEntryScreen, WordsScreen)) and s.e.audio == name: s.e = x
                    if isinstance(s, NotebookScreen) and s.saved and s.saved.audio == name: s.saved = x
            self.redraw(RD_FAST)

    # ---- live transcription at each pause while recording: each second the new audio is scanned (slate.wav_*);
    # a pause of 1 s after speech, of 0.6 s once 25 s have elapsed, or the quietest 0.1 s once 90 s have, cuts a
    # piece and sends it immediately. The pieces' words in order form the memo's text (the final piece is sent at
    # Stop). If offline, disabled, or any piece fails, the whole recording is sent after Stop instead. Saying
    # "stop recording" at the end of a piece stops the recording.
    QUIET = 1500   # a 0.1 s block whose loudest sample is under this is quiet (the memo is cleaned: silence is near 0)

    def live_busy(self, name):
        L = self.live
        return bool(L and L["name"] == name and (not L["fin"] or any(t is None for t in L["pieces"])))

    def live_bubbles(self):
        """The recording's words so far as bubbles: a piece joins the last one unless its words began LONG_PAUSE ms or
        more after the last words heard ended (their times: each piece's sentences); and whether a piece is still out."""
        L = self.live
        if not L: return [], False
        out, end, ss = [], None, L.get("sents", {})
        for k, t in enumerate(L["pieces"]):
            if not t: continue
            sn = ss.get(k) or []
            if not out or (sn and end is not None and sn[0]["start"] - end >= LONG_PAUSE): out.append(t)
            else: out[-1] += " " + t
            if sn: end = sn[-1]["end"]
        return out, any(t is None for t in L["pieces"])

    def live_step(self):
        L, vo = self.live, self.rec_voice
        if not L or not vo or vo["state"] != "rec" or vo.get("stream_on") or vo.get("stream_had") or not L["ok"] or time.monotonic() - L["t"] < 0.9: return
        L["t"] = time.monotonic()
        if not can_hear(self): L["ok"] = False; self.logm("journal: offline: the words after Stop, whole"); return
        p = audio_path(L["name"])
        info = slate.wav_info(p)
        if not info: return
        rate = info[0]
        n = info[2] - rate // 10 - L["cut"]
        if n < 2 * rate: return
        cp = audio_path(copy_name(L["name"], "kindle"))   # (the pauses found in the cleaned copy, where silence is near 0;
        ci = slate.wav_info(cp) if os.path.exists(cp) else None   # the pieces cut from the memo as recorded, at the same places)
        pk = slate.wav_peaks(slate.wav_read(cp, ci, L["cut"], n) if ci and ci[2] >= L["cut"] + n else slate.wav_read(p, info, L["cut"], n), rate)
        q = 0
        for x in reversed(pk):
            if x >= self.QUIET: break
            q += 1
        voiced = sum(1 for x in pk if x >= self.QUIET)
        cut = None
        if q >= 10 and voiced >= 15: cut = len(pk) - q + 4   # (a pause now: the piece ends 0.4 s into it)
        elif len(pk) >= 250:   # (25 s: an earlier pause of 0.6 s will do)
            run = 0
            for i in range(len(pk) - 1, 50, -1):
                run = run + 1 if pk[i] < self.QUIET else 0
                if run >= 6: cut = i + 3; break
            if cut is None and len(pk) >= 900:   # (90 s with no pause: the quietest of the last 20 s)
                lo = len(pk) - 200
                cut = min(range(lo, len(pk)), key=lambda i: pk[i]) + 1
        if cut is not None: self.live_piece(L, p, info, L["cut"], int(cut * rate / 10))

    def live_piece(self, L, p, info, at, n):
        k = len(L["pieces"])
        L["pieces"].append(None)
        L["cut"] = at + n
        d = os.path.join(journal_dir(), ".tr")
        os.makedirs(d, exist_ok=True)
        pp = os.path.join(d, "live-%d.wav" % k)
        slate.wav_write(pp, slate.wav_read(p, info, at, n), info[0])

        off = int(at * 1000 / info[0])   # (where the piece starts in the memo: its words' times from there)

        def got(ok, text, sents):
            try: os.unlink(pp)
            except OSError: pass
            if self.live is not L: return
            for s_ in sents or []:
                s_["start"] += off; s_["end"] += off
                s_["words"] = [(w, a0 + off, b0 + off) for w, a0, b0 in s_["words"]]
            L.setdefault("sents", {})[k] = sents or []
            if not ok: L["ok"] = False; L["pieces"][k] = ""; self.logm("journal: a piece's words didn't come (%s)" % (text or "")[:60])
            else:
                text = (text or "").strip()
                m = STOP_SAID.search(text)
                if m and self.rec_voice and self.rec_voice.get("name") == L["name"] and k == len(L["pieces"]) - 1:
                    text = text[:m.start()].rstrip(" ,")
                    self.logm("journal: \"stop recording\" said: stopped")
                    self.voice_stop()
                L["pieces"][k] = text
            self.live_done(L)
            if self.visible: self.redraw(RD_FAST)
        self.transcribe(pp, got, times=True)

    def live_finish(self, e):
        """Stop: the last piece sent (what came after the last pause), or, if the pieces can't make it (offline, off,
        one failed), the whole recording sent as before."""
        L = self.live
        if not L or L["name"] != e.audio: return
        L["fin"] = True
        p = audio_path(e.audio)
        info = slate.wav_info(p)
        if L["ok"] and info and info[2] - L["cut"] > info[0] // 2:
            pk = slate.wav_peaks(slate.wav_read(p, info, L["cut"], info[2] - L["cut"]), info[0])
            if sum(1 for x in pk if x >= self.QUIET) >= 3: self.live_piece(L, p, info, L["cut"], info[2] - L["cut"])
        self.live_done(L)

    def live_done(self, L):
        if not L["fin"] or any(t is None for t in L["pieces"]): return
        name = L["name"]
        self.live = None
        if not L["ok"] or not L["pieces"]:
            if auto_transcribe():
                for e in load():
                    if e.audio == name: self.transcribe_entry(e)
            self.after_change(name)
            return
        self.logm("journal: the words of %s came in %d piece%s" % (name, len(L["pieces"]), "" if len(L["pieces"]) == 1 else "s"))
        ss = L.get("sents", {})
        self.after_transcribed(name, True, " ".join(t for t in L["pieces"] if t), [x for k in sorted(ss) for x in ss[k]])


STOP_SAID = re.compile(r"[\s,.;:!?-]*\b(?:stop|end|finish)(?: the)? recording[\s.!?]*$", re.I)


def take_image(a, name):
    """A picture the system handed over (its inbox) moved in with the others (images/); its name, or "" if none."""
    src = os.path.join(a.inbox_dir(), os.path.basename(name or ""))
    if not name or not os.path.exists(src): return name if name and os.path.exists(image_path(name)) else name or ""
    os.makedirs(os.path.join(journal_dir(), "images"), exist_ok=True)
    os.replace(src, image_path(os.path.basename(name)))
    return os.path.basename(name)


def file_inbox(a):
    """What the system handed Journal (slate's App(inbox=)): an entry of text ({"kind":"entry","text":…}), filed into the
    file as it is now. Anything else (such as legacy player bookmarks) isn't Journal's and is discarded."""
    items = a.inbox_items()
    if not items: return
    lines = read_lines()
    for path, it in items:
        if it.get("kind") == "entry" and isinstance(it.get("text"), str) and it["text"].strip():
            e = Entry()
            d, t = now_stamp()
            e.num = next_num()
            e.date, e.time, e.text = (it.get("date") or d)[:10], (it.get("time") or t)[:5], it["text"]
            lines = read_lines()
            lines.append(e.line())
            write_lines(lines)
            a.logm("journal: filed an entry (#%d)" % e.num)
        else: log("journal: an inbox item that isn't an entry (%s): dropped" % it.get("kind", "?"))
        try: os.unlink(path)
        except OSError: pass
    a.J = load()


app = JournalApp()


def goto_quick(a, image=""):   # a quick note (the control center's Dream catcher, a screenshot's picture: in its inbox)
    image = take_image(a, image) if image else ""
    if a.in_hello and len(a.stack) == 1:   # (opened over another app: the note alone; its Done goes back there)
        a.replace_top(EntryScreen, None, True, image)
    elif not any(isinstance(s, EntryScreen) for s in a.stack):
        a.push(EntryScreen, None, True, image)
    else: a.logm("journal: a quick note: an entry is open already")


def goto_voice(a, mode=""):   # (`shot journal+voice[:paused|held|continuous|offrecord]`: full-screen voice notebook)
    a.push(NotebookScreen, None, None, mode)


def goto_record(a):
    """The headset's voice button (cyberslate.c journal_voice_press): opens full-screen New Entry in State C
    (Continuous: On) over whatever is in front; if already on NotebookScreen, toggles Continuous <-> Paused."""
    if isinstance(a.top(), NotebookScreen) and a.top().saved:   # (a memo whose turn has ended: a new one in its place)
        a.replace_top(NotebookScreen, None, True)
        return
    if isinstance(a.top(), NotebookScreen):
        top = a.top()
        if top.dock.holding or top.dock.continuous:
            top.pause_capture()
        elif top._dock_enabled():
            top.dock.continuous = True
            top.dock.timer_start()
            top.dock.sync_capturing(True)
            a.voice_resume()
            a.redraw(RD_FAST)
        else:
            a.rec_voice = None
            top.enter()
            a.redraw(RD_FAST)
        return
    if a.in_hello and len(a.stack) == 1:
        a.replace_top(NotebookScreen, None, True)
    else:
        a.push(NotebookScreen, None, True)


def goto_words(a, mode=""):   # (`shot journal+words[:segments|offrecord]`: the newest voice memo's words, whole)
    if mode in ("segments", "offrecord"):
        d, t = now_stamp()
        e = Entry()
        e.num, e.date, e.time, e.audio, e.secs, e.heard = 296, d, t, "V-preview-segments.wav", 42.0, True
        e.text = (
            "Walking back along the ridge trail. The unified push-to-talk dock feels consistent across Journal and Assistant.\n---\n"
            "Second push-to-talk segment: tapping a word replays just that bubble and underlines the spoken sentence.\n---\n"
            "Third thought before heading home: separate segments with a clean rule in the full-screen transcript view."
        )
        if mode == "offrecord":   # (a memo with a gap off the record: the bar among its words)
            parts = e.text.split("\n---\n")
            e.text = "\n---\n".join([parts[0], gap_line({"at": 9000, "from": "14:14", "to": "14:21"}), parts[2]])
        a.push(WordsScreen, e)
        return
    v = [e for e in a.J if e.audio]
    if v: a.push(WordsScreen, v[-1])


def goto_journal_entry(a, n="0"):   # (`shot journal+journal_entry`: the first entry of the file)
    if a.J: open_entry(a, a.J[min(int(n) if n.isdigit() else 0, len(a.J) - 1)])
