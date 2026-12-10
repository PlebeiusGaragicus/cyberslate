"""
Journal — the CyberSlate's journal (docs/guide/journal.md): entries written here and quick notes (the control center's
Dream catcher, over whatever is in front; a screenshot's "Journal entry", with its picture). Nothing else: the
players' bookmarks, which were here from 2026-11-13, are each player's own since 2026-11-29 (the user: "Journal should
only contain the journal, no more bookmarks"). Python since 2026-11-29, with no C of its own.

Voice memos are entries too (2026-11-30; the user: "Perhaps now is a good time to join Journal and Voice Memo into
one app. I'd like to keep the look and feel of the Journal app.. entries that are voice should just have an icon..
showing the transcription"): a new entry's Voice memo button records through the Bluetooth headset's microphone
(slate's App.record: a beep in the headset says it listens; Stop ends it), the recording is kept in audio/ and its
words, by ABVStudio's transcription over Wi-Fi, become the entry's text (what was typed before stays above them). In
the list a voice entry has a microphone under its time; opened, its player over the first lines of its words (a tap:
all of them, a page that scrolls). A voice memo's text is not edited (2026-12-02, the user: "I do want to remove the
ability to edit voice memos"). Voice Memo, the C app of 2026-11-28, is gone: its memos were moved here
(rossini/migrations/003-voicememo.sh).

The file: journal.jsonl in the app's data folder (app.data: /mnt/us/rossini/journal/ on the Kindle), a line each:
{"date":"YYYY-MM-DD","time":"HH:MM","text":…[,"image":…][,"audio":NAME,"secs":S[,"heard":1][,"rec":1][,"blank":1]]} (a
"suggest" from before 2026-12-02, the Assistant's offers, is dropped when its line is next written; heard: its
words are in the text; rec: being recorded; blank: the transcriber heard no words in it, so it isn't sent again by
itself: until 2026-11-30 a memo of noise was sent each time Journal opened, for ever). A voice memo is an entry from its first second (2026-11-30, the user:
"even if the Kindle power ran out in the middle of a 30-minute voice memo"): rossini-mic writes its WAV as it records,
and an entry still "rec" with no recording going on (a power cut, a crash) is mended when Journal next runs: its
length from the file, which has all but the last 2 s. Its words come by themselves when Wi-Fi is up, now or when it
comes back (its page in Apps, hold its tile: "Auto-send for transcription" (it was "Transcribe by itself"), app.json's switch "auto"; the app's sync, which rossini runs when Wi-Fi
comes up, at the sleep's wakes and from the control center's Sync). Only this app writes it; every change still reads the file
again, changes its own line (found by what it was) and writes it back whole (another process of it, a sleep's: the
same way); a line it can't read is kept as it is, and so is a bookmark's line from before (one with "app": not
shown; tools/migrate-journal-bookmarks.py moves those to their players).

Voice capture (2026-11-30 evening, docs/proposal-voice-capture.md): the headset's button records over whatever is in
front, a sheet with a glyph of dots that moves with the voice (2026-12-02), Stop and the words as they come (a piece
sent at each pause; "stop recording" said stops it). Since 2026-12-04 evening the sheet is laid out as Voice mode's
call: ‹ Stop at its top (bold, in a pill), your words in a dotted bubble that grows with each piece (a long pause: a
new bubble), the glyph at its foot; "Recording · 1:20" under the words, its time in tens of seconds. After Stop it is
saved, the sheet goes and a note says so, with Wi-Fi or without (2026-12-05, the user: "there's little reason to have
this pop up at all": on Wi-Fi its words come, then the agent's brief, by themselves; the memo's screen has Continue
with Agent). Until then a card after Stop on Wi-Fi offered Start a conversation, Save voice note and a bin. A voice
entry plays with the audio players' controls.

Journal is the inbox (2026-12-02, the user: "the journal is basically my inbox … send this to my agent"): an entry
with words has Share with Agent at its foot, a new conversation with the Agent that begins with them (a call through
the headset; the chat when there is none). It took the place of Start a conversation and Send to Assistant ("it's
the same thing"); the Assistant's offers on an entry (a to-do, an event, a reminder: "To sort") went with it: the
Agent has those tools itself now, and asks before it uses them.

List: newest first, each day under a small centred heading; each entry its time on the left (a picture: a small
framed one) and up to 4 lines. It scrolls under the finger in pops (rossini's scroll view). An entry: its day and
time (tap: the month), its text; at its foot Share with Agent and a small bin, which asks in a card before anything
goes (kit.Confirm: the slate's rule for a delete since 2026-12-02); emptied, it's deleted (a voice entry only by the
bin: its recording goes with it).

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


# A voice memo's files (2026-12-04, the user: "keep the raw audio for use in transcription" and "tap on a word and jump
# to that time in the voice memo"): audio/NAME.wav as recorded (since 2026-12-04 not cleaned: what the transcriber hears
# best, docs/eval-2026-12-04-voice-isolation.md; before then it was the Kindle's cleaned one and the only one),
# NAME.kindle.wav the same cleaned on the Kindle as it recorded (RNNoise: what is played, as memos always sounded),
# NAME.words.json its sentences with each word's time (slate.Spoken). (A choice of sounds to hear, with a third cleaned
# on ABVStudio, lived for an hour: the user, "It's a bad feature.. I honestly hear no difference".)
def copy_name(name, kind): return name[:-4] + "." + kind + ".wav"
def words_path(name): return audio_path(name[:-4] + ".words.json")
def brief_path(name): return brief.path_of(audio_path(name))   # (its brief by the agent: brief.py)
def memo_files(name): return [audio_path(name), audio_path(copy_name(name, "kindle")), words_path(name), brief_path(name)]


def play_path(name):   # the cleaned copy when there is one (a memo since 2026-12-04), else the memo (cleaned already)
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


class Entry:
    def __init__(self):
        self.num = 0                      # monotonic entry number (#1, #2, …; kept in journal/last like Tickets)
        self.date, self.time, self.text, self.image = "", "", "", ""
        self.audio, self.secs = "", 0.0   # a voice memo: its recording (in audio/), its length
        self.heard = False                # … its words are in the text (the transcript came)
        self.rec = False                  # … being recorded (or cut short: mend())
        self.redo = False                 # … its words to be fetched again (cut at 4,095 bytes before 2026-11-30)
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
        if self.audio and self.blank and not self.heard: d["blank"] = 1
        if self.audio and self.seen: d["seen"] = 1
        return json.dumps(d, ensure_ascii=False, separators=(",", ":"))


def parse(line):
    try:
        d = json.loads(line)
    except ValueError:
        return None
    if not isinstance(d, dict) or not isinstance(d.get("date"), str) or not isinstance(d.get("text"), str): return None
    if isinstance(d.get("app"), str) and d["app"]: return None   # (a player's bookmark from before: not Journal's, kept in the file)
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


def ensure_numbers():
    """Assign monotonic numbers chronologically to any journal entries that lack 'n' yet, and keep journal/last in sync."""
    raw = read_lines()
    parsed = [(i, parse(l)) for i, l in enumerate(raw)]
    un = [(i, e) for i, e in parsed if e is not None and e.num <= 0]
    hi = max([read_last_num()] + [e.num for _, e in parsed if e is not None])
    if not un:
        if hi > read_last_num(): write_last_num(hi)
        return
    un.sort(key=lambda pair: (pair[1].date, pair[1].time, pair[0]))
    for i, e in un:
        hi += 1
        e.num = hi
        raw[i] = e.line()
    write_lines(raw)
    write_last_num(hi)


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
    what came before the old words (where the new ones begin in it), the old words replaced."""
    if e.redo:
        k = e.text.find(text[:40]) if len(text) >= 40 else -1
        return ((e.text[:k] if k >= 0 else "") + text).strip()
    return (e.text + "\n" + text).strip()


def time_label(hm):   # "9:14 PM"
    try: h, m = (int(x) for x in hm.split(":"))
    except ValueError: return ""
    return "%d:%02d %s" % (h % 12 or 12, m, "AM" if h < 12 else "PM")


def now_stamp(): return time.strftime("%Y-%m-%d"), time.strftime("%H:%M")


def clock_label(secs):   # "0:12", "12:05"
    s = int(round(secs))
    return "%d:%02d" % (s // 60, s % 60)


def auto_transcribe():   # (app.json's switch "auto", on Journal's page in Apps: hold its tile)
    return app.setting("auto", True)


def brief_on():   # (app.json's switch "brief": each memo's words to the Studio's own model for a brief; on unless turned off)
    return app.setting("brief", True)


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


def mend(a):
    """Voice memos left "rec" with nothing recording them (the Kindle died, the app crashed): their length from the
    file, its header put right; one with no audio loses it (and goes, if it has no words either). A file still
    growing (written to in the last 10 s: another process of Journal records it) is left alone. And words cut at
    4,095 bytes (an entry opened in the editor before 2026-11-30 was saved so): fetched again (redo)."""
    live = a.rec_voice["name"] if a.rec_voice else ""
    for e in load():
        if e.audio and e.heard and not e.redo and len(e.text.encode("utf-8")) == 4095:
            e.redo, e.heard = True, False
            a.logm("journal: %s's words were cut at 4 KB: fetched again" % e.audio)
            change(e, e.line())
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
            a.logm("journal: a voice memo cut short, mended (%s, %s)" % (os.path.basename(p), clock_label(secs)))
            change(e, e.line())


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
    """What a row of the list measures and draws: the text's first ROW_CHARS (#184: a 10-minute memo is ~10,000; every
    row's whole text was measured as Journal opened), cut at a word so the row's "…" is where it was."""
    t = e.text or " "
    if len(t) <= ROW_CHARS: return t
    k = t.rfind(" ", 0, ROW_CHARS)
    return t[:k if k > 0 else ROW_CHARS] + " …"


class List(kit.ListScreen):
    name = "journal"
    swipe_back = False   # (a swipe right on the list does nothing: the header's ✕ closes Journal)

    def enter(self):
        kit.ListScreen.enter(self)
        os.makedirs(journal_dir(), exist_ok=True)
        self.msg = ""
        mend(self.app)
        ensure_numbers()
        self.app.J = load()
        self.app.after(0.4, self.sync_waiting)   # (after the first frame: #184, the list first, then the work)
        pv = os.environ.get("KAPPS_JOURNAL_OPEN") if self.app.preview else None   # (previews: entry N of the file open)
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

    def measure(self, items):   # (every row's measures asked at once: its first words, all a row shows: #184)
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
            d.text(SANS, TEXT_PT, TEXT_X, ty, GRAY, "Recording…" if j.rec else "Voice memo · %s%s" % (clock_label(j.secs), " · transcribing…" if j.audio in a.transcribing else " · no words heard" if j.blank else ""))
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
        d.text_box(SEMI, 15, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No entries yet")
        d.text_wrap(SANS, 11, MARGIN + 40, 410, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                    "Tap + to write or record one, or Dream catcher in the control center from anywhere.")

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


# ---- an entry: its day and time, its text; at its foot Share with Agent and the bin ----------------------------------
DATE_H, PIC_W, PIC_H = 70.0, 200.0, 270.0
VOICE_H = kit.Player.H   # a voice memo's player (the audio players' controls: kit.Player), over its words
HOT_DATE, HOT_DEL, HOT_VOICE, HOT_SHARE, HOT_TRANS, HOT_WORDS, HOT_PIC = 2, 3, 4, 5, 6, 7, 20
FOOT_Y = DH - 96.0       # an open entry's foot: Share with Agent at its left, the bin at its right
SHARE_W = 310.0
WORDS_LINES = 6          # a voice memo's words on its own screen: this many lines (a tap: all of them)
_eds = [0]


def open_entry(a, e):   # (a voice memo has a screen of its own: its player, its words to read, nothing to type)
    a.push(VoiceEntryScreen if e.audio else EntryScreen, e)


def first_words(t, n=8):
    w = t.split()
    return " ".join(w[:n]) + ("…" if len(w) > n else "")


def draw_date(d, a, y, date, tm):   # the day (a tap: the month) and the time, a rule under them
    d.text_box(SEMI, 10, MARGIN, y, 170, DATE_H, LEFT, DARK, "Date")
    d.text_box(SEMI, 11, MARGIN + 170, y, DW - 2 * MARGIN - 170, DATE_H, LEFT, BLACK, "%s · %s" % (a.date_label(date), time_label(tm)))
    d.hot(HOT_DATE, MARGIN, y + 4, DW - MARGIN - MARGIN, DATE_H - 8, 14)
    d.hline(MARGIN, DW - MARGIN, y + DATE_H + 4, 1.5, LIGHT)


def draw_foot(d, share, bin=True):
    """An open entry's foot: Share with Agent (an entry with words) and, small and off to the side, the bin (the user,
    2026-12-02: "The 'Delete this entry' button is too big.. it should have a trash can icon and be smaller (off to
    the side)"; every entry's is in its header since 2026-12-05: BIN False)."""
    if share: d.small_button(HOT_SHARE, MARGIN, FOOT_Y, SHARE_W, kit.TRASH_H, "Share with Agent")
    if bin: kit.trash_button(d, HOT_DEL, DW - MARGIN - kit.TRASH_W, FOOT_Y)


def talk(a, e, ev=None):
    """Share with Agent (2026-12-04, the user: "shouldn't immediately start a call..
    it should show text chat or voice mode option, then we should see the (journal 10:30pm x) chip and I should see all
    the options for a new thread … I want to edit settings before the conversation starts"): a card asks Text chat or
    Voice mode; either opens the Agent's new thread with the entry as its content (a chip with its ×: the whole text
    given to the model, as an article is), its options to set, nothing said yet. Until then it began a call at once."""
    title = "Journal · %s %s" % (a.date_label(e.date), time_label(e.time))
    md = "# %s\n\n%s\n" % (title, e.text.strip())
    key = "journal:" + (e.audio or "%s %s" % (e.date, e.time))

    def go(start):
        a.logm("journal: shared with the Agent (%s), %s" % (e.audio or e.time, start))
        a.chat_about(title, md, key, start=start)
    a.backdrop()
    a.push(ShareCard, ev.y if ev is not None else DH, lambda: go("chat"), lambda: go("voice"))


class ShareCard(kit.Confirm):
    """Share with Agent's question: Text chat or Voice mode, in a card over the screen blurred (kit.Confirm's: in the
    half the finger wasn't in; a tap beside it, ‹ or a swipe right: nothing)."""
    name = "journal_share"

    def __init__(self, app, at_y, on_chat, on_voice):
        kit.Confirm.__init__(self, app, "Share with Agent", "Its words go with it. Set the model and the rest before you begin.",
                             on_voice, "Voice mode", at_y, None)
        self.on_chat = on_chat

    def draw(self, d):
        x, y, w, h = (DW - kit.CONFIRM_W) / 2, self.y, kit.CONFIRM_W, kit.CONFIRM_H
        d.backdrop()
        d.round_rect(x, y, w, h, 34, WHITE)
        d.round_frame(x, y, w, h, 34, 3, BLACK)
        d.text_box(BOLD, 14, x + 30, y + 26, w - 60, 60, CENTRE, BLACK, self.title)
        d.text_wrap(SANS, 10, x + 40, y + 94, w - 80, 2, 0, CENTRE, DARK, self.note)
        bw = (w - 60 - 20) / 2
        d.button(kit.HOT_CONFIRM_NO, x + 30, y + h - 34 - 88, bw, 88, "Text chat", 1)
        d.button(kit.HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 34 - 88, bw, 88, "Voice mode", 1)

    def event(self, e):
        if e.type == "tap" and e.hot == kit.HOT_CONFIRM_NO: self.app.pop(); self.on_chat(); return
        kit.Confirm.event(self, e)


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
        # (no Done: ‹ keeps what was typed; a written entry's bin in the header, as a memo's, 2026-12-05, the user: "it
        # should be consistent. We don't need a 'Done' button on the top bar, and we should move the trash icon there")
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
            with d.when("kb_off"): draw_foot(d, bool(self.e.text.strip()), bin=False)

    def event(self, e):
        a = self.app
        if self.pic_view:   # the picture whole: a tap back
            if e.type == "tap": self.pic_view = False; a.redraw(RD_FAST)
            return
        if e.type == "date": self.date = e.data.get("ymd") or self.date; a.redraw(RD_FAST); return
        if e.type == "tap" and e.hot == HOT_PIC and self.image(): self.pic_view = True; a.redraw(RD_FAST); return
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.close(); return
        if e.hot == HOT_DATE: a.datepick(self.date); return
        if e.hot == HOT_VOICE and self.can_voice: VoiceScreen.over(a, self); return
        if e.hot in (HOT_SHARE, HOT_DEL) and self.e:
            self.commit()   # (what was typed is kept first: it is what goes to the Agent, and what Cancel comes back to)
            if not self.e: self.skip = True; a.pop(); return   # (it was emptied: gone already)
            if e.hot == HOT_DEL: ask_delete(self, e)
            elif self.e.text.strip(): talk(a, self.e, e)

    def leave(self):
        if not self.skip: self.commit()   # (closed some other way: Apps opened, the Kindle asleep)


def timed_words(a, e, w, pt):
    """Memo E's words as d.rich draws them at width W, size PT, matched to their times (NAME.words.json): ([(word boxes
    [(x, y, w, h)], its time ms or None, its sentence or -1)], [each sentence's start ms]), [] when it has no times.
    Built once a text (difflib: what was typed with it, or words told apart, just have no time of their own)."""
    md = memo_md(e)
    key = (e.audio, w, pt, md, os.path.getmtime(words_path(e.audio)) if os.path.exists(words_path(e.audio)) else 0)
    c = TIMED.get((e.audio, w, pt))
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
    TIMED[(e.audio, w, pt)] = (key, out, starts)
    return out, starts


def line_tops(a, w, md, pt):   # the lines' tops of MD as d.rich draws it at width W
    c = a.rich_cuts(w, md, pt, 1.0)
    t = [t for t in c[1:] if t < c[0] - 0.5]
    return (t if t and t[0] < 0.5 else [0.0] + t), c[0]


TIMED = {}   # (audio, width, size) → (what it was built from, the words' map, the sentences' starts)


def memo_md(e): return e.text.strip().replace("\n", "\n\n")   # (what was typed with it: a paragraph of its own)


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


# the memo's screen (2026-12-05): its words in a box of BOX_LINES lines that reads along; the brief under it
BOX_PT, BOX_LINES, BRIEF_PT = 10.0, 4, 9.5
TAIL_H = 16.0            # (the words' bubble's tail, under it: d.bubble, the chats')
HOT_BRIEF, HOT_MORE, HOT_CONT, HOT_MAKE, HOT_READ = 8, 9, 10, 11, 12


class VoiceEntryScreen(Screen):
    """A voice memo, opened (2026-12-02, the user: "there's the player UI at the top.. but we should see a few lines
    of the transcription.. and when tapped it should open up to a full screen view"; 2026-12-05: the player shrunk to
    two rows, "playback slider on the left 2/3rd width, move the play and skip buttons onto that same row", the bin in
    the header, the words' box reading along, the agent's brief under it). Top down: the header (‹, Voice memo, the
    bin: a card asks), its day and time (a tap: the month), the players' controls (kit.Player compact), its words in a
    box (BOX_LINES lines; while it plays the sentence heard is underlined there and the box turns a page when it runs
    past its last line; a tap anywhere on the box opens them all, WordsScreen, where a tap on a sentence plays from it:
    the box itself never seeks), then the brief (brief.py: its kind and title, its points, the drafts, an answer and
    its sources; Read it all › when longer than the room) and Continue with Agent (the Agent's chat begun with the
    voice-memo skill, the words and the brief as its answer). With "Agent brief" off: Share with Agent at the foot, as
    before. Nothing here is typed: a memo's words are what was said."""
    name = "journal_memo"

    def __init__(self, app, entry):
        Screen.__init__(self, app)
        self.e, self.skip, self.cur, self.i0, self.box = entry, False, -1, 0, (0.0, 0.0, 0.0, 0.0)
        self.shown: "tuple | None" = None   # (what the words' box shows now: view())

    def enter(self):
        a = self.app
        self.player = kit.Player(a, play_path(self.e.audio), self.e.secs, busy=lambda: "A recording is on" if a.rec_voice else None, compact=True)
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
        m, starts = timed_words(a, self.e, self.box_w(), BOX_PT)
        if not m: return
        self.cur = -1 if ms < 0 else sentence_at(starts, ms)
        v = self.view()
        if v == self.shown: return
        x, y, w, h = self.box
        a.redraw(slate.RD_QUIET)   # (the box alone)
        a.update(x, y, w, h, "GL16")

    def tops(self): return line_tops(self.app, self.box_w(), memo_md(self.e), BOX_PT)[0]

    def view(self):
        """What the words' box shows: (markdown, its first line's top, the bottom, underline, the sentence heard). The box shows BOX_LINES
        lines from i0, the sentence heard underlined; it turns its page to keep the word heard in sight (2026-12-05
        evening, the user: "as long as we can get it to accurately switch views such that long sentences update then
        it's fine - just like a page turn"). The pages are fixed, BOX_LINES lines each, and the box shows the one the
        word heard is on (the user, later: "it's a page turn, not a line scroll": it used to start at a sentence's
        first line, and moved by a line or two)."""
        a, e, bw = self.app, self.e, self.box_w()
        md = memo_md(e)
        tops, total = line_tops(a, bw, md, BOX_PT)
        if self.cur >= 0:
            m, _ = timed_words(a, e, bw, BOX_PT)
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
        # (2026-12-05 evening, the user: "remove the top row with 'Date' and the voice memo title... move the title to
        # the top bar replacing 'Voice memo' and allow it to flow into '...'": the brief's title in the header, cut
        # with … by the bin; its day and time at the head of the brief's box. The words in the chats' dotted bubble,
        # the brief in a solid box)
        a, e = self.app, self.e
        d.clear(WHITE)
        d.header_n(entry_header(e, "Voice memo"), [("trash", HOT_DEL)])
        y = HEADER_H + 10
        self.player.draw(d, y)
        y += kit.Player.H_COMPACT
        y = self.draw_words(d, y) + 18
        if not brief_on():
            d.text_box(SEMI, 9.5, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "%s · %s" % (a.date_label(e.date), time_label(e.time)))
            draw_foot(d, bool(e.text.strip()), bin=False); return
        self.draw_brief(d, y)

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
        m, _ = timed_words(a, e, bw, BOX_PT)
        more = len(tops) > BOX_LINES
        h = min(len(tops), BOX_LINES) * lh * 1.18 + 28 + (30 if more or m else 0)
        self.box = (x - 4, y - 4, w + 8, h + TAIL_H + 8)
        d.fill_rect(*self.box, WHITE)
        d.bubble(x, y, w, h, 20)
        d.rich(x + 24, y + 14, bw, md, BOX_PT, y0, y1)
        if m and ul: underline(d, m, self.cur, x + 24, y + 14, y0, y1)
        if more or m: d.text_box(SEMI, 8, x + 24, y + h - 38, bw, 30, slate.RIGHT, DARK, "Read along  ›" if m else "Read it all  ›")
        d.hot(HOT_WORDS, x, y, w, h, 20)
        return y + h + TAIL_H

    def draw_brief(self, d, y):
        """The agent's brief from Y down to the foot: its text (Read it all › when it doesn't fit), Continue with Agent."""
        a, e = self.app, self.e
        x, w, foot = MARGIN, DW - 2 * MARGIN, FOOT_Y
        b = load_brief(e.audio)
        # (under a rule, its heading with Continue with Agent beside it, then the brief the full width; cut where the
        # screen ends, "Continue reading ›" in the corner: 2026-12-05 evening, the user: "I don't want the assistant
        # summary to be in a box … # Agent synopsis (Continue with Agent >) … Continue reading > (small along the
        # bottom right)")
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
            room = DH - 4 - y   # (to the screen's foot: "Continue reading ›" the last line's own height under it)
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
        if e.text.strip(): draw_foot(d, True, bin=False)

    def event(self, e):
        a = self.app
        if e.type == "date" and e.data.get("ymd"):   # (moved to another day: kept at once)
            self.e.date, self.e.h = e.data["ymd"], 0
            change(self.e, self.e.line())
            lst = a.stack[0] if a.stack and isinstance(a.stack[0], List) else None
            if lst: lst.reveal = self.e
            a.redraw(RD_FAST); return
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
        if e.hot == HOT_SHARE and self.e.text.strip(): self.player.stop(); talk(a, self.e, e); return
        if e.hot == HOT_DEL: self.player.stop(); ask_delete(self, e)


def continue_chat(a, e):
    """Continue with Agent (2026-12-05, the user: "open up a chat with the `/voice-memo` skill, then our transcription,
    then the agent reply.. and we can just continue the conversation"): the Agent's chat begun with the memo's words
    and the brief as its answer, on the Studio's default model; the next question the user's."""
    b = load_brief(e.audio)
    if not brief.ready(b): return
    a.logm("journal: continued with the Agent (%s)" % e.audio)
    a.chat_seeded(brief.chat_question(e.text, memo_label(e)), brief.markdown(b), key=e.audio)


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
    PER = 5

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
    With its words' times (NAME.words.json; 2026-12-04, the user: "tap on a word and jump to that time in the voice
    memo", and the sentence heard underlined as it plays): a tap on a word plays from it; while it plays the sentence
    being heard is underlined and kept in view; the header's Pause / Play. The words shown are the entry's text, each
    matched to the timed words (difflib: what was typed with it, or words told apart, just have no time of their own)."""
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


# ---- a voice memo being recorded: a sheet with the voice's glyph, Stop and the words as they come ---------------------
# (2026-11-30, the user: "The recording screen has nothing else on it", a sheet over what was in front "the edges
# blurred", the words at each pause, "stop recording" said ends it; then "Save as" with "Start a conversation")
REC_H = 110.0
HOT_REC, HOT_CANCEL, HOT_STOP = 1, 2, 3
# your words as they come (2026-12-04, the user: "it would be nice to see my snippets after they come back with words in
# speech bubbles, like my prompts do in agent chat mode", "the user's speech bubble grow new words instead of having
# separate bubbles.. but long pauses get whole new bubbles"): the chats' dotted bubble, the newest at the foot over the
# glyph; a piece whose words start LONG_PAUSE ms or more after the last one's ended begins a new one
LONG_PAUSE = 3000
BUB_PT, BUB_PX, BUB_PY, BUB_TAIL, BUB_GAP = 11.0, 18.0, 10.0, 16.0, 14.0

# Voice glyph box dimensions (drawn natively via d.vglyph / rossini's vglyph.c).
GL_COLS, GL_ROWS, GL_P = 52, 8, 12.0
GL_W, GL_H = GL_COLS * GL_P, (2 * GL_ROWS + 1) * GL_P


def last_lines(a, text, w, n, pt=11.0):
    """TEXT's end that fits N lines W wide (the words so far: the newest shown)."""
    if a.text_lines(SANS, pt, w, text) <= n: return text
    words = text.split(" ")
    lo, hi = 0, len(words)
    while lo < hi:   # (the fewest words cut from the front)
        m = (lo + hi) // 2
        if a.text_lines(SANS, pt, w, "… " + " ".join(words[m:])) <= n: hi = m
        else: lo = m + 1
    return "… " + " ".join(words[lo:])


def rec_label(secs):   # "Recording · 1:20": the time recorded, in tens of seconds
    return "Recording · %s" % clock_label(int(secs) // 10 * 10)


def draw_bubbles(d, a, bubs, out, x, top, w, bottom):
    """Your words as bubbles BUBS (OUT: a piece still out, "…" after the last), the newest ending at BOTTOM; the oldest
    that fits only in part shows its end."""
    if out: bubs = bubs[:-1] + [(bubs[-1] + " …") if bubs else "…"]
    tw, lh = w * 0.9 - 2 * BUB_PX, a.line_h(SANS, BUB_PT)
    fit, need = [], 0.0
    for t in reversed(bubs):
        n = a.text_lines(SANS, BUB_PT, tw, t)
        h = n * lh + 2 * BUB_PY + BUB_TAIL + BUB_GAP
        if need + h > bottom - top:
            n = int((bottom - top - need - 2 * BUB_PY - BUB_TAIL - BUB_GAP) / lh)
            if n >= 1: fit.append((last_lines(a, t, tw, n, BUB_PT), n * lh + 2 * BUB_PY + BUB_TAIL + BUB_GAP))
            break
        fit.append((t, h)); need += h
    y = bottom - sum(h for _, h in fit)
    for t, h in reversed(fit):
        bw = min(a.text_w(SANS, BUB_PT, t), tw) + 2 * BUB_PX
        bx = x + w - bw
        d.bubble(bx, y, bw, h - BUB_GAP - BUB_TAIL, 20)
        d.text_wrap(SANS, BUB_PT, bx + BUB_PX, y + BUB_PY, bw - 2 * BUB_PX + 1, 0, 0, LEFT, BLACK, t)
        y += h


class VoiceScreen(kit.SheetScreen):
    """The recording (JournalApp.voice_start as it opens; the headset says "Recording..."), a sheet (kit.SheetScreen):
    the voice's glyph, Stop, what it is doing, the words so far. Stop, the headset's button, the power button or "stop
    recording" said end it, nothing else (a swipe right, a tap beside it, the swipe up home: nothing, 2026-12-05);
    then it is saved and the sheet goes, a note saying so (JournalApp.voice_on). UNDER: the entry it was started from (Journal's +: what was typed there goes
    first in its text); None: the headset's button, over whatever was in front."""
    name, ticks, title = "journal_voice", True, "Voice memo"

    def __init__(self, app, under):
        kit.SheetScreen.__init__(self, app)
        self.under = under
        self.gx = self.gy = 0.0
        self.say_at = (0.0, 0.0, 0.0, 0.0)   # the line that says what it is doing (refreshed alone as the time goes on)

    def enter(self):
        u = self.under
        if u: self.app.voice_start((self.app.text or "").strip(), u.date, u.time, u.pend_image)
        else: self.app.voice_start("", *now_stamp())

    def tick(self):
        """Each second: the words' next piece looked for; the time recorded said again when its tens of seconds change
        (2026-12-05, the user: "Recording · MM:SS" and "update the seconds every 10s"), that line alone refreshed."""
        a = self.app
        a.live_step()
        v = a.rec_voice
        if not v or v["state"] != "rec" or "t0" not in v: return
        m = rec_label(time.monotonic() - v["t0"])
        if m == v["msg"]: return
        v["msg"] = m
        if a.visible and a.top() is self:
            a.redraw(slate.RD_QUIET)
            a.update(*self.say_at, "GL16")

    def body(self, d, x, y, w, foot):
        """‹ Stop at the top left while it records; the glyph at the foot; over it what it is doing; above that your
        words in bubbles, the newest lowest (before it records, or when it couldn't: Record and Cancel)."""
        a, v = self.app, self.app.rec_voice
        st = v["state"] if v else "idle"
        gy = foot - 30 - GL_H
        self.gx, self.gy = x + (w - GL_W) / 2, gy
        d.vglyph(self.gx, self.gy, GL_ROWS, GL_COLS)
        if st in ("opening", "rec"): d.end_pill(HOT_STOP, kit.SHEET_X + 18, kit.SHEET_Y + 12, 60, "Stop")
        if st in ("idle", "err"):   # Record: an outlined pill with a dot
            y += 40
            lw = a.text_w(BOLD, 18, "Record")
            x0 = x + (w - lw - 64) / 2
            d.round_frame(x, y, w, REC_H, REC_H / 2, 3, BLACK)
            d.disc(x0 + 20, y + REC_H / 2, 20, BLACK)
            d.text_box(BOLD, 18, x0 + 64, y, lw + 10, REC_H, LEFT, BLACK, "Record")
            d.hot(HOT_REC, x, y, w, REC_H, REC_H / 2)
            say = (v or {}).get("msg") or "Tap Record, then talk"
            d.text_wrap(SANS, 10, x, y + REC_H + 18, w, 3, 0, CENTRE, DARK, say)
            d.small_button(HOT_CANCEL, x + w / 2 - 110, gy - 100, 220, 64, "Cancel")
            return
        L = a.live
        say = {"opening": "Opening the headset's microphone…", "saving": "Saving…"}.get(st) or (v or {}).get("msg") or ""
        if st == "rec" and L and not L["ok"]: say += " · the words come after Stop"
        self.say_at = (x, gy - 52, w, 40)
        d.text_box(SANS, 9.5, x, gy - 52, w, 40, CENTRE, DARK, say)
        top, bottom = y, gy - 64
        if self.under and self.under.text_now():
            d.text_wrap(SANS, 10, x, top, w, 1, 0, LEFT, GRAY, "With it: " + self.under.text_now())
            top += 48
        draw_bubbles(d, a, *a.live_bubbles(), x, top, w, bottom)

    def state(self): return self.app.rec_voice["state"] if self.app.rec_voice else "idle"

    def back(self):   # ‹, a swipe right, Cancel: out of it when nothing records; while it records, nothing (2026-12-05,
        # the user: no stray gesture may end a recording: Stop, the headset's button, the power button, "stop recording")
        a, st = self.app, self.state()
        if st in ("idle", "err"): a.rec_voice = None; a.pop(); return

    def tap(self, hot, e):
        a, st = self.app, self.state()
        if hot == HOT_CANCEL: self.back(); return
        if hot == HOT_STOP and st in ("opening", "rec"): a.voice_stop()
        elif hot == HOT_REC and st in ("idle", "err"): self.enter()
        else: return
        a.redraw(RD_FAST)

    def leave(self):   # (Apps, the Kindle asleep: what was said so far is kept, with what was typed under it)
        v = self.app.rec_voice
        if v and v["state"] in ("opening", "rec", "saving"):
            if self.under: self.under.skip = True
            self.app.voice_stop()


# ---- after Stop: back where it began ---------------------------------------------------------------------------------
def back_from(a, e, under=None, gone=False):
    """The recording's sheet (the top screen) closed: back where the recording began (the new entry it was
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
    """Voice memos whose words haven't come (and aren't on their way), or whose words have no times yet (a memo from
    before 2026-12-04: sent once more for them, its words kept): its times' file missing, looked for, not read (#184:
    reading every memo's times, ~45 KB of JSON each, took ~0.4 s of Journal's opening). J: the entries as read already."""
    return [e for e in (load() if J is None else J) if e.audio and not e.blank and not e.rec and e.audio not in a.transcribing
            and not a.live_busy(e.audio) and (not e.heard or not os.path.exists(words_path(e.audio)))]


def sync(a, done):
    """The app's sync (slate's App(sync=)): what waited for Wi-Fi sent for its words, then the memos with words and no
    brief given to the agent (brief.py), one at a time. rossini runs it when Wi-Fi comes up (app.json "online": 1), on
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
    def voice_start(self, text, date, tm, image=""):
        if self.rec_voice and self.rec_voice.get("e"): return   # (one is on)
        st = self.mic()
        if st == 0:
            self.rec_voice = {"state": "err", "msg": "The headset's microphone is off (Settings: hold Bluetooth, Headset mic)."}
            return
        os.makedirs(os.path.join(journal_dir(), "audio"), exist_ok=True)
        name = time.strftime("V-%Y%m%d-%H%M%S.wav")
        e = Entry()   # (in the file from the start: a power cut still leaves it, and the recording, mended later)
        e.num = next_num()
        e.date, e.time, e.text, e.image, e.audio, e.rec = date, tm, text, image, name, True
        change(e, e.line())
        self.rec_voice = {"state": "opening", "msg": "", "name": name, "e": e}
        self.live = {"name": name, "e": e, "cut": 0, "pieces": [], "ok": bool(auto_transcribe()), "fin": False, "t": 0.0}
        self.logm("journal: a voice memo: opening the microphone")
        # (the headset's button has started the recorder already, with these same wishes: cyberslate.c's
        # journal_voice_press; change them there too, or its early start is thrown away and this one begins again)
        self.record(audio_path(name), self.voice_on, wave=True, copy=audio_path(copy_name(name, "kindle")))   # (wave: the
        # glyph's numbers, VoiceScreen.wave; copy: the memo as recorded for the transcriber, the cleaned one to listen to)

    def voice_stop(self):
        if self.rec_voice and self.rec_voice["state"] in ("opening", "rec"):
            self.rec_voice["state"], self.rec_voice["msg"] = "saving", ""
            self.record_stop()
            if isinstance(self.top(), VoiceScreen) and self.visible:   # (the glyph's two-level frames leave their
                self.redraw(RD_FLASH)                                 # traces: one flash takes them, as dictation's)

    def voice_on(self, what, v):
        vo = self.rec_voice
        if not vo: return
        top = self.top()
        if what == "wave": return
        if what == "rec":
            vo["state"], vo["t0"] = "rec", vo.get("t0") or time.monotonic()
            vo["msg"] = rec_label(time.monotonic() - vo["t0"])
        elif what == "err" and wav_secs(audio_path(vo["name"])) > 0:   # (it stopped, but what it had is there: kept)
            self.logm("journal: the voice memo: %s (what was recorded is kept)" % v)
            self.voice_on("done", wav_secs(audio_path(vo["name"]), fix=True))
            return
        elif what == "err":
            vo["state"], vo["msg"] = "err", str(v)
            self.logm("journal: the voice memo: %s" % v)
            e = vo.pop("e", None)
            if e: change(e, None)   # (nothing was recorded: its entry goes; what was typed is still on the screen under)
            if not isinstance(top, VoiceScreen) and self.visible: self.toast(str(v))
        elif what == "done":
            e = vo["e"]
            e.secs, e.rec = float(v or 0), False
            change(e, e.line())
            self.rec_voice = None
            self.logm("journal: a voice memo saved (%s, %s)" % (e.audio, clock_label(e.secs)))
            self.live_finish(e)
            if isinstance(top, VoiceScreen):
                u = top.under
                if u: u.pend_image, self.text = "", ""
                self.J = load()
                back_from(self, e, u)   # (Wi-Fi or not, the same: its words and brief come by themselves)
                self.toast("Saved in Journal")
            else:   # (its sheet was closed under it: the power button, another app opened; still saved, and said)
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
            # times (the transcriber's plain JSON, as on 2026-12-04 before ndjson) are asked for again at the next sync)
            self.after_change(name)
            return
        asked = name in self.asked
        self.asked.discard(name)
        if ok and not text:   # (it was heard, and there are no words in it: noise, a breath. Not sent again by itself)
            self.logm("journal: no words were heard in %s" % name)
            for e in load():
                if e.audio == name and not e.heard:
                    e.blank = True
                    change(e, e.line())
                    break
            if asked and self.visible: self.toast("No words were heard in it")
            self.after_change(name)
            return
        if not ok:   # (said only when it was asked for by a tap: the sync tries again by itself)
            self.logm("journal: no words came back for %s (%s)" % (name, text[:80] or "nothing"))
            if asked and self.visible: self.toast(text if text and len(text) < 60 else "The transcript didn't come back")
            if self.visible: self.redraw(RD_FAST)
            return
        self.logm("journal: the words of %s: %d characters" % (name, len(text)))
        for e in load():
            if e.audio == name:
                e.text, e.heard = with_words(e, text), True
                e.redo = e.blank = False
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
            self.redraw(RD_FAST)

    # ---- the words at each pause, while it records (2026-11-30, the user: "Perhaps every break can auto send for
    # transcription"): each second the recording's new part is looked at (slate.wav_*); a pause of 1 s after some
    # speech, of 0.6 s once 25 s have gone by, or the quietest 0.1 s once 90 s have, ends a piece, sent at once; the
    # pieces' words, in order, are the memo's (its last piece sent at Stop: the words a few seconds after). Offline or
    # off, or a piece that failed: the whole recording instead, after Stop. "Stop recording" said at a piece's end stops it.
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
        if not L or not vo or vo["state"] != "rec" or not L["ok"] or time.monotonic() - L["t"] < 0.9: return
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
    file as it is now. Anything else isn't Journal's (a player's bookmark from before 2026-11-29): taken out of the way."""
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


def goto_voice(a):   # (`shot journal+voice`: a new entry, its voice memo being recorded)
    a.push(EntryScreen, None)
    a.push(VoiceScreen, a.top())


def goto_record(a):
    """The headset's voice button (cyberslate.c journal_voice_press): a memo recorded over whatever is in front (its
    sheet goes back there once it is saved), or the one being recorded stopped and saved."""
    if a.rec_voice and a.rec_voice["state"] in ("opening", "rec"):
        a.voice_stop()
        a.redraw(RD_FAST)
    elif isinstance(a.top(), VoiceScreen): a.top().enter()   # (its Record again, after an error)
    elif a.in_hello and len(a.stack) == 1: a.replace_top(VoiceScreen, None)
    else: VoiceScreen.over(a, None)


def goto_words(a):   # (`shot journal+words`: the newest voice memo's words, whole)
    v = [e for e in a.J if e.audio]
    if v: a.push(WordsScreen, v[-1])


def goto_journal_entry(a, n="0"):   # (`shot journal+journal_entry`: the first entry of the file)
    if a.J: open_entry(a, a.J[min(int(n) if n.isdigit() else 0, len(a.J) - 1)])
