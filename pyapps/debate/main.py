"""
Debate — practise out loud with Claude through the headset (2026-11-30, docs/proposal-debate.md; the user: "an example
'Debate' app … that starts a voice conversation with an agent, but has a special system prompt … practice job
interviews.. answer 'tough questions' or play 'Street Epistemology' a la Peter Boghossian"). The example of a voice
call in an app, and of kit.py's typed bases (docs/proposal-app-classes.md): the app is a kit.App, its conversation a
kit.CallScreen with a mode's words set on it; the prompts are in modes.py. All the call's screen and rules are the
base's.

Home: three modes, each a card. A tap opens the conversation and starts the call; Claude opens (the mode's stage
direction). The mode's buttons at the foot (Hint, Switch sides, Wrap up) are typed turns. On Claude Opus 5.5.

Data (app.data): sessions/YYYY-MM-DD-HHMMSS.jsonl, a first line {"mode","model","started"}, then a line for each thing
said, {"who": "you"|"agent"|"note", "text"} (kit.CallScreen's log). settings.json: {"speed"}.
"""
import kit
from slate import BLACK, BOLD, CENTRE, DARK, DW, GRAY, HEADER_H, HOT_BACK, LEFT, MARGIN, SANS, WHITE, Draw, Ev, Screen

import modes
from modes import Mode

HOT_MODE0: int = 10                         # a mode's card is touch area HOT_MODE0 + its number
CARD_H: float = 150.0                       # a card's height, in design units (the screen is 758 x 1024)
CARD_GAP: float = 24.0


class Home(Screen):
    name = "debate"
    app: "Debate"

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Debate")
        y = HEADER_H + 30
        d.text_wrap(SANS, 10.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, "Practise out loud. Pick one and talk: it starts the conversation.")
        y += 96
        for i, m in enumerate(modes.MODES):
            d.round_frame(MARGIN, y, DW - 2 * MARGIN, CARD_H, 26, 3, BLACK)
            d.text_box(BOLD, 14, MARGIN + 30, y + 22, DW - 2 * MARGIN - 60, 56, LEFT, BLACK, m["title"])
            d.text_box(SANS, 10, MARGIN + 30, y + 82, DW - 2 * MARGIN - 60, 44, LEFT, DARK, m["line"])
            d.hot(HOT_MODE0 + i, MARGIN, y, DW - 2 * MARGIN, CARD_H, 26)
            y += CARD_H + CARD_GAP
        why = "" if a.preview else "Calls need a headset connected for calls" if a.mic() <= 0 else "Calls need Wi-Fi" if not a.wifi()[1] else ""
        if why: d.text_wrap(SANS, 9.5, MARGIN, y + 10, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY, why)   # (only when it can't: the user, 2026-12-05)

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.close(); return
        i = e.hot - HOT_MODE0
        if 0 <= i < len(modes.MODES): a.push(Talk, modes.MODES[i])


class Talk(kit.CallScreen):
    """A mode's conversation: kit's call screen with the mode's words."""
    name = "debate_talk"
    model = None   # (the Studio's default model: never a paid one unless asked, 2026-12-05)
    preview = [["agent", "Good morning, and thanks for coming in. What role are you interviewing for today?"],
               ["you", "A product designer at a company that makes e-readers."],
               ["agent", "Great. Tell me about a time you changed your mind about a design because of what users did with it."],
               ["note", "You asked for a hint"],
               ["agent", "Pick one real project and say what you saw users do. So: tell me about a time you changed your mind about a design."],
               ["you", "We shipped a page-turn gesture nobody found, so I went back to buttons."]]

    def __init__(self, app: "Debate", mode: Mode) -> None:
        kit.CallScreen.__init__(self, app)
        self.title, self.instructions, self.opening = mode["title"], mode["instructions"], mode["opening"]
        self.buttons, self.meta = mode["taps"], {"mode": mode["id"]}


class Debate(kit.App):
    id = "debate"
    home = Home


app = Debate()


def goto_talk(a: Debate, n: str = "0") -> None:   # (`shot debate+talk`: a mode's conversation; in previews, seeded)
    a.push(Talk, modes.MODES[min(int(n) if n.isdigit() else 0, len(modes.MODES) - 1)])
