"""
Quizme — study decks the AI writes, played alone on the slate (docs/guide/quizme.md). Basic learning powered by AI
study decks, not a game: no points.

Decks:   DATA/decks/NAME.jsonl (DATA: CYBERSLATE_HOME/quizme), newest first; + makes a new one.
         {"deck":"title","topic":"…what the user typed…","made":"YYYY-MM-DD"}, then a card a line:
         {"q":"…","a":"…","wrong":["…","…","…"],"why":"…"}. "deck" may be "" (the first making names it). Cards are
         only ever appended: a card's index is its place.
A deck:  its topic, what you've answered of it (the last answer to each card, from DATA/answers.jsonl), and Study all,
         Review the ones I missed, Add 10 more cards, Delete (it asks again).
A card:  the question, four choices A–D in a new order each time, and "Or type your own answer". A choice tapped shows
         the right one (black) and yours if it wasn't (a cross), and the card's why. A typed answer goes to the AI
         (right / partly / wrong and a few sentences), shown with the card's answer.
The end: how many right, the ones missed with their answers, Review them again.
Making cards: the AI writes them (streamed into DECK.jsonl.stream: the list counts them as they come), then a second
         pass checks them as an editor (DECK.jsonl.review), and they're appended. One deck at a time.
"""
import json
import os
import random
import time

import kit
import slate
from slate import (BLACK, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RD_FULL,
                   SANS, SEMI, WHITE, Screen, log)

# ---- the prompts ----------------------------------------------------------------------------------------------------
GEN_SYSTEM = (
    "You write study cards for someone learning a subject on an e-ink reader. Each card is a multiple-choice question "
    "with one correct answer and three wrong ones, and a short explanation. The learner can also answer in their own "
    "words, so every question must have a clear answer that can be stated in a sentence.\n\n"
    "Output JSON Lines only: one JSON object per line, nothing else (no Markdown, no code fences, no numbering, no "
    "commentary). Each card is:\n"
    "{\"q\": \"the question\", \"a\": \"the correct answer\", \"wrong\": [\"wrong 1\", \"wrong 2\", \"wrong 3\"], "
    "\"why\": \"why the answer is right, with a bit of context\"}\n\n"
    "Rules:\n"
    "- Ask about understanding: how things work and why, what causes what, how the parts fit together, what follows "
    "from what. Avoid trivia such as exact dates, figures or obscure names unless they matter.\n"
    "- Make each question stand on its own: say what it is about. For a past time or place, name the place and period.\n"
    "- Keep it short: q at most 200 characters, a and each wrong answer at most 90, why at most 280.\n"
    "- Prefer concrete, specific details and examples over textbook generalities (for everyday life in the past: what "
    "was in the pot, who did which work, what a wage bought).\n"
    "- The wrong answers must be things a learner might reasonably believe, clearly wrong to someone who knows the "
    "subject: common misconceptions and near misses. Never jokes or absurd options, never giveaway words like \"all\", "
    "\"only\", \"never\", \"exclusively\", and, for a past time or place, never anachronisms (nothing that didn't "
    "exist there yet). Write them in the same style and length as the correct answer, which must not be the longest or "
    "the most detailed. No \"all of the above\" or \"none of the above\".\n"
    "- Cover the topic broadly. No two cards may ask the same thing.\n"
    "- Be accurate. Leave out anything you are not sure of. Where experts disagree, ask about something that is "
    "settled.\n"
    "- Plain text inside the strings: no Markdown, no LaTeX.")

REVIEW_SYSTEM = (
    "You are an exacting editor of study cards. You get a topic and draft cards, one JSON object per line: "
    "{\"q\", \"a\", \"wrong\": [three wrong answers], \"why\"}. Check every card:\n"
    "1. If the question, the answer or the explanation is inaccurate or doubtful, correct it, or leave the card out.\n"
    "2. Replace every wrong answer that a learner could rule out without knowing the subject: jokes, absurd or silly "
    "options, options with giveaway words such as all, only, never or exclusively, options that don't fit the question, "
    "and, for a past time or place, anything anachronistic (it did not exist there yet, such as shopping malls, electric "
    "light or digital money in the 1700s). A replacement must be something a learner might really believe, and be "
    "wrong.\n"
    "3. Make sure no wrong answer is also correct, and that the correct answer isn't the longest or most detailed.\n"
    "4. Keep each card's meaning and the plain style. No Markdown.\n\n"
    "Output every card you keep, corrected, as JSON Lines in the same format and order, and nothing else.")

GRADE_SYSTEM = (
    "You are a friendly tutor. A learner answered a study card in their own words. Judge the meaning, not the wording "
    "or spelling. An answer that is correct but differs from the card's answer is right. An answer that has the main "
    "idea but misses or confuses an important part is partly right.\n\n"
    "Reply in plain text (no Markdown) in exactly this form:\n"
    "RIGHT, PARTLY or WRONG alone on the first line\n"
    "then two to four short sentences to the learner: what they got right, what is missing or mistaken, and one fact "
    "that deepens the answer. Speak to them as \"you\".")


# ---- the files ------------------------------------------------------------------------------------------------------
def clean(s):
    """Spaces at both ends gone, and any control character a space."""
    if not isinstance(s, str): return ""
    return "".join(" " if ord(c) < 0x20 else c for c in s).strip(" ")


class Card:
    def __init__(self, q, a, wrong, why):
        self.q, self.a, self.wrong, self.why = q, a, wrong, why

    @staticmethod
    def parse(line):
        """A card from its line, or None (no question or no answer)."""
        try:
            d = json.loads(line)
        except ValueError:
            return None
        if not isinstance(d, dict) or "deck" in d: return None
        q, a = clean(d.get("q")), clean(d.get("a"))
        if not q or not a: return None
        wr = [clean(w) for w in (d.get("wrong") or []) if isinstance(w, str)]
        wr = [w for w in wr if w][:3]
        why = clean(d.get("why")) if isinstance(d.get("why"), str) else ""
        return Card(q, a, wr, why or None)

    def json(self):
        d = {"q": self.q, "a": self.a, "wrong": self.wrong}
        if self.why: d["why"] = self.why
        return json.dumps(d, ensure_ascii=False, separators=(",", ":"))


def head_parse(line):
    """The deck's first line: (title, topic, made, want), or None."""
    try:
        d = json.loads(line)
    except ValueError:
        return None
    if not isinstance(d, dict) or not isinstance(d.get("deck"), str): return None
    t = d.get("topic") if isinstance(d.get("topic"), str) else ""
    m = d.get("made") if isinstance(d.get("made"), str) else ""
    w = d.get("want") if isinstance(d.get("want"), int) and d.get("want") > 0 else 0
    return d["deck"], t, m, w


def head_json(title, topic, made, want=0):
    d = {"deck": title, "topic": topic, "made": made}
    if want and want > 0: d["want"] = int(want)
    return json.dumps(d, ensure_ascii=False, separators=(",", ":")) + "\n"


class DeckInfo:
    def __init__(self, slug):
        self.slug, self.title, self.topic, self.made, self.want, self.n = slug, "", "", "", 0, 0

    def name(self): return self.title or self.topic or self.slug


def read_lines(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f: return f.read().split("\n")
    except OSError:
        return None


class Quiz:
    """What the screens share: the decks, the open deck, the session, the AI's work (one deck's cards at a time)."""

    def __init__(self, app):
        self.app = app
        self.decks = []
        self.cur = ""            # the open deck's slug
        self.info = DeckInfo("")
        self.cards = []
        self.last = []           # per card: the last answer's verdict: -1 none, 0 wrong, 1 partly, 2 right
        self.order, self.pos = [], 0
        self.rand = random.Random()
        self.gen_slug = self.gen_err_slug = self.gen_err = ""
        self.gen_job = 0
        self.gen_seen = 0
        self.gen_draft = None    # the first pass's cards, while the review runs
        self.gen_title = ""
        self.gen_want = 0

    # paths
    def dir(self): return self.app.data
    def deck_path(self, slug): return os.path.join(self.dir(), "decks", slug + ".jsonl")
    def make_dirs(self): os.makedirs(os.path.join(self.dir(), "decks"), exist_ok=True)

    def deck_info(self, slug):
        lines = read_lines(self.deck_path(slug))
        if lines is None: return None
        d = DeckInfo(slug)
        for i, ln in enumerate(lines):
            if not ln: continue
            if i == 0:
                h = head_parse(ln)
                if h:
                    d.title, d.topic, d.made, d.want = h
                    continue
            if '"q"' in ln: d.n += 1
        return d

    def load_list(self):
        self.decks = []
        try:
            names = os.listdir(os.path.join(self.dir(), "decks"))
        except OSError:
            return
        for nm in names:
            if len(nm) < 7 or not nm.endswith(".jsonl") or nm.startswith(".") or len(nm) - 6 >= 96: continue
            d = self.deck_info(nm[:-6])
            if d: self.decks.append(d)
        self.decks.sort(key=lambda d: (d.made, d.slug), reverse=True)   # (newest made first, then the newest stamp)

    def reload(self):
        self.info = self.deck_info(self.cur) or DeckInfo(self.cur)
        self.cards = []
        for i, ln in enumerate(read_lines(self.deck_path(self.cur)) or []):
            if not ln or (i == 0 and head_parse(ln)): continue
            c = Card.parse(ln)
            if c: self.cards.append(c)
        self.last = [-1] * len(self.cards)
        for ln in read_lines(os.path.join(self.dir(), "answers.jsonl")) or []:
            if not ln or self.cur not in ln: continue   # (most lines are other decks': not parsed)
            try:
                d = json.loads(ln)
            except ValueError:
                continue
            if not isinstance(d, dict) or d.get("deck") != self.cur: continue
            k, v = d.get("card"), VERDICTS.get(d.get("verdict"), -1)
            if isinstance(k, int) and 0 <= k < len(self.cards) and v >= 0: self.last[k] = v

    def count_last(self, v):   # cards whose last answer was V (-2: answered, any)
        return sum(1 for x in self.last if (x >= 0 if v == -2 else x == v))

    def log_answer(self, card, how, verdict, text=None):
        d = {"t": int(time.time()), "deck": self.cur, "card": card, "how": how, "verdict": verdict}
        if text is not None: d["answer"] = text
        try:
            with open(os.path.join(self.dir(), "answers.jsonl"), "a", encoding="utf-8") as f:
                f.write(json.dumps(d, ensure_ascii=False, separators=(",", ":")) + "\n")
        except OSError as e:
            log("can't write answers.jsonl:", e)
        v = VERDICTS.get(verdict, -1)
        if 0 <= card < len(self.last) and v >= 0: self.last[card] = v

    def start_session(self, missed_only):
        self.order = [i for i in range(len(self.cards)) if not missed_only or 0 <= self.last[i] < 2]
        for i in range(len(self.order) - 1, 0, -1):   # (shuffled from the last, as the C one did)
            j = self.rand.randrange(i + 1)
            self.order[i], self.order[j] = self.order[j], self.order[i]
        self.pos = 0

    def card(self):
        return self.cards[self.order[self.pos]] if self.pos < len(self.order) and self.order[self.pos] < len(self.cards) else None

    # ---- making cards ----
    def making(self): return bool(self.gen_job)

    def gen_count(self):
        """Cards seen so far as they stream (drafts; then, + 1000, those the review has kept)."""
        p = self.deck_path(self.gen_slug)
        review = os.path.exists(p + ".review")
        lines = read_lines(p + (".review" if review else ".stream"))
        n = sum(1 for ln in lines or [] if '"q"' in ln)
        return 1000 + n if review else n

    def gen_tick(self):
        if not self.gen_job: return
        n = self.gen_count()
        if n != self.gen_seen:
            self.gen_seen = n
            self.app.redraw(RD_FAST)

    def status(self, d):
        """A deck's line under its title: "Making cards… 7", the error, or "20 cards · Today"; and if it's grey."""
        if self.gen_job and self.gen_slug == d.slug:
            if self.gen_seen >= 1000: return "Checking the cards… %d done" % (self.gen_seen - 1000), False
            if self.gen_seen: return "Making cards… %d so far" % self.gen_seen, False
            return "Making cards… (the AI is writing)", False
        if self.gen_err_slug == d.slug: return "No cards made: %s" % self.gen_err, False
        day = self.app.date_label(d.made) if d.made else ""
        return "%d card%s%s%s" % (d.n, "" if d.n == 1 else "s", " · " if day else "", day), True

    def gen_start(self, slug, count):
        if self.gen_job: return False
        want = max(1, min(60, count))
        lines = read_lines(self.deck_path(slug)) or []
        h = head_parse(lines[0]) if lines and lines[0] else None
        title, topic = (h[0], h[1]) if h else ("", "")
        if not topic:
            self.gen_failed(slug, "The deck has no topic")
            return False
        have = [c.q for c in (Card.parse(ln) for ln in lines[1:] if ln) if c]
        u = "Topic: " + topic + "\n\n"
        if not title:
            u += "First write one line {\"title\": \"a short title for this deck, at most 40 characters\"}, then the cards.\n"
        u += "Write %d cards." % want
        if have:
            u += " The deck already has these questions: don't ask them again, cover other ground.\n"
            u += "".join("- " + q + "\n" for q in have)
        self.gen_slug, self.gen_seen, self.gen_want, self.gen_title = slug, 0, want, title
        if self.gen_err_slug == slug: self.gen_err_slug = ""
        p = self.deck_path(slug)
        self.gen_job = self.app.llm(GEN_SYSTEM, u, lambda ok, out: self.gen_drafted(slug, topic, have, ok, out),
                                    stream=p + ".stream")
        log("making %d cards for %s" % (want, slug))
        return True

    def take_cards(self, reply, have, want, title_box):
        """The new cards a reply holds (one JSON object a line; a list marker or a trailing comma forgiven), checked:
        three different wrong answers, none the answer, not too long, not a question the deck has. A {"title"} line
        fills title_box[0] if it's empty. Returns (cards, lines dropped)."""
        got, bad = [], 0
        seen = {q.lower() for q in have}
        for ln in reply.split("\n"):
            if len(got) >= want: break
            ln = ln.lstrip(" \t-*").rstrip("\r ,")
            if not ln.startswith("{"): continue
            try:
                d = json.loads(ln)
            except ValueError:
                bad += 1
                continue
            if isinstance(d, dict) and isinstance(d.get("title"), str):
                if not title_box[0]: title_box[0] = clean(d["title"])
                continue
            c = Card.parse(ln)
            ok = c is not None and len(c.wrong) == 3 and len(c.q) <= 400 and len(c.a) <= 200
            if ok:
                lw = [w.lower() for w in c.wrong]
                ok = c.a.lower() not in lw and len(set(lw)) == 3 and all(len(w) <= 200 for w in c.wrong)
                ok = ok and c.q.lower() not in seen
            if ok:
                got.append(c)
                seen.add(c.q.lower())
            else:
                bad += 1
        return got, bad

    def gen_drafted(self, slug, topic, have, ok, out):
        p = self.deck_path(slug)
        if not ok: return self.gen_failed(slug, out, p + ".stream")
        title = [self.gen_title]
        cards, bad = self.take_cards(out, have, self.gen_want, title)
        self.gen_title = title[0]
        if not cards:
            log("gen: no usable cards (%d bad)" % bad)
            return self.gen_failed(slug, "The AI's answer had no usable cards", p + ".stream")
        # the review: the drafts back to the model as an editor (streamed into DECK.review: "Checking the cards"); used
        # if it kept at least half of them, else the drafts as they were
        self.gen_draft = cards
        try: open(p + ".review", "w").close()
        except OSError: pass
        try: os.unlink(p + ".stream")
        except OSError: pass
        ru = "Topic: " + topic + "\n\nThe cards:\n" + "".join(c.json() + "\n" for c in cards)
        self.gen_job = self.app.llm(REVIEW_SYSTEM, ru, lambda ok2, out2: self.gen_reviewed(slug, have, ok2, out2),
                                    stream=p + ".review")

    def gen_reviewed(self, slug, have, ok, out):
        p = self.deck_path(slug)
        cards = self.gen_draft or []
        if not ok:
            log("review failed (%s): the drafts kept" % out.strip()[:120])
        else:
            kept, rbad = self.take_cards(out, have, self.gen_want, ["-"])   # (a title line in the review is ignored)
            if len(kept) * 2 < len(cards):
                log("review kept %d of %d (%d bad): the drafts kept" % (len(kept), len(cards), rbad))
            else:
                log("review kept %d of %d cards" % (len(kept), len(cards)))
                cards = kept
        try: os.unlink(p + ".review")
        except OSError: pass
        lines = read_lines(p)
        if lines is None:   # (deleted while its cards were being made)
            return self.gen_failed(slug, "deleted")
        h = head_parse(lines[0]) if lines and lines[0] else None
        title = self.gen_title or (h[0] if h else "") or (h[1][:40] if h else "")
        out_text = head_json(title, h[1] if h else "", h[2] if h else "", h[3] if h else 0)
        out_text += "".join(ln + "\n" for ln in lines[1 if h else 0:] if ln)   # (the old cards as they were)
        out_text += "".join(c.json() + "\n" for c in cards)
        try:
            with open(p + ".tmp", "w", encoding="utf-8") as f: f.write(out_text)
            os.replace(p + ".tmp", p)
        except OSError as e:
            return self.gen_failed(slug, "Can't write the deck (%s)" % e)
        log("gen: %d cards added to %s" % (len(cards), slug))
        self.gen_finished()

    def gen_failed(self, slug, why, stream=None):
        why = (why or "it stopped").strip().split("\n")[0][:300] or "it stopped"
        if stream:
            try: os.unlink(stream)
            except OSError: pass
        log("no cards for %s: %s" % (slug, why))
        self.gen_err_slug, self.gen_err = slug, why
        self.gen_finished()

    def gen_finished(self):
        self.gen_slug, self.gen_job, self.gen_seen, self.gen_draft = "", 0, 0, None
        s = self.app.top()
        if isinstance(s, Decks): self.load_list(); self.app.redraw(RD_FAST)
        elif isinstance(s, Deck): self.reload(); self.app.redraw(RD_FAST)


VERDICTS = {"right": 2, "partly": 1, "wrong": 0}


class CRand:
    """The Mac's libc rand() (Park–Miller: x = 16807·x mod 2³¹−1), for previews: the guide's pictures, made on the Mac,
    show the cards in the order the C Quizme showed them (seed 1), so they stay the same pictures."""
    def __init__(self, seed=1): self.x = seed
    def seed(self, s): self.x = s or 1
    def randrange(self, n):
        self.x = self.x * 16807 % 2147483647
        return self.x % n


# ---- the decks ------------------------------------------------------------------------------------------------------
ROW_H = 118.0
LIST_Y = HEADER_H + 8
PAGER_Y = DH - 70
HOT_NEW, HOT_ROW0 = 1, 100


class Decks(Screen):
    name, ticks = "quizme", True

    def enter(self):
        q = self.app.q
        if self.app.preview: q.rand = CRand(1)   # (previews: the same order every run, the C one's)
        q.make_dirs()
        self.page = 0
        q.load_list()

    def resume(self): self.app.q.load_list()
    def tick(self): self.app.q.gen_tick()

    def per(self): return int((PAGER_Y - LIST_Y) / ROW_H)
    def npages(self): return max(1, (len(self.app.q.decks) + self.per() - 1) // self.per())

    def draw(self, d):
        q = self.app.q
        d.clear(WHITE)
        d.header_n("Quizme", [("+", HOT_NEW)])
        if not q.decks:
            d.text_box(SEMI, 15, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No decks yet")
            d.text_wrap(SANS, 11, MARGIN + 40, 410, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
                        "Tap + and type a topic: the AI writes a deck of study cards about it. Answer by picking a "
                        "choice, or in your own words.")
            return
        per = self.per()
        self.page = min(self.page, self.npages() - 1)
        for k in range(per):
            i = self.page * per + k
            if i >= len(q.decks): break
            dk = q.decks[i]
            y = LIST_Y + k * ROW_H
            d.text(SEMI, 13, MARGIN, y + 22, BLACK, self.app.fit_text(dk.name(), SEMI, 13, DW - 2 * MARGIN - 30))
            s, grey = q.status(dk)
            d.text(SANS, 10, MARGIN, y + 66, GRAY if grey else BLACK, self.app.fit_text(s, SANS, 10, DW - 2 * MARGIN - 30))
            d.line(DW - MARGIN - 12, y + ROW_H / 2 - 12, DW - MARGIN, y + ROW_H / 2, 2.5, GRAY)   # (›)
            d.line(DW - MARGIN, y + ROW_H / 2, DW - MARGIN - 12, y + ROW_H / 2 + 12, 2.5, GRAY)
            d.hline(MARGIN, DW - MARGIN, y + ROW_H - 1, 1.5, LIGHT)
            d.hot(HOT_ROW0 + i, 0, y + 2, DW, ROW_H - 4, 0)
        d.pager(PAGER_Y, self.page, self.npages())

    def event(self, e):
        q = self.app.q
        p = slate.pager_event(e, self.page, self.npages(), 0)
        if p is not None:
            if p != self.page: self.page = p; self.app.redraw(RD_FAST)
            return
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.close()
        elif e.hot == HOT_NEW: self.app.push(New)
        elif HOT_ROW0 <= e.hot < HOT_ROW0 + len(q.decks):
            q.cur = q.decks[e.hot - HOT_ROW0].slug
            self.app.push(Deck)


# ---- a deck ----------------------------------------------------------------------------------------------------------
HOT_ALL, HOT_MISSED, HOT_MORE, HOT_DEL = 1, 2, 3, 4


class Deck(Screen):
    name, ticks = "qdeck", True

    def enter(self):
        q = self.app.q
        if not q.cur and q.decks: q.cur = q.decks[0].slug   # (`shot quizme+qdeck`: the newest)
        q.reload()

    def resume(self): self.app.q.reload()
    def tick(self): self.app.q.gen_tick()

    def draw(self, d):
        q, ci = self.app.q, self.app.q.info
        W = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header(ci.name())
        y = HEADER_H + 24
        if ci.topic:
            d.text(SEMI, 10, MARGIN, y, GRAY, "About")
            y = d.text_wrap(SANS, 11, MARGIN, y + 34, W, 7, 0, LEFT, DARK, ci.topic) + 26
        s, _ = q.status(ci)
        d.text_wrap(SEMI, 12, MARGIN, y, W, 3, 0, LEFT, BLACK, s)
        y += 50
        nc = len(q.cards)
        answered, right, partly = q.count_last(-2), q.count_last(2), q.count_last(1)
        missed = answered - right
        if nc:
            pp = ", %d partly" % partly if partly else ""
            s = "Not studied yet." if not answered else \
                "You've answered %d of them: %d right%s, %d to go over again." % (answered, right, pp, missed)
            d.text_wrap(SANS, 11, MARGIN, y, W, 3, 0, LEFT, DARK, s)
        bh, gap = 84, 16   # (the buttons, from the bottom up)
        by = DH - 30 - bh
        d.button(HOT_DEL, MARGIN, by, W, bh, "Delete this deck", 0)
        by -= bh + gap
        making = q.making() and q.gen_slug == q.cur
        if not q.making():
            d.button(HOT_MORE, MARGIN, by, W, bh, "Add 10 more cards" if nc else "Make the cards", 0)
            by -= bh + gap
        elif not making:   # (one deck's cards are made at a time)
            d.text_box(SANS, 11, MARGIN, by, W, bh, CENTRE, GRAY, "More cards: when the other deck is made")
            by -= bh + gap
        if missed:
            d.button(HOT_MISSED, MARGIN, by, W, bh, "Review the %d I missed" % missed, 0)
            by -= bh + gap
        if nc:
            d.button(HOT_ALL, MARGIN, by, W, bh, "Study this card" if nc == 1 else "Study all %d cards" % nc, 1)

    def _do_delete(self):
        q = self.app.q
        if q.making() and q.gen_slug == q.cur:   # (its cards being made: stopped first)
            self.app.cancel(q.gen_job)
        p = q.deck_path(q.cur)
        for x in ("", ".stream", ".review", ".tmp"):
            try: os.unlink(p + x)
            except OSError: pass
        log("deleted", q.cur)
        self.app.pop()

    def event(self, e):
        q = self.app.q
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop()
        elif e.hot in (HOT_ALL, HOT_MISSED):
            q.start_session(e.hot == HOT_MISSED)
            if q.order: self.app.push(CardScreen)
        elif e.hot == HOT_MORE:
            if q.making(): return   # (another deck is being made: its row says so)
            q.gen_start(q.cur, 10 if q.cards else (q.info.want or self.app.settings.cards))
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_DEL:
            kit.Confirm.ask(self.app, e, "Delete this deck?", "All cards in this deck will be removed.", self._do_delete)


# ---- a card ----------------------------------------------------------------------------------------------------------
ASK, PICKED, TYPED_WAIT, TYPED_DONE, TYPED_FAIL = range(5)
HOT_END, HOT_TYPE, HOT_GO, HOT_CH0 = 1, 2, 3, 10
CH_GAP, CH_PAD, LETTER_W = 14.0, 32.0, 74.0


class Session:
    def __init__(self): self.right = self.partly = self.wrong = 0; self.missed = []


class CardScreen(Screen):
    name = "qcard"

    def enter(self):
        q = self.app.q
        if not q.order: q.start_session(False)   # (`shot quizme+qdeck+qcard`)
        self.app.session = Session()
        self.grade_gen = 0
        self.setup()

    def setup(self):
        q = self.app.q
        c = q.card()
        self.phase, self.pick, self.verdict = ASK, -1, ""
        self.typed = self.feedback = None
        self.grade_gen += 1
        self.slots = []   # what each of A–D shows: 0 the answer, 1–3 the wrong ones
        if not c: return
        self.slots = [0] + [i + 1 for i in range(len(c.wrong))]
        for i in range(len(self.slots) - 1, 0, -1):   # (shuffled: as the C one did, from the last)
            j = q.rand.randrange(i + 1)
            self.slots[i], self.slots[j] = self.slots[j], self.slots[i]

    def slot_text(self, c, s): return c.wrong[self.slots[s] - 1] if self.slots[s] else c.a

    def tally(self, v):
        ss, q = self.app.session, self.app.q
        if v == 2: ss.right += 1
        else:
            if v == 1: ss.partly += 1
            else: ss.wrong += 1
            ss.missed.append(q.order[q.pos])

    def choice_h(self, pt, s):
        a = self.app
        h = a.text_lines(SANS, pt, DW - 2 * MARGIN - LETTER_W - 24, s) * a.line_h(SANS, pt) + CH_PAD
        return max(84, h)

    def draw_choice(self, d, s, y, pt, txt, style):
        """One choice's box: STYLE 0 to tap, 1 the right answer (black), 2 yours and wrong (a cross), 3 the others."""
        a = self.app
        h, x, w = self.choice_h(pt, txt), MARGIN, DW - 2 * MARGIN
        cx, cy = x + 44, y + h / 2
        ink = WHITE if style == 1 else GRAY if style == 3 else BLACK
        if style == 1: d.round_rect(x, y, w, h, 18, BLACK)
        else: d.round_frame(x, y, w, h, 18, 5 if style == 2 else 2.5, LIGHT if style == 3 else BLACK)
        if style == 1:
            d.line(cx - 13, cy + 1, cx - 4, cy + 11, 4, WHITE)
            d.line(cx - 4, cy + 11, cx + 14, cy - 11, 4, WHITE)
        elif style == 2:
            d.line(cx - 11, cy - 11, cx + 11, cy + 11, 4, BLACK)
            d.line(cx - 11, cy + 11, cx + 11, cy - 11, 4, BLACK)
        else:
            d.ring(cx, cy, 21, 2.5, ink)
            d.text_box(SEMI, 11, cx - 21, cy - 21, 42, 42, CENTRE, ink, chr(ord("A") + s))
        lines = a.text_lines(SANS, pt, w - LETTER_W - 24, txt) * a.line_h(SANS, pt)
        d.text_wrap(SEMI if style == 1 else SANS, pt, x + LETTER_W, cy - lines / 2, w - LETTER_W - 24, 0, 0, LEFT, ink, txt)
        if style == 0: d.hot(HOT_CH0 + s, x, y, w, h, 18)
        return y + h + CH_GAP

    def draw(self, d):
        a, q = self.app, self.app.q
        W = DW - 2 * MARGIN
        d.clear(WHITE)
        c = q.card()
        d.header("Card %d of %d" % (q.pos + 1, len(q.order)), "End", HOT_END)
        if not c: return
        next_y, y = DH - 30 - 84, HEADER_H + 26
        texts = [self.slot_text(c, s) for s in range(len(self.slots))]
        # the sizes: the largest that fits (the question and the four choices, the type button or the reveal's room);
        # every size's measures asked at once
        sizes = [(14 - k, 12 - 0.5 * k) for k in range(4)]
        a.text_lines_many([(SEMI, qp, W, c.q) for qp, _ in sizes] +
                          [(SANS, p, W - LETTER_W - 24, t) for _, p in sizes for t in texts])
        qpt, pt = sizes[-1]
        for k, (qp, p) in enumerate(sizes):
            need = a.text_lines(SEMI, qp, W, c.q) * a.line_h(SEMI, qp) + 26
            need += sum(self.choice_h(p, t) + CH_GAP for t in texts) + 110   # (+ Or type your own answer)
            qpt, pt = qp, p
            if y + need <= DH - 20: break
        y = d.text_wrap(SEMI, qpt, MARGIN, y, W, 0, 0, LEFT, BLACK, c.q) + 26
        if self.phase == ASK:
            for s in range(len(self.slots)): y = self.draw_choice(d, s, y, pt, texts[s], 0)
            d.button(HOT_TYPE, MARGIN, y + 6, W, 80, "Or type your own answer", 0)
            return
        if self.phase == PICKED:   # the right answer, and yours if it wasn't; then why
            right = self.slots[self.pick] == 0
            for s in range(len(self.slots)):
                if self.slots[s] == 0 or s == self.pick:
                    y = self.draw_choice(d, s, y, pt, texts[s], 1 if self.slots[s] == 0 else 2)
            d.text(SEMI, 13, MARGIN, y + 4, BLACK, "Right." if right else "Not quite: the answer is in black.")
            y += 52
            if c.why: d.text_wrap(SANS, 11, MARGIN, y, W, int((next_y - 16 - y) / a.line_h(SANS, 11)), 0, LEFT, DARK, c.why)
            d.button(HOT_GO, MARGIN, next_y, W, 84, "Next card" if q.pos + 1 < len(q.order) else "Finish", 1)
            return
        # a typed answer: yours, then the AI's verdict and words, then the card's answer
        d.text(SEMI, 10, MARGIN, y, GRAY, "Your answer")
        y = d.text_wrap(SANS, 12, MARGIN, y + 34, W, 5, 0, LEFT, BLACK, self.typed or "") + 24
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y += 22
        room = int((next_y - 16 - y) / a.line_h(SANS, 11))
        if self.phase == TYPED_WAIT:
            d.text(SANS, 12, MARGIN, y, GRAY, "Checking your answer with the AI…")
            y += 60
        elif self.phase == TYPED_DONE:
            v = {"right": "Right.", "partly": "Partly right."}.get(self.verdict, "Not quite.")
            d.text(SEMI, 14, MARGIN, y, BLACK, v)
            y = d.text_wrap(SANS, 11, MARGIN, y + 54, W, room - 3 if room > 3 else 1, 0, LEFT, DARK, self.feedback or "") + 22
        else:
            y = d.text_wrap(SANS, 11, MARGIN, y, W, 3, 0, LEFT, DARK, self.feedback or "Couldn't check it.") + 22
        if self.phase != TYPED_WAIT:
            d.text(SEMI, 10, MARGIN, y, GRAY, "The card's answer")
            y = d.text_wrap(SEMI, 12, MARGIN, y + 34, W, 3, 0, LEFT, BLACK, c.a) + 12
            if self.phase == TYPED_FAIL and c.why:
                d.text_wrap(SANS, 11, MARGIN, y, W, int((next_y - 16 - y) / a.line_h(SANS, 11)), 0, LEFT, DARK, c.why)
        d.button(HOT_GO, MARGIN, next_y, W, 84,
                 "Skip" if self.phase == TYPED_WAIT else "Next card" if q.pos + 1 < len(q.order) else "Finish",
                 self.phase != TYPED_WAIT)

    def graded(self, gen, ok, out):
        if gen != self.grade_gen or self.phase != TYPED_WAIT: return   # (skipped, or another card's)
        q = self.app.q
        if ok:
            # the verdict: the first word of the first line that has one (stars and the like skipped)
            i = 0
            while i < len(out) and not out[i].isalpha(): i += 1
            w = out[i:i + 9].lower()
            v = "right" if w.startswith(("right", "correct")) else "partly" if w.startswith(("partly", "partial")) \
                else "wrong" if w.startswith(("wrong", "incorrect")) else None
            if not v:
                log("grade: no verdict in", out[:80].replace("\n", " "))
                ok, out = False, "The AI's answer had no verdict"
            else:
                nl = out.find("\n", i)
                fb = out[nl + 1:].lstrip("\n \r") if nl >= 0 else ""
                fb = fb.translate({ord("*"): " ", ord("#"): " ", ord("`"): " "}).rstrip("\n ")   # (Markdown it was told not to use)
                self.verdict, self.feedback, self.phase = v, fb, TYPED_DONE
                q.log_answer(q.order[q.pos], "typed", v, self.typed)
                self.tally(VERDICTS[v])
        if not ok:
            first = (out or "").strip().split("\n")[0]
            self.feedback = "Couldn't check it: %s" % (first or "the AI didn't answer.")
            self.phase = TYPED_FAIL
            q.log_answer(q.order[q.pos], "typed", "unchecked", self.typed)
        if self.app.top() is self: self.app.redraw(RD_FAST)

    def grade_start(self):
        q = self.app.q
        c = q.card()
        u = ("The deck's topic: " + q.info.topic + "\n\n" if q.info.topic else "")
        u += "The card's question: " + c.q + "\nThe card's answer: " + c.a
        if c.why: u += "\nThe card's explanation: " + c.why
        u += "\n\nThe learner's answer: " + self.typed
        self.phase = TYPED_WAIT
        gen = self.grade_gen
        self.app.llm(GRADE_SYSTEM, u, lambda ok, out: self.graded(gen, ok, out))

    def next_card(self):
        q = self.app.q
        if q.pos + 1 >= len(q.order):
            q.pos = len(q.order)
            self.app.replace_top(Done)
            return
        q.pos += 1
        self.setup()
        self.app.redraw(RD_FULL)

    def event(self, e):
        q = self.app.q
        if e.type != "tap": return
        c = q.card()
        if e.hot == HOT_BACK: self.app.pop(); return
        if e.hot == HOT_END:
            self.grade_gen += 1   # (a check still running: its answer is dropped)
            self.app.replace_top(Done)
            return
        if not c: return
        if self.phase == ASK and HOT_CH0 <= e.hot < HOT_CH0 + len(self.slots):
            self.pick = e.hot - HOT_CH0
            self.phase = PICKED
            right = self.slots[self.pick] == 0
            q.log_answer(q.order[q.pos], "pick", "right" if right else "wrong", self.slot_text(c, self.pick))
            self.tally(2 if right else 0)
            self.app.redraw(RD_FAST)
        elif self.phase == ASK and e.hot == HOT_TYPE:
            self.app.push(Answer, self)
        elif self.phase != ASK and e.hot == HOT_GO:
            if self.phase == TYPED_WAIT: self.grade_gen += 1   # (Skip: its answer, when it comes, is dropped)
            self.next_card()

    def resume(self):
        if self.phase == ASK and self.typed: self.grade_start()   # (Your answer's Check)

    def leave(self): self.grade_gen += 1


# ---- Your answer: the editor, the question above it -------------------------------------------------------------------
HOT_CHECK = 1
_editors = [0]


class Answer(Screen):
    name = "qanswer"

    def __init__(self, app, card_screen=None):
        Screen.__init__(self, app)
        self.card_screen = card_screen

    def enter(self):
        a = self.app
        c = a.q.card()
        ql = a.text_lines(SANS, 10, DW - 2 * MARGIN, c.q) if c else 1
        self.top_y = HEADER_H + 18 + min(ql, 4) * a.line_h(SANS, 10) + 34
        _editors[0] += 1
        self.ed = "answer-%d" % _editors[0]
        if self.card_screen is None:   # (`shot …+qcard+qanswer`: the card under it)
            s = a.stack[-2] if len(a.stack) > 1 else None
            self.card_screen = s if isinstance(s, CardScreen) else None
        if self.card_screen: self.card_screen.typed = None

    def draw(self, d):
        a = self.app
        d.clear(WHITE)
        d.header("Your answer", "Check", HOT_CHECK)
        c = a.q.card()
        if c: d.text_wrap(SANS, 10, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 4, 0, LEFT, DARK, c.q)
        d.hline(MARGIN, DW - MARGIN, self.top_y - 14, 1.5, LIGHT)
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, self.top_y, DH - 30, slate.KB_TOP - 10)
        with d.when("empty"):
            d.text(SANS, 12, MARGIN, self.top_y, GRAY, "Answer in your own words")

    def event(self, e):
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop()
        elif e.hot == HOT_CHECK:
            s = (e.text or "").rstrip(" \n")
            if not s: return
            if self.card_screen: self.card_screen.typed = s[:2000]
            self.app.pop()   # (the card's resume sends it)


# ---- the end of a session -----------------------------------------------------------------------------------------------
HOT_AGAIN, HOT_DECK = 1, 2


class Done(Screen):
    name = "qdone"

    def draw(self, d):
        a, q = self.app, self.app.q
        ss = getattr(a, "session", None) or Session()
        W = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header(q.info.name())
        seen = ss.right + ss.partly + ss.wrong
        y = HEADER_H + 30
        d.text(SEMI, 16, MARGIN, y, BLACK, "%d card%s answered" % (seen, "" if seen == 1 else "s") if seen else "No cards answered")
        y += 62
        if seen:
            pp = ", %d partly" % ss.partly if ss.partly else ""
            d.text(SANS, 12, MARGIN, y, DARK, "%d right%s, %d wrong." % (ss.right, pp, ss.wrong))
            y += 56
        bottom = DH - 30 - 84 - (100 if ss.missed else 0) - 20
        if ss.missed:
            d.text(SEMI, 10, MARGIN, y, GRAY, "To go over again")
            y += 40
            shown = 0
            for k in ss.missed:
                c = q.cards[k] if k < len(q.cards) else None
                if not c: continue
                h = a.text_lines(SANS, 10, W, c.q) * a.line_h(SANS, 10) + a.text_lines(SEMI, 10, W, c.a) * a.line_h(SEMI, 10) + 22
                if y + h > bottom - 40: break
                y = d.text_wrap(SANS, 10, MARGIN, y, W, 0, 0, LEFT, DARK, c.q)
                y = d.text_wrap(SEMI, 10, MARGIN, y, W, 0, 0, LEFT, BLACK, c.a) + 22
                shown += 1
            if shown < len(ss.missed): d.text(SANS, 10, MARGIN, y, GRAY, "and %d more" % (len(ss.missed) - shown))
            d.button(HOT_AGAIN, MARGIN, DH - 30 - 84 - 100, W, 84,
                     "Review this one again" if len(ss.missed) == 1 else "Review these %d again" % len(ss.missed), 1)
        d.button(HOT_DECK, MARGIN, DH - 30 - 84, W, 84, "Back to the deck", not ss.missed)

    def event(self, e):
        if e.type != "tap": return
        ss = getattr(self.app, "session", None)
        if e.hot in (HOT_BACK, HOT_DECK): self.app.pop()
        elif e.hot == HOT_AGAIN and ss and ss.missed:
            q = self.app.q
            q.order, q.pos = list(ss.missed), 0
            self.app.replace_top(CardScreen)


# ---- New deck: a topic and how many cards ---------------------------------------------------------------------------------
HOT_MAKE, HOT_N0 = 1, 10
COUNTS = [10, 20, 40]
NEW_TOPIC_Y = HEADER_H + 190


class New(Screen):
    name = "qnew"

    def enter(self):
        self.note = ""
        self.sel = COUNTS.index(self.app.settings.cards)   # (its Settings: Cards to start with)
        _editors[0] += 1
        self.ed = "topic-%d" % _editors[0]

    def draw(self, d):
        W = DW - 2 * MARGIN
        d.clear(WHITE)
        d.header("New deck", "Make", HOT_MAKE)
        y = HEADER_H + 28
        d.text_box(SEMI, 11, MARGIN, y, 260, 60, LEFT, BLACK, "How many cards")
        d.segmented_pill(HOT_N0, DW - MARGIN - 330, y, 330, 60, ["10", "20", "40"], self.sel)
        d.text(SEMI, 11, MARGIN, y + 100, BLACK, "What should the cards be about?")
        d.editor(self.ed, MARGIN, W, 12, NEW_TOPIC_Y, DH - 140, slate.KB_TOP - 10)
        with d.when("empty"):
            d.text_wrap(SANS, 11, MARGIN, NEW_TOPIC_Y, W, 0, 0, LEFT, GRAY,
                        "A subject and what to focus on, e.g. \"Home life in the French and American revolutions: "
                        "cooking, families, money, work, towns\".")
        if self.note:
            with d.when("kb_off"):
                d.text_wrap(SANS, 10, MARGIN, DH - 120, W, 3, 0, LEFT, BLACK, self.note)

    def event(self, e):
        a, q = self.app, self.app.q
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.pop(); return
        if HOT_N0 <= e.hot < HOT_N0 + 3:
            self.sel = e.hot - HOT_N0
            a.redraw(RD_FAST)
            return
        if e.hot != HOT_MAKE: return
        s = (e.text or "").rstrip(" \n")
        if not s: return
        if q.making():
            self.note = "Another deck is being made. Make this one when it's done."
            a.keyboard(False)
            a.redraw(RD_FAST)
            return
        topic = s[:1500].replace("\n", " ").replace("\t", " ")
        slug = time.strftime("deck-%Y%m%d-%H%M%S")
        q.make_dirs()
        try:
            with open(q.deck_path(slug), "w", encoding="utf-8") as f:
                f.write(head_json("", topic, time.strftime("%Y-%m-%d"), COUNTS[self.sel]))
        except OSError as err:
            log("can't write the deck:", err)
            self.note = "Couldn't write the deck."
            a.redraw(RD_FAST)
            return
        q.gen_start(slug, COUNTS[self.sel])
        a.pop()


# ---- its Settings: a new deck's cards (Apps › hold Quizme › Settings; quizme:settings). kit keeps them and draws the screen
class QuizSettings(kit.Settings):
    title = "Quizme settings"
    cards: int = kit.Choice("Cards to start with", COUNTS, default=20, heading="A new deck")


# ---- the app, and the screens `cyberslate shot quizme+NAME` opens ------------------------------------------------------------
class QuizApp(kit.App):
    id = "quizme"
    home = Decks
    settings = QuizSettings   # app.settings.cards
    links = {"qdeck": Deck, "qcard": CardScreen, "qanswer": Answer, "qnew": New, "qdone": Done}   # (`cyberslate shot quizme+qdeck`)
    q: "Quiz"                 # the decks, the answers, the making of cards
    session: "Session | None"   # the study under way

    def setup(self) -> None:
        self.q = Quiz(self)
        self.session = None


app = QuizApp()
