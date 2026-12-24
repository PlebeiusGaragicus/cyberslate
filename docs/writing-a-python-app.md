# Writing an app in Python

A Python app is a folder with a `main.py`: no C, no build. `cyberslate` (on the Mac `cyberslate-host`) runs it as a
process of its own and draws what it sends, with the same toolkit, screens and rules as a C app
(`docs/writing-an-app.md`).

**The docstrings are the reference.** Every call's units, arguments and answers are in the SDK's source; this page
says how the pieces fit and points there. The Vibe app's agent reads the same docstrings (as `/docs/slate.md`,
`/docs/kit.md`, made from the source by `pyapps/vibecoder/tools.py`'s `api_doc`), so a new SDK call isn't done until
its docstring lets someone who can't see the code use it.

| Module | What |
|---|---|
| `py/slate.py` | `App`: screens, redraw, measures, settings, sync, timers |
| `py/slate_draw.py` | `Screen`, `Ev`, `Draw` (every drawing call), `Response`, `WebSocket` |
| `py/slate_net.py` | the web, WebSockets, the AI (`llm`, `llm_turn`, `models`), secrets, inbox, `app_check` |
| `py/slate_audio.py` | recording, playing, speaking, notes, calls, handing things to other apps |
| `py/slate_types.py` | the constants (`DW`, `DH`, `MARGIN`, fonts, greys, `HOT_BACK`, `RD_*`) and the TypedDicts |
| `py/kit.py` (`kit_screens.py`, `kit_settings.py`, `kit_audio.py`, `kit_reader.py`) | typed bases: an app, lists, forms, sheets, a delete's card, declared settings, players, calls |
| `py/agentkit.py` | a chat with a model: the conversation file, the tool loop, skills, `web_tools` |
| `py/web.py` | search, a page as text, a picture kept safely, for anything a model or a page chose |
| `py/sessionkit.py`, `py/views.py`, `py/study.py`, `py/voiceover.py` | a whole spoken-or-typed session; charts and tables a model writes; practice apps; narration |
| `py/run.py`, `py/zygote.py` | how an app is started: cold, or forked from the warm Python |
| `src/runtime/pyapp*.c` | the shell's side: the folders found, the process, the frames, the jobs, the versions |

## Where apps live

| Folder | What |
|---|---|
| `pyapps/ID/` | core apps (Calendar, Journal, Photos, Debate, the Vibe app…): changed only by a deploy |
| `vibe/ID/` | vibe-coded apps (Quizme, Eyeball, Block Clock, what the Vibe app's agent makes): may be changed on the slate |
| `examples/ID/` | the Vibe store: finished apps as a model wrote them, each with `by` and `shows` in its `app.json` and a `shot.png` |

On the slate both app folders are under `CYBERSLATE_DIR` (`/opt/cyberslate`); an app's data is
`CYBERSLATE_HOME/ID/` (`/mnt/onboard/cyberslate/ID/`). ID is the folder's name: a lowercase letter, then lowercase
letters, digits, `-` or `_`, 31 at most. Of one id in both folders the core app stands.

Anything that holds keys or money is core. Apps' first page is the core apps, ending with Settings; the next page
starts with the Vibe app, then the vibe-coded apps (outline tiles).

A new folder is in Apps the next time Apps comes to the front. `tools/deploy.sh` sends every app's `.py` files and
`app.json`; it never deletes a `vibe/ID/` on the slate or overwrites a shipped file changed there.

## `app.json`

Optional: without it the app is named after its folder.

```json
{"name": "Moon", "what": "Tonight's phase", "after": "calendar", "net": 1,
 "icon": [["disc", 0, 0, 36, 1], ["disc", 14, -6, 30, 0]]}
```

| Key | What |
|---|---|
| `name` | under its tile; without it, the folder's name capitalised |
| `what` | the line on its page of settings (the header's ✦) |
| `after` | the id of the app its tile follows, of its own kind (core or vibe-coded); otherwise the last of its kind |
| `icon` | a system glyph by name, `"icon.svg"` in its folder, or shapes in a 100-wide box centred on (0, 0); without it, its first letter. How: `pyapps/vibecoder/skills/icon/SKILL.md` |
| `net` | `1`: opening it turns Wi-Fi on |
| `switches` | on/off rows on its page in Apps: `[{"key", "name", "sub", "on"}]`, read with `app.setting(key, default)`; turning one runs its sync |
| `settings` | the name of its own Settings screen (`goto_NAME`), for settings that are more than declared rows (below) |
| `tile` | `0`: no tile; opened by name only |
| `online` | `1`: its sync runs each time Wi-Fi comes up |
| `core` | `1`: its sync is part of the core sync, the one the system runs by itself (Calendar's, Journal's); the others sync when they are opened, and all of them at the control center's Sync |
| `util` | core only: `1` its tile is in the Settings folder, `2` in the Beta folder |
| `last`, `builder` | core only, the Vibe app's: first tile of the vibe-coded page; may write `vibe/` and ask `app_check`, `open_app` |
| `by`, `shows` | a store app's author and what it demonstrates |

Which system keys an app may use is not the manifest's to say: that is a grant (below). `tests/manifest-test.py`
checks the reading of it.

## A minimal app

```python
import slate
from slate import *

class Tally(Screen):
    name = "tally"
    def enter(self): self.n = 0
    def draw(self, d):
        d.clear(WHITE)
        d.header("Tally")
        d.text_box(SEMI, 40, MARGIN, 300, DW - 2 * MARGIN, 120, CENTRE, BLACK, str(self.n))
        d.button(1, MARGIN, 600, DW - 2 * MARGIN, 84, "Add one", 1)
    def event(self, e):
        if e.type != "tap": return
        if e.hot == HOT_BACK: self.app.pop()     # the first screen's Back closes the app
        elif e.hot == 1: self.n += 1; self.app.redraw(RD_FAST)

app = slate.App("tally", Tally)
```

Most apps start from `kit.App` instead, which says what the app is as attributes:

```python
import kit

class Tally(kit.App):
    id = "tally"
    home = TallyScreen                    # its first screen
    settings = TallySettings              # declared settings (below)
    links = {"history": History}          # screens that open by name: `cyberslate tally:history`, `shot tally+history`
    def setup(self): ...                  # once, with self.data and self.settings ready

app = Tally()
```

`vibe/eyeball/main.py` (a drag) and `vibe/quizme/main.py` (lists, typing, the AI) are whole apps to read;
`examples/hangman/main.py` is a small one; `pyapps/calendar/` is the largest.

## Screens, events, drawing

- **Coordinates** are design units: the screen is `DW` × `DH` (1024 × 758, landscape), whatever the panel.
- **A screen** (`slate.Screen`): `enter`, `draw(d)`, `event(e)`, `resume` (the screen above it closed), `leave`, and
  `tick` about once a second if `ticks = True`. `moves = True` adds `down`/`move`/`up` (a drag, drawn
  `with d.layer():` and redrawn by `app.layer`); `fingers = True` adds each finger's events; `sync_arrows = True` puts
  the app's sync in the header.
- **`draw(d)` draws everything from state and changes nothing.** A change of state is followed by
  `app.redraw(RD_FAST)` (`RD_FULL`, `RD_FLASH` for a clean page; `RD_QUIET` plus `app.update(...)` for a partial
  refresh).
- **Events** (`e`): `type` (`tap`, `swipe`, `hold`, `key`, `type`, `kb`, and the answers of async calls), `hot` (the
  touch area's id), `x`, `y`, `dir`, `key`; with an editor showing, `text` and `kb` too.
- **The app**: `push(Cls, *args)`, `pop()`, `replace_top(Cls)`, `close()`, `toast(msg)`, `after(seconds, fn)`,
  `after_frame(fn)`. `app.data` is the app's data folder; `app.folder` its code (read-only); `app.preview` is True for
  screenshots and checks, so keep those runs deterministic.
- **Text**: `d.text_box` for a label in a box (no round trip); `d.text_wrap` and `d.text` return the y below or the x
  after, measured by the shell's fonts, so a layout comes out as a C one would. Measure a whole layout at once
  (`app.text_lines_many`, `text_w_many`, `fit_text_many`, or `kit.ListScreen.measure`). `d.rich` draws Markdown
  someone else wrote.
- **Typing**: `d.editor(id, x, w, pt, y, bottom, bottom_kb, …)`; typing stays in the shell and never round-trips.
- **Pictures**: `d.image(path, …)`; the shell decodes, scales and keeps them. `app.preload` decodes ahead.
- **Lists that scroll**: `d.scroll(...)` and `with d.row(y, h):`, or `kit.ListScreen`.
- **The front buttons**: a press is the key `pageup` (left) or `pagedown` (right); held, they are the system's (a
  voice memo, the control center). A screen that uses them says so by drawing the dock at its foot, last. For
  pages it is `d.dock_pages(page, pages)`: small marks in the lowest 44 units, which answer no finger.
  `kit.ListScreen` draws them itself (`dock = False` for a list with a foot of its own; `dock_hold = "+ New"` where
  the hold makes something of the app's), and so does `d.pager` at the foot. For something that plays it is
  `d.dock_player(...)` (`kit.Player(docked=True)` with `player.dock(d)` and `player.key(e)`), or `d.dock(left, right)`
  place by place: the whole dock, in the lowest 86 units, where a place may name a key of the screen's own
  (`"dock_share"`: the right button held) and a finger on a place sends what the button would. `docs/device-contract.md`, "The front buttons".
- **Deep links**: `cyberslate APP:NAME:ARG…` opens `goto_NAME(app, ARG…)` (or the screen `links` names).
- **Never block.** No `time.sleep`, no network or `subprocess` wait in a handler: everything slow (`app.https`,
  `app.llm`, `app.record`…) returns at once and calls back on the app's loop. A Back unanswered for 3 s stops the app;
  before that, faulthandler writes where every thread was into its log.

## Bases (`kit`)

Start from a base when the app has a usual shape; each base's docstring says what to set and what to override.

| Base | For | Used in |
|---|---|---|
| `kit.App` | the app: `id`, `home`, `sleep`, `sync`, `inbox`, `settings`, `links` | most apps |
| `kit.ListScreen` | rows under headings, scrolled | Journal, Calendar's to-dos |
| `kit.FormScreen` | a title, rows, notes: one editor that moves between them | Calendar's to-do and event |
| `kit.SheetScreen` | a card over what was in front, blurred behind | Journal's recording sheet |
| `kit.Confirm`, `kit.trash_button` | a delete: a small bin, then a card that asks | Journal |
| `kit.Player`, `kit.CallScreen` | a recording's player; a voice call as a screen | Journal; Debate |
| `kit.KitScreen` | what they share: `back()`, `tap(hot, e)`, `other(e)` | |
| `study.*` | practice apps: skills, problems, worked solutions, lessons | Math, Logic |

A screen that is none of these (a month grid, a game) is a plain `slate.Screen`.

## Settings, declared

```python
class BitcoinSettings(kit.Settings):
    years: int = kit.Choice("Years of price shown", [1, 2, 3, 4], default=4, heading="Price chart")
    sound: bool = kit.Switch("Tick at each block", default=False)
    model: str = kit.ModelPick(heading="Model")
    api: str = kit.Value("https://mempool.space/api")             # kept, no row
    def changed(self, key: str, value) -> None: ...                # optional: changed while the app runs
```

The system draws them as rows on the app's page of settings (the header's ✦); `self.app.settings.years` is an int in
every screen. Also `kit.Number`, `kit.Date`, `kit.Text`, `kit.VoicePick` (`py/kit_settings.py`; `tests/setting-kinds-test.py`).
They are kept in `app.data/settings.conf`. Examples: `vibe/blockclock`, `vibe/quizme`. An app whose settings are more
than rows (Calendar's list of calendars) draws its own screen, named by the manifest's `settings`.

## The rules

- **No single-tap delete.** A small bin off to the side (`kit.trash_button`) whose tap opens a card that asks
  (`kit.Confirm.ask(app, e, "Delete this entry?", note, on_yes)`), never a second tap on the same button.
- **Leaving an audio app stops it.** The shell stops playback when the app is left for Apps (`play(keep=True)` is
  ignored); save the position in the screen's `leave` so the next open resumes there.
- **A press highlights the button's own shape**: `d.button`, or `d.hot`/`d.hot_shape` with the drawn rectangle and
  radius.
- **Typed SDK.** Annotate what crosses the SDK; what is more than a number or a text is a TypedDict in
  `slate_types.py` (`Model`, `Message`, `ToolSpec`, `TurnRequest`, `LocalSendResult`…). Declare the app's own state
  on its class (`models: list[Model]`): whoever reads the app next, a person or a model, starts there.
- **Don't take an SDK method's name** (`run`, `push`, `pop`, `close`, `redraw`, `models`…): `kit.App` refuses such a
  class as it is defined. The methods meant to be replaced are `setup`, `goto`, `started`, `setting_changed`,
  `sleep_sync`, `sync`, `inbox` (`kit.App.OVERRIDES`).
- **The web.** `app.https(url, done, …)` (there is no `ssl` module). An address a model or a page chose is fetched
  with `app.https(public=True)`: https only, public internet only at every redirect. `web.search`, `web.read`,
  `web.keep` and `agentkit.web_tools` do that for you, and are for pictures and data, never code. Without `public`,
  `app.https` may reach the home network (an address the app's own code chose). `app.websocket` for live services.
- **Keys are the system's.** An app never reads a key. The system grants one in the secrets folder's `grants/ID`
  (`keys=FILE:NAME…`, `host=…`), and `app.https(…, auth="keys")` has the shell add it, only to the granted hosts.
  The search key (`search.env`) is used by `app.https(auth="search")`; no app reads it. Logins and secret addresses:
  `app.secret_set`, `app.secret_url_set` (`py/slate_net.py`).
- **Everything the app keeps is in `app.data`.** It is the only place the app can write; there is no shared config.
- **`log()` what the app does.** It goes to `CYBERSLATE_HOME/logs/pyapp-ID.txt`.

## What an app can reach

On the slate each app runs in a mount namespace of its own as a uid of its own (`src/toolkit/jail.h`): its data
folder (read-write), its code, the SDK and Python (read-only), `/lib`, a few `/dev` nodes and an empty 2 MB `/tmp`.
Nothing else exists for it: no other app's data, no keys, no `/proc`, `/etc` or `/bin`. Another app's data folder
appears, read-only, only with a grant (`reads=ID2`). Paths an app hands the shell (a save file, a stream, a picture)
are opened beneath its data folder with no symlink followed. Its sockets are its own, but `app.https` and
`app.websocket` are the supported way out. Not walled: disk space, CPU, the network.

On the Mac there are no namespaces: the path rules are the same, the walls aren't there. `tests/jail-test.py`.

## Bigger pieces

Each is described in its module's docstrings; read an app that uses it.

- **The AI.** `app.llm(system, user, done)` is one question, one answer. A chat (streamed, with tools, kept in a file)
  is `agentkit.Conversation` + `agentkit.run_turn` on `app.llm_turn`; the same messages for every model, append-only
  (no edits to old messages; what changes each turn goes in the new user message). A tool that waits returns
  `agentkit.Later`. Examples: `pyapps/vibecoder/builder.py`, `tests/llmturn-test.py`.
- **A session with a model** (transcript, headset, kept sessions, approval cards for tools that change the user's
  data): `sessionkit.SessionApp` + `SessionScreen`. `pyapps/blankslate/main.py` is the whole of one,
  `pyapps/assistant/` one with tools of its own. Charts and tables in an answer: `views.py`.
- **A voice call** with Claude: `app.call` / `kit.CallScreen` (`pyapps/debate/`, `tests/call-test.py`). With one of
  the Studio's voices: `app.talk` (`pyapps/talk/`, `tests/talk-test.py`).
- **Sound**: `app.record`, `app.play`, `app.speak`, `app.transcribe`, notes (`app.note_on`, `app.loop`). The
  slate's audio is the Bluetooth headset's. One recording at a time on the whole slate. Journal's voice entries are
  the example; `docs/audio-io.md` says how it is done.
- **The app's own sync**: `sync=fn` (`fn(app, done)`), run by `app.run_sync()`, at the sleep's wakes and from Sync.
  Calendar's is the example.
- **Its inbox**: what the system or another app hands it arrives as JSON in `data/inbox/` (`inbox=fn`,
  `app.inbox_items()`); `app.hand(to, item, open)` hands one on. No app reads another's files.
- **A sleep face**: `sleep=Face` (a Screen drawn once from what is on disk, no fetch) and `sleep_sync` for its data.
  `vibe/blockclock/main.py`; `tests/sleepface-test.py`.
- **Files from a phone**: `app.localsend(kinds=[…])`; in a check, sample files arrive at once.
- **Pickers and overlays**: `app.datepick`, `app.timepick`, `d.backdrop()` / `app.backdrop()` for a card over a
  screen.

## Keeping startup fast

The first frame should come within about 100 ms from the warm Python.

1. **Top-level imports from the warm set only.** `py/zygote.py` preloads `slate`, `kit`, `agentkit`, `run` and
   `json math random re struct time traceback datetime textwrap select typing`. Import everything else (`shutil`,
   `urllib.parse`, `hashlib`, `subprocess`, `web`, `scene`, `voiceover`, secondary screens) where it is used.
2. **Draw what is on disk first**, then start network work, `app.models()` or scans from `app.after_frame(fn)`, never
   in `setup()` or `enter()`.
3. **Cache directory scans** in a dotfile index in `app.data/`, checked per entry by size and mtime.
4. **Batch measures** and skip a redraw (or a file rewrite) when a sync changed nothing.

Per-pixel work doesn't belong in Python: send shapes. One op line is limited to `slate.LINE_MAX`.

## Crashes and versions

- Everything the app prints, every traceback and every shell line about it (started, first frame in N ms, crashed)
  is in `CYBERSLATE_HOME/logs/pyapp-ID.txt`. `CYBERSLATE_PY_TRACE=1` adds each event and frame.
- A version (the fingerprint of its folder) that has drawn and run 20 s, or closed cleanly, is copied to
  `CYBERSLATE_HOME/pyapps/ID.good`. A new version that crashes while a different good copy exists is marked
  (`ID.bad`) and the good copy runs, with a toast, until the folder changes again. With no good copy the error
  screen shows the error, the file and line, and **Open it again**.
- `tests/pyapp-test.py` checks these nets.

## Run, shoot and check on the Mac

The host build runs the same Python. From `cyberslate/`:

```sh
tools/build.sh --host .build/cyberslate             # cyberslate-host
tools/shots.sh .build/shots ID ID+SCREEN            # .build/shots/ID.png, ID-SCREEN.png
python3 -I tests/drive.py ID tap 512 600 shot /tmp/x.png   # driven by taps
```

`tools/shots.sh` sets up what `.build/cyberslate/cyberslate-host shot ID[+SCREEN…] OUT.png` needs (a symlinked
`CYBERSLATE_DIR`, a fresh home from `tools/shots-seed`, a fixed clock, stand-in daemons) and draws through the real
protocol. `SCREEN` is a `links` name or a `goto_NAME`. Look at every screen you changed. Add the app's screens to
`LIST` in `tools/shots.sh` so `tools/check.sh` compares them against the blessed base.

An app's own test is `tests/ID-test.py`, built on `tests/drive.py`'s `Slate` (`tests/example-test.py` is the
pattern); `tools/check.sh` runs every `tests/*-test.py`. Before a commit: `tools/check.sh` (`--bless` once the
screens are right).

### `cyberslate app-check ID`

`cyberslate app-check ID [--png DIR] [X,Y …]` (on the Mac `cyberslate-host app-check`, with `CYBERSLATE_DIR` and
`CYBERSLATE_HOME` set) starts the app's newest version once with no screen, as opening it would; taps it at each X,Y
in design units; starts it as its sleep face if it offers one; and prints one line of JSON (`CheckResult` in
`py/slate_types.py`):

    {"ok":1,"ms":46,"ops":4,"kinds":"clear 1, header 1, text_box 1, button 1","texts":["Tally","0","Add one"],
     "cut":[],"tones":{"black":4,"white":96},"png":"first.png","taps":[…],"sleep":{…}}
    {"ok":0,"error":"NameError: name 'TITLE' is not defined","where":"File \"…/main.py\", line 17, in draw","log":"…"}

`cut` lists text that doesn't fit where it was put; `tones` is the share of each grey; a tap answers with its frame,
`"same":1`, `"closed":1` or an error. **A checked app never sees the user's data**: its data folder is
`CYBERSLATE_HOME/.check/ID`, emptied before each check, so its taps can press Reset or Delete safely. Nothing besides
drawing is done (no Wi-Fi, no request, no sound) and nothing is marked good or bad. Anything that runs an app for a
model uses it: the Vibe app's agent calls it as its `check` tool (`app.app_check`). `tests/vibecoder-test.py`.

## On the slate

`tools/deploy.sh` sends the app's files; the next open runs them, no restart. Its log is
`/mnt/onboard/cyberslate/logs/pyapp-ID.txt`, read over `tools/kssh`.

After changing the SDK's docstrings, a skill (`pyapps/vibecoder/skills/NAME/SKILL.md`) or
`pyapps/vibecoder/prompt.md`, run a real model through the Vibe app (`tools/vibe-try.py`) and read what it got wrong.
