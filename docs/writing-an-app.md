# Writing an app for the CyberSlate

The whole contract, with the app to copy: `rossini/src/apps/example/app_example.c` ("Tally", ~110 lines, no tile:
`rossini example`). It is built, drawn and tap-tested with everything else (`tools/example-test.py`), so it stays true.
Written 2026-11-15 on the user's note asking for "a well-defined starting point" for a new application.
An app can also be written in Python (since 2026-11-29): `docs/writing-a-python-app.md`, the same screens and rules.

What this is not: there are no classes and no event bus. It is C, one process, one loop. An app is a row in a table
and a few functions the loop calls. That is the SDK; the pieces below are all of it.

## The four places an app touches

| Where | What |
|---|---|
| `rossini/src/apps/FAMILY/app_NAME.c` | the app: its screens, its data, its Settings rows (a new family: a new folder, added to `SRC_DIRS` in tools/build-rossini.sh) |
| `rossini/src/system/app_apps.c`, `APPS_[]` | one row: `{"id", "Name", "A line about it", icon_fn, util, &first_screen, net, tick, online, .settings = …, .settings_tap = …}` |
| `rossini/src/system/rossini.h` | what that row names: `extern Screen NAME_screen;`, the icon, the settings pair |
| `tools/build-rossini.sh`, `OURS` | the file's name (not its path: `w NAME` finds it; no two files share a name) |

Nothing else names an app. `rossini ID`, `launch.sh ID`, the tile, Hidden apps and the Settings page all come from the row.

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
| `draw` | every redraw | draw everything, from state, in design units (758 × 1024). Never refresh here |
| `event` | a tap, swipe, hold, key | change state, then `redraw(RD_FAST)`. `e->hot` is the id of what was tapped |
| `tick` | each second while on top (`tick_ms` for faster: only while something needs it) | cheap; nothing when nothing changed |
| `resume` | the screen above it closed | re-read what that screen may have changed |
| `leave` | popped | free, stop children |
| `.overlay`, `.area`, `.blur` | a card over the screen below | a question or choice card sets `.blur = 1` |

`push(&screen)` / `pop()` move between screens. `header("Title", NULL, 0)` draws the bar with Back (`HOT_BACK`) and
the status box. No swipe goes back (ticket #183, 2026-12-05): Back is the header's ‹ (and ✕), and the swipe up from
the bottom edge goes home.

## Buttons and the three rules

- **Register what can be tapped** with `hot(id, x, y, w, h, radius)` right after drawing it; `button(id, …)` does both.
- **A press inverts the button's own shape.** Draw an outline (a `ring`, a `round_frame`) and give `hot` the same
  rectangle and radius. A touch area bigger than what's drawn: `hot_shape(id, touch…, drawn…, r)`. Never a `hot`
  larger than the button, never one over a picture (`hot_plain`: no feedback).
- **No single-tap delete.** Anything that deletes or resets asks first, in a popup card (blurred behind) whose Delete
  is not where the finger was: since 2026-12-02 the rule (AGENTS.md). The older way, still in most screens and in the
  example's Reset until they are moved over: the button arms on the first tap ("Tap again to …") and acts on the
  second; any other tap disarms.
- **Popups blur what's behind** (`.blur = 1`), except live panels.

## State and settings files

`cfg_path(p, n, "NAME.conf")` → `KAPPS_HOME/config/NAME.conf`; `cfg_get` / `cfg_set` / `cfg_seti` read and write
`KEY=value`. Secrets (keys, passwords) go through `secret_path` (root-only, off the USB drive), never `config/`.
Bigger data: a folder of its own under `KAPPS_HOME` (lists as JSONL, written to a temporary file and renamed:
`write_file` does that). Every path must come from `kapps_home` or an environment variable, never a literal
`/mnt/us/…`: the Mac build, the shots and the guide run on an invented home.

## Slow work never runs on the loop

- A command: `spawn(cmd, done, ctx)`; `done(status, out, ctx)` is called on the loop when it ends. Then `redraw`.
- A long-lived program (a player, a voice): `helper.h`. `helper_watch` makes the loop read its lines as they come; a
  screen needn't tick to poll it.
- The network: in a child (`spawn` of `curl`, or a `rossini SUBCOMMAND` child using `net.h`). Wi-Fi may be off: say so,
  don't wait.

## Its Settings page (Apps › hold the tile)

```c
double example_settings(double y);        /* draw rows from y with toolkit/settings.h, return the next y */
int example_settings_tap(const Ev *e);    /* a tap on one of them: 1 if it was this app's */
```

Rows: `setting_section`, `setting_row` (name … value ›), `setting_switch`, `setting_choice`. Hot ids start at
`SETTING_HOT0`. The page's frame (tile, name, Open) is the launcher's.

## Proving it works (before a commit)

1. `tools/build-rossini.sh --host BUILD_DIR`, then `BUILD_DIR/rossini-host shot ID out.png`: look at it.
2. Add its names to `LIST` in tools/shots-rossini.sh (`ID`, `ID+inner_screen`, `apps:info:ID`); an inner screen
   opened by name needs a line in cyberslate.c's `prog_inner_screen`.
3. A tap test: copy tools/example-test.py (`Slate(app)`, `tap`, `type`, `shot`, `logged`); check files and log lines.
4. `BUILD_DIR=… tools/check.sh`: both builds, every screen against the base, Bitchit's screens, every tap test.
5. Its guide page: `docs/guide/src/ID.md` (prose with `> app`, `> tap`, `> shot` lines), `python3 -I tools/guide.py ID`.
6. README's map: one line for each new file. NOTES.md: what was learned.

## Shared with Bitchit

A file in `CHIT_FILES` (tools/build-rossini.sh) is also built into the credit chit, which holds keys. A new app is not
in that list: keep it so. If an app needs a change in a shared file, the CyberSlate-only behaviour goes behind a
setting its `prog_init` sets (as `kb_caps_keys`), never a check of the program's name; then `tools/shots-chit.sh`.

## What is shared today, and what is still copied

Shared: screens, hots, the pager and `Scroller`, the keyboard and editor, `apps_field` (one typed line), the date
picker, the players' transport and sleep screen (`player_ui.h`), Settings rows (`settings.h`).
Still copied between apps, to be made shared (docs/open-work.md, section E): the confirm card, back handling, empty
states, the chat view (three copies), the row list and the title + notes form (two each), JSONL stores (four).
Until then: copy from the app named there, and say so in a comment.
