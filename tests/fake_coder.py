#!/usr/bin/env python3
"""
tests/fake_coder.py REQ.json [ROOT] — a stand-in for the model that writes apps, for tests/vibecoder-test.py.

Run in `cyberslate llm-stream`'s place (CYBERSLATE_LLM_STREAM_CMD: pyapp.c's turn_start): it reads the request the Vibe code
app's agent sent and prints llm-stream's events, a line of JSON each. What it "decides" is a fixed script, chosen by
the first message and by how many answers it has given in this conversation:

  "Make a new app …"   1 ls /skills, read /docs/slate.md, read /examples (to see the tree), write /sdk/x.py (refused)
                       2 (FAKE_CODER_SLOW seconds pass, if set) write main.py with a NameError in draw(), and icon.svg
                       3 check                      → FAILED
                       4 edit main.py (the fix)     5 check, with a tap on Roll → OK      6 its last words
  "… never finishes"   as above, but it only ever answers "I am thinking about it." (the harness sends it back)
  "… polish forever"   1 write main.py (good)   2 check → OK   3… an edit each time that breaks it, without end (the
                       harness ends the turn and puts back what passed)
  "Change the app …"   1 read main.py   2 edit it (the title)   3 check   4 its last words
  "… from the web"     (tests/web-test.py; FAKE_CODER_WEB: its server) 1 web_search for pictures, web_fetch a page, an http
                       address and a download as code (both refused)   2 download: a picture, a data file, a WebP and a
                       page as a picture (the last two fail)   3 write main.py: it draws the picture, and one that isn't
                       there   4 check → the missing picture said   5 edit   6 check → OK   7 its last words
"""
import json, os, sys, time

GOOD = '''"""Dice — a tap rolls a die."""
import random

import kit
from slate import BLACK, BOLD, CENTRE, DH, DW, MARGIN, RD_FAST, WHITE, Draw, Ev, Screen

HOT_ROLL = 1


class Home(kit.KitScreen):
    name = "dice"

    def enter(self) -> None: self.n = 1

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Dice")
        d.text_box(BOLD, 70, MARGIN, 300, DW - 2 * MARGIN, 140, CENTRE, BLACK, str(self.n))
        d.button(HOT_ROLL, MARGIN, DH - 124, DW - 2 * MARGIN, 90, "Roll", primary=True)

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_ROLL: self.n = random.randint(1, 6); self.app.redraw(RD_FAST)


class Face(Screen):
    name = "dice_face"
    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.disc(DW / 2, DH / 2, 120, BLACK)


class Dice(kit.App):
    id = "dice"
    home = Home
    sleep = Face


app = Dice()
'''
BAD = GOOD.replace('d.header("Dice")', 'd.header(TITLE)')
ICON = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><rect x="14" y="14" width="72" height="72" rx="14" fill="#000"/><circle cx="50" cy="50" r="9" fill="#fff"/></svg>\n'


def say(e, v): sys.stdout.write(json.dumps({"e": e, "v": v}, separators=(",", ":")) + "\n"); sys.stdout.flush()   # (as llm-stream writes them: no spaces)


def answer(text, calls, n):
    content = ([{"type": "text", "text": text}] if text else []) + [{"type": "tool_use", "id": "call_%d_%d" % (n, i), "name": c[0], "input": c[1]}
                                                                 for i, c in enumerate(calls)]
    if text: say("text", text)
    for b in content:
        if b["type"] == "tool_use": say("tool", {"id": b["id"], "name": b["name"], "input": b["input"]})
    say("usage", {"in": 1000 + 100 * n, "out": 50, "cached": 0, "context": 64000})
    say("message", {"role": "assistant", "content": content})
    say("done", "tool_use" if calls else "end_turn")


def main():
    req = json.load(open(sys.argv[1], encoding="utf-8"))
    log = os.environ.get("FAKE_CODER_LOG")
    msgs = req.get("messages", [])
    n = sum(1 for m in msgs if m.get("role") == "assistant")
    if log:
        with open(os.path.join(log, "req-%d-%d.json" % (int(time.time() * 1000) % 10**9, n)), "w") as f: json.dump(req, f)
    first = msgs[0]["content"] if msgs and isinstance(msgs[0].get("content"), str) else ""
    if "never finishes" in first: answer("I am thinking about it.", [], n); return
    if "polish forever" in first:
        good = GOOD.replace('"dice"', '"polish"')
        if n == 0: answer("", [("write", {"path": "main.py", "content": good})], n)
        elif n == 1: answer("", [("check", {})], n)
        else: answer("One more improvement.", [("write", {"path": "main.py", "content": good + "\nx%d = undefined_name\n" % n})], n)
        return
    if "from the web" in first:
        W = os.environ.get("FAKE_CODER_WEB", "https://localhost:1")
        lamp = (GOOD.replace('"dice"', '"lamp"').replace("import random\n", "import os\nimport random\n").replace("    sleep = Face\n", "")
                .replace('d.header("Dice")', 'd.header("Lamp")\n        d.image(os.path.join(self.app.folder, "assets", "one.jpg"), MARGIN, 100, 200, 180, missing="lamp")\n'
                                             '        d.image(os.path.join(self.app.folder, "assets", "nothere.jpg"), 400, 100, 200, 180, missing="?")'))
        steps = [("Looking for a picture.", [("web_search", {"query": "lighthouse engraving", "kind": "images", "count": 4}), ("web_fetch", {"url": W + "/page.html"}),
                                             ("web_fetch", {"url": "http://example.com/"}), ("download", {"files": [{"url": W + "/pic.png", "save": "main.py"}]}),
                                             ("web_search", {"query": "tide tables"})]),
                 ("", [("download", {"files": [{"url": W + "/pic.png", "save": "assets/one.png", "width": 200, "height": 300, "credit": "Public domain, a test"},
                                               {"url": W + "/data.json", "save": "assets/words.json"}, {"url": W + "/fake.webp", "save": "assets/bad.jpg"},
                                               {"url": W + "/page.html", "save": "assets/page.jpg"}]})]),
                 ("", [("write", {"path": "main.py", "content": lamp}), ("write", {"path": "icon.svg", "content": ICON})]),
                 ("", [("check", {})]),
                 ("One picture isn't there: taking it out.", [("edit", {"path": "main.py", "oldText": '        d.image(os.path.join(self.app.folder, "assets", "nothere.jpg"), 400, 100, 200, 180, missing="?")\n', "newText": ""})]),
                 ("", [("check", {})]), ("Lamp shows a lighthouse from the web.", [])]
        text, calls = steps[min(n, len(steps) - 1)]
        answer(text, calls, n)
        return
    if first.startswith("Change the app"):
        steps = [("I'll read it first.", [("read", {"path": "main.py"})]),
                 ("", [("edit", {"path": "/app/main.py", "edits": [{"oldText": 'd.header("Dice")', "newText": 'd.header("Dice!")'}]})]),
                 ("", [("check", {})]), ("The title has an exclamation mark now.", [])]
    else:
        steps = [("Let me look around.", [("ls", {"path": "/skills"}), ("read", {"path": "/docs/slate.md", "limit": 40}), ("find", {"pattern": "main.py", "path": "/examples"}),
                                          ("grep", {"pattern": "class .*KitScreen", "path": "/sdk", "glob": "*.py"}), ("write", {"path": "/sdk/x.py", "content": "x = 1\n"}),
                                          ("read", {"path": "../../etc/passwd"}), ("ls", {"path": "/examples/dice"})]),
                 ("", [("write", {"path": "main.py", "content": BAD}), ("write", {"path": "icon.svg", "content": ICON})]),
                 ("", [("check", {})]),
                 ("TITLE isn't defined: fixing.", [("edit", {"path": "main.py", "oldText": "d.header(TITLE)", "newText": 'd.header("Dice")'})]),
                 ("", [("check", {"taps": [[512, 680]]})]), ("Dice rolls a die when you tap Roll. It can also be the sleep screen.", [])]
        if n == 1 and os.environ.get("FAKE_CODER_SLOW"): time.sleep(float(os.environ["FAKE_CODER_SLOW"]))
    text, calls = steps[min(n, len(steps) - 1)]
    answer(text, calls, n)


if __name__ == "__main__": main()
