#!/usr/bin/env python3
"""
tests/setting-kinds-test.py — a Python app's declared settings that hold a value of their own (kit.Date, kit.Number,
kit.Text), on its page in Apps, on the Mac by presses of its words and controls, with a fixed clock (12 Nov 2026), on an app made here:
  the page: a date's row, a number's − value +, a text's row, each note under its row
  a number: + twice and − once; never past its range
  a date: its row opens the month with « » (a year at a step); a day tapped is kept; Cancel keeps what was
  a text: its row opens a line to type; Save keeps it
  the app reads them as a str, an int, a str (kit's parse), and hears a change while it runs
Usage: python3 -I tests/setting-kinds-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

T = tempfile.mkdtemp(prefix="setkinds-")
KD = f"{T}/kd"
os.makedirs(f"{KD}/vibe/born")
for d in ("fonts", "dict", "skills", "icons"): os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
for d in ("py", "pyapps", "examples"): os.symlink(f"{ROOT}/{d}", f"{KD}/{d}")
open(f"{KD}/vibe/born/app.json", "w").write('{"name": "Born"}')
open(f"{KD}/vibe/born/main.py", "w").write('''
import kit
from slate import BLACK, MARGIN, SANS, WHITE, Draw

class S(kit.Settings):
    born: str = kit.Date("Born", heading="You", note="Your birthday")
    years: int = kit.Number("Years expected", 80, 60, 82, 1)
    name: str = kit.Text("Name", note="What the face calls you")
    def changed(self, key, value):
        with open(self.app.data + "/changed.txt", "a") as f: f.write("%s=%r\\n" % (key, value))
        self.app.redraw()

class Home(kit.KitScreen):
    name = "born"
    def draw(self, d: Draw) -> None:
        d.clear(WHITE); d.header("Born")
        s = self.app.settings
        d.text(SANS, 12, MARGIN, 200, BLACK, "%r %r %r" % (s.born, s.years, s.name))

class Born(kit.App):
    id = "born"
    home = Home
    settings = S
app = Born()
''')
ENV = {"CYBERSLATE_DIR": KD, "SHOT_NOW": "1794508200", "TZ": "PST8PDT,M3.2.0,M11.1.0"}
# the page's controls (app_info.c: HOT_PYF + 20 * I for setting I): Born's row, the stepper's − and +, Name's row
ROW_DATE, MINUS, PLUS, ROW_TEXT = 420, 440, 441, 460
s = Slate("apps:info:born", host=host, env=ENV, wait=3.0)
conf = lambda: dict(l.split("=", 1) for l in open(f"{s.home}/born/settings.conf").read().splitlines() if "=" in l) if os.path.exists(f"{s.home}/born/settings.conf") else {}
for _ in range(3): s.press_id(PLUS, wait=0.5)
check("a number: + stops at its top (82)", conf().get("years") == "82", conf())
s.press_id(MINUS, wait=0.5)
check("… and − takes one off", conf().get("years") == "81", conf())
s.press_id(ROW_DATE, wait=1.0)
s.press("«"); s.press("«")                      # a year back, twice: November 2024
s.press("13", wait=1.0)
check("a date: the month with years; the day tapped two years back is kept", conf().get("born") == "2024-11-13", conf())
s.press_id(ROW_DATE, wait=1.0)
s.press("Cancel", wait=1.0)
check("… Cancel keeps it", conf().get("born") == "2024-11-13", conf())
s.press_id(ROW_TEXT, wait=1.2)
s.type("Ada", wait=0.5)
s.press("Save", wait=1.2)
check("a text: typed and saved", conf().get("name") == "Ada", (conf(), s.logtext()[-400:]))
s.shot(f"{T}/page.png")
s.close()
sys.path.insert(0, f"{ROOT}/py")
import kit
d, n, f = kit._Date("d", ""), kit._Number("n", 80, 60, 110, 1), kit._Number("f", 0.5, 0.0, 1.0, 0.25)
check("kit reads them: a date or \"\", an int in its range, a float", d.parse("2024-11-13") == "2024-11-13" and d.parse("soon") == "" and d.parse("") == "" and n.parse("81") == 81 and isinstance(n.parse("81"), int)
      and n.parse("500") == 110 and n.parse("x") == 80 and f.parse("0.75") == 0.75, (d.parse("soon"), n.parse("500"), f.parse("0.75")))
class _A: data = T
class _S(kit.Settings):
    born: str = kit.Date("Born", note=lambda v: "x")
    years: int = kit.Number("Years", 80, 60, 110, 5)
    name: str = kit.Text("Name", "Ada")
sc = _S(_A()).schema()
check("… and tells the system their kinds, a number's range", [(x["kind"], x["default"]) for x in sc] == [("date", ""), ("number", "80"), ("text", "Ada")] and (sc[1]["min"], sc[1]["max"], sc[1]["step"]) == ("60", "110", "5")
      and sc[0]["note"] == "" and all(x["values"] == [] for x in sc), sc)
if os.environ.get("SET_TEST_KEEP"): shutil.copy(f"{T}/page.png", os.environ["SET_TEST_KEEP"])
print("%d/%d ok" % (sum(ok), len(ok)))
shutil.rmtree(T, ignore_errors=True)
sys.exit(0 if all(ok) else 1)
