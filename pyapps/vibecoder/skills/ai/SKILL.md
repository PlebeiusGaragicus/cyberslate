---
name: ai
description: Having the app itself ask an AI model a question while it runs (generate text, make a quiz, summarise, answer). Read this when the finished app needs AI-written content.
---
# Asking an AI from the app

`self.app.llm(system, user, done)` asks the slate's AI one question and calls `done(ok, text)` later (seconds, up to a
minute). It needs Wi-Fi. The app never sees a key.

```python
def ask(self) -> None:
    self.state = "Thinking…"
    self.app.wifi_do("auto_on")
    self.app.llm("You write one short riddle. Answer with the riddle only, no preamble.",   # who the AI is, the format wanted
                 "A riddle about %s." % self.topic,                                          # this question
                 self.answered)
    self.app.redraw(RD_FAST)

def answered(self, ok: bool, text: str) -> None:
    self.state = "" if ok else "No answer: " + text        # ok False: text says why
    if ok: self.riddle = text.strip()
    self.app.redraw(RD_FAST)
```

- app.json needs `"net": 1`.
- Ask for exactly the format you will parse. For structured answers ask for JSON only and parse it in a try/except; a
  model sometimes wraps JSON in ``` fences: strip them before `json.loads`.
- Show "Thinking…" while it works, and the failure when it fails. Keep what came in a file in `self.app.data`.
- One question, one answer: there is no conversation memory between calls unless you send the earlier text again.

A full example: /examples/quizme/main.py (grep for `llm(`).
