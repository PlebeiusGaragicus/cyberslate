# Writing an app for the CyberSlate

The whole contract, with the app to copy: `cyberslate/src/apps/example/app_example.c` ("Tally", ~110 lines, no tile:
`cyberslate example`). It is built, drawn and tap-tested with everything else (`tests/example-test.py`), so it stays true.
Apps can also be written in Python (`docs/writing-a-python-app.md`) using the same screens and rules.

What this is not: there are no classes and no event bus. It is C, one process, one loop. An app is a row in a table
and a few functions the loop calls. That is the SDK; the pieces below are all of it.

## The four places an app touches

| Where | What |
|---|---|
| `cyberslate/src/apps/FAMILY/app_NAME.c` | the app: its screens, its data, its Settings rows (a new family: a new folder, added to `SRC_DIRS` in tools/build.sh) |
| `src/shell/app_apps.c`, `APPS_[]` | one row: `{"id", "Name", "A line about it", icon_fn, util, &first_screen, net, tick, online, .settings = …, .settings_tap = …}` |
| `cyberslate/src/apps/FAMILY/app_NAME.h` | what that row names: `extern Screen NAME_screen;`, the icon, the settings pair. The app includes it, and so does `app_apps.c` |
| `tools/build.sh`, `OURS` | the file's name (not its path: `w NAME` finds it; no two files share a name) |

Nothing else names an app. `cyberslate ID`, the tile, Hidden apps and the Settings page all come from the row.

**What an app includes**: the toolkit (`ui.h`, `cfg.h`, `settings.h`, … in `src/toolkit/`), its own header, and
`src/shell/os.h` for anything of the system's: the network, Bluetooth, the players' buttons, the audio and its volume,
the Light card, the end of a sleep timer, its standby face, the dock, a job that goes on untouched, files from a phone,
a recording's transcript, the models, the shell's own subcommands run in a child, opening another app. No other header
of `src/shell/`, `src/runtime/`, `src/boot/` or the daemons is an app's to include, and the system includes no app's
header but in the app table: `tools/layers.py`, run by `tools/check.sh`, fails on a new one.
`tools/layers.txt` lists every include that still crosses, and only shrinks. What an app needs and `os.h` lacks is added
to `os.h`; what it needs of another app is in that app's own header (`app_books.h`: a book opened in the Reader).

**An app that plays** (Audio, Books' Listen, Pink Noise) also gives the system one row about its player, `OsPlayer` in
`os.h`: what it is called, whether it sounds, how it pauses, its standby face. Its file hands that over with `os_player`
in a `NAME_setup` that `apps_setup` (`app_apps.c`) calls as the shell starts. The headset, the front buttons, standby, a
screenshot's Bookmark and the control center ask the rows, and name no player. A subcommand of an app's own (`os_sub`)
is a line of `apps_sub`, there too.

The row's fields: `util` 0 = a tile in Apps, 1 = in Utilities, -1 = no tile · `net` 1 = opening it turns Wi-Fi on ·
`tick` = called each second whatever is in front (work that outlives its screens: a download, a timer) · `online` =
called when Wi-Fi connects or drops · `settings` / `settings_tap` = its page in Apps (below).

## A screen

```c
Screen example_screen = {.name = "example", .enter = ex_enter, .draw = ex_draw, .event = ex_event};
```

| Field | When | Rule |
|---|---|---|
| `enter` | pushed | load state |
| `draw` | every redraw | draw everything, from state, in design units (1024 × 758). Never refresh here |
| `event` | a tap, swipe, hold, key | change state, then `redraw(RD_FAST)`. `e->hot` is the id of what was tapped |
| `tick` | each second while on top (`tick_ms` for faster: only while something needs it) | cheap; nothing when nothing changed |
| `resume` | the screen above it closed | re-read what that screen may have changed |
| `leave` | popped | free, stop children |
| `.overlay`, `.area`, `.blur` | a card over the screen below | a question or choice card sets `.blur = 1` |

`push(&screen)` / `pop()` move between screens. `header("Title", NULL, 0)` draws the bar with Back (`HOT_BACK`) and
the status box. No swipe goes back: Back is the header's ‹ (and ✕), and the swipe up from
the bottom edge goes home.

## Buttons and the three rules

- **Register what can be tapped** with `hot(id, x, y, w, h, radius)` right after drawing it; `button(id, …)` does both.
- **A press inverts the button's own shape.** Draw an outline (a `ring`, a `round_frame`) and give `hot` the same
  rectangle and radius. A touch area bigger than what's drawn: `hot_shape(id, touch…, drawn…, r)`. Never a `hot`
  larger than the button, never one over a picture (`hot_plain`: no feedback).
- **No single-tap delete.** Anything that deletes or resets asks first in a popup card (blurred behind) whose Delete
  button is not under the finger (`AGENTS.md`). (Some existing screens and the example's Reset still arm on the first
  tap — "Tap again to …" — and act on the second, with any other tap disarming; new screens must use a popup card.)
- **Popups blur what's behind** (`.blur = 1`), except live panels.

## State and settings files

`cfg_path(p, n, "NAME.conf")` → `CYBERSLATE_HOME/config/NAME.conf`; `cfg_get` / `cfg_set` / `cfg_seti` read and write
`KEY=value`. Secrets (keys, passwords) go through `secret_path` (root-only, off the USB drive), never `config/`.
Bigger data: a folder of its own under `CYBERSLATE_HOME` (lists as JSONL, written to a temporary file and renamed:
`write_file` does that). Every path must come from `cs_home` or an environment variable, never a literal
`/mnt/onboard/…`: the Mac build, the shots and the guide run on an invented home.

## Slow work never runs on the loop

- A command: `spawn(cmd, done, ctx)`; `done(status, out, ctx)` is called on the loop when it ends. Then `redraw`.
- A long-lived program (a player, a voice): `helper.h`. `helper_watch` makes the loop read its lines as they come; a
  screen needn't tick to poll it.
- The network: in a child (`spawn` of `curl`, or a `cyberslate SUBCOMMAND` child using `net.h`: `os_sub`). Wi-Fi may be off:
  say so, don't wait.

## Its Settings page (the header's ✦)

```c
double example_settings(double y);        /* draw rows from y with toolkit/settings.h, return the next y */
int example_settings_tap(const Ev *e);    /* a tap on one of them: 1 if it was this app's */
```

Rows: `setting_section`, `setting_row` (name … value ›), `setting_switch`, `setting_choice`. Hot ids start at
`SETTING_HOT0`. The page's frame (tile, name, Open) is the launcher's.

## Proving it works (before a commit)

1. `tools/build.sh --host BUILD_DIR`, then `BUILD_DIR/cyberslate-host shot ID out.png`: look at it.
2. Add its names to `LIST` in tools/shots.sh (`ID`, `ID+inner_screen`, `apps:info:ID`); an inner screen
   opened by name needs a line in `src/shell/cyberslate.c`'s `prog_inner_screen`.
3. A tap test: copy tests/example-test.py (`Slate(app)`, `tap`, `type`, `shot`, `logged`); check files and log lines.
4. `BUILD_DIR=… tools/check.sh`: host build, the layers, vault tests, every screen against the base, and the tests.
5. Its guide page: `docs/guide/src/ID.md` (prose with `> app`, `> tap`, `> shot` lines), `python3 -I tools/guide.py ID`.
6. README's map: one line for each new file.

## Shared helpers vs. per-app code

Shared: screens, hots, the pager and `Scroller`, the keyboard and editor, `apps_field` (one typed line), the date
picker, the players' transport and sleep screen (`src/shell/player_ui.h`), Settings rows (`src/toolkit/settings.h`).
Not yet factored into shared helpers (currently duplicated across apps): the confirm card, back handling, empty
states, the chat view, the row list and title + notes form, and JSONL stores.

## On e-ink

- A framebuffer grab shows what was drawn, not what the panel shows: ghosting and refreshes that didn't land are
  invisible in it. A change to waveforms or flashes is checked by eye on the device.
- A dense area (a graph, pictures) that ghosts on opening is drawn a beat later, alone, without a flash
  (`graph_later` in `src/shell/settings/app_battery.c`). Never wait on `fbink_wait_for_complete` in the tap path.
- A press highlight stays off pictures: an inverted image ghosts onto the next screen (`art_row_hot` in
  `src/apps/audio/app_podcasts.c`).
- Gestures act on release; nothing animates while the finger moves. No live meters or running clocks unless asked;
  the microphone's dot shows wherever it is on.
- A card that asks a choice blurs what's behind (`.blur = 1`); a live panel redrawn at every tap (sliders, pickers)
  doesn't. A delete's card sits in the half of the screen the tap wasn't in.
- Open at once on what was kept; fetch in the background and apply it in one redraw once the screen has been
  untouched for about 2 s (`app.idle_for()`). Never move the layout within 1.5 s of a touch.
- A speed-up must not keep a radio, a link or the CPU awake longer.
