---
name: voice
description: Sound through the Bluetooth headphones. The app reading a text aloud in the Kindle's own voice with no network (speak), or a spoken conversation with an AI that listens and answers (a call). Read this when the app talks, reads out, narrates, or holds a conversation.
---
# Voice: saying a text, and a spoken conversation

Two different things:

- **`self.app.speak(text)`**: the Kindle's own voice reads YOUR text. Offline: no Wi-Fi, no AI. Needs headphones.
- **A call (`kit.CallScreen`)**: an AI talks and listens, like a phone call. Needs Wi-Fi and a headset with a microphone.

A Kindle has no loudspeaker. Someone with no headphones hears nothing: **always show the words on the screen too.**

## Saying a text (offline)

```python
HOT_READ = 1

class Home(kit.KitScreen):
    name = "fortune"
    note: str                          # why nothing is heard, shown small ("" when all is well)

    def enter(self) -> None:
        self.text, self.note = "A stranger brings good news. Say yes to the second offer.", ""

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Fortune")
        d.text_wrap(SANS, 13, MARGIN, 200, DW - 2 * MARGIN, 0, 0, LEFT, BLACK, self.text)   # the words, always
        d.button(HOT_READ, MARGIN, DH - 220, DW - 2 * MARGIN, 90, "Stop" if self.app.speaking() else "Read it to me")
        d.text_box(SANS, 9.5, MARGIN, DH - 110, DW - 2 * MARGIN, 40, CENTRE, GRAY, self.note)

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_READ:
            self.note = ""
            if a.speaking(): a.speak_stop()
            else: a.speak(self.text, self.spoken)     # returns at once; the voice talks while the app goes on
        a.redraw(RD_FAST)

    def spoken(self, what: str, v: object) -> None:   # later: "end" (all said), or "err" (v says why, a sentence)
        self.note = str(v) if what == "err" else ""   # "No headphones connected", "A call is on", …
        self.app.redraw(RD_FAST)                      # (the button reads "Read it to me" again)
```

- Plain sentences read best. Markdown marks are not said; numbers and names are. Keep one `speak` under a page of text.
- A new `speak()` replaces what is being said. Leaving the app stops it. `rate=1.2` is faster (0.5 to 3).
- Never wait for "end" to show something: draw first, speak after. In `check` nothing is said and `spoken` is never
  called, so the screen must be right without it.
- Don't speak from `enter()` unasked every time: a tap starts it (or a setting "Read aloud" the user turned on).

## A spoken conversation with an AI (online)

`kit.CallScreen` is the whole call as a screen, laid out as the Agent's own call: ‹ End (it hangs up), the title and
the voice ▾ (the Agent's voice and speed) in the header; what is said (both sides, as text) filling the screen; up to
three buttons over the foot; then what the call is doing, Push to talk, and the voice's glyph (with push to talk the
user holds the glyph to talk and taps Send). Out of a call: Call at the foot. Opening the screen starts the call. You
write the instructions; the rest is the screen's.

```python
class Guess(kit.CallScreen):
    name = "guess_call"
    title = "Twenty Questions"
    instructions = ("You host a game of Twenty Questions on a voice call. The app picks the secret thing: call the "
                    "tool pick_secret once at the start and never say what it returned. Answer the player's yes/no "
                    "questions truthfully in one short sentence, count them aloud, and at twenty or a right guess "
                    "say how it went. Speak plainly: no lists, no asterisks, one thing at a time.")
    opening = "(The call starts now. Greet the player in one sentence and ask for their first question.)"   # the AI speaks first
    buttons = [("Hint", "(Give me a small hint.)", "You asked for a hint"),          # (label, the turn it sends, the note shown)
               ("Give up", "(I give up. Tell me the answer.)", "You gave up")]
    tools = [{"name": "pick_secret", "description": "The app picks the secret thing and returns it. Call once.",
              "input_schema": {"type": "object", "properties": {}, "required": []}}]
    preview = [["agent", "Hello! I'm thinking of something. Ask your first question."],   # what `check` and pictures show: no call is made there
               ["you", "Is it alive?"], ["agent", "Yes. That's one."]]
    log_dir = None                     # (or "sessions": a file per call in app.data)

    def on_tool(self, name: str, inp: dict) -> str:     # the AI called a tool: do it, answer in a sentence
        if name == "pick_secret":
            self.secret = random.choice(["an owl", "a lighthouse", "a teapot"])
            return "The secret is %s." % self.secret
        return "That can't be done here."

    def on_said(self, who: str, text: str) -> None: pass   # each thing said, whole: who is "you" | "agent" | "note"
```

Open it from another screen with `self.app.push(Guess)`. To hand it something (the user's question, what was drawn):
`self.app.push(Guess, topic)` and

```python
    def __init__(self, app: "MyApp", topic: str) -> None:
        kit.CallScreen.__init__(self, app)            # first
        self.instructions = "You host … about %s. …" % topic   # instructions, opening, buttons may be set here
```

- app.json needs `"net": 1`.
- A `check` has no Wi-Fi and no headset, so a button shown only when a call can be made is not there to tap: say in
  your last words that the call was not tried.
- **Anything random or kept is the app's, through a tool** (a card drawn, dice, a secret, a score saved): an AI asked
  to "pick a random card" picks the same few. The tool returns what happened; the AI talks about it.
- **Your own picture during the call** (a card, a board, a score): set `panel_h = 300` (its height) and write
  `draw_panel(self, d, x, y, w, h)`: it draws that band, under the header and above what is said, from the app's
  state. A tool changes the state (`self.card = …` in `on_tool`); the screen is drawn again by itself. Touch areas
  of your own in the band (ids 1 to 8999) come to `on_tap(self, hot, e)`.
- Instructions for a voice: say who it is, what the call is for, what the tools do, and how it ends. Ask it for short
  turns and one question at a time; it is heard, not read.
- `can_end = True` lets the AI hang up when it is done. `model` is left alone unless asked.

## Which one, when the app offers both

```python
a = self.app
can_call = a.wifi()[1] and a.mic() == 2      # the internet is reachable, and a headset for calls is connected
```

Offer the call when `can_call`, and the spoken text otherwise (or as a second button). When neither can be heard the
words on the screen are the app. Say in one grey line why a call can't be made ("A live reading needs Wi-Fi and a
headset"), never a dead button.
