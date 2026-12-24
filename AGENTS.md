# AGENTS.md

CyberSlate is a C system (the shell and the daemons, `src/`) under apps that are Python on its SDK (`py/`, `pyapps/`,
`vibe/`; the C apps in `src/apps/` until each is ported), drawn straight to `/dev/fb0`. What it is meant to do, and
how it is layered to do it, is `docs/device-contract.md`.

It is cyberslate, built for one device: the Kobo Libra Colour (`monza`). The device is named only where the hardware
forces it. The Kindle version is deprecated: it is branch `kindle` and the tags. Nothing is built for it, and what is
left of it in `main` (code, comments, docs) is not extended and goes as each file is rebuilt. Hardware is told apart
at run time by what the kernel calls things, never a model check.

## Never

- Weaken the way back to stock Kobo: `device/kobo-startup.sh`'s boot-once failsafe, the `/mnt/onboard/KOBO` escape
  hatch, the watchdog, Settings › Kobo, the untouched `mmcblk0p11` recovery (`docs/own-stack.md`). Nothing
  autostarts unless the user turned it on.
- Pair with, or take a link from, a Bluetooth device the user didn't ask for (`btd_pair_allowed`).
- Delete on one tap: a delete asks in a popup card (`ui_confirm`, `kit.Confirm.ask`).
- Keep audio playing after its app is left: leaving stops it and saves the position.
- Let an app reach a daemon or `/sys/` except through `src/shell/os.h`.
- Commit a binary: everything is built from source with `zig cc`.
- Let a test or Mac build with a made-up key reach the real Studio: `api.abvstudio.net` bans the home address after
  five 401s. Point it at `127.0.0.1`.
- Use a real Cashu mint or a mainnet seed: testnet, until the user says.
- Overwrite the user's apps on the slate: a deploy never deletes `vibe/ID/` there or a shipped file changed there.

## Build, check, deploy

- Mac: `tools/build.sh --host .build/cyberslate`; look at a changed screen with `cyberslate-host shot APP OUT.png`.
  Device: `tools/build.sh .build/cyberslate-kobo`. Zero warnings.
- `tools/check.sh` (`--quick`, `--bless`) before a commit; run it in the background. It is green: keep it so.
- `tools/deploy.sh`, `tools/kssh` (host in `ssh/kobo_host`: the slate's name, `cyberslate-XXXX.local`, which a
  deploy writes there; never an address, which changes with the network). Logs: `/mnt/onboard/cyberslate/logs/`. Device
  scripts are BusyBox `ash` (`sh -n`); the clock is UTC.

## Code

- The code is the spec. Comments say what and why, as of today.
- A change to the slate's states, light, buttons, touch, pen, radios or what an app may ask is held to
  `docs/device-contract.md`: one owner a thing, and nothing else keeping a copy to decide by.
- The system is being rebuilt against that page, and each step takes code out. What a feature replaces goes with it
  (the old path, its setting, its test), never kept beside it. A test of behaviour that is gone is deleted; one worth
  keeping is rewritten small. The test files that fail as the tree is (most tap the portrait layout) are listed in
  `tests/broken.txt` and not run, so `tools/check.sh`'s total is the state of the tree. That list only shrinks: a
  file leaves it rewritten small or deleted, and nothing is added to it to get a commit through.
- The layers are checked (`tools/layers.py`, in `tools/check.sh`): an app includes the toolkit and `src/shell/os.h`,
  and the system includes no app's header but in the app table. `tools/layers.txt` lists the includes that still
  cross, and only shrinks. What has a tile of its own in Apps is an app; Settings' pages (`src/shell/settings/`) and
  Tickets are the system's own screens and are filed with it.
- Screens are 1024×758 design units, drawn in `draw()`; slow work goes through `spawn()`, never on the loop. A new
  app: `docs/writing-an-app.md` (C), `docs/writing-a-python-app.md` (Python).
- The Vibe app's model learns from the SDK's docstrings, then `pyapps/vibecoder/skills/`, then its `prompt.md`; after
  changing any of them, run `tools/vibe-try.py` and read what the model got wrong.
- `docs/guide/` and `site/` change only when the user cuts a release.
