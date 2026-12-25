"""
Talk — call one of ABVStudio's voices through the headset. The voices are full-duplex speech models on the Studio
(Haru-4B, PersonaPlex-7B): they listen and talk at once, so they can be talked over and say "mm-hm" while you talk.
Not Claude (that is the Agent's Voice mode, and Debate): small conversation models that chat in character, make
things up and follow no instructions.

Home: who can be called, the Studio's Phone contacts for this slate's key: yours first, then the Studio's own under
its headings (People, Places to call, Ask, Make-believe, Other languages), kept for when the Studio can't be asked.
A tap on a row calls; its ⓘ opens the contact: who they are, who answers (Haru or PersonaPlex, chosen there and
kept), Call, and Edit (one of yours) or "Make my own from this" (one of the Studio's). + makes a contact: say who
it is in a line and the Studio's language model writes it, or fill it in. A contact is one of three kinds, the three
shapes PersonaPlex was trained on: someone to talk with, a place that answers its phone, a teacher to ask; the
editor's rows are the kind's. The Studio keeps the contacts (they are the same ones as its Phone page's); deleting
one asks twice.

The call: kit.CallScreen with the Studio's voice in Claude's place (app.talk): Ringing… while the model loads (a
ringback in the headset), the model's words a phrase at a time, Mute where the speed is (silence is sent: the models
keep time by the caller's sound). A busy line: the Studio's GPU is in use (a picture, a chat), said on the screen
with a busy tone; a key's call takes nobody's turn there.

The network: /v1/calls… with the system's key (app.https auth="keys": grants/talk, written by the deploy's migration
004): GET the list, POST /characters (a new contact), PUT and DELETE /characters/ID, POST /characters/draft (one
written from a line). The call's sound is cyberslate-duplex's, which holds the key itself.

Data (app.data): contacts.json (the last list: {"at", "contacts": [Contact], "studio": Studio}), answers.json (who
answers each contact, where that was chosen: {id: engine}), sessions/YYYY-MM-DD-HHMMSS.jsonl (a first line
{"contact", "name", "started"}, then {"who": "agent", "text"} for each run of the model's words).
"""
import json
import os
import time
from typing import Callable, TypedDict

import kit
import slate
from slate import BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen

API = "https://api.abvstudio.net/v1/calls"
ROW_H: float = 104.0
FOOT_H: float = 92.0
HOT_MUTE: int = 20        # the call screen's Mute
HOT_NEW: int = 30         # Home's +
HOT_AGAIN: int = 31       # Home's "Ask again" (a header button)
HOT_VOICES: int = 32      # Home's "Voices" (cloned voices)
HOT_CLONE_PICK: int = 33  # Voice picker's "+ Clone" button
HOT_CALL: int = 40        # a contact's page: Call, Edit / Make my own, Delete, who answers (a pill: + its segment)
HOT_EDIT: int = 41
HOT_DELETE: int = 42
HOT_ANSWERS: int = 50
HOT_GO: int = 60          # a header's Done / Save / Write it
HOT_SELF0: int = 61       # the describe screen's "fill it in myself" (a person, a place)
HOT_CALL0: int = 1000     # Home's rows: the row calls, its ⓘ opens the contact
HOT_INFO0: int = 2000
HOT_ROW0: int = 3000      # the editor's rows: a text row; a pill's segments (row * 8 + segment); the tail's button
HOT_PILL0: int = 4000
HOT_FILL: int = 5000
_eds = [0]                # (each editor opened gets a new id)


class Contact(TypedDict):
    id: str        # the Studio's id: "grandma", or twelve hex digits for one of the person's own
    name: str      # "Grandma June"
    hint: str      # "A Sunday call to hear about your week."
    own: bool      # one the person made (here or in the Studio's Phone)
    group: str     # where the Studio files it ("people", "places", …); "" for one of the person's own
    engine: str    # who answers it best: an engine's id ("haru", "personaplex"); "" not said
    language: str  # "en"
    raw: dict      # the Studio's own record (label, hint, kind, card, personaplex, …): what its page shows, what the editor changes


class Studio(TypedDict):
    """What the Studio said with its list, for the contact's page and the editor."""
    engines: "list[dict]"      # who can answer: {"id", "label", "ready", "languages"?, "voices"?, "card"?}
    groups: "list[dict]"       # the headings of its own contacts, in order: {"id", "label"}
    own_voices: "list[dict]"   # the voices a contact can be given: {"id", "label", "gender", "language", "note"}
    languages: "list[dict]"    # {"code", "label"}
    voices: "list[dict]"       # the person's own recordings: {"id", "name"}


def card_of(name: str, persona: str, relationship: str = "", situation: str = "", gender: str = "", backchannel: str = "mid") -> dict:
    return {"name": name, "persona": persona, "gender": gender, "backchannel": backchannel, "relationship": relationship, "situation": situation}


# What the Studio's own contacts are, for previews (a shot, the guide, a check): no network there.
PREVIEW_STUDIO: Studio = {
    "engines": [{"id": "haru", "label": "Haru-4B", "ready": True}, {"id": "personaplex", "label": "PersonaPlex-7B", "ready": True, "languages": ["en"],
                                                                     "voices": [{"id": "NATF2", "label": "Natural female 3"}, {"id": "NATM1", "label": "Natural male 2"}]}],
    "groups": [{"id": "people", "label": "People"}, {"id": "places", "label": "Places to call"}, {"id": "ask", "label": "Ask"}],
    "own_voices": [{"id": "af_heart", "label": "Heart", "gender": "female", "language": "en", "note": ""},
                   {"id": "am_michael", "label": "Michael", "gender": "male", "language": "en", "note": ""}],
    "languages": [{"code": "en", "label": "English"}, {"code": "es", "label": "Español"}], "voices": []}
PREVIEW: "list[Contact]" = [
    {"id": "0123456789ab", "name": "Uncle Bo", "hint": "Tells terrible jokes, loves fishing.", "own": True, "group": "", "engine": "haru", "language": "en",
     "raw": {"label": "Uncle Bo", "hint": "Tells terrible jokes, loves fishing.", "kind": "chat", "language": "en", "engine": "haru", "speak_first": False,
             "topic": "casual chat about fishing and terrible puns",
             "card": card_of("Bo", "Bo is 52 and lives in a cabin by a quiet lake. Cheerful, loud and sure his puns are hilarious. Spends every weekend fishing.",
                             "Bo is the other person's uncle. They tease each other.", "Bo calls after a day of fishing, eager to tell a new joke.", "male")}},
    {"id": "haru", "name": "Haru", "hint": "A college senior, curious about everything. A first chat.", "own": False, "group": "people", "engine": "haru", "language": "en",
     "raw": {"kind": "chat", "card": card_of("Haru", "Haru is 22 and a senior in college. Goes running most mornings to clear the head. Curious about a lot of things.",
                                             "Haru and the other person have never met before.", "The two are meeting for the first time and just chatting.")}},
    {"id": "grandma", "name": "Grandma June", "hint": "A Sunday call to hear about your week.", "own": False, "group": "people", "engine": "haru", "language": "en",
     "raw": {"kind": "chat", "speak_first": True,
             "card": card_of("June", "June is 78 and lives in a little house with a big garden. Warm, patient and a bit funny. Loves baking pies, doing the crossword "
                             "and hearing about everyone's week. Tells stories about growing up on a farm, and always has one more question.",
                             "June is the other person's grandmother. They adore each other.",
                             "A Sunday afternoon phone call. June called to hear all about the week, and to tell about the pie she baked this morning.", "female", "high")}},
    {"id": "pizza", "name": "Tony's Pizza", "hint": "Order dinner: practice for a real phone call.", "own": False, "group": "places", "engine": "personaplex", "language": "en",
     "raw": {"kind": "service", "business": "Tony's Pizza", "business_kind": "pizza shop", "speak_first": True,
             "card": card_of("Tony", "Tony runs a small, busy pizza shop and answers the phone himself. Knows the menu by heart.",
                             "The other person is a customer calling the shop.", "Someone calls to order pizza for dinner.", "male")}},
    {"id": "shakshuka", "name": "Jerusalem Shakshuka", "hint": "A drive-through: order breakfast. PersonaPlex's own example.", "own": False, "group": "places",
     "engine": "personaplex", "language": "en", "raw": {"kind": "service", "business": "Jerusalem Shakshuka", "business_kind": "restaurant", "card": card_of("Owen", "Owen answers.")}},
    {"id": "teacher", "name": "Ask anything", "hint": "A wise and friendly teacher, for questions and advice.", "own": False, "group": "ask", "engine": "personaplex", "language": "en",
     "raw": {"kind": "teacher", "card": card_of("Sage", "Sage taught school for forty years and still loves a good question.", gender="male", backchannel="low")}},
]
WHAT_FOR = {"haru": "Haru chats the way people do, in nine languages. It doesn't follow instructions.",
            "personaplex": "PersonaPlex holds a role: a counter to call, a teacher to ask. English only."}


def contacts_of(listing: dict) -> "list[Contact]":
    """The Studio's answer (its Phone's list) as contacts: the person's own first, then its presets."""
    out: "list[Contact]" = []
    for key, own in (("characters", True), ("presets", False)):
        for c in listing.get(key) or []:
            if isinstance(c, dict) and c.get("id"): out.append(contact_of(c, own))
    return out


def contact_of(c: dict, own: bool) -> Contact:
    return {"id": str(c["id"]), "name": str(c.get("label") or c["id"]), "hint": str(c.get("hint") or ""), "own": own, "group": "" if own else str(c.get("group") or ""),
            "engine": str(c.get("engine") or ""), "language": str(c.get("language") or "en"), "raw": c}


def studio_of(listing: dict) -> Studio:
    def dicts(key: str) -> "list[dict]": return [x for x in listing.get(key) or [] if isinstance(x, dict)]
    return {"engines": dicts("engines"), "groups": dicts("groups"), "own_voices": dicts("own_voices"), "languages": dicts("languages"), "voices": dicts("voices")}


# ---- who can be called ------------------------------------------------------------------------------------------------------
class Home(kit.ListScreen):
    """Who can be called."""
    name = "talk"
    title = "Talk"
    row_hot = False   # (a row calls, its ⓘ opens the contact: two touch areas)
    app: "Talk"

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        if self.app.contacts:
            self.app.after_frame(self.app.ask)
        else:
            self.app.ask()

    def resume(self) -> None:   # (back from a call or a contact: the line may be free again, or taken; the list may have changed)
        self.app.ask()

    def buttons(self) -> "list[tuple[str, int]]":
        a = self.app
        return [("+", HOT_NEW), ("Voices", HOT_VOICES)] + ([("Ask again", HOT_AGAIN)] if a.said and not a.asking else [])

    def items(self) -> "list[Contact]":
        a = self.app
        order = {g.get("id"): n for n, g in enumerate(a.studio["groups"])}
        return [c for c in a.contacts if c["own"]] + sorted((c for c in a.contacts if not c["own"]), key=lambda c: order.get(c["group"], len(order)))

    def section(self, item: Contact) -> str: return "Yours" if item["own"] else self.app.group_label(item["group"])
    def section_label(self, section: str) -> str: return section
    def row_h(self, item: Contact) -> float: return ROW_H

    def measure(self, items: list) -> None:
        w = DW - 2 * MARGIN - 84
        self.app.fit_text_many([(SANS, 9.5, w, c["hint"]) for c in items])
    def foot(self) -> str: return self.app.why_not() or (self.app.said if self.app.contacts else "")
    dock = property(lambda self: not self.foot())   # (the front buttons' marks, unless its own foot is there)
    def view_bottom(self) -> float: return DH - FOOT_H if self.foot() else kit.ListScreen.view_bottom(self)
    def same(self, item: Contact, shown: Contact) -> bool: return item["id"] == shown["id"]

    def draw_row(self, d: Draw, item: Contact, y: float, h: float) -> None:
        w, n = DW - 2 * MARGIN - 84, self.drawing
        d.text_box(BOLD, 12.5, MARGIN, y + 12, w - 190, 44, LEFT, BLACK, item["name"])
        d.text_box(SANS, 8.5, MARGIN + w - 180, y + 14, 180, 40, RIGHT, GRAY, self.app.answers(item))
        d.text_box(SANS, 9.5, MARGIN, y + 56, w, 36, LEFT, DARK, self.app.fit_text(item["hint"], SANS, 9.5, w))
        cx, cy = DW - MARGIN - 30, y + h / 2
        d.ring(cx, cy, 26, 2.5, BLACK)
        d.text_box(SEMI, 11, cx - 26, cy - 26, 52, 52, CENTRE, BLACK, "i")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT)
        d.hot_plain(HOT_CALL0 + n, 0, y + 2, DW - MARGIN - 76, h - 4)   # (in a list's row a touch area is a plain one)
        d.hot_plain(HOT_INFO0 + n, DW - MARGIN - 76, y + 2, MARGIN + 76, h - 4)

    def draw_empty(self, d: Draw) -> None:
        a = self.app
        d.text_wrap(SANS, 10.5, MARGIN, 300, DW - 2 * MARGIN, 4, 0, CENTRE, DARK, "Asking the Studio who can be called…" if a.asking else a.said or "Nobody to call yet.")

    def draw_over(self, d: Draw) -> None:   # (the foot: only when a call can't be placed now, or the list is an old one)
        say = self.foot()
        if not say: return
        y = DH - FOOT_H
        d.fill_rect(0, y, DW, FOOT_H, WHITE)
        d.hline(0, DW, y, 1, LIGHT)
        d.text_wrap(SANS, 9.5, MARGIN, y + 14, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY, say)

    def tap(self, hot: int, e: Ev) -> None:
        a, ents = self.app, getattr(self, "ents", [])
        for hot0, info in ((HOT_CALL0, False), (HOT_INFO0, True)):
            n = hot - hot0
            if 0 <= n < len(ents) and ents[n][0] == "row":
                if info: a.push(Page, ents[n][1]["id"])
                else: self.call(ents[n][1])
                return
        if hot == HOT_AGAIN: a.ask(); a.redraw(RD_FAST)
        elif hot == HOT_NEW: a.push(Describe)
        elif hot == HOT_VOICES:
            import voices_ui
            a.push(voices_ui.VoicesScreen)

    def call(self, item: Contact) -> None:
        a = self.app
        if a.why_not():   # (said at the foot; the Studio is asked again: its line or its GPU may be free by the next tap)
            a.ask()
            a.redraw(RD_FAST)
            return
        a.push(Call, item)


# ---- a contact: who they are, who answers, Call, Edit ---------------------------------------------------------------------
class Page(kit.ListScreen):
    """A contact's page: its line, who answers, what its card says (scrolled when it is long), and at the foot Call,
    Edit or Make my own, Delete."""
    name = "talk_contact"
    row_hot = False
    app: "Talk"
    cid: str              # the contact's id (the contact itself is read from the app's list at each draw: an edit shows)
    deleting: bool

    def __init__(self, app: "Talk", cid: str) -> None:
        kit.ListScreen.__init__(self, app)
        self.cid, self.deleting = cid, False

    def header_title(self) -> str:
        c = self.app.contact(self.cid)
        return c["name"] if c else "Talk"

    def foot_h(self) -> float:
        c = self.app.contact(self.cid)
        return 0.0 if c is None else 332.0 if c["own"] else 236.0

    dock = False   # (a foot of its own where the dock would be)
    def view_bottom(self) -> float: return DH - self.foot_h()

    def items(self) -> "list[tuple[str, str, str]]":
        """The page's rows: (what, a heading, a text): its line, who answers, then the card's parts."""
        a, c = self.app, self.app.contact(self.cid)
        if c is None: return []
        raw = c["raw"]
        card = raw.get("card") if isinstance(raw.get("card"), dict) else {}
        fit = a.engines_for(c)
        rows = [("hint", "", c["hint"])] if c["hint"] else []
        if len(fit) > 1: rows.append(("answers", "Answered by", WHAT_FOR.get(a.engine_of(c), "")))
        elif fit: rows.append(("text", "", "%s answers. %s" % (fit[0].get("label") or "", WHAT_FOR.get(str(fit[0].get("id")), ""))))
        for label, text in (("What they know" if raw.get("kind") == "service" else "About them", card.get("persona")), ("You and them", card.get("relationship")),
                            ("The call", card.get("situation")), ("What you talk about", raw.get("topic"))):
            if text: rows.append(("part", label, str(text)))
        return rows

    def row_h(self, item: "tuple[str, str, str]") -> float:
        a, w, (what, _, text) = self.app, DW - 2 * MARGIN, item
        if what == "hint": return 22 + a.text_lines(SANS, 11, w, text) * a.line_h(SANS, 11)
        if what == "answers": return 126 + a.text_lines(SANS, 9, w, text) * a.line_h(SANS, 9)
        if what == "text": return 20 + a.text_lines(SANS, 9, w, text) * a.line_h(SANS, 9)
        return 56 + a.text_lines(SANS, 10, w, text) * a.line_h(SANS, 10)

    def draw_row(self, d: Draw, item: "tuple[str, str, str]", y: float, h: float) -> None:
        a, w, (what, label, text) = self.app, DW - 2 * MARGIN, item
        c = a.contact(self.cid)
        if what == "hint": d.text_wrap(SANS, 11, MARGIN, y + 12, w, 0, 0, LEFT, BLACK, text)
        elif what == "text": d.text_wrap(SANS, 9, MARGIN, y + 6, w, 0, 0, LEFT, GRAY, text)
        elif what == "answers" and c is not None:
            fit = a.engines_for(c)
            ids = [str(e.get("id")) for e in fit]
            d.text_box(SEMI, 9, MARGIN, y + 4, w, 34, LEFT, DARK, label)
            row_pill(d, HOT_ANSWERS, MARGIN, y + 42, w, 64, [str(e.get("label") or e.get("id")) for e in fit], ids.index(a.engine_of(c)) if a.engine_of(c) in ids else 0)
            d.text_wrap(SANS, 9, MARGIN, y + 116, w, 0, 0, LEFT, GRAY, text)
        else:
            d.hline(MARGIN, DW - MARGIN, y + 4, 1.5, LIGHT)
            d.text_box(SEMI, 9, MARGIN, y + 14, w, 34, LEFT, DARK, label)
            d.text_wrap(SANS, 10, MARGIN, y + 50, w, 0, 0, LEFT, BLACK, text)

    def draw_empty(self, d: Draw) -> None:
        d.text_wrap(SANS, 11, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "This contact is gone.")

    def draw_over(self, d: Draw) -> None:   # (the foot: fixed under the list)
        c = self.app.contact(self.cid)
        if c is None: return
        w, foot = DW - 2 * MARGIN, DH - self.foot_h()
        d.fill_rect(0, foot, DW, self.foot_h(), WHITE)
        d.hline(0, DW, foot, 1, LIGHT)
        d.button(HOT_CALL, MARGIN, foot + 12, w, 92, "Call", 1)
        d.button(HOT_EDIT, MARGIN, foot + 118, w, 92, "Edit" if c["own"] else "Make my own from this")
        if c["own"]: d.small_button(-1 if self.deleting else HOT_DELETE, MARGIN + w / 2 - 190, foot + 232, 380, 64, "Deleting…" if self.deleting else "Delete this contact", 0)

    def _do_delete(self) -> None:
        a, c = self.app, self.app.contact(self.cid)
        if c is None: return
        self.deleting = True
        a.remove(c, self.removed)
        a.redraw(RD_FAST)

    def tap(self, hot: int, e: Ev) -> None:
        a, c = self.app, self.app.contact(self.cid)
        if c is None: return
        if hot == HOT_DELETE:
            kit.Confirm.ask(a, e, "Delete this contact?", "It will be removed from your Studio.", self._do_delete)
            return
        fit = a.engines_for(c)
        if HOT_ANSWERS <= hot < HOT_ANSWERS + len(fit):
            a.choose_engine(c, str(fit[hot - HOT_ANSWERS].get("id")))
            a.redraw(RD_FAST)
        elif hot == HOT_CALL:
            if a.why_not(): a.toast(a.why_not()); a.ask()
            else: a.push(Call, c)
        elif hot == HOT_EDIT:
            import copy
            a.push(Editor, copy.deepcopy(c["raw"]), c["id"] if c["own"] else "")

    def removed(self, why: str) -> None:
        self.deleting = False
        if why: self.app.toast(why); self.app.redraw(RD_FAST)
        else: self.app.pop()


# ---- a contact made: said in a line, or filled in ---------------------------------------------------------------------------
KINDS = ("chat", "service", "teacher")
KIND_WORDS = ["A person", "A place to call", "A teacher"]
ABOUT = ("Who they are, in a few sentences that use their name: how old, where they live or work, what they love, how they talk. "
         "\"June is 78 and lives in a little house with a big garden. Warm, patient and a bit funny.\" Describe a person: these models don't follow instructions.")
# The editor's rows by kind: (the contact's key, the row's name, what it is, the words for it).
# what: "line" / "text" (typed: one line, several), "pill" (one of a few: [(value, label)]), "switch", "voice", "language", "answers".
GENDER = [("", "—"), ("female", "A woman"), ("male", "A man")]
ROWS: "dict[str, list[tuple]]" = {
    "chat": [("label", "Name in the list", "line", "As the list shows it: \"Grandma June\"."),
             ("hint", "The line under it", "line", "What the call is, in a few words: \"A Sunday call to hear about your week.\""),
             ("card.name", "Their name", "line", "What they are called: \"June\"."),
             ("card.persona", "About them", "text", ABOUT),
             ("card.relationship", "You and them", "text", "Who you are to each other: \"June is the other person's grandmother. They adore each other.\""),
             ("card.situation", "The call", "text", "What this call is: \"A Sunday afternoon phone call. June called to hear all about the week.\""),
             ("topic", "What you talk about", "line", "As it would follow \"Have a\": \"warm conversation about how the week went\". PersonaPlex is told it."),
             ("card.gender", "They are", "pill", GENDER),
             ("card.backchannel", "Says mm-hm", "pill", [("low", "Rarely"), ("mid", "Sometimes"), ("high", "Often")]),
             ("speak_first", "Greets you first", "switch", None), ("language", "Language", "language", None), ("engine", "Answered by", "answers", None),
             ("voice", "Voice", "voice", None)],
    "service": [("business", "The place's name", "line", "\"Tony's Pizza\"."),
                ("business_kind", "What it is", "line", "\"pizza shop\", \"dentist's office\", \"drone rental company\"."),
                ("hint", "The line under it", "line", "What the call is, in a few words: \"Order dinner: practice for a real phone call.\""),
                ("card.name", "Who picks up", "line", "The name of the person at the counter: \"Tony\"."),
                ("card.persona", "What they know", "text", "The facts a caller asks about: what is offered, prices, hours, what to check. \"Pizzas: cheese ($14), pepperoni "
                 "($16). Sides: garlic knots ($5). Pickup in 20 minutes or delivery in 40; take the address for delivery.\""),
                ("card.gender", "They are", "pill", GENDER), ("engine", "Answered by", "answers", None), ("voice", "Voice", "voice", None)],
    "teacher": [("label", "Name in the list", "line", "As the list shows it: \"Ask anything\"."),
                ("hint", "The line under it", "line", "\"A wise and friendly teacher, for questions and advice.\""),
                ("card.name", "Their name", "line", "What they are called: \"Sage\"."), ("card.persona", "About them", "text", ABOUT),
                ("card.gender", "They are", "pill", GENDER), ("engine", "Answered by", "answers", None), ("voice", "Voice", "voice", None)],
}
HEARS = ("personaplex", "For PersonaPlex", "text", "PersonaPlex was taught three shapes of text, and this contact is told to it in the one of its kind. Empty: "
         "the Studio writes it from the rows above at each call, plainly. \"Have the Studio write what is empty\" writes a better one. Yours must keep the "
         "shape: \"You enjoy having a good conversation. Have a … You are …\", or \"You work for … which is a … and your name is …. Information: …\"")
ROWS["chat"].append(HEARS)
ROWS["service"].append(HEARS)
STALES = ("card.name", "card.persona", "topic", "business", "business_kind")   # (what PersonaPlex's text is written from)
EDIT_H: float = 78.0


def row_pill(d: Draw, hot0: int, x: float, y: float, w: float, h: float, labels: "list[str]", sel: int) -> None:
    """d.segmented_pill for a list's row (where a touch area is a plain one: the list scrolls under the finger)."""
    d.round_frame(x, y, w, h, h / 2, 2.5, BLACK)
    sw = w / len(labels)
    for i, label in enumerate(labels):
        if i == sel: d.round_rect(x + i * sw + 4, y + 4, sw - 8, h - 8, (h - 8) / 2, BLACK)
        d.text_box(SANS, 10, x + i * sw, y, sw, h, CENTRE, WHITE if i == sel else BLACK, label)
        d.hot_plain(hot0 + i, x + i * sw, y, sw, h)


def blank(kind: str = "chat") -> dict:
    """A contact not yet written, as the Studio takes one."""
    return {"label": "", "hint": "", "language": "en", "speak_first": kind == "service", "voice": None, "engine": "haru" if kind == "chat" else "personaplex",
            "personaplex": "", "kind": kind, "business": "", "business_kind": "", "topic": "", "own_voice": None, "voice_preset": None, "card": card_of("", "")}


def whole(c: dict) -> dict:
    """C (one of the Studio's contacts, a draft, a kept one from before a field was there) with every field an editor reads."""
    out = blank(c.get("kind") if c.get("kind") in KINDS else "chat")
    for k in out:
        if k == "card": out["card"].update({f: v for f, v in (c.get("card") or {}).items() if f in out["card"] and isinstance(v, str)})
        elif k in c and (c[k] is None or isinstance(c[k], type(out[k])) or out[k] is None): out[k] = c[k]
    return out


def field(c: dict, key: str):
    return c["card"].get(key[5:], "") if key.startswith("card.") else c.get(key)


def put(c: dict, key: str, v) -> None:
    if key.startswith("card."): c["card"][key[5:]] = v
    else: c[key] = v


class Describe(Screen):
    """A new contact, said in a line: the Studio's language model writes it, in the shapes its speech models were
    taught; or one of two empty forms."""
    name = "talk_new"
    app: "Talk"
    text0: str        # what the editor opens with
    writing: bool     # the Studio is writing

    def enter(self) -> None:
        self.text0, self.writing = "", False
        self.open_editor()

    def open_editor(self) -> None:
        _eds[0] += 1
        self.ed, self.app.text = "talknew-%d" % _eds[0], self.text0

    def resume(self) -> None: self.open_editor()

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("New contact", "Writing…" if self.writing else "Write it", -1 if self.writing else HOT_GO)
        w = DW - 2 * MARGIN
        y = d.text_wrap(SANS, 10, MARGIN, HEADER_H + 20, w, 0, 0, LEFT, DARK,
                        "Say who answers, in a line: \"my uncle Bo who tells terrible jokes and loves fishing\", \"a bakery that takes cake orders\". "
                        "The Studio writes the rest, and you can change any of it.") + 22
        h = 3 * self.app.line_h(SANS, 12)
        d.round_frame(MARGIN - 10, y - 10, w + 20, h + 24, 14, 2.5, BLACK)
        if self.writing: d.text_wrap(SANS, 12, MARGIN, y, w, 3, 0, LEFT, GRAY, self.text0)
        else: d.editor(self.ed, MARGIN, w, 12, y, y + h, y + h, kb=True, text=self.text0, page_keys=0)
        with d.when("kb_off"):
            y += h + 50
            d.text_box(SEMI, 9, MARGIN, y, w, 34, LEFT, DARK, "Or fill it in yourself")
            for n, label in enumerate(KIND_WORDS[:2]): d.button(-1 if self.writing else HOT_SELF0 + n, MARGIN, y + 44 + n * 106, w, 92, label)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type == "kb": a.redraw(RD_FAST); return
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.pop()
        elif e.hot == HOT_GO:
            said = " ".join((a.text or "").split())[:600]
            if len(said) < 4: a.toast("Say who it is first"); return
            self.text0, self.writing = said, True
            a.draft(said, None, "en", self.written)
            a.redraw(RD_FAST)
        elif HOT_SELF0 <= e.hot < HOT_SELF0 + 2:
            a.replace_top(Editor, blank(KINDS[e.hot - HOT_SELF0]), "")

    def written(self, c: "dict | None", why: str) -> None:
        a = self.app
        self.writing = False
        if a.top() is not self: return
        if c is None:
            a.toast(why)
            self.open_editor()
            a.redraw(RD_FAST)
        else: a.replace_top(Editor, c, "")


class Editor(kit.ListScreen):
    """A contact, changed: its kind on top (the three shapes PersonaPlex was taught), then the kind's rows. Save keeps it
    at the Studio; "Write what is empty" has the Studio's language model fill the rest from what is there."""
    name = "talk_edit"
    row_hot = False
    list_y = HEADER_H + 96.0
    app: "Talk"
    c: dict           # the contact as the Studio takes one (CharacterIn's fields)
    cid: str          # its id there; "": a new one
    busy: str         # what is being waited for ("Saving…", "Writing…"); "" nothing

    def __init__(self, app: "Talk", c: dict, cid: str) -> None:
        kit.ListScreen.__init__(self, app)
        self.c, self.cid, self.busy = whole(c), cid, ""

    def header_title(self) -> str: return "Edit" if self.cid else "New contact"
    def rows(self) -> "list[tuple]": return ROWS[self.c["kind"]]
    def items(self) -> "list[tuple]": return self.rows()
    def row_h(self, item: tuple) -> float: return EDIT_H + (72 if item[2] in ("pill", "answers") else 0)
    def tail(self) -> "list[tuple[str, float]]": return [("fill", 176.0)]

    def draw_header(self, d: Draw) -> None:
        d.header(self.header_title(), self.busy or "Save", -1 if self.busy else HOT_GO)
        d.segmented_pill(HOT_PILL0 - 8, MARGIN, HEADER_H + 16, DW - 2 * MARGIN, 64, KIND_WORDS, KINDS.index(self.c["kind"]))

    def value(self, item: tuple) -> str:
        a, c, (key, _, what, _) = self.app, self.c, item
        if what == "language": return next((str(l.get("label")) for l in a.studio["languages"] if l.get("code") == c["language"]), c["language"])
        if what == "voice": return a.voice_label(c)
        if key == "personaplex" and not c["personaplex"]: return "Written from the rows above"
        return " ".join(str(field(c, key) or "").split())

    def choices(self, item: tuple) -> "list[tuple[str, str]]":
        if item[2] == "answers": return [(str(e.get("id")), str(e.get("label") or e.get("id"))) for e in self.app.engines_ready(self.c["language"])]
        return item[3]

    def draw_row(self, d: Draw, item: tuple, y: float, h: float) -> None:
        a, n, w = self.app, self.drawing, DW - 2 * MARGIN
        key, label, what, _ = item
        d.text_box(SEMI, 10.5, MARGIN, y, 290, EDIT_H, LEFT, BLACK, label)
        if what in ("pill", "answers"):
            ch = self.choices(item)
            now = field(self.c, key) or ""
            if ch: row_pill(d, HOT_PILL0 + n * 8, MARGIN, y + EDIT_H - 6, w, 64, [l for _, l in ch], max(0, [v for v, _ in ch].index(now) if now in [v for v, _ in ch] else 0))
        elif what == "switch":
            sx, sy = DW - MARGIN - 112, y + 9
            d.switch_pill(sx, sy, bool(field(self.c, key)))
            d.hot_plain(HOT_ROW0 + n, sx - 8, sy - 6, 128, 72)
        else:
            v = self.value(item)
            d.text_box(SANS, 10, MARGIN + 290, y, w - 330, EDIT_H, RIGHT, DARK if v else GRAY, a.fit_text(v or "Not said", SANS, 10, w - 340))
            d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, EDIT_H, RIGHT, BLACK, "›")
            d.hot_plain(HOT_ROW0 + n, 0, y + 2, DW, h - 4)
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def draw_tail(self, d: Draw, key: str, y: float, h: float) -> None:
        d.small_button(-1, MARGIN, y + 20, DW - 2 * MARGIN, 64, "Have the Studio write what is empty")
        if not self.busy: d.hot_plain(HOT_FILL, MARGIN, y + 20, DW - 2 * MARGIN, 64)
        d.text_wrap(SANS, 8.5, MARGIN, y + 94, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY, "The line under its name, what you talk about, and what PersonaPlex is told.")

    def tap(self, hot: int, e: Ev) -> None:
        a, c, rows = self.app, self.c, self.rows()
        ents = getattr(self, "ents", [])
        if self.busy: return
        if HOT_PILL0 - 8 <= hot < HOT_PILL0:   # the kind: its rows change, what was typed stays
            c["kind"] = KINDS[hot - (HOT_PILL0 - 8)]
            if c["kind"] != "chat": c["engine"] = "personaplex" if any(v == "personaplex" for v, _ in self.choices(("engine", "", "answers", None))) else "haru"
            c["personaplex"], self.off = "", 0.0
        elif HOT_PILL0 <= hot < HOT_FILL:
            n, seg = divmod(hot - HOT_PILL0, 8)
            if n < len(ents) and ents[n][0] == "row":
                ch = self.choices(ents[n][1])
                if seg < len(ch): put(c, ents[n][1][0], ch[seg][0])
        elif HOT_ROW0 <= hot < HOT_PILL0 and hot - HOT_ROW0 < len(ents) and ents[hot - HOT_ROW0][0] == "row":
            key, label, what, words = ents[hot - HOT_ROW0][1]
            if what == "switch": put(c, key, not field(c, key))
            elif what == "language": a.push(Pick, "Language", a.languages(), c["language"], self.set_language)
            elif what == "voice": a.push(Pick, "Voice", a.voices_for(c), a.voice_of(c), self.set_voice, c.get("engine") != "personaplex")
            else: a.push(Field, label, words, str(field(c, key) or ""), what == "line", lambda text, key=key: self.typed(key, text))
            return
        elif hot == HOT_FILL:
            self.busy = "Writing…"
            a.draft("", self.sending(), c["language"], self.filled)
        elif hot == HOT_GO: self.save()
        a.redraw(RD_FAST)

    def typed(self, key: str, text: str) -> None:
        """A text of the contact was typed. What PersonaPlex is told was written from the others: one of them changed,
        and it is written again (by the Studio at the next call, or here by "Have the Studio write what is empty")."""
        c = self.c
        if key in STALES and text != str(field(c, key) or ""): c["personaplex"] = ""
        put(c, key, text)

    def set_language(self, code: str) -> None:
        c = self.c
        if code != c["language"]: c["language"], c["own_voice"], c["voice"] = code, None, None
        if c["engine"] not in [v for v, _ in self.choices(("engine", "", "answers", None))]: c["engine"] = "haru"

    def set_voice(self, v: str) -> None:
        c = self.c
        c["voice"] = c["own_voice"] = c["voice_preset"] = None
        if v.startswith("mine:"): c["voice"] = v[5:]
        elif v.startswith("theirs:"): c["voice_preset"] = v[7:]
        elif v: c["own_voice"] = v

    def sending(self) -> dict:
        """The contact as it is sent: a place is listed by its name, and has what a call's card needs."""
        import copy
        c = copy.deepcopy(self.c)
        card = c["card"]
        for k in ("label", "hint", "business", "business_kind", "topic"): c[k] = " ".join(str(c[k]).split())
        if c["kind"] == "service":
            c["label"] = c["business"] or c["label"]   # (a place is listed by its name)
            c["speak_first"] = True
            who = card["name"] or "Someone"
            card["relationship"] = card["relationship"] or "The other person is a customer calling %s." % (c["business"] or "the place")
            card["situation"] = card["situation"] or "Someone calls %s. %s answers and helps with what they ask." % (c["business"] or "the place", who)
        else: c["business"] = c["business_kind"] = ""
        if c["kind"] != "chat": c["topic"] = ""
        c["label"] = c["label"] or card["name"]
        return c

    def filled(self, got: "dict | None", why: str) -> None:
        """The Studio's language model wrote the contact out: what was empty here takes its words."""
        a, c = self.app, self.c
        self.busy = ""
        if got is None: a.toast(why)
        else:
            new = whole(got)
            for key in ("label", "hint", "topic", "business", "business_kind", "personaplex", "card.name", "card.persona", "card.relationship", "card.situation"):
                if not str(field(c, key) or "").strip(): put(c, key, field(new, key))
        if a.top() is self: a.redraw(RD_FAST)

    def save(self) -> None:
        a, c = self.app, self.sending()
        if not c["label"]: a.toast("Give it a name first"); return
        if not c["card"]["persona"].strip(): a.toast("Say what they know first" if c["kind"] == "service" else "Say something about them first"); return
        if a.voice_of(c) == "" and not a.voices_for(c)[0][0] == "": a.toast("Choose a voice: none here speaks that language"); return
        self.busy = "Saving…"
        a.keep(c, self.cid, self.saved)
        a.redraw(RD_FAST)

    def saved(self, why: str, cid: str = "") -> None:
        a = self.app
        self.busy = ""
        if why:
            a.toast(why)
            if a.top() is self: a.redraw(RD_FAST)
        elif a.top() is self:
            a.pop()
            under = a.top()
            if isinstance(under, Page) and not self.cid: under.cid = cid   # (made from one of the Studio's: its page is now the new one's)

    def back(self) -> None:
        if not self.busy: self.app.pop()


class Field(Screen):
    """One of a contact's texts, typed: a title, the words for it, the text, Done → done(text)."""
    name = "talk_field"
    app: "Talk"

    def __init__(self, app: "Talk", title: str, words: str, text: str, line: bool, done: "Callable[[str], None]") -> None:
        Screen.__init__(self, app)
        self.title, self.words, self.text0, self.line, self.done = title, words, text, line, done

    def enter(self) -> None:
        _eds[0] += 1
        self.ed, self.app.text = "talkfield-%d" % _eds[0], self.text0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.title, "Done", HOT_GO)
        w = DW - 2 * MARGIN
        y = d.text_wrap(SANS, 9.5, MARGIN, HEADER_H + 20, w, 0, 0, LEFT, DARK, self.words) + 26
        if self.line:
            h = 2 * self.app.line_h(SANS, 12)
            d.round_frame(MARGIN - 10, y - 10, w + 20, h + 24, 14, 2.5, BLACK)
            d.editor(self.ed, MARGIN, w, 12, y, y + h, y + h, kb=True, text=self.text0, page_keys=0, single=1)
        else:
            d.hline(MARGIN, DW - MARGIN, y - 12, 1.5, LIGHT)
            d.editor(self.ed, MARGIN, w, 11.5, y, DH - 30, slate.KB_TOP - 10, kb=True, text=self.text0)

    def finish(self, text: str) -> None:
        self.done(" ".join(text.split()) if self.line else text.strip())
        self.app.pop()

    def event(self, e: Ev) -> None:
        if e.type == "kb": self.app.redraw(RD_FAST)
        elif e.type == "enter": self.finish(e.text or "")
        elif e.type == "tap" and e.hot == HOT_GO: self.finish(self.app.text or "")
        elif e.type == "tap" and e.hot == HOT_BACK: self.app.pop()


class Pick(kit.ListScreen):
    """One of a list: [(value, label, heading)]; a tap chooses → done(value)."""
    name = "talk_pick"
    app: "Talk"

    def __init__(self, app: "Talk", title: str, choices: "list[tuple[str, str, str]]", chosen: str, done: "Callable[[str], None]", allow_clone: bool = False) -> None:
        kit.ListScreen.__init__(self, app)
        self.title, self.choices, self.chosen, self.done, self.allow_clone = title, choices, chosen, done, allow_clone

    def buttons(self) -> "list[tuple[str, int]]":
        return [("+ Clone", HOT_CLONE_PICK)] if self.allow_clone else []

    def items(self) -> "list[tuple[str, str, str]]": return self.choices
    def row_h(self, item: tuple) -> float: return 84.0
    def section(self, item: tuple) -> "str | None": return item[2] or None

    def draw_row(self, d: Draw, item: tuple, y: float, h: float) -> None:
        on = item[0] == self.chosen
        if on: d.disc(MARGIN + 16, y + h / 2, 12, BLACK)
        else: d.ring(MARGIN + 16, y + h / 2, 12, 2.5, GRAY)
        d.text_box(SEMI if on else SANS, 11.5, MARGIN + 50, y, DW - 2 * MARGIN - 50, h, LEFT, BLACK, item[1])
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def on_row(self, item: tuple) -> None:
        self.done(item[0])
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_CLONE_PICK and self.allow_clone:
            import voices_ui

            def created(v: dict) -> None:
                self.done("mine:%s" % v["id"])
                if self.app.top() is self:
                    self.app.pop()

            self.app.push(voices_ui.CloneVoiceScreen, created)
            return
        kit.ListScreen.tap(self, hot, e)


# ---- the call ---------------------------------------------------------------------------------------------------------------
class Call(kit.CallScreen):
    """A call with a contact: kit's call screen, one of the Studio's voices in Claude's place."""
    name = "talk_call"
    app: "Talk"
    idle_hint = "Tap to call again"
    voice_input = False   # (a Studio voice: no glyph, no push to talk; Mute in the header)
    state_words = {"speaking": "Speaking", "starting": "Ringing…"}
    problem: str          # why the call didn't go through (a busy line: the Studio's sentence), shown in the band; "" none
    preview = [["agent", "Hi, sweetheart! Oh, it is so good to hear your voice."],
               ["agent", "I baked a pie this morning, the apple one, and the whole house smells of it. So tell me, how was your week?"],
               ["agent", "Mm-hm. Oh, I know. And did you get any sleep after all that?"]]

    def __init__(self, app: "Talk", contact: Contact) -> None:
        kit.CallScreen.__init__(self, app)
        self.contact, self.title, self.muted, self.problem = contact, contact["name"], False, ""
        self.model = app.answers(contact)
        self.meta = {"contact": contact["id"], "name": contact["name"]}

    def place(self) -> None:   # (kit.CallScreen.start: the Studio's voice, not Claude)
        a, c = self.app, self.contact
        self.muted, self.problem, self.panel_h = False, "", 0
        chosen = a.chosen.get(c["id"])   # (only one chosen on its page is said: else the Studio knows who answers it best)
        a.talk(c["id"], self.on_call, engine=chosen if chosen and chosen == a.engine_of(c) else None)

    def draw_panel(self, d: Draw, x: float, y: float, w: float, h: float) -> None:   # (the band: only when a call didn't go through)
        d.text_wrap(SANS, 10.5, x, y + 4, w, 3, 0, LEFT, BLACK, self.problem)

    def speed_pill(self, d: Draw, x: float, y: float, w: float, h: float) -> None:   # (where Claude's call has its speed: Mute)
        live = self.app.calling() and self.state not in ("starting", "ringing", "ending", "off")
        bw = min(w, 220.0)
        bx = x + w - bw
        if self.muted:
            d.round_rect(bx, y, bw, h, h / 2, BLACK)
            d.text_box(SEMI, 10.5, bx, y, bw, h, CENTRE, WHITE, "Muted")
        else:
            d.round_frame(bx, y, bw, h, h / 2, 2.5, BLACK if live else LIGHT)
            d.text_box(SEMI, 10.5, bx, y, bw, h, CENTRE, BLACK if live else GRAY, "Mute")
        if live: d.hot(HOT_MUTE, bx, y, bw, h, h / 2)

    def on_tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_MUTE and self.app.calling():
            self.muted = not self.muted
            self.app.call_mute(self.muted)
            self.app.redraw(RD_FAST)

    def on_call(self, what: str, v: object) -> None:
        if what == "ended": self.muted = False
        if what == "err":   # (a whole sentence: in the band, not the line under the state)
            self.problem, self.panel_h = str(v), 110
            if self.app.visible and self.app.top() is self: self.app.redraw(RD_FAST)
            return
        kit.CallScreen.on_call(self, what, v)


class Talk(kit.App):
    id = "talk"
    home = Home
    contacts: "list[Contact]"   # who can be called: the Studio's last answer (kept in contacts.json)
    studio: Studio              # what it said with them: who answers, the headings, the voices (kept there too)
    chosen: "dict[str, str]"    # who answers a contact, where that was chosen on its page: {id: engine} (answers.json)
    asking: bool                # the Studio is being asked
    said: str                   # what the last asking came to, when it wasn't a list ("" then): a sentence for the screen
    gpu: str                    # what the Studio's GPU is busy with ("a picture"), "" when free: a call now would be a busy line
    line: str                   # who is on the Studio's one line ("" nobody)

    def setup(self) -> None:
        import voices_ui
        self.contacts, self.asking, self.said, self.gpu, self.line, self.chosen = [], False, "", "", "", {}
        self.studio = {"engines": [], "groups": [], "own_voices": [], "languages": [], "voices": []}
        self.voice_client = voices_ui.VoiceClient(self)
        if self.preview:
            import copy
            self.contacts, self.studio = copy.deepcopy(PREVIEW), copy.deepcopy(PREVIEW_STUDIO)
            self.studio["voices"] = [{"id": v["id"], "name": v["name"]} for v in self.voice_client.mine]
            return
        try:
            with open(os.path.join(self.data, "contacts.json"), encoding="utf-8") as f: kept = json.load(f)
            self.contacts = [contact_of({**(c.get("raw") or {}), "id": c["id"], "label": c.get("name"), "hint": c.get("hint"), "group": c.get("group"),
                                         "engine": c.get("engine"), "language": c.get("language")}, bool(c.get("own")))
                             for c in kept["contacts"] if isinstance(c, dict) and c.get("id")]
            if isinstance(kept.get("studio"), dict): self.studio = studio_of(kept["studio"])
        except (OSError, ValueError, KeyError, TypeError): pass
        try:
            with open(os.path.join(self.data, "answers.json"), encoding="utf-8") as f: self.chosen = {str(k): str(v) for k, v in json.load(f).items()}
        except (OSError, ValueError, AttributeError): pass

    # ---- the list ----
    def url(self, more: str = "") -> str: return (self.secret_env("voice.env", "CALLS_LIST_URL") or (self.studio_origin() + "/v1/calls")) + more
    def contact(self, cid: str) -> "Contact | None": return next((c for c in self.contacts if c["id"] == cid), None)
    def group_label(self, gid: str) -> str: return next((str(g.get("label")) for g in self.studio["groups"] if g.get("id") == gid), "Who to call")

    def why_not(self) -> str:
        """Why a call can't be placed now, as a sentence; "" when it can."""
        if self.preview: return ""
        if self.mic() <= 0: return "Calls need a headset connected for calls."
        if not self.wifi()[1]: return "Calls need Wi-Fi."
        if self.line: return "%s is on the Studio's line: there is one. Try when it hangs up." % self.line
        if self.gpu: return "The Studio is busy with %s: a call now would get a busy tone." % self.gpu
        return ""

    def ask(self) -> None:
        """Ask the Studio who can be called, and whether its line and its GPU are free."""
        if self.preview or self.asking: return
        self.asking = True
        self.https(self.url(), self.asked, auth="keys", timeout=20)

    def keep_list(self) -> None:
        with open(os.path.join(self.data, "contacts.json"), "w", encoding="utf-8") as f:
            json.dump({"at": time.strftime("%Y-%m-%d %H:%M"), "contacts": self.contacts, "studio": self.studio}, f, ensure_ascii=False)

    def asked(self, r) -> None:
        self.asking = False
        listing = None
        if r.ok:
            try: listing = r.json()
            except ValueError: listing = None
        if isinstance(listing, dict):
            self.contacts, self.studio, self.said = contacts_of(listing), studio_of(listing), ""
            self.gpu = str(listing.get("gpu") or "")
            busy = listing.get("busy")
            self.line = str(busy.get("who") or "Someone") if isinstance(busy, dict) and not self.calling() else ""
            self.keep_list()
        elif r.refused or r.status in (401, 403): self.said = "The Studio didn't take this slate's key."
        elif r.error.startswith("No key"): self.said = "This slate has no key for the Studio yet."
        elif r.status: self.said = "The Studio answered %d. The list is the last one it gave." % r.status
        else: self.said = "The Studio can't be reached. The list is the last one it gave." if self.contacts else "The Studio can't be reached."
        if self.said: self.logm("talk: %s (%s)" % (self.said, r.error or r.status))
        if self.visible: self.redraw(RD_FAST)

    # ---- who answers ----
    def engines_ready(self, language: str) -> "list[dict]":
        """Who could answer a contact in LANGUAGE: the Studio's models that are set up, speak it and play a character."""
        return [e for e in self.studio["engines"] if e.get("ready") and e.get("card", True) and language in (e.get("languages") or [language])]

    def engines_for(self, c: Contact) -> "list[dict]": return self.engines_ready(c["language"])

    def engine_of(self, c: Contact) -> str:
        """Who answers C: the one chosen on its page, else its own, else Haru; "" when the Studio named nobody."""
        fit = [str(e.get("id")) for e in self.engines_for(c)]
        for want in (self.chosen.get(c["id"]), c["engine"], "haru"):
            if want in fit: return str(want)
        return fit[0] if fit else ""

    def answers(self, c: Contact) -> str:
        e = self.engine_of(c)
        return next((str(x.get("label") or "") for x in self.studio["engines"] if x.get("id") == e), "")

    def choose_engine(self, c: Contact, engine: str) -> None:
        if engine == c["engine"]: self.chosen.pop(c["id"], None)
        else: self.chosen[c["id"]] = engine
        with open(os.path.join(self.data, "answers.json"), "w", encoding="utf-8") as f: json.dump(self.chosen, f)

    # ---- an editor's lists ----
    def languages(self) -> "list[tuple[str, str, str]]":
        """The languages a contact can speak here: those a voice speaks, and any at all with a recording of the person's own."""
        spoken = {v.get("language") for v in self.studio["own_voices"]}
        return [(str(l.get("code")), str(l.get("label")), "") for l in self.studio["languages"] if l.get("code") in spoken or self.studio["voices"]] or [("en", "English", "")]

    def voices_for(self, c: dict) -> "list[tuple[str, str, str]]":
        """The voices C can have with who answers it: PersonaPlex's own; else the speech server's in its language and the
        person's recordings. The first is "the usual one" (by gender) where there is one."""
        s = self.studio
        if c.get("engine") == "personaplex":
            theirs = next((e.get("voices") or [] for e in s["engines"] if e.get("id") == "personaplex"), [])
            return [("", "The usual one", "")] + [("theirs:%s" % v.get("id"), str(v.get("label")), "PersonaPlex's own") for v in theirs if isinstance(v, dict)]
        own = [v for v in s["own_voices"] if v.get("language") == c.get("language")]
        out = [("", "The usual one", "")] if own else []
        for gender, head in (("female", "Women"), ("male", "Men")):
            out += [(str(v.get("id")), "%s%s" % (v.get("label"), " (%s)" % v["note"] if v.get("note") else ""), head) for v in own if v.get("gender") == gender]
        return out + [("mine:%s" % v.get("id"), str(v.get("name") or "A recording"), "Your recordings") for v in s["voices"]] or [("", "None here speaks it", "")]

    def voice_of(self, c: dict) -> str:
        """C's voice as voices_for() names it; "": the usual one."""
        if c.get("engine") == "personaplex": return "theirs:%s" % c["voice_preset"] if c.get("voice_preset") else ""
        return "mine:%s" % c["voice"] if c.get("voice") else str(c.get("own_voice") or "")

    def voice_label(self, c: dict) -> str:
        now = self.voice_of(c)
        return next((label for v, label, _ in self.voices_for(c) if v == now), "The usual one")

    # ---- the Studio's contacts, changed ----
    def why(self, r, what: str) -> str:
        """Why the Studio didn't do WHAT, as a sentence: its own where it gave one."""
        try: said = r.json().get("detail") if r.data else None
        except (ValueError, AttributeError): said = None
        if isinstance(said, str) and said: return said
        if r.status == 422: return "The Studio didn't take that: something in it is too long or not allowed."
        return "The Studio answered %d: %s." % (r.status, what) if r.status else "The Studio can't be reached: %s." % what

    def draft(self, about: str, so_far: "dict | None", language: str, done: "Callable[[dict | None, str], None]") -> None:
        """Have the Studio's language model write a contact: from ABOUT (a line), or SO_FAR filled in. DONE(contact, why)."""
        if self.preview: done(None, "Not in a preview"); return

        def got(r) -> None:
            c = None
            if r.ok:
                try: c = r.json().get("character")
                except (ValueError, AttributeError): c = None
            done(c if isinstance(c, dict) else None, "" if isinstance(c, dict) else self.why(r, "nothing was written"))
        self.https(self.url("/characters/draft"), got, method="POST", headers={"Content-Type": "application/json"}, auth="keys", timeout=170,
                   body={"about": about, "language": language, **({"so_far": so_far} if so_far else {})})

    def keep(self, c: dict, cid: str, done: "Callable[[str, str], None]") -> None:
        """Keep contact C at the Studio (CID: the one it replaces; "": a new one). DONE(why, id): why "" when it is kept, as ID."""
        if self.preview: done("Not in a preview", ""); return

        def got(r) -> None:
            made = None
            if r.ok:
                try: made = r.json()
                except ValueError: made = None
            if not (isinstance(made, dict) and made.get("id")): done(self.why(r, "it wasn't saved"), ""); return
            new = contact_of(made, True)
            self.contacts = [new if x["id"] == new["id"] else x for x in self.contacts] if self.contact(new["id"]) else [new] + self.contacts
            self.keep_list()
            done("", new["id"])
        self.https(self.url("/characters" + ("/" + cid if cid else "")), got, method="PUT" if cid else "POST", headers={"Content-Type": "application/json"}, auth="keys",
                   timeout=30, body=c)

    def remove(self, c: Contact, done: "Callable[[str], None]") -> None:
        """Delete one of the person's own contacts at the Studio. DONE(why): "" when it is gone."""
        def got(r) -> None:
            if not (r.ok or r.status == 404): done(self.why(r, "it wasn't deleted")); return
            self.contacts = [x for x in self.contacts if x["id"] != c["id"]]
            self.chosen.pop(c["id"], None)
            self.keep_list()
            done("")
        self.https(self.url("/characters/" + c["id"]), got, method="DELETE", auth="keys", timeout=30)


app = Talk()


def goto_call(a: Talk, n: str = "1") -> None:   # (`shot talk+call`: a contact's call; in previews, seeded)
    cs = a.contacts or PREVIEW
    a.push(Call, cs[min(int(n) if n.isdigit() else 0, len(cs) - 1)])


def goto_contact(a: Talk, n: str = "2") -> None:   # (`shot talk+contact`: a contact's page)
    cs = a.contacts or PREVIEW
    a.push(Page, cs[min(int(n) if n.isdigit() else 0, len(cs) - 1)]["id"])


def goto_edit(a: Talk, n: str = "0") -> None:   # (`shot talk+edit`: the editor on a contact)
    import copy
    cs = a.contacts or PREVIEW
    c = cs[min(int(n) if n.isdigit() else 0, len(cs) - 1)]
    a.push(Editor, copy.deepcopy(c["raw"]), c["id"] if c["own"] else "")


def goto_new(a: Talk) -> None: a.push(Describe)   # (`shot talk+new`)


def goto_voices(a: Talk) -> None:   # (`shot talk+voices`: cloned voices list)
    import voices_ui
    a.push(voices_ui.VoicesScreen)


def goto_voice(a: Talk, n: str = "0") -> None:   # (`shot talk+voice`: one cloned voice's detail)
    import voices_ui
    vs = a.voice_client.mine or voices_ui.PREVIEW_VOICES
    v = vs[min(int(n) if n.isdigit() else 0, len(vs) - 1)]
    a.push(voices_ui.VoiceDetailScreen, str(v["id"]))


def goto_clone(a: Talk, mode: str = "rec") -> None:   # (`shot talk+clone`: clone a new voice)
    import voices_ui
    s = a.push(voices_ui.CloneVoiceScreen)
    if mode == "phone":
        s.mode = 1
    elif mode == "live":
        s.recording = True
        s.rec_live = True
        s.rec_mark = 2
