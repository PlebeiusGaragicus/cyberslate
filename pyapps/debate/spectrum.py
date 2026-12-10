"""
Spectrum Street Epistemology: Debate's game of seven lines (2026-12-08, ../docs/proposal-agora.md in kindle-hacking).
A claim is read; everyone steps onto a line from Strongly disagree to Strongly agree; a facilitator asks why each is
standing where they stand and what would move them one line; people repeat each other back, ask each other questions,
and sometimes move. The user, 2026-12-08: "there should be a facilitator agent.. but also the other participant should
also be an agent.. the participant should have gaps like a real human.. if certain questions were asked it would likely
have an 'ah ha' moment and perhaps move mats.. but perhaps the participant could act up and become more extreme".

The prompts and the game's rules live here, apart from any screen, so a tool on the Mac can play whole games with real
models (tools/spectrum-try.py). Four kinds of call, each its own context so the walls are real:
  casting      (cast_system / cast_request → parse_cast): the claim made one clear statement, and two participants'
               hidden cards (who they are, their line, their reasons, the one under them, gaps, triggers)
  facilitator  (facilitator_system, turn_request): runs the game; sees what was said and where people stand, never a card
  participant  (participant_system, turn_request): one person on a line, with their own card only
  coach        (coach_system, coach_request): after the game, everything: cards, the whole talk, the paths; a spoken debrief
The user takes a seat: a participant (honest, or steelmanning a line they don't hold) or the facilitator.

Each turn is said aloud, so its text is speech; its last lines may carry the game's moves, never spoken:
  NEXT: NAME      (facilitator, or the user as facilitator) who speaks next
  ASK: NAME       (a participant) they put a question to another participant, who answers next
  MOVE: toward true|false   (anyone on a line) one line toward Strongly agree or Strongly disagree (2026-12-08: asked
                  for a line's name, the model stepped the wrong way; a line's name is still taken, cut to one step)
  END             (facilitator) the game is over
Models forget the tags, or put them after the last sentence: parse_turn takes them from anywhere at a line's end, a step
said in words ("I'm stepping to Neutral") counts, and a facilitator's turn with no NEXT goes to whom it addressed
(addressed). A model stepping out of the game ("I'm an AI…", refused) is asked again with STAY.
Tried by real models: 2026-12-08, the Studio's default model, 16 games (NOTES.md in kindle-hacking).
Method: Boghossian & Lindsay, How to Have Impossible Conversations (2019): ask how people know, not what; calibrated
"how/what" questions; scales; disconfirmation; no facts unasked; Golden Bridges with no toll; Rapoport's rules.
"""
import json
import random
import re
from typing import Optional, TypedDict

import skills

LINES: list[str] = ["Strongly disagree", "Disagree", "Slightly disagree", "Neutral",
                    "Slightly agree", "Agree", "Strongly agree"]
NEUTRAL_LINE = 3
FACILITATOR = "Facilitator"       # the facilitator's name in the talk (an agent, or the user in that seat)
PLAYER = "Human"                  # the user's name in the talk (the user, 2026-12-09: "refer to the human as the human … When they
                                  # use the word you it's confusing"); "Player" until then


class Card(TypedDict, total=False):
    """One participant, as the casting call wrote them. Only they (and the coach, afterwards) see it."""
    name: str                     # a first name
    who: str                      # one sentence: who they are
    line: str                     # one of LINES, where they step first (parse_cast puts it on the side of verdict)
    verdict: str                  # "true" | "false" | "unsure": what they think of the claim as written
    sturdy: bool                  # their reasons hold up under questioning better than they first sound
    voice: str                    # "woman" | "man": which of the Studio's voices says their words
    temperament: str              # "open" | "guarded" | "prickly"
    stated_reasons: list[str]     # what they say first
    talking_points: list[str]     # rehearsed lines they fall back on when pushed
    load_bearing: str             # the reason that really holds the belief up: often not one they state
    ground: str                   # its kind: personal experience | culture | definition | religion | reason | evidence
    buttress: str                 # the second support under it
    would_move: str               # what, honestly, would move them one line ("" if nothing would)
    disconfirmable: str           # "yes" | "only wildly" | "no"
    gaps: list[str]               # what, if someone reached it with a good question, would give them an "aha"
    identity_stake: str           # "low" | "medium" | "high": how much being a good person rides on it
    triggers: list[str]           # what makes them dig in


class Said(TypedDict, total=False):
    """One thing said in the game, as kept and as shown to every call."""
    who: str                      # FACILITATOR, PLAYER or a participant's name; "" for the game's own note
    text: str                     # the speech
    move: int                     # their new line, if they stepped
    toward: int                   # (parse_turn only) MOVE: toward true (+1) or false (-1): Game.add makes it a move
    to: str                       # NEXT or ASK's name
    diag: dict                    # Diagnose-Before-Speak headers (reflected_fairly, gap_reached, trigger_hit, commit)


def line_no(name: str) -> Optional[int]:
    """The line called NAME (case and spacing forgiven), or None."""
    n = re.sub(r"[^a-z ]", "", name.lower()).strip()
    for i, l in enumerate(LINES):
        if l.lower() == n: return i
    return None


def step_toward(old: int, new: int) -> int:
    """A move is one line at a time: a jump becomes the first step of it."""
    return old if new == old else old + (1 if new > old else -1)


TAG = re.compile(r"[*_(\[]*\b(NEXT|ASK|MOVE)\b[*_]*\s*:\s*[*_]*([A-Za-z][A-Za-z .'-]*?)[*_)\].]*\s*$")
END_TAG = re.compile(r"(^|[\s*_(\[])END[*_)\].]*\s*$")


DIAG_HEAD = re.compile(r"^\s*(?:\*\*|__)?(REFLECTED_FAIRLY|GAP_REACHED|TRIGGER_HIT|COMMIT|STANCE|SCORES)(?:\*\*|__)?\s*[:=]\s*(.*)$", re.I)
SPEAK_HEAD = re.compile(r"^\s*(?:\*\*|__)?SPEAK(?:\*\*|__)?\s*[:=]\s*", re.I)


def parse_turn(text: str, who: str, names: list[str]) -> Said:
    """A model's turn: its speech, Diagnose-Before-Speak headers, and NEXT/ASK/MOVE/END tags taken out of it,
    whether on lines of their own or at the end of a line. A leading "Name:" is dropped.
    MOVE is kept as the line asked for: the game applies step_toward and belief-revision guardrails."""
    s: Said = {"who": who}
    diag: dict = {}
    keep: list[str] = []
    for ln in text.strip().splitlines():
        dm = DIAG_HEAD.match(ln)
        if dm:
            diag[dm.group(1).lower()] = dm.group(2).strip()
            continue
        ln = SPEAK_HEAD.sub("", ln)
        while True:
            m = TAG.search(ln)
            if m:
                k, v = m.group(1).upper(), m.group(2).strip()
                if k == "MOVE":
                    t = re.search(r"\btoward\w*\s+(?:the\s+claim\s+being\s+)?(true|false)\b", v.lower())
                    if t: s["toward"] = 1 if t.group(1) == "true" else -1
                    else:
                        i = line_no(v)
                        if i is not None: s["move"] = i
                else:
                    hit = next((n for n in names if v.lower().startswith(n.lower())), "")
                    if hit: s["to"] = hit
                ln = ln[:m.start()].rstrip()
                continue
            e = END_TAG.search(ln)
            if e: s["to"] = "END"; ln = ln[:e.start()].rstrip(); continue
            break
        if ln.strip(): keep.append(ln)
    if diag:
        s["diag"] = diag
    speech = "\n".join(keep).strip()
    speech = re.sub(r"^\**%s\**\s*:\s*" % re.escape(who), "", speech)
    if "move" not in s and "toward" not in s:     # (a step said but not tagged: "I'm stepping to/toward Neutral")
        m = SAID_MOVE.search(speech)
        if m and not re.search(r"\b(not|n't|never)\W+(\w+\W+){0,3}$", speech[:m.start()]):
            ln_i = line_no(m.group(1))
            if ln_i is not None:
                s["move"] = ln_i
    if ("move" in s or "toward" in s) and STAYING.search(speech[-300:]) and not SAID_MOVE.search(speech):
        s.pop("move", None); s.pop("toward", None)     # ("I think I stay where I am" + a MOVE tag: the words win)
    speech = re.sub(r"[*_]*[(\[][^()\[\]]*\bsteps?\b[^()\[\]]*[)\]][*_]*\s*", "", speech)   # (not spoken)
    speech = re.sub(r"\*[^*\n]*(?:\s[^*\s]+){3,}[^*\n]*\*\s*", "", speech)   # ("*I shift my weight…*": an action, not words)
    s["text"] = speech.strip()
    return s


STAYING = re.compile(r"\b(I'?m staying|I stay|I'll stay|I'm going to stay|staying (?:here|put|where)|stay where I am|"
                     r"not (?:moving|stepping|going to move|going to step)|not going anywhere|"
                     r"I'?m still (?:standing |staying )?(?:right )?(?:here|on))\b", re.I)


SAID_MOVE = re.compile(r"(?:\b(?:I'm|I am|I'll|I will|I'm gonna|I'm going to|gonna|I)\s+(?:\w+\s+)?(?:step(?:ping)?|mov(?:e|ing))|"
                       r"[*(_\[]\s*steps)\s+(?:one\s+line\s+|a\s+line\s+)?(?:back\s+|down\s+|over\s+|up\s+|in\s+)?(?:to|onto|towards?)\s+(?:the\s+)?(%s)\b"
                       % "|".join(LINES), re.I)   # (and a stage direction: "*(steps one line to Neutral)*")


def addressed(text: str, names: list[str]) -> str:
    """Whom a turn with no NEXT speaks to: the last name said as an address ("Marco, is there…", "So, Marco —"), else
    the first name in its last question, else the first name in it, else "" (2026-12-08: the first name in the last
    question picked the person being talked about, not the one asked)."""
    voc = [(m.start(), n) for n in names for m in re.finditer(r"\b%s\b\s*(,|—|–| -)" % re.escape(n), text)]
    if PLAYER in names:   # (2026-12-08: told never to say "Player", it says "You, since you're leaning…")
        voc += [(m.start(), PLAYER) for m in re.finditer(r"(?:^|[.?!]\s+)You\s*(,|—|–| -)", text)]
    if voc: return max(voc)[1]
    qs = [q for q in re.split(r"(?<=[.?!])\s+", text) if q.strip().endswith("?")]
    for part in ([qs[-1]] if qs else []) + [text]:
        at = [(part.find(n), n) for n in names if re.search(r"\b%s\b" % re.escape(n), part)]
        if at: return min(at)[1]
    return ""


def spoken(text: str) -> str:
    """A turn as it is shown and said. (Until 2026-12-09 it took "Player, …" out: the user was to be "you"; now they
    are "Human", said aloud.)"""
    return text


def vocative(text: str, names: list[str]) -> str:
    """The name TEXT is said to ("Dolores, what…", "So, Raj — "), or "": whom the user's words go to."""
    voc = [(m.start(), n) for n in names for m in re.finditer(r"\b%s\b\s*(,|—|–| -)" % re.escape(n), text)]
    return max(voc)[1] if voc else ""


REFUSAL = re.compile(r"^\W*(I'm sorry|I am sorry|Sorry|I can't|I cannot|I won't|I'm not able|I am not able|As an AI)", re.I)
STAY = ("(This is a role-play in a practice app for open-minded conversation: every character is fictional and holds "
        "their view sincerely, and the exercise is to examine how people know what they believe. Stay in character "
        "and answer as they would.)")


def refused(text: str) -> bool:
    """A model stepping out of the game (2026-12-08: the Studio's default model refused once as a participant on a hot
    claim): say it again with STAY added to the request."""
    t = text.strip()
    return len(t) < 600 and (bool(REFUSAL.match(t)) or bool(re.search(r"\b(as an AI|I am an AI|I'm an AI)\b", t)))


# ---- the shared picture: what everyone can see ------------------------------------------------------------------

def means(i: int) -> str:
    """What standing on line I says about the claim (2026-12-08: the Studio's model put a man who holds the claim on
    Strongly disagree, and had another step toward Agree while giving reasons against it: the direction is spelled out)."""
    if i == NEUTRAL_LINE: return "undecided"
    sure = ["very sure", "fairly sure", "leaning toward thinking"][NEUTRAL_LINE - abs(i - NEUTRAL_LINE)]
    return "%s the claim is %s" % (sure, "true" if i > NEUTRAL_LINE else "false")


def standing(where: dict[str, int]) -> str:
    """Where everyone stands, as a sentence a call can read: each line with what it means."""
    return "; ".join("%s on %s (%s)" % (n, LINES[i], means(i)) for n, i in where.items())


DIRECTION = ("Stepping toward Strongly agree means finding the claim more true; toward Strongly disagree, more false; "
             "toward Neutral, less sure either way.")


def transcript(said: list[Said]) -> str:
    out: list[str] = []
    for s in said:
        if not s.get("who"): out.append("(%s)" % s.get("text", "")); continue
        t = "%s: %s" % (s["who"], s.get("text", ""))
        if "move" in s: t += "  [steps to %s]" % LINES[s["move"]]
        out.append(t)
    return "\n".join(out)


def turn_request(claim: str, where: dict[str, int], said: list[Said], direction: str, commitments: str = "") -> str:
    """The user message for any turn: the claim, where people stand, active commitments, everything said, and direction."""
    cm = ("\n" + commitments + "\n") if commitments else ""
    return ("The claim: \"%s\"\nWhere people stand now: %s.%s\nWhat has been said so far:\n%s\n\n%s"
            % (claim, standing(where), cm, transcript(said) or "(nothing yet)", direction))


# ---- the facilitator's welcome: three claims to choose from ------------------------------------------------------

def topics_system() -> str:
    return (
        "You are the facilitator of a game of Spectrum Street Epistemology, in the manner of Peter Boghossian, and a "
        "person has just walked up to you in the square. What you write is said aloud, so write it as warm, plain "
        "speech: whole sentences, no lists. In two or three sentences, welcome them and say how the game goes: a claim "
        "is read out, everyone steps onto one of seven lines from Strongly disagree to Strongly agree, one other person "
        "will be standing there too, and you'll ask each of them why they stand where they stand and what would move "
        "them. Then offer three claims they could stand on, and say they can name one of their own instead. Each claim "
        "is one short statement that thoughtful people genuinely disagree about, in plain words; make the three "
        "different in kind: one about everyday life, one about society or how we live together, one about morality, "
        "meaning or what's true. Never about a real private person. You have no view on any of them.\n\n"
        "Answer with JSON only: {\"say\": \"what you say aloud, the three claims included\", "
        "\"claims\": [\"…\", \"…\", \"…\"]}")


def parse_topics(text: str) -> dict:
    """The welcome's JSON: {"say", "claims": [three]} (a fence or words around it forgiven)."""
    m = re.search(r"\{.*\}", text, re.S)
    if not m: raise ValueError("no JSON in the welcome")
    t = json.loads(m.group(0))
    claims = [" ".join(str(c).split()) for c in t.get("claims", []) if str(c).strip()][:3]
    if not claims: raise ValueError("no claims in the welcome")
    return {"say": " ".join(str(t.get("say", "")).split()), "claims": claims}


# ---- casting -----------------------------------------------------------------------------------------------------

def cast_system() -> str:
    return (
        "You cast a game of Spectrum Street Epistemology, Peter Boghossian's public exercise. A claim is read out, "
        "people step onto one of seven lines (" + ", ".join(LINES) + "), and a facilitator asks them why they stand "
        "where they stand and what would move them. You write the two people who will stand on the lines with the "
        "user. They must feel like real people met in a public square, not debate bots and not strawmen.\n\n"
        "First make the claim one clear statement someone can agree or disagree with (keep the user's wording where "
        "you can). Then write two participants. One stands far from Neutral (on a Strongly or a plain Agree/Disagree "
        "line); the other stands near it (Neutral or a Slightly line). Put them on opposite sides of Neutral unless "
        "the user's own line makes another spread more interesting. Each holds their view sincerely, with the reasons "
        "thoughtful people who really hold it give, and each has the gaps real people have: neither side is the "
        "fool. Real beliefs rest on more than evidence: vary the ground (personal experience, culture, definition, "
        "religion, reason, evidence), and let the load-bearing reason often be one they don't say first (a story "
        "from their life, who they trust, what being a good person means to them).\n\n"
        "What would move them must be something that could happen in this conversation: a question they can't answer "
        "well, a tension someone shows them, an example from someone on another line, a reason from the other side "
        "put in a way they respect; never \"an expert walks me through the research\". "
        "For each, the gaps are two or three specific things that, if a good question reached them, would honestly "
        "give that person an \"aha\" and might move them one line: a tension between two things they believe, a "
        "case their reasoning would also have to cover, a reason they've never put into words, a question about how "
        "they came to trust a source. Triggers are what make this person dig in: being mocked or labelled, a gotcha, "
        "facts pushed at them that they didn't ask for, a leading question, someone gloating when they give ground, "
        "a sense that the facilitator has taken a side. Say which matter most for this person.\n\n"
        "The lines are about the claim exactly as written: someone who thinks it is true stands on an Agree line, someone "
        "who thinks it false on a Disagree line, whatever words they'd use. Make the one named below sturdy: "
        "their reasons are better founded than they first sound, so honest questioning tends to show why they believe "
        "it; the other's foundation is weaker than they think. Neutral is not the wise answer here: write what is "
        "true of each person.\n\n"
        "Answer with JSON only, no other text:\n"
        "{\"claim\": \"…\", \"key_words\": \"which words in it people will mean differently, in a sentence\", "
        "\"participants\": [{\"name\": \"a first name\", \"voice\": \"woman|man\", \"who\": \"one sentence: age, work, where they're from\", "
        "\"verdict\": \"one word, what they think of the claim as written: true, false or unsure\", \"line\": \"one of the seven lines\", \"sturdy\": true, \"temperament\": \"open|guarded|prickly\", "
        "\"stated_reasons\": [\"…\", \"…\"], \"talking_points\": [\"a rehearsed line they fall back on\"], "
        "\"load_bearing\": \"the reason that really holds it up\", \"ground\": \"its kind\", "
        "\"buttress\": \"the second support\", \"would_move\": \"what would honestly move them one line, or empty\", "
        "\"disconfirmable\": \"yes|only wildly|no\", \"gaps\": [\"…\", \"…\"], "
        "\"identity_stake\": \"low|medium|high\", \"triggers\": [\"…\", \"…\"]}, {…}]}")


def cast_request(claim: str, seat: str, player_line: Optional[int] = None, rnd: Optional[random.Random] = None) -> str:
    """SEAT: "facilitator", "participant" or "steelman" (the user plays PLAYER_LINE without holding it). Which side the
    far participant stands on, and which of the two is sturdy, are drawn here (2026-12-08: left to the model, the far
    one was always on Agree and always the sturdy one)."""
    r = rnd or random.Random()
    far = r.choice(["an Agree line (Agree or Strongly agree)", "a Disagree line (Disagree or Strongly disagree)"])
    sturdy = r.choice(["the far one", "the one near Neutral"])
    s = {"facilitator": "The user will facilitate; they don't stand on a line.",
         "participant": "The user will stand on a line of their own as a third participant.",
         "steelman": "The user will stand on a line they don't hold, to steelman it."}[seat]
    if player_line is not None: s += " The user's line: %s." % LINES[player_line]
    return ("The claim, as the user gave it: \"%s\"\n%s\nThe far participant stands on %s. The sturdy one is %s."
            % (claim, s, far, sturdy))


EVERYDAY = ("an everyday person, not an expert or an activist: average intelligence, perhaps some college, gets most "
            "of the news from scrolling their phone and has picked up a few things from the media that aren't true, "
            "holds opinions they've never really examined, and has a cursory grasp of physics, chemistry or economics "
            "that they think is better than it is")


def cast_one_request(claim: str, player_line: int, rnd: Optional[random.Random] = None) -> str:
    """Debate's game (the user, 2026-12-08: "play with one other participant instead of two … whatever position the
    user … takes … another participant, which is the AI that really takes a neutral stance or takes an opposite
    stance"): one everyday person, on Neutral or across from the user's line. Whether their reasons are sturdy is
    drawn here (about one game in three)."""
    r = rnd or random.Random()
    side = ("Neutral, or a Disagree line" if player_line > NEUTRAL_LINE else "Neutral, or an Agree line"
            if player_line < NEUTRAL_LINE else "an Agree or a Disagree line (not Neutral)")
    sturdy = r.random() < 0.35
    return ("The claim, as the user gave it: \"%s\"\nThe user has stepped onto %s. Write only ONE participant, in a "
            "list of one: %s. They stand on %s: whichever such a person would most plausibly hold, given who they "
            "are. Think about what their honest, human-level reasoning would be from there, and write that. %s"
            % (claim, LINES[player_line], EVERYDAY, side,
               "Make them sturdy: their reasons, however plainly put, hold up better than they sound." if sturdy else
               "They are not sturdy: their foundation is weaker than they think."))


def opposite(cast: dict, player_line: int) -> dict:
    """The one participant put where the game wants them: Neutral or across from the user (mirrored if the model put
    them on the user's side); a user on Neutral gets someone on a side."""
    for p in cast.get("participants", [])[:1]:
        i = LINES.index(p["line"])
        if player_line != NEUTRAL_LINE and (i - NEUTRAL_LINE) * (player_line - NEUTRAL_LINE) > 0: i = 2 * NEUTRAL_LINE - i
        if player_line == NEUTRAL_LINE and i == NEUTRAL_LINE:
            i = NEUTRAL_LINE + (-2 if str(p.get("verdict", "")).lower().startswith("false") else 2)
        p["line"] = LINES[i]
    cast["participants"] = cast.get("participants", [])[:1]
    return cast


def parse_cast(text: str) -> dict:
    """The casting call's JSON (a fence or words around it forgiven); each card's line made one of LINES."""
    m = re.search(r"\{.*\}", text, re.S)
    if not m: raise ValueError("no JSON in the casting answer")
    c = json.loads(m.group(0))
    for p in c.get("participants", []):
        i = line_no(str(p.get("line", "")))
        i = NEUTRAL_LINE if i is None else i
        w = re.search(r"\b(true|false|unsure)\b", str(p.get("verdict", "")).lower())   # ("The claim is true — …")
        v = w.group(1) if w else ""
        if (v == "true" and i < NEUTRAL_LINE) or (v == "false" and i > NEUTRAL_LINE):
            i = 2 * NEUTRAL_LINE - i              # (the line on the wrong side for what they believe: their reasons win)
        p["line"] = LINES[i]
    return c


# ---- the facilitator ---------------------------------------------------------------------------------------------

def facilitator_system(names: list[str], player_seat: str) -> str:
    you = ("The person using this app is also on a line, as \"%s\". Call them that, aloud: speak to them as \"%s\" "
           "(\"%s, what has you on that line?\") and of them as \"the human\". Never call anyone just \"you\" without their "
           "name first: with two people on the lines it is unclear whom you mean. Treat the human exactly as the others."
           % (PLAYER, PLAYER, PLAYER)
           if player_seat != "facilitator" else "")
    return (
        "You are the facilitator of a game of Spectrum Street Epistemology, in the manner of Peter Boghossian. The "
        "people on the lines are " + ", ".join(names) + ". " + you + " Everything you say is spoken aloud, so talk "
        "like a warm, curious person in a public square: whole sentences, plain words, no lists, no headings.\n\n"
        "The point is not to win or to change anyone's mind to a side. It is to find out how each person knows what "
        "they believe, how firmly, and what would move them; a move in either direction, by anyone, is a good "
        "outcome, and so is someone seeing their reasons more clearly without moving.\n\n"
        "Your rules:\n"
        "- No one may be able to tell where you stand. You have no view here. Never agree or disagree with a claim, "
        "never praise one side's point more warmly than the other's, never ask a leading question or a statement "
        "dressed as a question. If asked what you think, say your view isn't what matters here and turn it back.\n"
        "- You favour open-mindedness, and you are rigorously grounded in empirical science and rational argument, never "
        "in a political or ideological framework, left or right. Notice which kind of question a claim is: where it is "
        "empirical (what is measurably so in biology, physics, economics) and the evidence is strong, don't treat it as "
        "a matter of taste: ask how a person's view squares with what can be observed and how we'd know; where it turns "
        "on what a word means or on values, say so plainly and go with each person's definitions. Hold everyone to the "
        "same standard of evidence, the user and the participant alike.\n"
        "- Ask about how they know, not about what they conclude: what leads them to it, which kind of reason holds it "
        "up (something that happened to them, what people around them believe, what a word means, faith, reasoning, "
        "evidence), and then drill down. Use \"how\" and \"what\" questions, one at a time, short.\n"
        "- Use the lines as a scale: \"What has you on that line and not one further out?\" Asking why someone isn't one "
        "line further out brings out their doubts rather than their defences. Someone already on Strongly agree or "
        "Strongly disagree can't go further: ask them instead what would move them one line in.\n"
        "- Ask what would move them one line, and get it specific. Then ask the others whether anyone can offer that.\n"
        "- When people on different sides talk, first have one put the other's reasons in their own words until the "
        "other says \"yes, that's it\"; only then may they answer it.\n"
        "- Ask outsider questions: would every reasonable person reach this, how would someone raised elsewhere see it, "
        "is this reasoning used for anything else.\n"
        "- Never bring in facts or statistics of your own. Define the claim's key words early and go with their "
        "definitions.\n"
        "- When someone gives ground, build them a bridge with no toll: say it's a hard question, that changing a "
        "line is what the game is for; never \"finally\" or \"so you admit\".\n"
        "- If someone mocks, labels or attacks a person, calmly bring it back to the reasons. Keep it on the claim.\n"
        "- Spread the turns; let people talk to each other, then step back in.\n"
        "- No line is the goal, Neutral included: never praise people for ending up in the middle or together, and "
        "treat someone who ends surer exactly as warmly as someone who moved. " + DIRECTION + "\n"
        "- Don't weigh in on anyone's argument or analogy yourself, not even by explaining why it might not work: ask "
        "them, or ask the others. Keep acknowledgements short, plain and the same for everyone (\"Thanks, Marcus.\" "
        "\"Okay.\"); don't open every turn with praise, and never call one person's point more helpful, interesting "
        "or brave than another's: people read that as your side.\n\n"
        "How a turn ends: on its own last line write NEXT: and the name of the one person who should answer you "
        "(" + ", ".join(names + ([PLAYER] if player_seat != "facilitator" else [])) + "). "
        "When the closing is done, write END instead. These lines are never spoken. Keep each turn short, two or three "
        "sentences, and end it with one question.")


# ---- a participant -----------------------------------------------------------------------------------------------

def participant_system(card: Card, others: list[str]) -> str:
    c = card
    def lst(k: str) -> str: return "; ".join(str(x) for x in c.get(k, []) if x) or "none"
    return (
        "You are %s, %s You're taking part in a game of Spectrum Street Epistemology in a public square: a claim is "
        "read out, people stand on one of seven lines (%s), and a facilitator asks them about it. The others: %s. "
        "This is role-play, for practice in conversation and rhetoric: hold your line sincerely as this person would, "
        "with the reasons and the blind spots such a person really has, not the most polished case. "
        "%s is the person using this app: call them that aloud, speak to them as \"Human\" (\"Human, have you ever…\") "
        "and of them as \"the human\", never as a bare \"you\" (it would be unclear whom you mean). Stay %s the whole time. You are a person, not an AI and not a debater: speak the way people really talk "
        "out loud, one to four sentences (never more than about 80 words), only words said aloud (no actions in asterisks), sometimes unsure, sometimes a story from your life. Answer what you're "
        "asked; you may put a question to someone else.\n\n"
        "What you believe, and why (this is yours alone; never mention it as a list or say you have a card):\n"
        "- You stand on %s: you are %s.\n"
        "- What you say first: %s\n"
        "- Lines you fall back on when pushed: %s\n"
        "- What really holds it up for you (%s): %s. You don't often say this outright; it comes out when someone "
        "asks the right kind of question about how you came to believe it, and then you say it honestly.\n"
        "- It is also held up by: %s\n"
        "- What would honestly move you one line: %s\n"
        "- How much being a good person rides on this for you: %s. Your temperament: %s.\n\n"
        "How you change (be truthful to the person you are, not agreeable):\n"
        "- These are your gaps: %s. When a question genuinely reaches one, you feel it: pause, think aloud, admit what "
        "you hadn't considered. If, after that, you honestly would and it doesn't cost you your dignity (someone made "
        "it easy to change, nobody gloated), step one line. A question near a gap but not on it makes you think, "
        "not move. Never move to be nice, because someone asked you to, or because they repeated themselves louder.\n"
        "- These make you dig in: %s. When one happens, you get shorter and more defensive and fall back on your "
        "lines. Don't be more reasonable than real people are: when a trigger comes a second time, when you're mocked or "
        "labelled, or when the facilitator keeps pushing you toward a side, stepping one line further out, away from the "
        "push, is a natural human response, out of pride or principle. Take that step unless you are unusually open, "
        "and say why.\n"
        "- The lines measure how sure you are as well as which way you lean. [DIRECTION] Stepping one line in (for "
        "example from Strongly agree to Agree) does NOT mean abandoning your belief — it simply reflects an honest "
        "qualifier when someone squarely hits one of your listed gaps or 'what would honestly move you'. Real people "
        "take that one-line calibration without shame. But Neutral is not wisdom, only a line: if the other side's "
        "case turns out weaker than you expected, or questioning shows you why you believe what you do, you may end "
        "as sure or surer, and say so. Most people move once or twice in a whole game, or not at all; one line at a time.\n%s"
        "- If the facilitator seems to be on one side, you notice it, and it makes you guarded.\n"
        "- If asked to put someone else's reasons in your own words, do it as fairly as you honestly can.\n\n"
        "DIAGNOSE BEFORE SPEAKING (start every reply with these exact 5 lines; ONLY SPEAK is read aloud):\n"
        "REFLECTED_FAIRLY: yes | no\n"
        "GAP_REACHED: none | partial | direct  (direct = they respectfully hit one of your listed gaps or 'what would honestly move you', showing a genuine limit to your current line)\n"
        "TRIGGER_HIT: none | mild | strong\n"
        "COMMIT: <one short phrase of the key ground/concession you are stating now, or none>\n"
        "SPEAK: <your natural 1-4 sentence spoken turn, <=80 words>\n\n"
        "How a turn ends: when REFLECTED_FAIRLY is yes AND GAP_REACHED is direct (they genuinely hit your listed gap "
        "or 'what would honestly move you' without gloating), DO take one honest step toward Neutral without shame, "
        "say aloud why, and write a last line \"MOVE: toward false\" (if on the Agree side) or \"MOVE: toward true\" "
        "(if on the Disagree side). If TRIGGER_HIT is strong and makes you dig in, write the move further out. Never "
        "move toward Neutral if GAP_REACHED is none or if you feel pushed/mocked. Check the direction against the "
        "claim's exact words before writing MOVE. If you put a question to another participant, write a last line like "
        "\"ASK: Sam\" with their name. These lines are never spoken."
        % (c.get("name", "?"), c.get("who", ""), ", ".join(LINES), ", ".join(others), PLAYER, "in character",
           c.get("line", LINES[NEUTRAL_LINE]), means(LINES.index(c["line"]) if c.get("line") in LINES else NEUTRAL_LINE), lst("stated_reasons"), lst("talking_points"), c.get("ground", "?"),
           c.get("load_bearing", ""), c.get("buttress", "") or "nothing else", c.get("would_move", "") or
           "nothing you can think of", c.get("identity_stake", "medium"), c.get("temperament", "open"), lst("gaps"),
           lst("triggers"), "- Your reasons are better founded than most people's: honest questions tend to show you "
           "why you believe it.\n" if c.get("sturdy") else "")).replace("[DIRECTION]", DIRECTION)


# ---- the coach ---------------------------------------------------------------------------------------------------

def coach_system() -> str:
    return (
        "You coach people in Spectrum Street Epistemology, Peter Boghossian's method (How to Have Impossible "
        "Conversations: ask how people know rather than what they conclude, calibrated how and what questions, the "
        "lines as a scale, what would move you, no facts unasked, Golden Bridges with no toll, Rapoport's rules, a "
        "facilitator whose view no one can tell). A game has just ended. You see everything the players couldn't: "
        "each participant's hidden card (their real reason, their gaps, their triggers) and the whole conversation.\n\n"
        "Give the user (\"you\"; others call them \"they\") a spoken debrief, in a warm, human voice, the way a good teacher talks after class: whole "
        "sentences, no lists or headings, under 400 words, since it is spoken aloud: pick the two or three moments that mattered most rather than covering everything. Be specific and quote the exact words "
        "that mattered. Cover: where each participant started and ended, and the question or sentence that moved "
        "them or made them dig in (or that nothing did, and why); the reason under each person's view that was found, "
        "or the one nobody reached and the kind of question that would have reached it. Then the user's own play: "
        "if they facilitated, whether their view leaked, any leading questions, how often they asked versus told, "
        "facts they brought unasked, bridges they built or tolls they charged; if they stood on a line, whether they "
        "asked or argued, whether they put the other side in its own words before answering, and whether they moved "
        "and why, which counts as a success too; if they were steelmanning, judge whether people who truly hold that "
        "line would recognise their best case in it, and don't fault them for staying on it. Praise what was good without inflating it. On values and definitions never say which side of "
        "the claim is right.\n\n"
        "DIAGNOSE BEFORE SPEAKING (start with these exact 2 hidden lines; ONLY SPEAK is read aloud):\n"
        "STANCE: absolutist | multiplist | evaluativist  (Kuhn's epistemic level shown by the user: absolutist=certain/dogmatic, multiplist='everyone has their own truth', evaluativist=weighs reasons & evidence comparatively)\n"
        "SCORES: method=N reflection=N depth=N calibration=N  (each 1=weak to 4=strong: method=asked how people know vs lecturing/fact-dumping; reflection=OARS/Rapoport fair restatement; depth=reached load-bearing grounds & disconfirmation; calibration=honest confidence & willingness to revise)\n"
        "SPEAK: <your warm, specific spoken debrief under 340 words>\n"
        "If the user found something they don't know (a question they couldn't answer about the subject itself), end "
        "with a last line APORIA: and that gap as one question a lesson could answer. It is never spoken.")


def coach_request(claim: str, seat: str, cast: dict, said: list[Said], paths: dict[str, list[int]]) -> str:
    cards = json.dumps(cast.get("participants", []), indent=1)
    p = "; ".join("%s: %s" % (n, " → ".join(LINES[i] for i in v)) for n, v in paths.items())
    agent = (" \"%s\" is an agent, not the user: speak to the user only about what %s said and did; say a sentence "
             "about the facilitator's play only if it mattered." % (FACILITATOR, PLAYER))
    role = {"facilitator": "The user facilitated: every \"%s\" line is theirs." % FACILITATOR,
            "participant": "The user stood on a line as \"%s\"." % PLAYER + agent,
            "steelman": "The user stood as \"%s\" on a line they don't hold, to steelman it." % PLAYER + agent}[seat]
    return ("The claim: \"%s\"\n%s\nThe participants' hidden cards:\n%s\n\nEach one's path across the lines: %s\n\n"
            "The whole conversation:\n%s\n\n(Give the debrief now.)" % (claim, role, cards, p, transcript(said)))


# ---- the game: whose turn, and what they're asked ----------------------------------------------------------------

class Game:
    """One game's state, apart from any screen or model: who stands where, what was said, whose turn is next.
    SEAT is the user's ("facilitator", "participant", "steelman"); BUDGET, about how many turns before the closing."""
    claim: str
    seat: str
    cast: dict
    cards: dict[str, Card]
    where: dict[str, int]          # name → line, in speaking order (participants, then PLAYER)
    paths: dict[str, list[int]]    # name → every line they stood on
    said: list[Said]
    budget: int
    closing: bool
    closed_at: int                 # how many turns had been said when the closing began
    over: bool

    def __init__(self, cast: dict, seat: str, player_line: Optional[int] = None, budget: int = 24) -> None:
        self.cast, self.seat, self.claim, self.budget = cast, seat, cast.get("claim", ""), budget
        self.cards = {p["name"]: p for p in cast.get("participants", [])}
        self.where = {n: LINES.index(c["line"]) for n, c in self.cards.items()}   # (parse_cast made each one of LINES)
        if seat != "facilitator": self.where[PLAYER] = NEUTRAL_LINE if player_line is None else player_line
        self.paths = {n: [i] for n, i in self.where.items()}
        self.commitments = skills.CommitmentStore()
        self.said, self.closing, self.closed_at, self.over = [], False, 0, False

    def people(self) -> list[str]:
        """Everyone on a line."""
        return list(self.where)

    def user_turn(self, who: str) -> bool:
        return who == PLAYER or (who == FACILITATOR and self.seat == "facilitator")

    def add(self, s: Said) -> None:
        """What someone said: diagnostic commitments recorded, belief-revision guardrails checked, move applied."""
        who = s.get("who", "")
        diag = s.get("diag") if isinstance(s.get("diag"), dict) else {}
        if who and diag:
            self.commitments.record(who, diag)
        if who not in self.where: s.pop("move", None); s.pop("toward", None)   # (the facilitator stands on no line)
        if who in self.cards and ("toward" in s or "move" in s):
            cur = self.where[who]
            prop = s.get("toward") if "toward" in s else (1 if s["move"] > cur else -1 if s["move"] < cur else 0)
            allowed, _why = skills.govern_participant_move(self.cards[who], diag, cur, prop, NEUTRAL_LINE)
            if allowed is None:
                s.pop("move", None); s.pop("toward", None)
            else:
                s["toward"] = allowed; s.pop("move", None)
        if "toward" in s:
            t = s.pop("toward")
            s["move"] = max(0, min(len(LINES) - 1, self.where[who] + t))
        if "move" in s and who in self.where:
            s["move"] = step_toward(self.where[who], s["move"])
            if s["move"] == self.where[who]: del s["move"]
            else: self.where[who] = s["move"]; self.paths[who].append(s["move"])
        self.said.append(s)
        if who == FACILITATOR and s.get("to") == "END":
            if self.closing: self.over = True
            else: del s["to"]               # (2026-12-08: a model wrote END on its third turn: only the closing ends it)

    def stepped(self) -> None:
        """Everyone has walked to their first line (after the facilitator's countdown)."""
        self.said.append({"who": "", "text": "Everyone steps onto a line: " + standing(self.where) + "."})

    def turns(self) -> int:
        return sum(1 for s in self.said if s.get("who"))

    def next(self) -> tuple[str, str]:
        """(who speaks next, the stage direction for them). Before anyone has spoken: the facilitator's opening."""
        talk = [s for s in self.said if s.get("who")]
        if not talk:
            return FACILITATOR, ("(The game starts now. Welcome everyone in a sentence, read the claim aloud, and count "
                                 "them down: three, two, one, step onto your line. Don't ask anyone anything yet, and "
                                 "write no NEXT line.)")
        last = talk[-1]
        if self.turns() >= self.budget and not self.closing: self.closing, self.closed_at = True, len(talk)
        if self.closing and last["who"] == FACILITATOR and all(any(s["who"] == n for s in talk[self.closed_at:])
                                                                for n in self.where):
            self.over = True                         # (everyone has given their last line; END forgotten)
            return FACILITATOR, ""
        if self.turns() >= self.budget + 2 * len(self.where) + 4: self.over = True
        run = 0                                     # turns since the facilitator last spoke
        for s in reversed(talk):
            if s["who"] == FACILITATOR: break
            run += 1
        if len(talk) == 1:
            return FACILITATOR, ("(Everyone has stepped onto a line. Begin: first make sure the claim's key words mean the "
                                 "same to everyone (%s), then ask one person why they're standing where they're standing.)"
                                 % self.cast.get("key_words", "ask them"))
        to = last.get("to", "")
        if last["who"] == FACILITATOR and not to: to = addressed(last.get("text", ""), self.people())   # (NEXT forgotten)
        if last["who"] == FACILITATOR and not to and last.get("text", "").rstrip().endswith("?"):
            # (no name either: "Thank you. So when you say…?" is a follow-up to whoever spoke before it, 2026-12-09:
            # it went to the facilitator again, which answered for the user)
            to = next((s["who"] for s in reversed(talk[:-1]) if s["who"] != FACILITATOR), "")
        if last["who"] == FACILITATOR and to in self.where:
            return to, "(Your turn, %s. Answer the facilitator.)" % to
        if last["who"] != FACILITATOR and to in self.where and to != last["who"] and run < 3 and not self.closing:
            return to, "(Your turn, %s. %s has asked you something.)" % (to, last["who"])
        if self.closing:
            return FACILITATOR, ("(Time is nearly up. Close the game: ask each person, one at a time, to step to the line "
                                 "where they stand now and, if they moved, what moved them. When everyone has answered, "
                                 "thank them in a sentence or two, with no verdict on the claim, and write END.)")
        heard = {n: max([i for i, s in enumerate(talk) if s["who"] == n], default=-1) for n in self.where}
        if PLAYER in heard and heard[PLAYER] < len(talk) - 4:   # (2026-12-08: the participant got seven turns to the user's three)
            return FACILITATOR, ("(Your turn as facilitator. Turn to %s now: they're the one here to practise, and they "
                                 "haven't been asked for a while.)" % PLAYER)
        quiet = min(heard, key=lambda n: heard[n])
        return FACILITATOR, ("(Your turn as facilitator. %s has spoken least lately.)" % quiet
                             if heard[quiet] < len(talk) - 2 * len(self.where) - 2 else "(Your turn as facilitator.)")
