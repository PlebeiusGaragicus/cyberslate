"""
brief.py — a voice memo's brief, made by the agent: a summary, drafted calendar events / to-dos / tickets, or web
search answers returned to the Journal entry.

A memo with words is given to the Studio's own model (agentkit.run_turn with private=True: cyberslate refuses any other
model so transcriptions are never auto-sent elsewhere), with brief.md as its instructions, the web (a few searches and
pages: Tavily, the system's key) and one tool, file_brief, whose input is the brief. It only drafts: no calendar or
to-do tool is given. The brief is kept beside the memo's words, audio/NAME.brief.json (a Brief), and goes with the
memo. A run that failed is kept as {"err", "tries"} and tried again at the next sync, MAX_TRIES times in all.
"""
import json
import os
import time
from typing import Any, Callable, Literal, TypedDict

import agentkit

PROMPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "brief.md")
MAX_TRIES = 3
MIN_WORDS = 8              # a memo shorter than this gets no brief (a test, "okay"): its words say it all
SEARCHES, PAGES = 3, 5     # the web, for one memo
KINDS = ("idea", "todo", "event", "question", "ticket", "note")
KIND_LABEL = {"idea": "Idea", "todo": "To-do", "event": "Event", "question": "Question", "ticket": "Ticket", "note": "Note"}


class Draft(TypedDict, total=False):
    type: Literal["todo", "event", "ticket"]
    text: str          # a to-do's or a ticket's words; an event's title
    due: str           # a to-do's day, YYYY-MM-DD
    start: str         # an event's start, YYYY-MM-DD HH:MM (or a day alone)
    end: str
    where: str


class Source(TypedDict):
    title: str
    url: str


class Brief(TypedDict, total=False):
    kind: str          # one of KINDS
    title: str
    summary: list[str]
    drafts: list[Draft]
    answer: str
    sources: list[Source]
    model: str         # what made it ("default": the Studio's)
    made: int          # when (epoch seconds)
    err: str           # a run that failed: why (no brief yet)
    tries: int         # runs that failed


SPEC = {
    "description": "File the memo's brief. Call this once, when the brief is ready.",
    "input_schema": {
        "type": "object",
        "properties": {
            "kind": {"type": "string", "enum": list(KINDS), "description": "What the memo mostly is."},
            "title": {"type": "string", "description": "What it is about, 8 words at most."},
            "summary": {"type": "array", "items": {"type": "string"}, "description": "3 to 8 short bullet lines, the user's own words quoted where they said it best."},
            "drafts": {"type": "array", "description": "Every to-do, event or ticket the memo holds (none: an empty list).",
                       "items": {"type": "object", "properties": {
                           "type": {"type": "string", "enum": ["todo", "event", "ticket"]},
                           "text": {"type": "string", "description": "The to-do or the ticket; the event's title."},
                           "due": {"type": "string", "description": "A to-do's day, YYYY-MM-DD, if said."},
                           "start": {"type": "string", "description": "An event's start, YYYY-MM-DD HH:MM."},
                           "end": {"type": "string", "description": "An event's end, YYYY-MM-DD HH:MM, if said."},
                           "where": {"type": "string"}}, "required": ["type", "text"]}},
            "answer": {"type": "string", "description": "For a question you looked up: the answer, a few plain sentences."},
            "sources": {"type": "array", "items": {"type": "object", "properties": {"title": {"type": "string"}, "url": {"type": "string"}},
                                                     "required": ["title", "url"]}},
        },
        "required": ["kind", "title", "summary"],
    },
}


def path_of(audio_path: str) -> str:
    """The brief's file beside the memo AUDIO_PATH (…/V-….wav → …/V-….brief.json)."""
    return audio_path[:-4] + ".brief.json"


def load(p: str) -> "Brief | None":
    try:
        with open(p, encoding="utf-8") as f: b = json.load(f)
        return b if isinstance(b, dict) else None
    except (OSError, ValueError): return None


def save(p: str, b: Brief) -> None:
    with open(p + ".tmp", "w", encoding="utf-8") as f: json.dump(b, f, ensure_ascii=False)
    os.replace(p + ".tmp", p)


def ready(b: "Brief | None") -> bool: return bool(b and b.get("title") and not b.get("err"))


def wants(words: str, b: "Brief | None") -> bool:
    """A memo with these words should be briefed now: long enough, no brief yet, not given up on."""
    return len(words.split()) >= MIN_WORDS and not ready(b) and (b or {}).get("tries", 0) < MAX_TRIES


def clean(inp: dict) -> Brief:
    """The model's file_brief input, as a Brief: its kinds and fields checked, strings only."""
    s = lambda v, n=400: str(v).strip()[:n] if isinstance(v, (str, int, float)) else ""
    b: Brief = {"kind": inp.get("kind") if inp.get("kind") in KINDS else "note", "title": s(inp.get("title"), 120) or "Voice memo",
                "summary": [s(x) for x in inp.get("summary") or [] if s(x)][:10]}
    drafts = []
    for d in inp.get("drafts") or []:
        if not isinstance(d, dict) or d.get("type") not in ("todo", "event", "ticket") or not s(d.get("text")): continue
        x: Draft = {"type": d["type"], "text": s(d["text"])}
        for k in ("due", "start", "end", "where"):
            if s(d.get(k), 40 if k != "where" else 120): x[k] = s(d.get(k), 40 if k != "where" else 120)   # type: ignore[literal-required]
        drafts.append(x)
    if drafts: b["drafts"] = drafts[:6]
    if s(inp.get("answer"), 2000): b["answer"] = s(inp.get("answer"), 2000)
    src = [{"title": s(x.get("title"), 160), "url": s(x.get("url"), 400)} for x in inp.get("sources") or []
           if isinstance(x, dict) and s(x.get("url"), 400).startswith("http")]
    if src: b["sources"] = src[:6]   # type: ignore[typeddict-item]
    return b


def markdown(b: Brief, head: str = "") -> str:
    """The brief as the memo's screen and the Agent's chat show it. HEAD: the entry's day and time (shown on the line
    right under the full brief title, since the memo's top bar shows only the entry number)."""
    kind = KIND_LABEL.get(b.get("kind", ""), "Note")
    if head and b.get("title"): out = ["**%s**<br>**%s** · %s" % (b["title"], kind, head)]
    else: out = ["**%s** · %s" % (kind, head or b.get("title", ""))]
    if b.get("summary"): out.append("\n".join("- " + x for x in b["summary"]))
    if b.get("answer"): out.append(b["answer"])
    for d in b.get("drafts") or []:
        if d["type"] == "todo": out.append("**To-do:** %s%s" % (d["text"], " (by %s)" % d["due"] if d.get("due") else ""))
        elif d["type"] == "event":
            when = " · ".join(x for x in (d.get("start", ""), ("until " + d["end"]) if d.get("end") else "", d.get("where", "")) if x)
            out.append("**Event:** %s%s" % (d["text"], " (%s)" % when if when else ""))
        else: out.append("**Ticket:** %s" % d["text"])
    if b.get("sources"): out.append("Sources: " + " · ".join("[%s](%s)" % (x["title"] or x["url"], x["url"]) for x in b["sources"]))
    return "\n\n".join(out)


MEMO = (
    "Below is one of the user's voice memos, in the words speech recognition heard (names and odd words may be "
    "misheard). They record memos on walks, thinking out loud: an idea, something to remember or to do, a question, "
    "or thoughts. Your first answer was a brief of it. Now help them take it further: refine a draft, look into a "
    "follow-up question, flesh the idea out. You can't add to their calendar or to-do list: write a to-do or an event "
    "out as a draft when they ask for one. Never invent what they didn't say."
)


def chat_question(words: str, label: str) -> "tuple[str, str]":
    """A chat about a memo, its first message: (what the model is sent, what its bubble shows)."""
    shown = "Recorded %s.\n\n%s" % (label, words.strip())
    return MEMO + "\n\n" + shown, shown


def make(app: Any, words: str, label: str, scratch: str, done: "Callable[[Brief | None, str], None]") -> "agentkit.Turn":
    """The brief of a memo of WORDS (recorded LABEL: "Thursday, December 5, 2:20 PM") asked of the Studio's model.
    DONE(brief, "") or DONE(None, why), on the app's loop. SCRATCH: a file in app.data for the run's conversation."""
    try: os.unlink(scratch)
    except OSError: pass
    conv = agentkit.Conversation(scratch)
    with open(PROMPT, encoding="utf-8") as f: system = f.read().strip()
    system += "\n\nToday is %s." % time.strftime("%A, %B %-d, %Y, %-I:%M %p")
    conv.user("My voice memo, recorded %s:\n\n%s" % (label, words.strip()))
    got: dict[str, Brief] = {}
    turn: list[Any] = [None]

    def file_brief(inp: dict) -> str:
        got["b"] = clean(inp)
        return "Filed. You're done: say nothing more."

    def on(what: str, v: Any) -> None:
        if what == "tool_result" and v.get("name") == "file_brief" and got and turn[0]: turn[0].stop(); return
        if what not in ("done", "err", "stopped"): return
        if got: done(dict(got["b"], model="default", made=int(time.time())), "")
        else: done(None, str(v) if what == "err" else "no brief was filed (%s)" % v)

    tools = dict(agentkit.web_tools(app, searches=SEARCHES, pages=PAGES), file_brief=(SPEC, file_brief))
    turn[0] = agentkit.run_turn(app, conv, model="", system=system, tools=tools, on=on, max_rounds=10, effort="low", private=True)
    return turn[0]
