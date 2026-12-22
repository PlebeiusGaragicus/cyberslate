"""
Vibe app — the app that makes apps. A core app: not one the slate's agent
may change. Its manifest says "builder": 1, which gives it, and only it, the vibe-coded apps' folder to write.

  Home        "New app", "Vibe store", and every app it has written or changed: how each stands
  Store       the store's finished apps (CYBERSLATE_DIR/examples); StoreItem: one, with Add and Add and change
  New         a name, what the app should do, how its icon should look, the model that writes it → Build
  BuildScreen one app's writing as it goes: the steps, Stop; then Open, Change, Put it back, or Try again / Delete
  ChangeAsk   what to change in an app that is there (an app's page in Apps › Change: vibecoder:change:ID)
  ModelPick   the models the slate can ask, one chosen for this build

The work itself is builder.Build (the conversation with the model, the check, the repairs) with tools.py's file
tools; prompt.md is the agent's instructions and skills/ its how-tos. One build at a time. A build goes on while the
app is closed (the process stays up while a model answers); the new app's tile on the home screen fills meanwhile, and
a tap on it comes back here (vibecoder:build:ID).
"""
import json
import os
import time

import kit
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev,
                   Model, Screen)
import slate

import builder
from builder import Build, BuildState

HOT_NEW, HOT_GO, HOT_ICON, HOT_MODEL, HOT_STORE, HOT_ADD, HOT_ADD_CHANGE = 1, 2, 3, 4, 5, 6, 7   # touch ids: Home's, the forms', the store's
HOT_STOP, HOT_OPEN, HOT_CHANGE, HOT_UNDO, HOT_RETRY, HOT_DELETE = 10, 11, 12, 13, 14, 15   # … the build screen's foot
STATUS_WORD = {"running": "Being written", "done": "Ready", "failed": "Didn't work", "stopped": "Stopped"}
FOOT_H = 124.0                 # the build screen's row of buttons
_eds = [0]                     # (each editor opened gets a new id)


class VibeSettings(kit.Settings):
    """Drawn on the app's page in Apps: the system's models, one ticked."""
    model: str = kit.ModelPick(heading="Default model", note="Writes a new app unless you pick another for it.")
    effort: str = kit.Choice("Thinking", ["auto", "none", "low", "medium", "high"], default="auto", names=["Auto", "Off", "Low", "Medium", "High"],
                             heading="How hard it thinks", note="More thinking is slower. Auto: low for an open model (minutes faster), a Claude model's own.")
    look: str = kit.Choice("Show it the screen", ["auto", "off"], default="auto", names=["Auto", "Off"], heading="What it sees of its app",
                           note="Auto: pictures of the app's screens go to the model with each check (left out for a model that can't see). "
                                "Off: words only. The app is checked on an empty data folder: nothing of yours is shown.")


def tokens(n: int) -> str: return "%d" % n if n < 1000 else "%.1fk" % (n / 1000) if n < 100000 else "%dk" % (n // 1000)


def setting_row(d: Draw, a: "VibeCode", y: float, hot: int, k: str, v: str, hint: str = "") -> float:
    """A row as the settings pages': a name, its value (or a grey hint), ›; the y under it."""
    d.text_box(SEMI, 10.5, MARGIN, y, 150, 76, LEFT, BLACK, k)
    d.text_box(SANS, 10, MARGIN + 150, y, DW - 2 * MARGIN - 190, 76, RIGHT, DARK if v else GRAY, a.fit_text(v or hint, SANS, 10, DW - 2 * MARGIN - 200))
    d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, 76, RIGHT, BLACK, "›")
    d.hot(hot, MARGIN - 12, y + 4, DW - 2 * MARGIN + 24, 68, 14)
    d.hline(MARGIN, DW - MARGIN, y + 76, 1.5, LIGHT)
    return y + 78


# ---- the home screen ------------------------------------------------------------------------------------------------------
class Home(kit.ListScreen):
    """"New app" on top, then the apps this one has written or changed, the newest first."""
    name = "vibecoder"
    title = "Vibe app"
    list_y = HEADER_H + 150.0
    ticks = True               # (a build waiting for Wi-Fi asks once it is up)
    app: "VibeCode"

    def tick(self) -> None: self.app.poke()

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self.app.after_frame(lambda: self.app.models(self.app.got))

    def back(self) -> None: self.app.close()
    def items(self) -> list[BuildState]: return self.app.states()
    def row_h(self, s: BuildState) -> float: return 96.0

    def draw_header(self, d: Draw) -> None:
        d.header(self.title)
        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_NEW, MARGIN, HEADER_H + 24, bw, 90, "New app", primary=True)
        d.button(HOT_STORE, MARGIN + bw + 16, HEADER_H + 24, bw, 90, "Vibe store")
        d.hline(MARGIN, DW - MARGIN, self.list_y - 6, 1.5, LIGHT)

    def draw_row(self, d: Draw, s: BuildState, y: float, h: float) -> None:
        w = DW - 2 * MARGIN
        d.text_box(BOLD, 12, MARGIN, y + 8, w - 40, 44, LEFT, BLACK, s["name"])
        d.text_box(SANS, 9.5, MARGIN, y + 50, w - 40, 36, LEFT, DARK if s["status"] in ("running", "done") else GRAY, status_line(s))
        d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, h, RIGHT, BLACK, "›")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_wrap(SANS, 11, MARGIN, self.list_y + 30, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
                    "Describe an app and the slate writes it: a model you choose writes the code, the slate checks that it starts, and "
                    "its tile appears on the home screen's second page, after Vibe app.\n\nAn app made here can be changed later the same way: open it, "
                    "tap the top-bar Genie (✦) button, then Change.\n\nThe Vibe store has finished apps to add as they are, or to add and change.")

    def on_row(self, s: BuildState) -> None: self.app.push(BuildScreen, s["id"])

    def on_button(self, id: int) -> None:
        if id == HOT_NEW: self.app.push(New)
        elif id == HOT_STORE: self.app.push(Store)


def status_line(s: BuildState) -> str:
    what = STATUS_WORD.get(s["status"], s["status"])
    if s["status"] == "running": what += " · %d step%s" % (len(s["steps"]), "" if len(s["steps"]) == 1 else "s")
    elif s["change"] and s["status"] == "done": what = "Changed"
    return "%s · %s · %s" % (what, s["model_name"] or s["model"] or "default model", time.strftime("%b %-d, %-I:%M %p", time.localtime(s["started"])))


# ---- the store: finished apps to add ------------------------------------------------------------------------------------------
class Store(kit.ListScreen):
    """The store's apps (CYBERSLATE_DIR/examples): a name and a line each; a tap opens its page."""
    name = "vibecoder_store"
    title = "Vibe store"
    app: "VibeCode"

    def items(self) -> list[builder.Example]: return builder.store()
    def row_h(self, x: builder.Example) -> float: return 104.0

    def draw_row(self, d: Draw, x: builder.Example, y: float, h: float) -> None:
        w = DW - 2 * MARGIN
        have = builder.installed(x["id"])
        d.text_box(BOLD, 12.5, MARGIN, y + 10, w - 190, 44, LEFT, BLACK, x["name"])
        d.text_box(SANS, 10, MARGIN, y + 54, w - 60, 38, LEFT, DARK, a_fit(self.app, x["what"], w - 60))
        d.text_box(SANS, 9.5, DW - MARGIN - 220, y + 12, 180, 40, RIGHT, GRAY, "Added" if have else "")
        d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, h, RIGHT, BLACK, "›")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_wrap(SANS, 11, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "The store is empty.")

    def on_row(self, x: builder.Example) -> None: self.app.push(StoreItem, x["id"])


def a_fit(a: "VibeCode", s: str, w: float) -> str: return a.fit_text(s, SANS, 10, w)


class StoreItem(kit.KitScreen):
    """One app of the store: a picture of it, what it is, who wrote it, what its code shows; Add, or Add and change
    (once it is added: Open, Change)."""
    name = "vibecoder_store_item"
    app: "VibeCode"
    app_id: str

    def __init__(self, app: "VibeCode", app_id: str = "") -> None:
        kit.KitScreen.__init__(self, app)
        self.app_id = app_id

    def example(self) -> "builder.Example | None":
        return next((x for x in builder.store() if x["id"] == self.app_id), None)

    def draw(self, d: Draw) -> None:
        x = self.example()
        d.clear(WHITE)
        d.header(x["name"] if x else "Vibe store")
        if not x:
            d.text_wrap(SANS, 11, MARGIN, HEADER_H + 30, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "The store has no such app.")
            return
        pw, ph, top = 296.0, 400.0, HEADER_H + 26
        if x["shot"]:
            d.image(x["shot"], MARGIN, top, pw, ph, 0, "")
            d.round_frame(MARGIN - 2, top - 2, pw + 4, ph + 4, 6, 2.5, BLACK)
        tx = MARGIN + (pw + 26 if x["shot"] else 0)
        tw = DW - MARGIN - tx
        y = d.text_wrap(BOLD, 13, tx, top, tw, 3, 0, LEFT, BLACK, x["what"] or x["name"]) + 14
        if x["by"]: y = d.text_wrap(SANS, 9.5, tx, y, tw, 3, 0, LEFT, GRAY, "Written by " + x["by"]) + 14
        y = d.text_wrap(SANS, 9.5, tx, y, tw, 2, 0, LEFT, GRAY, "%d lines of Python" % x["lines"]) + 22
        if x["shows"]:
            d.text_box(SEMI, 9, tx, y, tw, 30, LEFT, DARK, "ITS CODE SHOWS")
            y += 36
            for line in x["shows"][:5]:
                d.disc(tx + 6, y + 15, 3.5, DARK)
                y = d.text_wrap(SANS, 9.5, tx + 22, y, tw - 22, 3, 0, LEFT, DARK, line) + 6
        have = builder.installed(self.app_id)
        d.text_wrap(SANS, 10, MARGIN, DH - 260, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
                    "It is on your home screen's second page. Change tells a model what should be different in your copy." if have else
                    "Add puts it on your home screen's second page as it is. Add and change also asks what should be different, and a "
                    "model changes your copy.")
        bw = (DW - 2 * MARGIN - 16) / 2
        d.button(HOT_OPEN if have else HOT_ADD, MARGIN, DH - 124, bw, 90, "Open" if have else "Add", primary=True)
        d.button(HOT_CHANGE if have else HOT_ADD_CHANGE, MARGIN + bw + 16, DH - 124, bw, 90, "Change" if have else "Add and change")

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot in (HOT_ADD, HOT_ADD_CHANGE):
            if not builder.installed(self.app_id) and not a.app_free(self.app_id) and not os.path.isdir(builder.app_dir(self.app_id)):
                a.toast("Another app has that name already"); return
            builder.install(self.app_id)
            a.logm("vibecoder: %s added from the store" % self.app_id)
            if hot == HOT_ADD_CHANGE: a.push(ChangeAsk, self.app_id)
            else: a.toast("Added: it is on the home screen")
        elif hot == HOT_OPEN: a.open_app(self.app_id)
        elif hot == HOT_CHANGE: a.push(ChangeAsk, self.app_id)
        a.redraw(RD_FAST)


# ---- a new app: its name, what it does, its icon, the model ------------------------------------------------------------------
class New(kit.FormScreen):
    """The request for a new app. The title is its name, the notes what it should do; between them the icon's
    description and the model, a row each."""
    name, ed_name, retap = "vibecoder_new", "vibenew", False
    title_hint, notes_hint = "Its name", "What should the app do? Say it in your own words."
    app: "VibeCode"
    icon: str                  # how its icon should look ("": the model designs one)
    model: "str | None"        # the model's id for this build; None: not chosen here (the app's default)

    def enter(self) -> None:
        self.f, self.icon, self.model = ["", ""], "", None
        self.open_field(kit.F_TITLE, kb=True)

    def resume(self) -> None: self.open_field(self.af, kb=False)   # (back from a row's screen: the editor anew, where it was)
    def draw_header(self, d: Draw) -> None: d.header("New app", "Build", HOT_GO)
    def rows_h(self) -> float: return 2 * 78.0 + 8
    def notes_limit(self) -> float: return DH - 30

    def draw_rows(self, d: Draw, y: float) -> None:
        a = self.app
        d.hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT)
        y = setting_row(d, a, y, HOT_ICON, "Icon", self.icon, "The model designs one")
        setting_row(d, a, y, HOT_MODEL, "Model", a.model_name(self.model), "None listed yet")

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        model = a.model() if self.model is None else self.model
        if hot == HOT_ICON:
            self.take_field()
            a.push(Field, "Icon", "Say how the app's icon should look: a few words. It is one ink on a small tile, so a simple shape "
                   "reads best (\"a paint brush\", \"three overlapping circles\").", self.icon, self.set_icon)
        elif hot == HOT_MODEL:
            self.take_field()
            a.push(ModelPick, model, self.set_model)
        elif hot == HOT_GO:
            self.take_field()
            name, about = kit.one_spaced(self.f[kit.F_TITLE])[:40], self.f[kit.F_NOTES].strip()
            if not name: a.toast("Give it a name first"); return
            if len(about) < 8: a.toast("Say what it should do"); return
            why = a.start_new(name, about, self.icon, model)
            if why: a.toast(why)

    def set_icon(self, text: str) -> None: self.icon = text
    def set_model(self, model: str) -> None: self.model = model


class Field(Screen):
    """One line typed: a title, a hint, the line, Done → done(text)."""
    name = "vibecoder_field"
    app: "VibeCode"

    def __init__(self, app: "VibeCode", title: str, hint: str, text: str, done) -> None:
        Screen.__init__(self, app)
        self.title, self.hint, self.text0, self.done = title, hint, text, done

    def enter(self) -> None:
        _eds[0] += 1
        self.ed, self.app.text = "vibefield-%d" % _eds[0], self.text0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.title, "Done", HOT_GO)
        y = d.text_wrap(SANS, 10, MARGIN, HEADER_H + 24, DW - 2 * MARGIN, 0, 0, LEFT, DARK, self.hint) + 24
        h = 3 * self.app.line_h(SANS, 12)
        d.round_frame(MARGIN - 10, y - 10, DW - 2 * MARGIN + 20, h + 24, 14, 2.5, BLACK)
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, y, y + h, y + h, kb=True, text=self.text0, page_keys=0, single=1)

    def finish(self, text: str) -> None:
        self.done(" ".join(text.split())[:200])
        self.app.pop()

    def event(self, e: Ev) -> None:
        if e.type == "enter": self.finish(e.text or "")
        elif e.type == "tap" and e.hot == HOT_GO: self.finish(self.app.text or "")
        elif e.type == "tap" and e.hot == HOT_BACK: self.app.pop()


class ModelPick(kit.ListScreen):
    """The models the slate can ask; a tap chooses one for this build (the default is the app's setting)."""
    name = "vibecoder_models"
    title = "Model"
    app: "VibeCode"

    def __init__(self, app: "VibeCode", chosen: str, done) -> None:
        kit.ListScreen.__init__(self, app)
        self.chosen, self.done = chosen, done

    def items(self) -> list[Model]: return self.app.model_list
    def row_h(self, m: Model) -> float: return 84.0
    def section(self, m: Model) -> str: return "Claude" if m["provider"] == "claude" else "Your endpoint"

    def draw_row(self, d: Draw, m: Model, y: float, h: float) -> None:
        on = m["id"] == self.chosen
        if on: d.disc(MARGIN + 16, y + h / 2, 12, BLACK)
        else: d.ring(MARGIN + 16, y + h / 2, 12, 2.5, GRAY)
        d.text_box(SEMI if on else SANS, 11.5, MARGIN + 50, y, DW - 2 * MARGIN - 50, h, LEFT, BLACK, m["name"])
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.5, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        d.text_wrap(SANS, 11, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
                    "No models are listed yet. They are asked for when Wi-Fi is on: open this again in a moment.")

    def on_row(self, m: Model) -> None:
        self.done(m["id"])
        self.app.pop()


# ---- what to change in an app -----------------------------------------------------------------------------------------------
class ChangeAsk(Screen):
    """Opened on a vibe-coded app (its page in Apps › Change, or a build's Change): what to change, typed; the model."""
    name = "vibecoder_change"
    app: "VibeCode"
    app_id: str                # the app to change (its folder in vibe/)
    model: "str | None"        # the model's id for this change; None: not chosen here (the app's default)
    text0: str                 # what the editor opens with

    def __init__(self, app: "VibeCode", app_id: str = "") -> None:
        Screen.__init__(self, app)
        self.app_id = app_id

    def enter(self) -> None:
        a = self.app
        a.models(a.got)
        self.model, self.text0 = None, ""
        self.open_editor()

    def open_editor(self) -> None:
        _eds[0] += 1
        self.ed, self.app.text = "vibechange-%d" % _eds[0], self.text0

    def resume(self) -> None: self.open_editor()
    def set_model(self, model: str) -> None: self.model = model

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        name = a.app_name(self.app_id)
        if not name:
            d.header("Change an app")
            d.text_wrap(SANS, 11, MARGIN, HEADER_H + 30, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
                        "There is no app here to change. Only apps made here (the outline tiles on the home screen's second page) can be changed.")
            return
        d.header("Change " + name, "Change", HOT_GO)
        y = HEADER_H + 6
        y = setting_row(d, a, y, HOT_MODEL, "Model", a.model_name(self.model), "None listed yet") + 16
        d.editor(self.ed, MARGIN, DW - 2 * MARGIN, 12, y, DH - 30, slate.KB_TOP - 10, kb=True, text=self.text0)
        with d.when("empty"): d.text(SANS, 12, MARGIN, y, GRAY, "What should change? Say it in your own words.")

    def event(self, e: Ev) -> None:
        a = self.app
        if e.type != "tap": return
        if e.hot == HOT_BACK: a.pop()
        elif e.hot == HOT_MODEL:
            self.text0 = a.text or ""
            a.push(ModelPick, a.model() if self.model is None else self.model, self.set_model)
        elif e.hot == HOT_GO:
            what = (a.text or "").strip()
            if len(what) < 4: a.toast("Say what should change"); return
            self.text0 = what
            why = a.start_change(self.app_id, what, a.model() if self.model is None else self.model)
            if why: a.toast(why)


# ---- one app's writing, as it goes --------------------------------------------------------------------------------------------
class BuildScreen(kit.ListScreen):
    """A build: how it stands at the top (when it is over: the model's last words, or why it failed), its steps (the
    newest at the foot, in view), buttons for what can be done now."""
    name = "vibecoder_build"
    ticks = True               # (a build waiting for Wi-Fi asks once it is up)
    TOP = HEADER_H + 118.0     # where the status lines end
    NOTE_LINES = 6             # the note's lines shown at most
    list_y = TOP + 14
    head_h = 0.0
    row_hot = False
    app: "VibeCode"
    app_id: str

    def __init__(self, app: "VibeCode", app_id: str = "") -> None:
        kit.ListScreen.__init__(self, app)
        self.app_id = app_id

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        self.seen = -1

    def tick(self) -> None: self.app.poke()
    def state(self) -> "BuildState | None": return self.app.builds.get(self.app_id)
    def header_title(self) -> str: return (self.state() or {}).get("name") or "App"
    dock = False   # (a foot of its own where the dock would be)
    def view_bottom(self) -> float: return DH - FOOT_H - 8
    def items(self) -> list: return list((self.state() or {}).get("steps", []))
    def same(self, item, shown) -> bool: return item == shown

    def measure(self, items: list) -> None:
        a = self.app
        self.lines = dict(zip((id(s) for s in items), a.text_lines_many([(SANS, 10, DW - 2 * MARGIN - 44, s["text"]) for s in items])))

    def row_h(self, s) -> float: return min(self.lines.get(id(s), 1), 4) * self.app.line_h(SANS, 10) + 14

    def draw_row(self, d: Draw, s, y: float, h: float) -> None:
        k = s["kind"]
        if k == "error": d.text_box(BOLD, 10, MARGIN, y + 4, 30, 30, LEFT, BLACK, "!")
        elif k == "say": d.text_box(SANS, 10, MARGIN, y + 4, 30, 30, LEFT, GRAY, "“")
        elif k == "check": d.ring(MARGIN + 9, y + 20, 7, 2.5, BLACK)
        else: d.disc(MARGIN + 9, y + 20, 4, GRAY if k == "tool" else BLACK)
        d.text_wrap(SANS, 10, MARGIN + 44, y + 4, DW - 2 * MARGIN - 44, 4, 0, LEFT, DARK if k in ("tool", "say") else BLACK, s["text"])

    def draw_header(self, d: Draw) -> None:
        a, s = self.app, self.state()
        d.header(self.header_title())
        if not s:
            d.text_wrap(SANS, 11, MARGIN, HEADER_H + 30, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
                        "Nothing is known here about how this app was written." if a.app_name(self.app_id) else "There is no such app.")
            return
        w = DW - 2 * MARGIN
        what = STATUS_WORD.get(s["status"], s["status"]) + ("…" if s["status"] == "running" else "")
        if s["change"] and s["status"] == "done": what = "Changed"
        d.text_box(BOLD, 14, MARGIN, HEADER_H + 14, w, 52, LEFT, BLACK, what)
        secs = (s["ended"] or int(time.time())) - s["started"]
        d.text_box(SANS, 9.5, MARGIN, HEADER_H + 66, w, 34, LEFT, DARK, "%s · %s · %s in, %s out" % (
            s["model_name"] or s["model"] or "default model", builder.took(secs), tokens(s["tokens_in"]), tokens(s["tokens_out"])))
        if self.note(): d.text_wrap(SANS, 10.5, MARGIN, self.TOP, w, self.NOTE_LINES, 0, LEFT, BLACK, self.note())
        d.hline(MARGIN, DW - MARGIN, self.list_y - 8, 1.5, LIGHT)

    def note(self) -> str:
        s = self.state()
        return s["note"] if s and s["status"] != "running" else ""

    def place(self) -> None:
        """Where the steps begin: under the status lines, and under the note when there is one."""
        a, n = self.app, self.note()
        lines = min(a.text_lines(SANS, 10.5, DW - 2 * MARGIN, n), self.NOTE_LINES) if n else 0
        self.list_y = self.TOP + lines * a.line_h(SANS, 10.5) + (26 if n else 14)

    def foot(self) -> list[tuple[int, str, bool]]:
        """The buttons now: [(touch id, label, primary)]."""
        a, s = self.app, self.state()
        if not s: return []
        if s["status"] == "running": return [(HOT_STOP, "Stop", False)]
        made = os.path.isfile(os.path.join(builder.app_dir(s["id"]), "main.py"))
        undo = [(HOT_UNDO, "Put it back", False)] if s["change"] and os.path.isdir(os.path.join(a.data, "builds", s["id"], "before-%d" % s["n"])) else []
        if s["status"] == "done": return [(HOT_OPEN, "Open", True), (HOT_CHANGE, "Change", False)] + undo
        if made: return [(HOT_RETRY, "Try again", True)] + (undo or [(HOT_OPEN, "Open", False)])
        return [(HOT_RETRY, "Try again", True), (HOT_DELETE, "Delete", False)]

    def draw(self, d: Draw) -> None:
        s = self.state()
        n = len(s["steps"]) if s else 0
        if s and n != self.seen:   # (a new step: the last one into view)
            self.seen = n
            its = self.items()
            if its: self.show(its[-1])
        self.place()
        kit.ListScreen.draw(self, d)

    def draw_over(self, d: Draw) -> None:
        bs = self.foot()
        if not bs: return
        d.fill_rect(0, DH - FOOT_H - 8, DW, FOOT_H + 8, WHITE)
        d.hline(MARGIN, DW - MARGIN, DH - FOOT_H - 8, 1.5, LIGHT)
        gap = 16.0
        bw = (DW - 2 * MARGIN - gap * (len(bs) - 1)) / len(bs)
        for i, (hot, label, primary) in enumerate(bs):
            d.button(hot, MARGIN + i * (bw + gap), DH - FOOT_H + 10, bw, 90, label, primary)

    def _do_delete(self) -> None:
        a, s = self.app, self.state()
        if not s: return
        Build(a, s).delete_app()
        a.builds.pop(s["id"], None)
        a.pop()

    def tap(self, hot: int, e: Ev) -> None:
        a, s = self.app, self.state()
        if not s: return
        if hot == HOT_STOP and a.live and a.live.s is s: a.live.stop()
        elif hot == HOT_OPEN: a.open_app(s["id"])
        elif hot == HOT_CHANGE: a.push(ChangeAsk, s["id"])
        elif hot == HOT_UNDO:
            Build(a, s).undo()
            a.toast("Put back as it was")
        elif hot == HOT_RETRY:
            why = a.start_change(s["id"], s["request"], s["model"]) if s["change"] else a.start_new(s["name"], s["request"], s["icon"], s["model"], again=s["id"])
            if why: a.toast(why)
        elif hot == HOT_DELETE:
            kit.Confirm.ask(a, e, "Delete this app?", "Its files and build log are removed.", self._do_delete)
            return
        a.redraw(RD_FAST)


# ---- the app ---------------------------------------------------------------------------------------------------------------------
class VibeCode(kit.App):
    id = "vibecoder"
    home = Home
    links = {"change": ChangeAsk, "build": BuildScreen, "store": Store, "item": StoreItem}   # vibecoder:change:ID (an app's page in Apps › Change), :build:ID (a waiting tile), :store, :item:ID
    settings = VibeSettings        # app.settings.model: the chosen model's id ("": none chosen: the endpoint's default)
    model_list: list[Model]        # the models the system lists (app.models()), as last asked
    builds: dict[str, BuildState]  # each app's last build, by the app's id
    live: "Build | None"           # the build running now (one at a time)

    def setup(self) -> None:
        self.model_list, self.builds, self.live = [], {}, None
        for s in reversed(builder.load_states(self.data)): self.builds[s["id"]] = s
        for s in self.builds.values():   # (a build cut short: its app, if it has code, is no longer "being written")
            mark = os.path.join(builder.app_dir(s["id"]), ".building")
            if os.path.isfile(os.path.join(builder.app_dir(s["id"]), "main.py")) and os.path.exists(mark):
                try: os.unlink(mark)
                except OSError: pass

    def states(self) -> list[BuildState]:
        return sorted(self.builds.values(), key=lambda s: -s["started"])

    # ---- models ----
    def got(self, ms: list[Model]) -> None:
        self.model_list = ms
        if self.visible and self.stack: self.redraw(RD_FAST)

    def model(self) -> str:
        """The id of the model that writes apps: the one chosen in its settings (must be a Studio model; any saved
        Claude model id is ignored), else "default" (the Studio's own) or the Studio's first listed. Claude is used
        only when picked explicitly for a single build via its Model row."""
        ids = [m["id"] for m in self.model_list if m["provider"] != "claude"]
        chosen = "" if self.settings.model.startswith("claude-") else self.settings.model
        if not ids: return chosen or "default"
        return chosen if chosen in ids else "default" if "default" in ids else ids[0]

    def effort(self, model: str) -> "str | None":
        """The thinking effort a build asks MODEL for (agentkit.run_turn's `effort`); None: the model's own."""
        e = self.settings.effort
        if e != "auto": return e
        m = next((m for m in self.model_list if m["id"] == model), None)
        return "low" if m and m["provider"] == "endpoint" and "low" in (m["efforts"] or []) else None

    def looks(self) -> bool:
        """The setting "Show it the screen": a check's pictures go to the model."""
        return self.settings.look != "off"

    def model_name(self, model: "str | None" = None) -> str:
        model = self.model() if model is None else model
        return next((m["name"] for m in self.model_list if m["id"] == model), model)

    # ---- apps ----
    def app_name(self, app_id: str) -> str:
        """A vibe-coded app's name (its app.json's; its folder's name without one); "": no such app."""
        d = builder.app_dir(app_id)
        if not app_id or not os.path.isfile(os.path.join(d, "main.py")): return ""
        try:
            with open(os.path.join(d, "app.json"), encoding="utf-8") as f: return str(json.load(f).get("name") or app_id.capitalize())
        except (OSError, ValueError, AttributeError): return app_id.capitalize()

    def new_id(self, name: str) -> str:
        """An id for a new app called NAME that nothing on the slate has; "": none could be made."""
        base = builder.slug(name)
        if not base: return ""
        for k in range(1, 10):
            i = base if k == 1 else "%s-%d" % (base[:22], k)
            if not os.path.exists(builder.app_dir(i)) and self.app_free(i): return i
        return ""

    # ---- builds ----
    def busy_with(self) -> str:
        return "One at a time: %s is being written" % self.live.s["name"] if self.live and self.live.running() else ""

    def start_new(self, name: str, request: str, icon: str, model: str, again: str = "") -> str:
        """A new app asked for: its build started and shown. "" or why not (a sentence for a toast). AGAIN: the id of
        one that was started before and has no code yet (Try again)."""
        why = self.busy_with()
        if why: return why
        app_id = again or self.new_id(name)
        if not app_id: return "That name can't be used: try another"
        n = self.builds[app_id]["n"] + 1 if app_id in self.builds else 1
        self.begin(builder.new_state(app_id, name, request, icon, False, model, self.model_name(model), n))
        return ""

    def start_change(self, app_id: str, request: str, model: str) -> str:
        why = self.busy_with()
        if why: return why
        name = self.app_name(app_id)
        if not name: return "There is no such app to change"
        n = self.builds[app_id]["n"] + 1 if app_id in self.builds else 1
        self.begin(builder.new_state(app_id, name, request, "", True, model, self.model_name(model), n))
        return ""

    def begin(self, s: BuildState) -> None:
        self.builds[s["id"]] = s
        self.live = Build(self, s)
        self.wifi_do("auto_on")
        self.live.start()
        while len(self.stack) > 1: self.stack.pop().leave()   # (the forms closed: Home, then the build)
        self.push(BuildScreen, s["id"])

    def poke(self) -> None:
        """About once a second while one of the app's screens shows: a build that waits for Wi-Fi."""
        if self.live and self.live.waiting: self.live.wait_for_wifi()

    def build_changed(self, b: Build) -> None:
        t = self.top()
        if self.visible and t and (isinstance(t, Home) or (isinstance(t, BuildScreen) and t.app_id == b.s["id"])): self.redraw(RD_FAST)

    def build_over(self, b: Build) -> None:
        t = self.top()
        if self.visible and not (isinstance(t, BuildScreen) and t.app_id == b.s["id"]):   # (its own screen says so already; a toast there would take the next tap)
            self.toast("%s is ready" % b.s["name"] if b.s["status"] == "done" else "%s: %s" % (b.s["name"], STATUS_WORD.get(b.s["status"], "")))
        self.build_changed(b)


app = VibeCode()
