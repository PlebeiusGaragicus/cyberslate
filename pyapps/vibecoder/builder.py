"""
builder.py — one app being written or changed by a model.

A Build is one request ("make this app", "change this in it") and the agent's work on it: a conversation with a model
(agentkit.run_turn) whose tools are the file tools of tools.py and `check` (the system starts the app once and says
whether it draws). The harness, not the model, decides when it is done: when the model stops, the app is checked; if it
doesn't start the error goes back to the model (REPAIRS times at most).

What is kept, all in the Vibe code app's own data folder (app.data/builds/):
    ID.json            the build's state (BuildState): what was asked, how it stands, its steps, its tokens
    ID/chat-N.jsonl    the conversation of request N, a message a line (agentkit.Conversation)
    ID/before-N/       the app's files as they were before request N changed them (for "Put it back")
and in the app's own folder (CYBERSLATE_DIR/vibe/ID/), while it is being written: `.building`, a number 0–1 the home
screen draws as a ring on its tile.
"""
import json
import os
import time
from typing import Any, Literal, TypedDict

import agentkit
import slate
from slate import CheckResult, FrameSummary

REPAIRS: int = 3            # how often a failed check goes back to the model after it stopped
MAX_ROUNDS: int = 60        # requests in one turn at most (each tool call is a round)
WIFI_WAIT: float = float(os.environ.get("VIBE_WIFI_WAIT", "40"))   # seconds a build waits for Wi-Fi to come up before it asks anyway (the Mac's tests: 0)
AFTER_OK: int = 8           # rounds a model may go on after a check passed (looking, fixing, polishing) before the harness ends the turn
LAST_LOOKS: int = 3         # … and in the last of them a check that passes says so: the model's own closing words are worth having
ENOUGH: str = " This build is about to be ended: you have checked it enough. Stop now and answer the user in one or two plain sentences."
STEPS_KEPT: int = 300       # steps kept in the state file
PICS: int = 12             # pictures of its screens a build shows its model, in all (each stays in the conversation)
FINISHED: str = " You are finished: answer the user now in one or two plain sentences. Call no more tools unless something that was asked for is still missing."

SDK_DIR: str = os.path.dirname(os.path.abspath(slate.__file__))   # CYBERSLATE_DIR/py
VIBE_DIR: str = os.path.join(os.path.dirname(SDK_DIR), "vibe")    # CYBERSLATE_DIR/vibe: the vibe-coded apps
STORE_DIR: str = os.path.join(os.path.dirname(SDK_DIR), "examples")   # CYBERSLATE_DIR/examples: the store's apps (not installed; the agent's examples too)
HERE: str = os.path.dirname(os.path.abspath(__file__))            # this app's own folder: prompt.md, skills/

Status = Literal["running", "done", "failed", "stopped"]


class Step(TypedDict):
    """One line of a build's progress, as the Build screen lists them."""
    t: int                  # when (epoch seconds)
    kind: str               # "tool" (a file tool was used) | "check" | "say" (the model's words) | "note" (ours) | "error"
    text: str


class BuildState(TypedDict):
    """A build as kept in builds/ID.json."""
    id: str                 # the app's id: its folder's name in vibe/
    name: str               # its name, as the user typed it
    request: str            # what was asked this time (what the app should do, or what to change)
    icon: str               # how the user described its icon ("" not described)
    change: bool            # True: an app that was there is being changed; False: a new one
    model: str              # the model's id (slate.Model["id"])
    model_name: str         # … and its name, for the screen
    status: Status
    n: int                  # which request on this app this is (1: the one that made it)
    started: int            # epoch seconds
    ended: int              # 0 while it runs
    steps: list[Step]
    rounds: int             # requests to the model so far
    tokens_in: int          # tokens sent, summed over the requests
    tokens_out: int         # tokens the model wrote
    repairs: int            # failed checks sent back after the model stopped
    note: str               # the model's last words (what it made), or why it failed
    checked: bool           # the app as it is now started when last checked


def app_dir(app_id: str) -> str: return os.path.join(VIBE_DIR, app_id)


def slug(name: str) -> str:
    """An app's id from its name: lowercase letters and digits, words joined by "-", a letter first, 24 at most
    ("Abstract Art!" → "abstract-art"); "" if nothing is left."""
    out, dash = [], False
    for c in name.lower():
        if ("a" <= c <= "z") or ("0" <= c <= "9"):
            if dash and out: out.append("-")
            out.append(c); dash = False
        else: dash = True
    s = "".join(out).lstrip("0123456789-")[:24].rstrip("-")
    return s


def skills_block() -> str:
    """The skills as the system prompt lists them (pi's <available_skills>): each skills/NAME/SKILL.md's name and
    description (its header between --- lines)."""
    root, out = os.path.join(HERE, "skills"), []
    try: names = sorted(os.listdir(root))
    except OSError: names = []
    for n in names:
        try:
            with open(os.path.join(root, n, "SKILL.md"), encoding="utf-8") as f: head = f.read(2000)
        except OSError: continue
        if not head.startswith("---"): continue
        h = {}
        for line in head[3:].partition("\n---")[0].split("\n"):
            k, c, v = line.partition(":")
            if c: h[k.strip()] = v.strip()
        if h.get("description"):
            out.append("  <skill>\n    <name>%s</name>\n    <description>%s</description>\n    <location>/skills/%s/SKILL.md</location>\n  </skill>"
                       % (h.get("name") or n, h["description"], n))
    return "<available_skills>\n%s\n</available_skills>" % "\n".join(out)


def system_prompt() -> str:
    """The agent's instructions: prompt.md with the skills' list put in. The same text for every build, so a model's
    server keeps it cached."""
    with open(os.path.join(HERE, "prompt.md"), encoding="utf-8") as f: s = f.read()
    return s.replace("{{SKILLS}}", skills_block())


def tones_text(f: FrameSummary) -> str:
    """A frame's tones as words: "90% white, 8% black, 2% gray"."""
    return ", ".join("%d%% %s" % (v, k) for k, v in sorted((f.get("tones") or {}).items(), key=lambda kv: -kv[1]))


def tones_flaw(f: FrameSummary, where: str) -> str:
    """What a frame's tones give away that a model can't see: a screen with nothing on it, a screen covered in black."""
    t = f.get("tones") or {}
    if len(t) == 1: return " NOTE: %s is one flat tone (%s): nothing can be seen on it." % (where, tones_text(f))
    if t.get("black", 0) + t.get("dark", 0) >= 85:
        return (" NOTE: %s is almost all black (%s). Unless that was asked for, something drawn late covers the rest: shapes are drawn in "
                "order, each over the ones before it." % (where, tones_text(f)))
    return ""


def tap_name(t: Any, i: int) -> str:
    hot = t.get("hot", -1)
    return "Tap %d at (%d, %d)%s" % (i + 1, t.get("x", 0), t.get("y", 0), " on Back" if hot == 9000 else " on touch area %d" % hot if hot >= 0 else " (no touch area there)")


def check_text(r: CheckResult, app_id: str) -> str:
    """A check's result as the model reads it."""
    def tidy(s: str) -> str:   # (the Kindle's paths as the agent's own tree)
        return s.replace(app_dir(app_id), "/app").replace(SDK_DIR, "/sdk")

    def drew(f: FrameSummary, before: "FrameSummary | None" = None) -> str:
        texts = [t for t in (f.get("texts") or []) if before is None or t not in (before.get("texts") or [])][:12]
        said = ", ".join('"%s"' % t for t in texts)
        words = ("; new texts: " + said if said else "; no new text") if before is not None else ("; texts: " + said if said else "; no text")
        return "%d drawing calls (%s)%s%s" % (f.get("ops", 0), f.get("kinds", ""), words, "; tones: " + tones_text(f) if f.get("tones") else "")

    def cut(f: FrameSummary, where: str) -> str:
        c = f.get("cut") or []
        return "" if not c else (" BUT on %s these lines of text do not fit and are drawn cut off: %s. Shorten each, make it smaller, or wrap it "
                                 "(text_wrap); then call check again." % (where, "; ".join('"%s"' % x for x in c)))

    def nopic(f: FrameSummary, where: str) -> str:
        c = f.get("nopic") or []
        return "" if not c else (" BUT %s draws pictures whose files are not there or can't be read: %s. A file the app was built with is at "
                                 "os.path.join(self.app.folder, \"assets\", NAME): check the name against ls /app/assets; then call check again."
                                 % (where, "; ".join(tidy(x) for x in c)))

    if not r.get("ok"):
        return "FAILED: the app does not start.\n%s\n%s\n\nIts log:\n%s" % (tidy(r.get("error", "")), tidy(r.get("where", "")),
                                                                        tidy(r.get("log", ""))[-4000:])
    s = "OK: the app starts (on an empty data folder: a first start). Its first screen: " + drew(r) + "."
    flaws, notes, before = cut(r, "its first screen") + nopic(r, "its first screen"), tones_flaw(r, "its first screen"), r
    for i, t in enumerate(r.get("taps") or []):
        if t.get("error"):
            return ("FAILED: the app starts, but it broke at %s.\n%s\n%s\n\nIts log:\n%s"
                    % (tap_name(t, i).lower(), tidy(t.get("error", "")), tidy(t.get("where", "")), tidy(r.get("log", ""))[-4000:]))
        if t.get("closed"): s += " %s: the app closed (the taps after it were not done)." % tap_name(t, i)
        elif t.get("same"):
            s += " %s: nothing was drawn after it%s." % (tap_name(t, i), " (if it should change something, its handler must call self.app.redraw)" if t.get("hot", -1) >= 0 else "")
        else:
            s += " %s: the screen after it: %s." % (tap_name(t, i), drew(t, before))
            flaws += cut(t, "the screen after tap %d" % (i + 1)) + nopic(t, "the screen after tap %d" % (i + 1))
            notes += tones_flaw(t, "the screen after tap %d" % (i + 1))
            before = t
    face = r.get("sleep")
    if face is None: s += " It offers no sleep face."
    elif face.get("ok"):
        s += " Its sleep face: " + drew(face) + "."
        flaws += cut(face, "its sleep face") + nopic(face, "its sleep face")
        notes += tones_flaw(face, "its sleep face")
    else:
        return ("FAILED: the app's first screen draws (%s), but its sleep face does not.\n%s\n%s\n\nIts log:\n%s"
                % (drew(r), tidy(face.get("error", "")), tidy(face.get("where", "")), tidy(r.get("log", ""))[-4000:]))
    if flaws: return s + flaws
    if notes: return s + notes + " If that is what you meant, you are finished: answer the user now. If not, fix it and call check again."
    return s + FINISHED


def plain(md: str) -> str:
    """A model's last words as the screen shows them: strips Markdown syntax (bold, code marks, heading #, and list
    dashes to bullets) because the screen draws plain text verbatim."""
    out = []
    for l in md.replace("**", "").replace("__", "").replace("`", "").split("\n"):
        t = l.lstrip()
        if t.startswith("#"): t = t.lstrip("#").lstrip()
        elif t[:2] in ("- ", "* "): t = "\u2022 " + t[2:]
        out.append(t.rstrip())
    return "\n".join(out).strip()


def check_ok(r: CheckResult) -> bool:
    return (bool(r.get("ok")) and (r.get("sleep") is None or bool(r["sleep"].get("ok")))
            and not any(t.get("error") for t in (r.get("taps") or [])))


class Build:
    """One request on one app, and the model's work on it. `owner` is the Vibe code app: it is told when anything
    changes (owner.build_changed(build)) so the screen showing it can draw again."""
    owner: Any                      # the VibeCode app (main.py)
    s: BuildState
    turn: "agentkit.Turn | None"    # the model's turn, while one runs
    space: Any                      # what the agent's file tools see (tools.Space)
    conv: agentkit.Conversation
    said: str                       # the model's words since its last tool call (kept as a "say" step when it goes on)
    saved_at: float                 # when the state file was last written (time.monotonic())
    good: "dict[str, bytes] | None"   # the app's files as they were when a check last passed (None: none has)
    after_ok: int                   # rounds since a check first passed
    pics_left: int                  # pictures of its screens this build may still show the model
    capped: bool                    # the harness ended the turn (it went on too long after a check passed)
    system: str                     # the agent's instructions for this build (agentkit's rule: the same for the life of a chat)
    assets: Any                     # what it fetched from the web into the app (assets.Assets)
    web: agentkit.Tools             # web_search and web_fetch (agentkit.web_tools)
    waiting: float                  # waiting for Wi-Fi since then (time.monotonic()); 0: not waiting

    def __init__(self, owner: Any, state: BuildState) -> None:
        import assets, tools
        self.owner, self.s, self.turn, self.said, self.saved_at = owner, state, None, "", 0.0
        self.good, self.after_ok, self.capped, self.waiting = None, 0, False, 0.0
        self.pics_left = PICS
        self.system = system_prompt()   # (read once: a build's instructions don't change under it, whatever a deploy brings)
        self.space = tools.Space(
            [tools.Mount("app", app_dir(state["id"]), write=True),
             tools.Mount("examples", [STORE_DIR, VIBE_DIR], hide={state["id"]} | unmade()),
             tools.Mount("sdk", SDK_DIR),
             tools.Mount("skills", os.path.join(HERE, "skills"))],
            made={"/docs/%s.md" % m: (lambda m=m: tools.api_doc(os.path.join(SDK_DIR, m + ".py"))) for m in ("slate", "kit", "agentkit")})
        self.conv = agentkit.Conversation(os.path.join(self.dir(), "chat-%d.jsonl" % state["n"]))
        self.assets = assets.Assets(self)   # (its `download`; the web's two tools beside it: made once, they count a build's searches and pages)
        self.web = agentkit.web_tools(owner, look=owner.looks(), picture_hint="To keep it as a file of the app, use download.",
                                      scratch=os.path.join(self.assets.tmp(), "web"), restrict_urls=False, prefer_extract=False)

    # ---- its files ----
    def dir(self) -> str: return os.path.join(self.owner.data, "builds", self.s["id"])
    def state_path(self) -> str: return os.path.join(self.owner.data, "builds", self.s["id"] + ".json")
    def code(self, name: str = "") -> str: return os.path.join(app_dir(self.s["id"]), name) if name else app_dir(self.s["id"])
    def before(self) -> str: return os.path.join(self.dir(), "before-%d" % self.s["n"])

    def save(self, now: bool = True) -> None:
        if not now and time.monotonic() - self.saved_at < 2: return
        self.saved_at = time.monotonic()
        os.makedirs(os.path.dirname(self.state_path()), exist_ok=True)
        self.s["steps"] = self.s["steps"][-STEPS_KEPT:]
        with open(self.state_path() + ".tmp", "w", encoding="utf-8") as f: json.dump(self.s, f, ensure_ascii=False)
        os.replace(self.state_path() + ".tmp", self.state_path())

    def progress(self, p: "float | None") -> None:
        """How far along, for the tile on the home screen (the app's .building); None: no longer being written."""
        path = self.code(".building")
        try:
            if p is None:
                if os.path.exists(path): os.unlink(path)
            else:
                old = 0.0
                try:
                    with open(path) as f: old = float(f.read() or 0)
                except (OSError, ValueError): pass
                with open(path, "w") as f: f.write("%.2f\n" % max(old, min(p, 0.95)))   # (it never goes back)
        except OSError as e: slate.log("build %s: .building: %s" % (self.s["id"], e))

    def step(self, kind: str, text: str) -> None:
        self.s["steps"].append({"t": int(time.time()), "kind": kind, "text": " ".join(text.split())[:400]})
        slate.log("build %s: %s: %s" % (self.s["id"], kind, text[:200].replace("\n", " ")))
        self.save(now=False)
        self.owner.build_changed(self)

    def running(self) -> bool: return self.s["status"] == "running"

    # ---- the request ----
    def first_message(self) -> str:
        s = self.s
        if s["change"]:
            return ("Change the app \"%s\". It is in /app (its id is `%s`): read its files first.\n\nWhat to change:\n%s\n\n"
                    "Keep everything else as it is. When it is changed, call check." % (s["name"], s["id"], s["request"]))
        icon = ("Its icon, as the user describes it: %s" % s["icon"]) if s["icon"] else "Its icon: not described. Design a simple one that fits the app."
        if os.path.isfile(self.code("main.py")):   # (Try again, after a build that left code which doesn't work)
            return ("Finish the app \"%s\". An earlier try left files in /app (its id is `%s`) that do not work yet: read them, then fix or rewrite "
                    "them.\n\nWhat it should do:\n%s\n\n%s\n\nThen call check." % (s["name"], s["id"], s["request"], icon))
        return ("Make a new app.\n\nName: %s\nId (its folder's name, and `id` in its code): %s\n\nWhat it should do:\n%s\n\n%s\n\n"
                "/app is empty but for app.json, which has the name. Write /app/main.py and /app/icon.svg, then call check."
                % (s["name"], s["id"], s["request"], icon))

    def start(self) -> None:
        """The build begins: the folder made (a new app: its app.json with the name; one being changed: its files
        copied aside first), the request said, the model asked."""
        s = self.s
        os.makedirs(self.code(), exist_ok=True)
        if s["change"]:
            import shutil
            shutil.rmtree(self.before(), ignore_errors=True)
            shutil.copytree(self.code(), self.before(), ignore=shutil.ignore_patterns("__pycache__", ".*"))
        elif not os.path.exists(self.code("app.json")):
            with open(self.code("app.json"), "w", encoding="utf-8") as f: json.dump({"name": s["name"]}, f, ensure_ascii=False, indent=1)
        self.progress(0.05)
        self.conv.user(self.first_message())
        self.owner.logm("vibecoder: %s %s (%s) with %s" % ("changing" if s["change"] else "building", s["id"], s["name"], s["model"] or "the default model"))
        if self.owner.preview or self.owner.wifi()[1]: self.go()
        else:   # (Wi-Fi was off: it is coming up. The app's screens ask again each second: wait_for_wifi)
            self.waiting = time.monotonic()
            self.step("note", "Waiting for Wi-Fi")

    def wait_for_wifi(self) -> None:
        """Called about once a second while the build waits for the network: asked as soon as it is there (or after
        WIFI_WAIT seconds anyway: the model's error then says what is wrong)."""
        if self.waiting and (self.owner.wifi()[1] or time.monotonic() - self.waiting > WIFI_WAIT): self.go()

    def go(self) -> None:
        self.waiting = 0.0
        self.step("note", "Asked %s" % (self.s["model_name"] or self.s["model"] or "the default model"))
        self.ask()

    def tool_set(self) -> agentkit.Tools:
        import tools
        sp, specs = self.space, tools.specs()
        fns = {"read": sp.read, "write": sp.write, "edit": sp.edit, "ls": sp.ls, "grep": sp.grep, "find": sp.find}
        ts: agentkit.Tools = {n: (specs[n], fns[n]) for n in fns}
        ts["check"] = ({"description": "Start the app in /app once, as opening it would (on an empty data folder: a first start, never the user's "
                                       "real data), and report what its first screen shows: the drawing calls, the texts, any text that is cut "
                                       "off, the tones (how much of the screen is black, grey, white), and its sleep face if it has one; or "
                                       "FAILED with the Python error and where. You cannot see the screen: this report is your eyes. "
                                       "`taps`: up to 8 points [x, y] tapped in turn after the first screen, as the user's finger would; what "
                                       "the screen shows after each is reported the same way (and if a tap draws nothing, closes the app, or "
                                       "raises an error). Use taps to try a button (its middle: x + w / 2, y + h / 2), to reach a second "
                                       "screen, or to see several pictures of an app that draws a different one each time. For a model that "
                                       "can see, each screen is attached as a picture too. Takes a few seconds. Call it after writing or "
                                       "changing the code, and again after every fix.",
                        "input_schema": {"type": "object", "properties": {"taps": {
                            "type": "array", "description": "Points to tap in turn after the first screen, at most 8: [[x, y], …] in screen units "
                                                            "(the screen is 758 wide, 1024 high)",
                            "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}}}, "required": []}}, self.tool_check)
        ts.update(self.web)
        ts["download"] = (self.assets.spec(), self.assets.download)
        return ts

    def ask(self) -> None:
        self.said = ""
        self.turn = agentkit.run_turn(self.owner, self.conv, model=self.s["model"], system=self.system, tools=self.tool_set(), on=self.on,
                                      max_rounds=MAX_ROUNDS, effort=self.owner.effort(self.s["model"]))

    # ---- check ----
    def tool_check(self, inp: dict[str, Any]) -> Any:
        import tools
        if not os.path.isfile(self.code("main.py")): raise tools.ToolError("There is no /app/main.py yet: write it first.")
        taps: list[tuple[float, float]] = []
        for t in inp.get("taps") or []:
            if isinstance(t, dict): t = [t.get("x"), t.get("y")]
            if not (isinstance(t, (list, tuple)) and len(t) == 2 and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in t)):
                raise tools.ToolError("taps is a list of [x, y] points, like [[379, 500], [120, 900]]")
            if not (0 <= t[0] <= slate.DW and 0 <= t[1] <= slate.DH): raise tools.ToolError("A tap at (%s, %s) is off the screen: it is %d wide and %d high." % (t[0], t[1], int(slate.DW), int(slate.DH)))
            taps.append((float(t[0]), float(t[1])))
        if len(taps) > 8: raise tools.ToolError("At most 8 taps a check: call check again for more.")
        self.step("check", "Checking that it starts" + (", and tapping it %s" % ("once" if len(taps) == 1 else "%d times" % len(taps)) if taps else ""))

        def start(done: Any) -> None:
            def got(r: CheckResult) -> None:
                self.note_check(r)
                done(self.shown(r), not check_ok(r))
            self.owner.app_check(self.s["id"], got, taps)
        return agentkit.Later(start)

    def shown(self, r: CheckResult) -> Any:
        """A check's result for the model: its words, and (the setting "Show it the screen", while the build's PICS
        last) each frame's picture after them. The pictures stay in the conversation, so a build shows a few."""
        text = check_text(r, self.s["id"])
        if check_ok(r) and self.good is not None and self.after_ok >= AFTER_OK - LAST_LOOKS: text += ENOUGH
        if not self.owner.looks() or self.pics_left <= 0: return text
        frames: list[tuple[str, Any]] = [("The first screen", r)]
        frames += [("The screen after tap %d" % (i + 1), t) for i, t in enumerate(r.get("taps") or [])]
        if r.get("sleep"): frames.append(("The sleep face", r["sleep"]))
        out: list[Any] = [{"type": "text", "text": text}]
        for name, f in frames:
            png = f.get("png") if isinstance(f, dict) else None
            if not png or "/" in png or self.pics_left <= 0: continue
            try: pic = agentkit.picture(os.path.join(self.owner.data, ".checks", png))
            except OSError: continue
            out += [{"type": "text", "text": name + " (half size):"}, pic]
            self.pics_left -= 1
        return out if len(out) > 1 else text

    def note_check(self, r: CheckResult) -> None:
        ok = check_ok(r)
        self.s["checked"], self.space.changed = ok, False
        bad = next((t for t in (r.get("taps") or []) if t.get("error")), None)
        self.step("check", "It starts" + (" (and its sleep face draws)" if r.get("sleep") else "") if ok
                  else "It breaks when tapped: %s" % bad.get("error", "") if bad and r.get("ok")
                  else "It doesn't start: %s" % ((r.get("sleep") or {}).get("error") or r.get("error", "")))
        if ok:
            self.progress(0.9)
            self.good = self.files()

    def files(self) -> dict[str, bytes]:
        """The app's files now (its code and manifest: no dotfile, no __pycache__; not what it fetched from the web,
        which is kept whatever happens to the code), by their path in its folder."""
        import tools
        out: dict[str, bytes] = {}
        for root, dirs, names in os.walk(self.code()):
            dirs[:] = [d for d in dirs if not d.startswith(".") and d != "__pycache__"]
            for n in names:
                if n.startswith(".") or n.endswith(".jpg"): continue
                p = os.path.join(root, n)
                try:
                    if os.path.getsize(p) > tools.MAX_WRITE: continue   # (a fetched data file: nothing the write tool made)
                    with open(p, "rb") as f: out[os.path.relpath(p, self.code())] = f.read()
                except OSError: pass
        return out

    def restore(self, files: dict[str, bytes]) -> None:
        """The app's folder made FILES again."""
        for rel in self.files():
            if rel not in files: os.unlink(self.code(rel))
        for rel, b in files.items():
            os.makedirs(os.path.dirname(self.code(rel)), exist_ok=True)
            with open(self.code(rel), "wb") as f: f.write(b)

    # ---- the model's turn, as it comes ----
    def on(self, what: str, v: Any) -> None:
        s = self.s
        if what == "text": self.said += v or ""
        elif what == "usage":
            s["tokens_in"] += int(v.get("in", 0)); s["tokens_out"] += int(v.get("out", 0))
        elif what == "tool":
            if self.said.strip(): self.step("say", self.said.strip())
            self.said = ""
            inp, name = v.get("input", {}), v.get("name", "")
            if name in ("check", "download"): return   # (the tool says it itself)
            if name in ("web_search", "web_fetch"):
                self.step("tool", "%s %s" % ("search" if name == "web_search" else "fetch", str(inp.get("query") or inp.get("url") or "")[:160]))
                return
            path = "/" + "/".join(self.space.norm(str(inp.get("path") or "."))) if isinstance(inp.get("path", ""), str) else "?"
            detail = {"write": "%s (%d lines)" % (path, str(inp.get("content", "")).count("\n") + 1), "grep": "%s in %s" % (inp.get("pattern", ""), path),
                      "find": "%s in %s" % (inp.get("pattern", ""), path)}.get(name, path)
            self.step("tool", "%s %s" % (name, detail))
        elif what == "tool_result":
            if v.get("error") and v.get("name") not in ("check", "download"): self.step("error", v.get("text", "").split("\n")[0])
        elif what == "round":
            s["rounds"] += 1
            if self.good is not None:   # (it worked already: a model that polishes on and on is ended here)
                self.after_ok += 1
                if self.after_ok > AFTER_OK and self.turn:
                    self.capped = True
                    self.step("note", "It worked %d steps ago: enough polishing" % self.after_ok)
                    self.turn.stop()
                    return
            self.progress(min(0.8, 0.1 + 0.07 * s["rounds"]) if not os.path.isfile(self.code("main.py")) else min(0.85, 0.5 + 0.04 * s["rounds"]))
        elif what == "done": self.turn_over(str(v))
        elif what == "err": self.finish("failed", str(v))
        elif what == "stopped":
            if self.capped: self.settle()
            else: self.finish("stopped", "Stopped")

    def turn_over(self, why: str) -> None:
        """The model stopped by itself: the app is checked (unless it just was, and passed); a failure goes back."""
        s = self.s
        s["rounds"] += 1
        if self.said.strip(): s["note"] = plain(self.said)[:1200]
        if why == "max_tokens": self.repair("Your answer was cut off because it was too long. Go on from where you stopped; write files in smaller pieces if needed."); return
        if not os.path.isfile(self.code("main.py")):
            self.repair("There is no /app/main.py yet, so there is no app. Write it now with the write tool, then call check.")
            return
        if s["checked"] and not self.space.changed: self.finish("done", s["note"]); return
        self.step("check", "Checking that it starts")
        self.owner.app_check(s["id"], self.final_check)

    def final_check(self, r: CheckResult) -> None:
        if not self.running(): return
        self.note_check(r)
        if check_ok(r): self.finish("done", self.s["note"])
        else: self.repair("The app was checked after you stopped, and it does not work yet:\n\n%s\n\nFix it, then call check." % check_text(r, self.s["id"]))

    def settle(self) -> None:
        """The harness ended a turn that went on after a check had passed: the app as it is now if that still starts,
        else as it was when the check passed."""
        if not self.space.changed: self.finish("done", self.s["note"] or "It is ready."); return
        self.step("check", "Checking that it starts")

        def got(r: CheckResult) -> None:
            if not self.running(): return
            if check_ok(r): self.note_check(r)
            elif self.good is not None:
                self.restore(self.good)
                self.step("note", "Its last changes broke it: put back to when it worked")
            self.finish("done", self.s["note"] or "It is ready.")
        self.owner.app_check(self.s["id"], got)

    def repair(self, msg: str) -> None:
        s = self.s
        if s["repairs"] >= REPAIRS: self.finish("failed", "It still doesn't start after %d tries to fix it." % REPAIRS); return
        s["repairs"] += 1
        self.step("note", "Sent back to be fixed (%d of %d)" % (s["repairs"], REPAIRS))
        self.conv.user(msg, when=False)
        self.ask()

    def finish(self, status: Status, note: str) -> None:
        s = self.s
        s["status"], s["ended"], s["note"], self.turn = status, int(time.time()), note[:1200], None
        ok = status == "done"
        self.assets.clean()
        if ok: self.tidy_manifest()
        if ok or s["change"] or os.path.isfile(self.code("main.py")): self.progress(None)   # (a new app with no code: its tile waits on)
        self.step("note" if ok else "error", "Done in %s" % took(s["ended"] - s["started"]) if ok else note)
        self.owner.logm("vibecoder: %s %s: %s (%d rounds, %d + %d tokens, %s)" % (s["id"], status, note[:120].replace("\n", " "), s["rounds"], s["tokens_in"],
                                                                                   s["tokens_out"], took(s["ended"] - s["started"])))
        self.save()
        self.owner.build_over(self)

    def tidy_manifest(self) -> None:
        """app.json as the system needs it, whatever the model left: valid JSON with the app's name."""
        p, m = self.code("app.json"), {}
        try:
            with open(p, encoding="utf-8") as f: m = json.load(f)
        except (OSError, ValueError): pass
        if not isinstance(m, dict): m = {}
        was = dict(m)
        if not isinstance(m.get("name"), str) or not m["name"].strip(): m["name"] = self.s["name"]
        if "icon" not in m and os.path.isfile(self.code("icon.svg")): m["icon"] = "icon.svg"
        if m != was or not os.path.exists(p):
            with open(p, "w", encoding="utf-8") as f: json.dump(m, f, ensure_ascii=False, indent=1)

    def stop(self) -> None:
        self.waiting = 0.0
        if self.turn and self.turn.running: self.turn.stop()
        elif self.running(): self.finish("stopped", "Stopped")

    # ---- afterwards ----
    def can_undo(self) -> bool: return self.s["change"] and not self.running() and os.path.isdir(self.before())

    def undo(self) -> None:
        """The app's files as they were before this request (a change that went wrong, or that isn't liked)."""
        import shutil
        for n in os.listdir(self.code()):
            if n.startswith(".") or n == "__pycache__": continue
            p = self.code(n)
            shutil.rmtree(p) if os.path.isdir(p) else os.unlink(p)
        shutil.copytree(self.before(), self.code(), dirs_exist_ok=True)
        shutil.rmtree(self.before(), ignore_errors=True)
        self.progress(None)
        self.step("note", "Put back as it was")
        self.owner.logm("vibecoder: %s put back as it was before request %d" % (self.s["id"], self.s["n"]))
        self.save()

    def delete_app(self) -> None:
        """A new app that was never finished: its folder and this record gone."""
        import shutil
        shutil.rmtree(self.code(), ignore_errors=True)
        shutil.rmtree(self.dir(), ignore_errors=True)
        try: os.unlink(self.state_path())
        except OSError: pass
        self.owner.logm("vibecoder: %s deleted (never finished)" % self.s["id"])


def took(secs: int) -> str:
    return "%d s" % secs if secs < 90 else "%d min" % round(secs / 60)


def unmade() -> set[str]:
    """The folders in vibe/ that aren't apps yet (no main.py): not shown as examples."""
    try: return {n for n in os.listdir(VIBE_DIR) if not os.path.isfile(os.path.join(VIBE_DIR, n, "main.py"))}
    except OSError: return set()


# ---- the store: finished apps to add as they are, or to add and change (CYBERSLATE_DIR/examples/ID/) -----------------------------
class Example(TypedDict):
    """One app of the store, from its folder's app.json."""
    id: str                 # its folder's name: the id it is installed under
    name: str
    what: str               # one line: what it is
    by: str                 # who wrote it ("Model, on the slate, YYYY-MM-DD"); "": not said
    shows: list[str]        # what its code is an example of (for whoever reads it to learn)
    shot: str               # a picture of it (shot.png in its folder): its path; "": none
    lines: int              # how long its main.py is


def store() -> list[Example]:
    """The store's apps, by name."""
    out: list[Example] = []
    try: ids = sorted(os.listdir(STORE_DIR))
    except OSError: ids = []
    for i in ids:
        d = os.path.join(STORE_DIR, i)
        if i.startswith(".") or not os.path.isfile(os.path.join(d, "main.py")): continue
        try:
            with open(os.path.join(d, "app.json"), encoding="utf-8") as f: m = json.load(f)
        except (OSError, ValueError): m = {}
        if not isinstance(m, dict): m = {}
        with open(os.path.join(d, "main.py"), encoding="utf-8", errors="replace") as f: n = f.read().count("\n")
        shot = os.path.join(d, "shot.png")
        out.append({"id": i, "name": str(m.get("name") or i.capitalize()), "what": str(m.get("what") or ""), "by": str(m.get("by") or ""),
                    "shows": [str(x) for x in m.get("shows") or []], "shot": shot if os.path.isfile(shot) else "", "lines": n})
    out.sort(key=lambda e: e["name"].lower())
    return out


def installed(app_id: str) -> bool: return os.path.isfile(os.path.join(app_dir(app_id), "main.py"))


def install(app_id: str) -> None:
    """The store's app APP_ID copied to the vibe-coded apps as it is (its code, its manifest, its icon; not its
    picture): a tile on the home screen's second page (the vibe-coded apps', after the Vibe code app) the next time it shows. An app of that id already there is left."""
    if installed(app_id): return
    import shutil
    shutil.copytree(os.path.join(STORE_DIR, app_id), app_dir(app_id), dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns("__pycache__", ".*", "shot.png"))
    p = os.path.join(app_dir(app_id), "app.json")   # (the store's own lines aren't the installed app's)
    try:
        with open(p, encoding="utf-8") as f: m = json.load(f)
        for k in ("by", "shows"): m.pop(k, None)
        with open(p, "w", encoding="utf-8") as f: json.dump(m, f, ensure_ascii=False, indent=1)
    except (OSError, ValueError, AttributeError): pass


def new_state(app_id: str, name: str, request: str, icon: str, change: bool, model: str, model_name: str, n: int) -> BuildState:
    return {"id": app_id, "name": name, "request": request, "icon": icon, "change": change, "model": model, "model_name": model_name,
            "status": "running", "n": n, "started": int(time.time()), "ended": 0, "steps": [], "rounds": 0, "tokens_in": 0, "tokens_out": 0,
            "repairs": 0, "note": "", "checked": False}


def load_states(data: str) -> list[BuildState]:
    """Every build kept, the newest first. One that says "running" isn't (its process is gone): stopped."""
    root, out = os.path.join(data, "builds"), []
    try: names = [n for n in os.listdir(root) if n.endswith(".json")]
    except OSError: names = []
    for n in names:
        try:
            with open(os.path.join(root, n), encoding="utf-8") as f: s = json.load(f)
        except (OSError, ValueError): continue
        if not isinstance(s, dict) or "id" not in s or "steps" not in s: continue
        if s.get("status") == "running":
            s["status"], s["note"], s["ended"] = "stopped", "Interrupted: the slate restarted while it was being written.", s.get("ended") or int(time.time())
        out.append(s)
    out.sort(key=lambda s: -int(s.get("started", 0)))
    return out
