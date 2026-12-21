# AGENTS.md

CyberSlate is a C shell, apps and daemons (`src/`) plus a Python SDK and apps (`py/`, `pyapps/`, `vibe/`), drawn
straight to `/dev/fb0`. Development is Kobo first: `main` builds for the Kobo Libra Colour (`monza`). The Kindle Basic
2024 (`rossini`) version is branch `kindle`; it takes the Kobo's work once that is refined. Kindle code and docs still
in `main` stay until then: don't delete them, don't extend them. Hardware is told apart at run time by what the
kernel calls things, never a model check.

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
- `tools/check.sh` (`--quick`, `--bless`) before a commit; run it in the background.
- `tools/deploy.sh`, `tools/kssh` (host in `ssh/kobo_host`). Logs: `/mnt/onboard/cyberslate/logs/`. Device
  scripts are BusyBox `ash` (`sh -n`); the clock is UTC.

## Code

- The code is the spec. Comments say what and why, as of today.
- How the slate behaves (its three states, the light, buttons, touch, the pen, radios, what an app may ask of the
  system) is `docs/device-contract.md`: a change to any of them is held to it.
- Screens are 1024×758 design units, drawn in `draw()`; slow work goes through `spawn()`, never on the loop. A new
  app: `docs/writing-an-app.md` (C), `docs/writing-a-python-app.md` (Python).
- The Vibe app's model learns from the SDK's docstrings, then `pyapps/vibecoder/skills/`, then its `prompt.md`; after
  changing any of them, run `tools/vibe-try.py` and read what the model got wrong.
- `docs/guide/` and `site/` change only when the user cuts a release.
