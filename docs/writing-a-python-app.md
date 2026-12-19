# Writing an app in Python

Quizme (`cyberslate/pyapps/quizme/main.py`, screens, the editor, the AI) and Eyeball
(`cyberslate/pyapps/eyeball/main.py`, a drag) are good starting examples.
The C contract (`docs/writing-an-app.md`) applies here too: the same screens, rules, and drawing calls,
written in Python.

## The pieces

| Where | What |
|---|---|
| `cyberslate/pyapps/ID/main.py` | The app: `app = slate.App("ID", FirstScreen)`, its screens and its data. More `.py` files in the folder are fine (`import` them). |
| `cyberslate/py/slate.py` | The SDK: `App`, `Screen`, `Draw`, `Ev`, `log`, `pager_event` and the toolkit's constants (fonts, greys, `DW`, `MARGIN`, `HOT_BACK`…). |
| `cyberslate/py/run.py` | How the app is started: it imports `main`, then runs `app.run()`. A load error is reported whole. |
| `cyberslate/py/zygote.py` | The warm Python: imports the SDK and the usual standard library once; each app opened is a fork of it that runs `run.run_app`. |
| `cyberslate/pyapps/ID/app.json` | What Apps shows of it (below, "The manifest"). Optional: without it the app is named after its folder. |
| `cyberslate/pyapps/calendar/` | The biggest one: Calendar, the To-do and Today (ten files; feeds, a sync, an editor, a sleep face, settings with secrets). |
| `src/runtime/pyapp.c` | rossini's side: the folders found, the process, the frames, the questions, the AI, the versions, the error screen. Nothing in it names an app. |

**A new app is a folder: no C, no build.** Put `cyberslate/pyapps/ID/` (a `main.py`, an `app.json`) on the Kindle
(`tools/deploy.sh` sends every app's `.py` files and `app.json`; or copy the folder to
`/mnt/us/cyberslate/pyapps/`), and it is in Apps the next time Apps comes to the front. ID is the folder's name: a
lowercase letter, then lowercase letters, digits, `-` or `_`, 31 at most. `rossini ID` and `rossini shot ID out.png`
open it by name. 32 Python apps at most.

## Two folders: core and vibe-coded

`cyberslate/pyapps/ID/` holds the core Python apps (Calendar, Journal, Photos, Debate, Vibe code): changed only by a deploy.
`cyberslate/vibe/ID/` holds the vibe-coded ones (Quizme, Eyeball, Bitcoin, and what the slate's agent makes):
the ones that may be changed on the slate. Everything below is the same for both. Of one id in both folders the core app stands. On Apps the core apps are the first page (ending with
the Experiments folder, then Settings); the next page starts with the Vibe code app and the vibe-coded apps follow it (outline tiles), never on the first page. An `"after"` works within a
kind: a vibe-coded app that names a core one is the last of the vibe-coded.

**The docstrings are the reference.** `slate.Draw`, `Screen`, `Ev`, the app's core calls
and kit's `KitScreen`, `ListScreen`, `TwoTap`, `Settings` say what each call does, its units and what it returns; the
Vibe code app's agent reads them as `/docs/slate.md` and `/docs/kit.md`, made from the source when asked
(`cyberslate/pyapps/vibecoder/tools.py`, `api_doc`), so they are never out of date. A new SDK call isn't done until its
docstring would let someone who can't see the code use it.

**An app's own method must not take an SDK method's name** (`run`, `push`, `pop`, `close`, `redraw`, `top`, `models`…):
`kit.App` refuses the class by name as it is defined (`__init_subclass__`), instead of the app stopping in a way that
is hard to read. `setup`, `goto`, `started`, `setting_changed`, `sleep_sync`, `sync` and `inbox` are the ones to replace.

**Types.** What an SDK call gives or takes that is more than a number or a text is a class in `slate.py` (`Model`,
`Message`, `ToolSpec`, `TurnRequest`, `ToolCall`, `Usage`), named in the call's annotations. Declare your app's own
state on its class (`model_list: list[Model]`): whoever reads the app next, a person or a model, starts there. The
older calls are being annotated as they are touched.

## The manifest (`app.json`)

```json
{"name": "Moon", "what": "Tonight's phase", "after": "calendar", "net": 1, "settings": "settings",
 "icon": [["disc", 0, 0, 36, 1], ["disc", 14, -6, 30, 0]]}
```

| Key | What |
|---|---|
| `name` | Under its tile, and its header when it fails to start. Without it: the folder's name, capitalised. |
| `what` | The line on its page in Apps (hold its tile). |
| `after` | The id of the app its tile follows (a C app or a Python one, of its own kind: core or vibe-coded). Without it, or if that app isn't there or is of the other kind: the last of its kind (a core app: before Settings; a vibe-coded one: the last tile). |
| `icon` | One of the system's glyphs by name (`cards journal picture socrates academy aristotle bitcoin eye checklist book robot calendar newspapers papers podcast cassette storybook dreamcatcher compass`), its own as an SVG file in its folder (`"icon": "icon.svg"`, below), or its own as shapes (below). Without it, or if the SVG can't be drawn: the name's first letter. |
| `net` | `1`: opening it turns Wi-Fi on. |
| `settings` | The name of its Settings screen (its `goto_NAME`): a Settings row on its page in Apps. |
| `switches` | On/off rows on its page in Apps, as the C apps' are: `[{"key": "auto", "name": "Auto-send for transcription", "sub": "a line under it", "on": 1}]` (4 at most; `on` the default). Read with `app.setting(key, default)`; turning one over runs its sync. Prefer these to a Settings screen for plain switches. |
| `tile` | `0`: no tile; opened by name only. |
| `util` | `1`: its tile is in the Settings folder, not on Apps' pages (a core app only; Demo). `after` then names one of the folder's (`about`, `wordmark`…). `2`: in the Experiments folder, before Settings (Cashu, Talk, Pray, Music). |
| `online` | `1`: its sync (`App(sync=)`) runs each time Wi-Fi comes up (Journal: memos' words that waited). |
| `builder` | `1`, a core app only (the Vibe code app): it may write the vibe-coded apps' folder (`CYBERSLATE_DIR/vibe` is in its namespace, writable) and ask `app.app_check`, `app.open_app`, `app.app_free`. Read from `pyapps/ID/app.json` alone: nothing in `vibe/` can say it of itself. |

**An SVG icon** (`toolkit/svg.c`, nanosvg): `icon.svg` beside `main.py`, `viewBox="0 0 100 100"`. A glyph is
one ink on its tile, so the picture is read as ink: black all of it, white none (a white shape over a black one cuts it
out), where nothing is drawn the tile shows. Paths, the basic shapes, strokes and `g` transforms work; `text`, `<style>`,
`use`, `image`, filters and masks don't. 64 KB at most. The Vibe code app's skill `icon` is the how-to
(`cyberslate/pyapps/vibecoder/skills/icon/SKILL.md`).

An icon's shapes are in a box 100 across centred on (0, 0), y down; the tile leaves it about 78% of its width. Each
shape's last number is its ink: 1 the glyph's colour (white on Apps' black tile), 0 the tile's, between them a grey.
`["disc", x, y, r, c]`, `["ring", x, y, r, t, c]`, `["rect", x, y, w, h, r, c]` (r: the corners), `["frame", x, y, w,
h, r, t, c]`, `["line", x0, y0, x1, y1, t, c]`, `["arc", x, y, r, t, a0, a1, c]`, `["polygon", [x, y, …], c]`,
`["text", "Aa", pt, x, y, c]` (bold, centred on x, y).

The manifest is read when rossini starts and when Apps comes to the front, if a folder or an `app.json` changed. What
it can't say: which system keys the app may use. That is a grant, the system's to give ("System keys", below).
A C app's row of the same id stands instead of the manifest's tile (the To-do's, which opens Calendar on its tab).
Test: `tests/manifest-test.py`.

## An app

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
        if e.hot == HOT_BACK: self.app.pop()   # (the first screen's Back closes the app)
        elif e.hot == 1: self.n += 1; self.app.redraw(RD_FAST)

app = slate.App("tally", Tally)
def goto_more(a): a.push(More)   # `rossini shot tally+more` opens this screen
```

- **Screen**: `enter`, `draw(d)`, `event(e)`, `resume` (the screen above it closed), `leave`, and `tick` (about once a
  second while on top, if `ticks = True`). `draw` draws everything from state and changes nothing.
- **App**: `push(Cls, *args)`, `pop()`, `replace_top(Cls)`, `close()`, `redraw(RD_FAST|RD_FULL)`, `toast(msg)`.
  `data` is the app's data folder (`CYBERSLATE_HOME/ID/`, on the Kindle `/mnt/us/cyberslate/ID/`): everything the app keeps
  goes there (its files, its settings, its cache), and it is the only place it can write ("What an app can reach",
  below). Apps have no shared `config` or `home` folder. `preview` is True for the guide's and the
  shots' runs, so make them deterministic (Quizme seeds its shuffle).
- **Markdown**: `d.rich(x, y, w, md, pt)` draws text you didn't write (a model's answer, an article) with its headings,
  bold, lists, quotes and code, and returns the y below; `app.rich_h(w, md, pt)` measures it; `app.rich_cuts(…)` says
  where a text taller than the screen can be cut into rows of a scroll view (`d.rich(…, y0, y1)` draws one part).
- **Draw** (`d`): the toolkit's calls with the same arguments, in design units: `clear fill_rect round_rect round_frame
  line dashed_line disc ring arc polygon hline text text_box text_wrap header header_n button small_button
  segmented_pill pager progress_bar switch_pill hot hot_plain hot_shape editor`. `text_wrap` returns the y below and
  `text` the x after, measured by rossini's fonts, so a layout comes out as the C one would.
- **Measures**: `app.text_lines(f, pt, w, s)`, `line_h`, `text_w`, `fit_text`, `date_label`, and batched
  `text_lines_many`, `text_w_many`, `fit_text_many` (one IPC question for many texts). Results are cached. Each new
  measure is a round trip of about 1 ms on the Kindle, so batch a whole layout's at once (or use `ListScreen.measure`).
  Prefer `d.text_box` over `d.text` when you do not need the ending x: `d.text` measures its string synchronously.
- **After the first frame**: `app.after_frame(fn)` runs `fn()` once shortly after the next frame flushes to the panel
  (skipped if the app closes or sleeps, and never holds a closed app alive). Call it in `enter()` to defer network sync,
  remote refreshes, or secondary directory scans until the first frame is on screen.
- **Events** (`e`): `type` (`tap`, `swipe`, `hold`, `key`, `type`, `kb`), `hot` (the hotspot id), `x`, `y`, `dir`, `key`.
  While an editor shows, `text` (its text) and `kb` (keyboard up) come with every event.
- **The editor**: `d.editor(id, x, w, pt, y, bottom, bottom_kb, kb=True)`. A new id opens a fresh one, and a frame
  without one closes it. Typing stays in rossini and never round-trips. `app.keyboard(False)` hides the keyboard.
  `with d.when("empty"):` (or `"kb_on"`, `"kb_off"`) draws a placeholder rossini shows only while that holds.
  `single=1` makes a one-line field: a newline typed comes as an `enter` event with the text (the To-do's title moves
  on to its notes). `keys="number"`: the keyboard opens on a ten-key number pad (ABC for letters); `suggest=False`:
  no autocorrect, no capitals and no suggestion strip. Either way the keys start at `slate.KB_KEYS`, not `KB_TOP`.
- **Clipping**: `with d.clip(x, y, w, h):` cuts what's drawn inside to that box.
- **Paging**: `slate.pager_event(e, page, npages, flags)` matches the C function.
- **Drags** (Eyeball): a screen with `moves = True` also gets `down`, `move` and `up` events, with `cs` (the touch's
  time). What moves under the finger is drawn `with d.layer():`. rossini draws the layer last and keeps the rest (the
  scene). `app.layer(fn, e.cs)` redraws only the layer by `fn(d)`: the box it covers is restored from the scene, drawn
  and refreshed in A2. The layer is sent once the moves waiting are read, so a fast finger draws only its newest place.
  Each one draws, and a `layer` event comes back with rossini's `draw`, `ink` and `lag` ms.
- **Each finger**: a screen with `fingers = True` also gets `finger_down`, `finger_move`, `finger_up` for
  every finger apart, `e.finger` saying which (0 or 1: the Basic's panel tells two at most), read from the touch panel
  beside X (toolkit ui.c, `set_fingers`) while such a screen is on top. The first finger's taps, holds and swipes come
  as ever. A check's tap on such a screen is `finger_down`, the tap, `finger_up`.
- **Pictures**: `d.image(path, x, y, w, h, mode, missing, turn)` (`turn`: 90, 180 or 270 degrees clockwise). rossini decodes, scales and dithers the file, and keeps
  it decoded (by path, size and mtime; 48 MB at most) for the next draw. `app.preload([(path, x, y, w, h), …])`
  decodes pictures ahead while idle (the next page), and `app.image_size(path)` reads a file's size from its header.
  Photos is the app to copy.
- **The system**:
  - `app.piggyback()`: a phone's page is linked (Settings › Piggyback): `app.transcribe` works through the phone though
    `app.wifi()` says there is no internet. Nothing else goes that way yet.
  - `app.wifi()` is `(state, online, held by)`; `app.wifi_off_say(text)` and `app.wifi_do("auto_on" | "note_online" |
    "check_soon")`.
  - `app.screensaver_mode()` and `app.set_screensaver(mode, picture=None)`. `picture` is a file in `app.data`:
    rossini copies it as the Photo mode's picture (the sleep screen's file is the system's, not the app's to write).
  - `app.logm(msg)` puts a line in rossini's own log too.
  - Apps cannot run root scripts; network access goes through `app.https` or `app.websocket`.
  - A deep link to a screen with arguments: `rossini photos:album:ID:N` (or cyberslate_open of it) becomes
    `goto_album(app, "ID", "N")`; any `APP:NAME…` works the same.
- **A scroll view** (Journal): `d.scroll(y, h, content_h, max_off, off, rule, stops)`, then the rows `with d.row(y, h):`
  in content coordinates. rossini scrolls the band under the finger, in pops from stop to stop, as the C lists do. A
  `scroll` event brings the offset where it came to rest, and the app draws again. Rows far from the band can be left
  out.
- **Overlays and other apps**: `app.datepick(ymd, allow_none=False)` opens the month, and its `date` event brings the
  choice (`""` for No date).
  An `editor_tap` event means a tap in the editor, so an armed Delete can disarm.
- **Opened over another app** (Journal's quick note, pyapp_push_at): its first screen's close goes back to that app.
  `app.in_hello` tells a `goto_NAME` it may replace the first screen.
- **Partial refreshes**: `app.redraw(RD_QUIET)` draws into the framebuffer without a refresh. Then
  `app.update(x, y, w, h, "GC16", flash)` refreshes part of the panel. Eyeball's reveal and its flash at each lift use
  this pair. `RD_FLASH` is a frame through black (a new puzzle).
- **The web**: `app.https(url, done, method="GET", headers={}, body=None, save=None, timeout=30, max_bytes=16 MB)`
  returns at once; `done(resp)` comes later with `resp.ok` (a 2xx answer came whole), `status`, `type`, `url` (after
  redirects), `data` (bytes), `text`, `json()` and `error`. A dict or list body is sent as JSON; `save=PATH` (in the
  app's data folder) puts a big answer in a file instead of memory. It runs as `rossini https-once` (net.c's TLS,
  BearSSL with the Kindle's certificates), as nobody from its first line when it carries no login or key, in a
  namespace that holds the app's data folder and nothing else. The request, its body file and its answer's file are
  opened beneath that folder with no symlink followed.
  `app.cancel(job)` stops one. Tested on the Mac against a local HTTPS server: `tests/https-test.py`.
- **System keys an app may use**: the system can grant an app keys from the secrets folder's KEY=value files: a file
  `SECRETS/grants/ID` (on the Kindle `/var/local/cyberslate/grants/ID`, root's, written over SSH) with two lines,
  `keys=photos.env:PHOTOS_KEY storytime.env:STORY_KEY llm.env:API_KEY` and `host=api.abvstudio.net` (several hosts:
  a space between). `app.https(…, auth="keys")` sends the first one set as Bearer, only to the grant's hosts;
  `app.secret_env(file, "X_URL")` reads a URL from those files, never a key (a URL there adds no host). A refusal (401, 403) stops it until a key file
  changes. The grant is the system's, not the app's: nothing in the app's folder gives it a key, and without the file
  the request isn't sent ("No key set"). (Example: Photos.)
- **The web for an agent, or for anything a model or a page chose** (`web.py`; `tests/web-test.py`):
  `web.search(app, query, done, kind="web" | "images", count=8)` → `done(found)`: `found["hits"]` (each a `web.Hit`:
  title, url, text; a picture also thumb, width, height, licence, by, page), `found["note"]` (who answered, what
  failed). Pages come from the slate's search service when it has a key (`SECRETS/search.env`, `TAVILY_API_KEY=tvly-…`:
  rossini sends it, as Bearer, to api.tavily.com alone, for ANY app that asks with `app.https(auth="search")`; no app
  reads it; `app.search_key()` says whether there is one), else from Wikipedia alone; pictures from Wikimedia Commons
  and Openverse (no key), each with its licence. `web.read(app, url, done)` → a `web.Page`: an HTML page as text
  (headings, lists, links as `[words](address)`, pictures as `![alt](address)`), JSON and plain text as they are, a
  picture or other file only named. `web.keep(app, url, dst, done, box=(w, h))` → a `web.Kept`: a picture (JPEG, PNG,
  GIF) decoded by `rossini image-fit` (a child, as nobody, shut in the data folder), made grey, shrunk to the box in
  pixels and written as a JPEG, so the server's bytes are never what `d.image` decodes; a UTF-8 text file (2 MB at
  most) as it came; anything else refused. `web.sheet(app, pictures, dst, done)`: many pictures small on one numbered
  sheet, for a model that sees. All of it asks with `app.https(public=True)`: https only, and net.c connects only to
  an address of the public internet at every hop (not this Kindle, a private range, a link's own, 100.64/10; checked
  on the address connected to, so a name that resolves inwards or a redirect there is refused). `app.https` without it
  allows reaching the local network (when the app's own code chose the address).
  `app.image_shrink(src, dst, w, h, done)` is the picture step by itself. `agentkit.web_tools(app, look=False)` gives
  an agent `web_search` and `web_fetch` as tools (counted per chat; with `look`, a picture search's results as a
  sheet). What a page says is the page's: say so in the agent's instructions.
- **The app's own folder**: `app.folder` (read-only: main.py and what the app was built with). The Vibe code agent's
  `download` puts pictures and data there (`assets/`, `SOURCES.txt`): `d.image(os.path.join(app.folder, "assets",
  "x.jpg"), …)`.
- **WebSockets**: `w = app.websocket(url, on_message, on_close=None, on_open=None)` (ws:// or wss://: a nostr relay,
  any live service); `w.send(text)`, `w.close()`. Each is a `rossini ws-relay` child, as nobody; pings are answered
  there; messages up to 8 MB; at most 6 open (across apps); all of an app's close with it. tests/websocket-test.py.
- **Logins (secrets)**: `app.secret_set(name, machine, login, password)` hands a login to rossini, which keeps it
  root's (SECRETS/pyapps/ID/NAME.netrc, 0600) and never gives it back: `app.secret_info(name)` says the machine, the
  login and whether a password is kept. `app.https(…, auth=NAME)` has rossini add it (Basic) to that request, and only
  to that machine. A login the server refused (401) isn't sent again until it's set anew (`resp.refused`).
  `want=["ETag"]` brings response headers back (`resp.headers`).
- **The app's own sync**: `slate.App(id, root, sync=fn)`, where `fn(app, done)` ends with `done(True)`, `done(False)`,
  `done(None)` (not set up) or `done(-1)` (something waits, e.g. no network). The app runs it with `app.run_sync()`.
  The system runs it with no screen at the sleep's wakes and from the control center's Sync (an `{"ev":"sync"}` when
  the app is open). A screen with `sync_arrows = True` has the sync arrows in its header (left of the Wi-Fi icon): a
  tap runs the sync, and `app.sync_state(busy, result)` keeps them right. Calendar's (its feeds and the To-do's CalDAV)
  is the example.
- **iCalendar files**: `app.ical(paths, t0, t1)` gives the events of `.ics` files in `app.data` that overlap the
  span, repeating ones expanded with the file's own time zones: `(start, end, allday, index of its file, title,
  location, notes, uid)`, sorted. rossini parses them (ical.c: 0.06 s for 0.9 MB on the Kindle; Python would take
  seconds).
- **A secret address**: `app.secret_url_set(name, url)` hands rossini an address that is itself a secret (a
  calendar's private link); `app.https(None, done, secret_url=name)` fetches it; `app.secret_info(name)["url_host"]` is
  all the app sees of it afterwards, and the answer's `url` is empty.
- **A granted key in the body**: `app.https(url, done, method="POST", body='{"token":"{{KEY}}",…}', auth="keys",
  key_in="body")`: rossini puts the key where `{{KEY}}` is (as a JSON string's inside) instead of a header, and sends
  that body only to the grant's hosts. For a service that takes its key in the request (a Google Apps Script).
- **Pickers**: `app.datepick(ymd, allow_none)` (a `date` event) and `app.timepick(minutes, title, id)` (a `time`
  event with `min` and `id`, if Done was tapped): the toolkit's cards over the screen.
- **Files from a phone**: `app.localsend(kinds=["image"], max_files=0, max_bytes=0)` opens the LocalSend card over the
  screen ("<the app> wants pictures · this Kindle is CyberSlate-XXXX"): the user sends from the LocalSend app on a
  phone or computer and accepts each send on the Kindle. Kinds: `book`, `audio`, `image`, `text`, `any`; nothing of
  another kind reaches the app. When the card closes, a `localsend` event: `e.data` is a `LocalSendResult` (`why`:
  done, cancel or timeout; `files`: paths in the app's own `inbox_dir()/localsend/`, its to move or delete; `texts`).
  The app sees no network. A check's run (the sandbox) opens no card: two sample pictures and a sample text arrive at
  once (for kinds that include them), so the model sees its screen filled.
- `app.battery()` is `(percent, charging)` or None.
- **Its inbox**: what the system hands the app to file itself (an entry of text for Journal: `{"kind":"entry","text":…}`) comes as
  JSON files in `data/inbox/` (C's `pyapp_inbox(id, json)`, `pyapp_inbox_path` for a file to go with one).
  `slate.App(…, inbox=fn)`: `fn(app)` runs as the app starts and on `{"ev":"inbox"}` while it runs; `app.inbox_items()`
  lists them oldest first; the app deletes each it files. Journal is the example.
- **Settings**: plain on/off ones are the manifest's `switches`, drawn on its page in Apps (hold its tile) and read
  with `app.setting(key)` (rossini keeps them in `data/settings.conf`); anything more is a screen of the app's own
  (`goto_settings`), a row on that page from the manifest's `"settings": "settings"`. Journal is the switches' example.
- **The AI**: `app.llm(system, user, done, stream=PATH)` returns at once and calls `done(ok, text)` later. It is
  `app.llm_turn` with one message: the request runs as `rossini llm-stream` with llm.env's key, which the app never sees. `stream` is a file in `data` that fills while
  the answer comes. `app.cancel(job)` stops one. While a job runs, the process stays alive after the app closes
  (up to 30 min) so in-flight work finishes cleanly.
- **Sound** (Journal's voice memos are the example). The Kindle Basic has no speaker and no microphone:
  both are the Bluetooth headset's.
  - `app.mic()`: 0 no microphone to be had (no recorder on this Kindle, or the headset mic is switched off: Utilities,
    hold Bluetooth), 1 no headset connected for calls yet, 2 ready.
  - `app.record(path, on, max_s=3600, clean=True)` records into `path` (a 16 kHz mono WAV in `data`, its folder there
    already); `on(what, value)` comes later: `"rec"` (it listens: the headset beeped), `"done"` (whole: its seconds),
    `"err"` (nothing recorded, why: a sentence to show). `app.record_stop()` ends it; `"done"` follows at once (`sent=True` when its words go on to another app that listens next, `app.hand`: the headset hears the "sent" chime in place of the end beeps). The
    file is written as it records (the noise cleaned out as it comes, unless `clean=False`): its header is put right
    and it goes to the disk every 2 s, so a power cut or a crash leaves all but the last 2 s (a 16-bit WAV's length
    from its size: Journal's `mend`). The app closing stops it and keeps what was said. Every player on the slate lets
    go of the audio first, and no music starts in the headset while it records. One recording at a time on the whole
    slate (the keyboard's dictation key is one too). With `stream=True` its words come live (`"partial"`, `"final"`);
    with `offrecord=True` as well the recorder obeys "off the record" and "on the record" by itself (`"off"`, `"cut"`,
    `"on"`: the docstring; Journal's voice memos are the example, `docs/audio-io.md` says how it is done).
  - `app.play(path, on, at=0, rate=1.0, keep=False)` plays a WAV, MP3 or M4A of the app's through the headphones from
    `at` ms: `on("pos", ms)` once a second, `"len"` (the file's length in ms), `"button"` (a headphone button: 0 Play,
    1 Pause, 2 Stop, 3 Next, 4 Previous), `"end"` (0: over; 1: something else took the audio: don't go on), `"err"`
    ("No headphones connected", …). `keep=True` (for a music player): it plays on after the app is closed, the
    process kept up while it plays (and 10 minutes paused): start the next file from the App, not a screen (Music's
    `pyapps/music/main.py` is the example). `app.play_stop()`, `app.play_seek(ms)`, `app.play_pause()`, `app.play_resume()`,
    `app.play_rate(r)`. The audio players' controls as draw calls: `d.ptransport(cy, playing, prev, back, play, fwd,
    next, back_s, fwd_s)` (⏮ 15 ⏯ 15 ⏭, their glyphs and hot shapes) and `d.pspeed(x, ry, rate_ix, slower, faster)`
    (`slate.PLAYER_RATES[rate_ix]`). Journal's voice entry is the example.
  - `app.transcribe(path, done)`: the recording's words by ABVStudio's transcription over Wi-Fi, `done(ok, text)`
    later. The key is rossini's (on curl's stdin); the app never has it. A WAV longer than 1.5 × `slate.TR_PIECE_S`
    (150 s) goes in pieces cut in pauses, one after another, the words joined: any length works.
  - **Narration in one of the Studio's voices** (`py/voiceover.py`: Math's lessons, Academy's artifacts):
    `v = voiceover.VoiceOver(app, voice)`; `v.prepare(texts, step, done)` fetches each text's MP3 once (kept in
    `data/vo/`; needs the app's grant: "System keys" above), `v.ready(t)`, `v.have(t)`, `v.say(t, done)`, `v.stop()`.
  - `app.speak(text, on=None, rate=1.0)` says a text through the headphones in the Kindle's own voice (cyberslate-tts,
    Joanna): offline, no key. Markdown is said as its words, a sentence at a time; a new text takes the place of the
    one being said. `on("end", 0)` (all said, or something else took the audio) or `on("err", why)` ("No headphones
    connected", "A call is on", "No voice on this Kindle", …). `app.speak_stop()`, `app.speaking()`. Only the app in
    front; it stops with the app; every other player lets go first. In a check nothing is said and `on` never comes.
    tests/speak-test.py.
  - **The instrument** (`cyberslate-tone`): notes made as they play. `app.note_on(voice, hz, vol, wave)` a held
    note (voice 0–9; again while it sounds: it glides there), `app.note_off(voice)`, `app.note(hz, ms, vol, wave, at)`
    a note by itself (`at` ms after now: notes sent together keep their spacing), `app.loop(steps, step_ms)` a loop of
    steps of `slate.Note`s kept in time by cyberslate-tone (again while it plays: from the next step), `app.loop_stop()`,
    `app.hush()`, `app.tone_events(on)` (opens the sound now; `on("step", i)`, `on("err", why)`). `slate.WAVES`,
    `note_hz`, `scale_hz`, `SCALES`. Only the app in front; leaving it stops everything; the first note stops other
    players. A ~50 ms lead + Bluetooth's lag: play on the finger's down. In a check nothing is heard. The agent's skill:
    vibecoder/skills/music. tests/tone-test.py; tools/tone-preview.sh renders the waves to a WAV on the Mac.
    `slate.wav_info / wav_read / wav_write / wav_peaks / wav_quietest` read and cut 16-bit mono WAVs (a recording
    being made too: Journal sends a piece at each pause while it records).
- **A sheet over what was in front**: `d.backdrop()` draws the screen the app came over (pushed over another app:
  `app.over`), blurred and washed, as the whole screen; draw a card on it. `app.backdrop()` takes the app's own
  screen as it shows now, for a sheet over itself. Journal's recording and Save as card are the example.
- **Handing something to another app**: `app.hand(to, item, open, keep=False)` (no OPEN: nothing opens, TO files it now;
  KEEP: this app stays under the one that opens, a chat that goes on) on the user's tap: ITEM (a dict with a `kind` the
  other app knows) goes in app TO's inbox, and TO opens at its screen OPEN over what was in front; the other app
  files it (Calendar's `goto_handed`: a new to-do or event, filled in, for Save). `to="chat"`: Blank Slate, a new
  chat with `item["text"]` as its first message, sent. `app.chat_about(title, md, key)`: Blank Slate on a chat about
  that text (its last one about KEY, or `start="chat"` a new one); `app.chat_seeded(user, answer, key, shown)`: one
  that has begun with an exchange of the app's (Journal's Continue with Agent), found again by `chat_seeded_list(key)`
  and `chat_resume(key, name)`. No app reads another's files.
  - A recording or a transcript under way keeps the process up after the app closes, as a job does, so a memo left
    while it is being written is still filed. Keep the recording's logic in the app, not in a screen
    (`JournalApp.voice_*`): the screens are gone by then.
- **Never block**: no `time.sleep`, no network or `subprocess` waits in a handler. A Back unanswered for 3 s stops the
  app. Before that, rossini sends it SIGUSR1, and slate's faulthandler writes where every thread is into its log.

The slate's rules apply unchanged:
- a press highlights the button's own shape (`button`, or `hot` with the drawn rectangle and radius);
- no single-tap delete: a small bin (`kit.trash_button`) whose tap opens a confirmation card (`kit.Confirm.ask`); do
  not use a second tap on the same button (`kit.TwoTap`) in new screens;
- `log()` what the app does (Quizme logs every deck made, answered and deleted).

## Typed bases (`kit.py`)

Start from a base when the app has a usual shape; use slate directly for the rest.

```python
import kit

class Talk(kit.CallScreen):             # a voice call as a screen: the base draws it and runs the call
    title = "Job interview"
    instructions = "You are a fair hiring manager…"
    opening = "(The interview starts now. Greet them and ask your first question.)"
    buttons = [("Hint", "(Hint)", "You asked for a hint")]

class Debate(kit.App):                  # the app: what it is, as attributes
    id = "debate"
    home = Home

app = Debate()
```

Each base's docstring says what to set and what to override:

| Base | For | See it used |
|---|---|---|
| `kit.App` | the app itself: `id`, `home`, `sleep`, `sync`, `inbox` as attributes | every app below |
| `kit.ListScreen` | rows under headings, scrolled | Journal's list, the To-do's list |
| `kit.FormScreen` | a title, your rows, notes; one editor that moves between the two | the To-do's item, Calendar's event |
| `kit.SheetScreen` | a card over what was in front, blurred behind | Journal's recording sheet, its Save card |
| `kit.CallScreen` | a voice call with Claude | Debate |
| `kit.Player` | a recording's player as a part of a screen | Journal's voice entry |
| `kit.Confirm`, `kit.trash_button` | a delete: a small bin and a confirmation card before anything goes | Journal's entries and its card after a recording |
| `kit.TwoTap` | two-tap arming on the same button (legacy; use `kit.Confirm` in new screens) | Calendar's Deletes |
| `kit.KitScreen` | what they share: `back()`, `tap(hot, e)`, `other(e)` | |
| `study.App`, `study.Registry`, `study.SkillsScreen`, `study.ProblemScreen`, `study.SolutionScreen`, `study.LessonsScreen`, `study.LessonScreen`, `study.AskScreen` (`py/study.py`) | a practice app: skills by level whose makers build a problem and its worked solution from the same draws, a streak a skill, lessons and asked explainers as scenes on the board | Math, Logic |

A screen that is none of these (a month grid, a game) is a plain `slate.Screen`.

## Settings, declared

An app says what its settings are; `kit` keeps them and hands the app their values, and the system draws them on the
app's page in Apps (hold its tile), with the same rows as every other app's. No file code, no screen, no link.

```python
class BitcoinSettings(kit.Settings):
    years: int = kit.Choice("Years of price shown", [1, 2, 3, 4], default=4, heading="Price chart")   # a pill
    sound: bool = kit.Switch("Tick at each block", default=False)                                       # a switch
    model: str = kit.ModelPick(heading="Model")                  # one of the system's models, a row each
    api: str = kit.Value("https://mempool.space/api")            # kept in the file, no row

    def changed(self, key: str, value) -> None: self.app.reload()   # (optional) changed while the app runs

class Bitcoin(kit.App):
    id = "blockclock"
    home = Main
    settings = BitcoinSettings      # self.app.settings.years is an int, in every screen
```

- Values of their own (`tests/setting-kinds-test.py`): `kit.Number(label, default, lo, hi, step=1)` (− value
  +; an int when all four are), `kit.Date(label, default="")` ("YYYY-MM-DD", "" not set: its row opens the month
  with « » for years) and `kit.Text(label, default="")` (its row opens a line to type, field.c's). In the schema:
  kinds "number" (with "min", "max", "step"), "date", "text"; pyapp.c `pyapp_setting_set`. A note of these is a text,
  not a function of the value.
- `app.datepick(ymd, allow_none=False, years=False)`: the month over the app's own screen; `years` adds the « ».
- Kept in `app.data/settings.conf` (`key=value` lines; an app.json switch is in the same file).
- The app tells the system its fields as it starts (kept in `pyapps/ID.settings`); the first time its page is opened
  the system runs it for a moment with no screen to ask. A note may be a function of the value.
- `changed()` is called when one is changed while the app runs; changed while it is closed, it is simply what the
  app reads at its next start.
- `kit.App.setup()` runs once as the app starts, with `self.data` and `self.settings` ready: load what the app keeps
  there (Bitcoin: `self.D = Data(self)`).
- `links = {"deck": Deck}` on the app: screens that open by name (`ID:deck`, `rossini shot ID+deck`); a module-level
  `goto_NAME(app, …)` is only for a link that needs more than opening a screen.
- **No settings screen opens from the page.** An app whose settings are more than these rows (Calendar: a list of
  calendars, addresses typed in) draws the page itself: app.json `"settings": "NAME"` makes a hold on its tile open
  that screen (`goto_NAME`), which starts with `d.app_head(HOT_OPEN)` (the same top row: tile, name, Open →
  `app.open_home()`) and puts its rows from `slate.PAGE_TOP` down (Calendar's: a `kit.ListScreen`, so it scrolls).
  New apps shouldn't need it.
- A vibe-coded app's page has **Archive** and **Change** pinned at its foot, the system's: Archive asks on a card
  (it says how to get the app back: Settings › Hidden apps) and deletes nothing; Change opens the Vibe code app on
  the app (`vibecoder:change:ID`): say what to change and its agent changes it.
- The examples: `cyberslate/vibe/blockclock` (a Choice, a Value, `changed`), `cyberslate/vibe/quizme` (a Choice, `links`),
  `cyberslate/pyapps/vibecoder` (a ModelPick).

## A conversation with a model

A whole spoken-or-typed session with a model (the transcript, a headset's talk, typing without one, pinned views,
one session held and the rest archived) is `sessionkit.SessionScreen` with `sessionkit.SessionApp`: a subclass says
who the model is (`build_system`) and what it can do (`make_dispatcher`); `pyapps/blankslate/main.py` is the whole of
one, `pyapps/assistant/` the one with tools of its own. Another app opens a session with an item in the app's inbox,
`{"kind": "open", …}`, and the app opened at `open` (`sessionkit.goto_open`: a kept session by its id, the newest
under a key, a new one about a thing); `kept_list = True` puts the kept sessions behind `…` in the header (a tap takes
one up again, a bin deletes one). A chat about a book, a paper, an article or a recording asks the runtime what to
tell the model (`app.about(names, voice, whole)`, the root grant `books=1`), a book's tools run as `app.about_tool`, and
`app.about_pick()` opens the slate's picker (its choice comes back as `{"kind": "open", "add": NAME}`). A screen's own
parts: `chat_set` (its settings, kept with the session: `turn_model`, `turn_effort`, `long_replies`,
`default_settings`), `prepare_message` (what a message is sent as), `header_extra`/`on_header`, `starters`. A typed
answer goes on when the chat is left or another is taken up, and lands in its own session (`SessionApp.land`); a
question held is edited (its versions kept) or deleted.

`app.llm()` is one question, one answer. A chat (streamed, with tools, kept in a file) is `agentkit.py` on
`app.llm_turn()`. See the minimal test app inside `tests/llmturn-test.py`.

```python
import agentkit
conv = agentkit.Conversation(os.path.join(app.data, "chats", "1.jsonl"))   # JSON lines; appended as each message ends
conv.user("What's in my notes about tides?")                                # (+ the local time, for the model)
turn = agentkit.run_turn(app, conv, model="claude-opus-5-5", system="You are …", on=on,
    tools={"search_notes": ({"description": "Search the notes for words.",
                             "input_schema": {"type": "object", "properties": {"q": {"type": "string"}}, "required": ["q"]}},
                            lambda inp: search(inp["q"]))})
def on(what, v): ...   # "text" / "think" pieces · "status" · "usage" · "tool" · "tool_result" · "round" · "done" | "err" | "stopped"
turn.stop()            # Stop: what came is kept as the answer
```

- **Models**: `app.models(done)` gives `[{"id", "name", "context", "efforts", "default_effort", "provider"}]`: Claude's
  (when claude.env has a key) and the endpoint's (llm.env). `model=""` is the endpoint's default. The keys are
  rossini's; the request runs as `rossini llm-stream` (root), read from the app's `data/.jobs/`.
- **One shape for every model**: messages are `{"role", "content"}` with content text or blocks (`text`, `tool_use`,
  `tool_result`, a model's `thinking` blocks), Anthropic's. For Claude they are sent as they are; for the endpoint
  rossini turns them into OpenAI's (tool_calls, role "tool"). A chat can change model between turns.
- **Append-only**: the same `system` and `tools` for the life of a chat, and no edits to old messages. A model's
  thinking blocks are valid only while everything before them is unchanged, and the server's prompt cache is lost
  too. What changes each turn goes into the new user message (`conv.user` adds the time there). `Conversation`'s
  edits keep the rule: `truncate(n)`, `fork(path, n)`, `delete(i, j)` (strips later thinking), `pop_user()` (a failed
  turn's message given back), `heal()` (open tool calls closed after a stop).
- **Tools** are Python functions of the app, run on its loop when the model asks: `fn(input) → text`, or raise (the
  model reads the error). All of a round's results go back in one message. `max_rounds` (40) ends a runaway. A tool
  that must wait for something (a program, a web request) returns `agentkit.Later(start)`: `start(done)` is called at
  once and calls `done(text)` or `done(text, True)` (an error) when it has the answer; the turn waits, the loop doesn't.
- **The example with real tools**: the Vibe code app (`cyberslate/pyapps/vibecoder/builder.py`): file tools, a check that
  answers later, a turn that is sent back when its result fails.
- **Abilities**: what an agent can do besides answer, each an `agentkit.Ability` (a few tools, a line saying
  when to use it and when not, a skill: its how-to as a `SKILL.md`, and whether the user is asked: `ASK_EACH` for
  what changes something of theirs (a calendar, a list), `ASK_NEVER` for what only reads or shows, `ASK_ANSWER` once
  an answer). `agentkit.Toolbox(conv, abilities, on_ask)` makes them `run_turn`'s tools:
  a call that asks waits in `box.pending` (each `.text`: the call in the user's words) until the app answers
  `box.approve()`, `box.deny()` (holds for the rest of the answer), `box.modify("what to do instead")` or
  `box.resolve(req, text)` (the app did it its own way); a skill
  reaches the model with its ability's first result (or instead of it, `before=True`, when the tool can't be called
  right without it), or when it asks (the `skill` tool). `box.prompt()` is the abilities as a few lines for SYSTEM: keep
  the app's own instructions short, the how-to in the skills. The SDK's two, neither asked for: `agentkit.web_ability(app,
  limits=)` (search and fetch; `limits()` → how many of each one answer may make) and `agentkit.view_ability(shown)`
  (below). In a call: `kit.CallScreen.on_tool` may return what a Toolbox's tool returns (an `agentkit.Later` too); a
  call's tool result is 7.5 kB at most. The Assistant (`pyapps/assistant/`) is the example.
- **Views**: `views.py`: a model shows a chart, headline numbers or a table with its answer by writing a few lines
  (`root = Card([head, chart])` …: a subset of OpenUI Lang; the components are the slate's, `views.prompt()` lists
  them). `page = views.parse(text)` (never raises; `page.errors` for the model), `page.height(app, w)`,
  `page.draw(d, x, y, w, hot0)`, `page.actions` (its buttons: touch id → the message to send as the user's turn).
- **Skills**: `agentkit.Skills(folder)`: `/name …` prompts as Markdown files; `conv.user(typed, sent=expanded)` keeps
  what was typed for the screen.
- A turn goes on after the app's screen closes (the process stays up while it has work) and each message is in the
  file before its event is heard. The Kindle stays awake while one runs. At most 4 turns at once on the slate.
- One request without the kit: `app.llm_turn(req, on)` (slate.py's docstring has the request and the events).

## A call with one of the Studio's voices

`app.talk(contact, on, engine=None)`: a call with one of ABVStudio's full-duplex speech models (Haru-4B,
PersonaPlex-7B, Moshi) through the headset. They listen and talk at once: they can be talked over and say "mm-hm".
Not Claude: small conversation models that chat in character, make things up and follow no instructions; no tools,
nothing typed. Talk is the example (`cyberslate/pyapps/talk/`).

```python
def on(what, v):                        # "state" ringing|listening|speaking · "agent" (the model's words, a phrase at
    ...                                 # a time) · "err" (a busy line: the Studio's sentence) · "ending" · "ended"
app.talk("grandma", on)                 # a contact's id in the Studio's Phone; engine="personaplex": who answers instead
app.call_mute(True); app.call_end(); app.calling()
```

- The Studio knows the contact: its character, who answers it best, its voice. Who can be called: `GET
  https://api.abvstudio.net/v1/calls` (`app.https(…, auth="keys")` with a grant for that host): `presets`,
  `characters` (the person's own), `engines`, `busy` (someone on the one line), `gpu` (what the GPU is busy with).
- It is the slate's one call, as `app.call` is: the same refusals, the same `call_end()` and `calling()`.
- **A busy line**: a key's call never takes the Studio's GPU from a picture or a chat; it answers busy at once
  (`on("err", "The Studio is busy with a picture. …")`, a busy tone in the headset, then `"ended"`).
- As a screen: `kit.CallScreen` with `place()` replaced (`self.app.talk(id, self.on_call)`), `speed_pill()` drawn as
  something else (Talk: Mute), `state_words` for the words of its states.
- The sound is `cyberslate-duplex`'s (16 kHz both ways over a WebSocket; it holds the Studio's key, the app never does).
  Test: `tests/talk-test.py` (a stand-in helper: `CYBERSLATE_DUPLEX_CMD`).

## A voice call

An app can hold a spoken call with Claude through the headset. Debate is the example (`cyberslate/pyapps/debate/`).

```python
def on(what, v):                        # on the app's loop
    ...                                 # "state" listening|hearing|thinking|speaking · "you" · "typed" · "agent" (a
                                        # sentence as it starts to be said) · "cut" · "tool" {"id","name","input"} ·
                                        # "err" · "ending" · "ended" (always the last)
app.call("You are a fair hiring manager running a job interview…", on,
         opening="(The interview starts now. Greet them and ask your first question.)",   # Claude speaks first
         model="claude-opus-5-5", speed=1.0)
app.call_say("(Hint)")                  # a typed turn: answered aloud, cuts in on what is being said
app.call_speed(1.2); app.call_end(); app.calling()
```

- **Yours**: the instructions (who Claude is, what the call is for), the tools, what you do with each line. **The
  system's**: how to talk on a call (short spoken sentences, no Markdown, misheard words, the time of each thing
  said), the audio, the ears and the voice, turn-taking and cutting in.
- `first=` in place of `opening=`: a first turn as if the user said it (shown as theirs). Neither: it listens first.
- `tools=[{"name","description","input_schema"}]`: Claude's calls come as `on("tool", {...})`; answer each with
  `app.call_result(id, text)` (30 s). `can_end=True`: Claude may hang up itself (its `end_call`).
- `model`, `voice`, `speed` left out: the default model, the read-aloud voice and its speed.
- As a screen: `kit.CallScreen` (Debate's). A band of the app's own between the call's row and what is said (a
  card, a board): `panel_h` and `draw_panel(d, x, y, w, h)`; its own touch areas come to `on_tap(hot, e)`. In a
  preview and in a check (a check runs in preview mode) it shows its `preview` lines and makes no call.
- **Refused** (`on("err", why)` then `"ended"`): no Wi-Fi, a call on already (one on the whole slate), a recording
  on, the app not in front. `app.mic()` says whether a headset's microphone can be had.
- It ends with `call_end()`, the headset's button, the app closed, or the app's process gone. Keep what was said on
  disk as it comes (the screens are gone when the app closes).
- The chat look: `d.bubble(x, y, w, h)` is the dotted bubble for the user's words (a tail under its right).
- Test: `tests/call-test.py` (a stand-in cyberslate-call: `CYBERSLATE_CALL_CMD`).

## A sleep face

An app can draw the Kindle's sleep screen. Bitcoin's Block Clock is one (`cyberslate/pyapps/blockclock/main.py`).

```python
class Face(Screen):                     # drawn once, no touch: app.sleeping is True
    def draw(self, d): ...

def sleep_sync(app, done):              # optional: at the sleep's wakes, Wi-Fi up
    app.https(API + "/blocks/tip/height", lambda r: done(r.ok))

app = slate.App("blockclock", Main, sleep=Face, sleep_sync=sleep_sync)
```

- **Offered**: every start sends `{"c":"caps"}`, which rossini keeps as `CYBERSLATE_HOME/pyapps/ID.caps`. Screensaver then
  shows a card under the app's name. The card is a capture (`pyapps/ID.face.png`), made again when the face changes.
- **Drawn**: `rossini sleepscreen ID` (sleepscreen.c, after Amazon's cover lands) starts the app with
  `{"mode":"sleep"}`. The face's screen draws one frame and the process ends. rossini inks it as it inks its own faces,
  and keeps its ops (`pyapps/ID.face`).
- **If it fails**: if the face crashes, draws nothing within 8 s, or its new version is bad, the kept face is drawn
  instead. With none kept, Today is drawn. The log says which (`logs/pyapp-ID.txt`, `logs/sleep.txt`).
- **Synced**: with `sleep_sync`, the sleep's wakes (Sync › Updates while asleep: midnight, or 4 a day) run the app with
  `{"mode":"sleep_sync"}` before the face is drawn. rossini answers its jobs (its web requests) for up to 60 s.
  `done(ok)` ends it.
- **Rules**: a face is a still picture. Draw it from what the app keeps on disk, with no fetch and no Wi-Fi; the sync
  does those. Don't use `app.wifi()`, a layer or the editor in it. One frame's ops are all that's kept, so a picture
  it shows (`d.image`) must still be there at the next sleep.
- **Test**: `tools/shots.sh OUT sleep-ID`, the guide's `> sleep ID NAME`, and `tests/sleepface-test.py`
  (drawn, kept, the kept one after a crash, Today with none, the sync, Screensaver's card).

## What an app can reach

Each app is isolated so it cannot read another app's data or secrets unless explicitly granted access (for example,
granting read access to Journal). The goal is containment against an app doing more than intended.

On the Kindle an app's process runs in a mount namespace of its own (`toolkit/jail.c`), as a uid of its own
(100000–899999, from its id). Its whole filesystem is:

| Path | |
|---|---|
| `/mnt/us/cyberslate/ID/` | its data folder (`app.data`): read and write |
| `/mnt/us/cyberslate/pyapps/ID/` | its code: read-only, but for `__pycache__` |
| `/mnt/us/cyberslate/py/`, `/mnt/base-us/python3/` | the SDK and the Python: read-only |
| `/lib`, `/dev/null zero urandom random`, `/tmp` | glibc; an empty 2 MB `/tmp` of its own |
| `/mnt/us/cyberslate/ID2/` | another app's data, read-only, only with a grant (below) |

Nothing else exists for it: not the Journal, another app's files, the Kindle's books, `bin/` and the scripts root runs,
`/var/local` (the keys), `/proc`, `/etc`, `/bin`. It can't signal or trace another app (another uid), and nothing
setuid counts. So:

- **Keep everything in `app.data`.** A path outside it doesn't exist. rossini draws a picture the app names
  (`d.image(path)`) and reads its feed and inbox there.
- **Another app's data**: a grant, the system's file (`/var/local/cyberslate/grants/ID`, root's, written over SSH):
  `reads=journal` gives ID Journal's data folder, read-only. Without it, it isn't there. No app has one today.
- **The data folder is the system's to give**: rossini makes it and marks it (`.pyapp` in it). An app whose id is the
  name of a folder that is something else's (`config`, `bin`, `books`…) doesn't start: "its data folder's name is
  taken".
- **Paths the app hands to rossini** (a request, a body file, an answer's file, a stream, the sleep screen's picture)
  are opened beneath its data folder with no symlink followed (`open_beneath`), so a link the app leaves there never
  makes root open another file.
- **Handing a book to Audiobooks** (e.g. YouTube): `app.add_audiobook(file, name)` moves an audio file at
  the top of the data folder into `AUDIOBOOKS/<the app's name>/NAME/`, which no app can write; its tags name it.
- **Its network is its own**: the process can still open sockets by address; `app.https` and `app.websocket` are the
  supported way (they have the certificates and the names). What it can send is only what it can read.
- On the Mac there are no namespaces (the builds and tests run as you): the layout and the path rules are the same,
  the walls aren't there. `tests/jail-test.py` checks the path rules on the Mac and the walls on the Kindle
  (`--kindle cyberslate.local`); `rossini pyapp-jail ID CMD…` runs a command as app ID's process would.

Not walled: an app can fill its data folder (the disk), use the CPU, and reach the network. Pictures it names are
decoded by rossini, as root.

## What protects the Kindle

- **The process**: `rossini pyapp-exec` makes the namespace above, then drops root for the app's uid, for good. It
  also gets a 384 MB address-space limit and `-I -S -X faulthandler`, so even a C-level crash prints a Python traceback.
  It ends with the rossini that started it (PR_SET_PDEATHSIG), even when it is stuck in a loop that never reads its
  closed pipe.
- **The warm Python**: `rossini pyapp-zygote` (the cap, `logs/pyapp-zygote.txt`). On the Kindle it stays root, with
  only the capabilities for what follows: for each app rossini makes the namespace and hands over its fd; the fork
  joins it, becomes the app's uid, checks it can't go back, and only then runs the app. It runs the SDK alone (`py/`,
  which no app can write). It is
  started a second after rossini, and again if it ends (after a minute) or if `py/` changes (a deploy: that open is
  cold). An app forked from it says "from the warm Python" in its log. If it isn't ready, or any step fails, the app
  starts cold. It ends with its rossini, and the apps it forked end with it. Not used by `rossini shot`.
- **The log**: `CYBERSLATE_HOME/logs/pyapp-ID.txt` (one old copy kept as `.1` past 512 KB) has its stderr. That is every
  `log()` line, every traceback and faulthandler dump, and every rossini line about it (`--- … rossini: …`: started,
  first frame in N ms, crashed, marked bad, kept as good). `CYBERSLATE_PY_TRACE=1` adds each event and frame (ops, ms).
- **Versions** (retains the last known-good version as a fallback):
  1. A version is the fingerprint of its folder: names, sizes and mtimes, `__pycache__` aside.
  2. A version that has drawn and run 20 s, or closed cleanly, is copied to `CYBERSLATE_HOME/pyapps/ID.good`.
  3. A version that crashes (at load, or later) while a different good copy exists is marked. `pyapps/ID.bad` holds
     its fingerprint. The good copy then runs at once, with a toast: "A new version failed: the last one runs".
  4. The good copy keeps running until the folder changes again (a new deploy). A crash with no other copy shows the
     error screen (*Quizme stopped*, the error, the file and line, the log's name) with **Open it again** and Back.
     **Open it again** clears the mark and runs the newest version again.

## Does it start, and what does it show? (`rossini app-check ID`)

`rossini app-check ID [--png DIR] [X,Y …]` (on the Mac: `cyberslate-host app-check ID`, with CYBERSLATE_DIR and CYBERSLATE_HOME set)
starts an app's newest version once with no screen, as opening it would (its own process, its namespace, its uid),
until its first frame; taps it at each X,Y in turn (design units, eight at most), as a finger would; then starts it
once more as its sleep face if it offers one; and prints one line of JSON:

    {"ok":1,"ms":46,"ops":4,"kinds":"clear 1, header 1, text_box 1, button 1","texts":["Dice","1","Roll"],"cut":[],
     "tones":{"black":4,"white":96},"png":"first.png",
     "taps":[{"x":379,"y":945,"hot":1,"ms":12,"ops":4,"kinds":"…","texts":[…],"cut":[],"tones":{…},"png":"tap-1.png"},
             {"x":379,"y":500,"hot":-1,"same":1}, {"x":40,"y":44,"hot":9000,"closed":1}],
     "sleep":{"ok":1,"ms":42,"ops":2,"kinds":"clear 1, disc 1","texts":[],"cut":[],"tones":{"black":5,"white":95},"png":"sleep.png"}}
    {"ok":0,"error":"NameError: name 'TITLE' is not defined","where":"File \"…/main.py\", line 17, in draw","log":"…"}

- **"cut"**: lines of text that don't fit where they were put. **"tones"**: the share of the frame nearest each of
  the SDK's greys (black, dark, gray, light, pale, white), in percent: `{"black":100}` is a screen nobody can read.
  **"png"** (with `--png DIR`): the frame as a picture, half size, in DIR (first.png, tap-N.png, sleep.png; the last
  check's are removed first).
- **A tap** is answered with the frame it led to, or `"same":1` (nothing drew), `"closed":1` (the app asked to be
  closed: the later taps aren't done), or the handler's `"error"` and `"where"` (exit 1, the traceback in "log").
  `"hot"` is the touch area found under it (−1 none, 9000 the header's Back).
- **A checked app never sees its real data**: its data folder for the check is `CYBERSLATE_HOME/.check/ID`, emptied before
  each check. What a check reports goes to a model, and its taps press the app's buttons (Reset, Delete): neither may
  touch what the user keeps in the app. So a check always shows a first start.
- Every frame is drawn into a buffer of the check's own, never the panel. Nothing the app asks for besides drawing is
  done (no Wi-Fi turned on, no request sent, no toast), nothing is marked bad or kept as good, and what it offers (its
  sleep face, its settings) is noted as at any start. An app that draws nothing in 8 s is stopped ("a loop that
  doesn't end?", where it was in its log).

The Vibe code app's agent calls it as its `check` tool (`app.app_check(id, done, taps)`, a child of rossini: the loop
isn't held; its pictures land in the asking app's `data/.checks/`, and `agentkit.picture(path)` makes one a block of a
tool's result); by hand it is the quickest look at an app just copied to the Kindle.

## The dev loop

On the Mac (the host build runs the same Python, `/opt/homebrew/bin/python3.14`, with `-B`, so it writes no
`__pycache__` into the repo):

1. `tools/build.sh --host BUILD_DIR`, then `BUILD_DIR/cyberslate-host shot ID+SCREEN… out.png`. This draws a
   screen through the real protocol. `tools/shots.sh` includes the app's screens; compare them before and after.
2. `python3 -I tools/drive.py ID tap X Y … shot out.png` drives it by taps (`Slate` in a test). The test is
   `tests/ID-test.py`; `tools/check.sh` runs every one. `tests/pyapp-test.py` checks the safety nets above.
3. The guide: `docs/guide/src/ID.md` and `python3 -I tools/guide.py ID` (`--check` after a change).
4. When something fails, read `HOME/logs/pyapp-ID.txt`: the drive harness's home, or the shots' temp one.

On the Kindle:

1. `tools/deploy.sh` (the app's files are class `p`: no restart needed, the next open runs them). The interpreter
   is `tools/deploy-python.sh` (once).
2. A screen without touching the panel: `CYBERSLATE_HOME=/tmp/h CYBERSLATE_PY_TRACE=1 /mnt/us/cyberslate/bin/cyberslate shot
   ID+SCREEN /tmp/h/x.png` over `tools/kssh`, with seed data copied into `/tmp/h/ID/`.
3. Its log is `/mnt/us/cyberslate/logs/pyapp-ID.txt`.

## Keeping startup fast

The Kindle Basic's ARM CPU and FUSE flash punish eager imports and uncached scans. Keep first-frame latency under ~100 ms
from the warm Python by following five habits:

1. **Keep `main.py` top-level imports to the warm set.** The warm Python (`py/zygote.py`) preloads `slate`, `kit`,
   `agentkit`, `run`, `json`, `math`, `random`, `re`, `struct`, `time`, `traceback`, `datetime`, `textwrap`, `select`,
   and `typing` once at boot so importing them costs ~0 ms. Import everything else inside the method or screen that uses
   it:
   - Heavy stdlib modules: `shutil` (~90 ms on the Basic), `urllib.parse` (~45 ms), `xml.etree.ElementTree`, `hashlib`,
     `secrets`, `threading`, `subprocess`, `uuid`, `copy`, `html.parser`.
   - Heavy SDK modules: `scene`, `sceneplay`, `web`, `voiceover`.
   - Secondary screens and feature modules (editors, settings, sync engines, builders): import inside tap/push/goto
     handlers so opening the home screen loads only what the home screen draws.
2. **Draw cached state first, then defer work with `app.after_frame(fn)`.** Never start network syncs (`app.https`,
   `run_sync`), `app.models()`, or secondary directory scans synchronously in `setup()` or `enter()` before the first
   frame. Render what is cached on disk, and schedule refreshes with `self.app.after_frame(...)` so `rossini` gets the
   first frame immediately.
3. **Cache directory scans in `app.data/.<name>_index.json`.** When a home screen lists a folder of artifacts, scenarios,
   tracks, or sittings, avoid opening and JSON-parsing every file on every open. Store the summary fields in a dotfile
   index inside `app.data/` validated per entry on `(st_size, st_mtime_ns)` (falling back to a full scan only for changed
   or missing entries). Keep index files in `app.data/`, never inside content subdirectories that tests enumerate.
4. **Batch text measurements and avoid needless redraws.** Prefer `d.text_box` (zero IPC) over `d.text` when you don't
   use the returned x. Before drawing a loop of cards or list rows, call `app.text_lines_many`, `app.text_w_many`, or
   `app.fit_text_many` (in `kit.ListScreen`, override `measure(items)`). When a background sync finishes with no actual
   changes, skip rewriting unchanged JSON files and skip calling `redraw()`.
5. **Precompile `.pyc` for read-only core apps.** Core `pyapps/ID/` folders are mounted read-only inside app jails, so
   an app process cannot write `.pyc` files itself. `tools/deploy.sh` byte-compiles every swapped `.py` file on
   deploy, and `py/zygote.py` compiles any stale `.pyc` in `py/` and `pyapps/` on boot while root.

## Costs and limits (measured on the Basic)

- **Opening**: started cold, the first frame comes 0.26–0.40 s after the start for Quizme and Eyeball and 0.3–0.6 s for
  Journal. The interpreter runs from `/mnt/base-us/python3`, the ext4 under `/mnt/us`'s FUSE, which starts in
  0.12 s instead of 0.28 s. From the warm Python (ready ~1–2 s after rossini starts; it holds 12 MB while it waits):
  Quizme ~32 ms, Debate ~24 ms Python work, Journal ~98 ms, Academy ~115 ms total to first frame. `deploy.sh`
  and `zygote.py` keep `.pyc` compiled so deployed core apps never pay source-compile latency at open.
- **Speed**: a frame takes 3–17 ms including its measures. A tap is answered within the 400 ms rossini waits.
  Pure-Python loops are slow: 1M steps take 2.9 s, 17× slower than Lua. Per-pixel work doesn't belong in an app; send
  shapes.
- **Imports**: `shutil` costs ~90 ms, `urllib.parse` ~45 ms, `hashlib` ~21 ms, `traceback` ~400 ms (preloaded in the warm
  Python), and `asyncio` ~1.2 s. Import heavy modules where they're used.
- **Line size**: one op line is limited to 16 KB (slate cuts a longer string and logs it), and a measure question to
  40 texts (slate splits).
- **No ssl module**: the Python has no OpenSSL; `app.https` is the way to the web over TLS.
- **Not yet there**: sliders.
- **Drag measurements**: Eyeball's drag frames on the Basic (injected swipes) run at 5.8 fps, with 161 ms of ink and
  4 ms of drawing (matching C at 5–6 fps, 160 ms), and 275–370 ms lag vs. 180–230 ms for C with finger input (not yet
  compared like for like).
