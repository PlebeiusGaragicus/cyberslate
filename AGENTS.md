# AGENTS.md — CyberSlate Agent Instructions

Welcome! Start by reading `README.md` (repository layout) and `INSTALL.md` (BYOK setup procedure).

## First-Time Setup for a User (BYOK)

If the user cloned this repository to install CyberSlate on their jailbroken Kindle:
1. Follow `INSTALL.md` and `agent-skills/cyberslate-setup/SKILL.md` step by step.
2. Never ship or commit binaries (`bin/`, `.build/`, `ssh/` are gitignored). Build every binary from source with `zig cc`.
3. Never run a jailbreak or re-enable Amazon OTA updates (`otaupd`/`otav3`).
4. If the user's Kindle is not a **Kindle Basic 2024 (`rossini`)**, run the read-only hardware probe in `INSTALL.md` Step 4 and use `docs/porting-other-kindles.md` + `agent-skills/cyberslate-porting/SKILL.md` to adapt runtime detection cleanly on a local branch.

## Hard Safety & UX Rules

- **Guaranteed way back to stock Kindle UI:** With Start up › Apps, CyberSlate is an X window over Amazon's UI. With Start up › CyberSlate only (`device/startup.sh`), Amazon's UI and daemons are held back at boot and ours run (`docs/rossini-own-stack.md`): its boot-once failsafe, the `KINDLE` file and the guard are the way back, and no change may weaken them. Never `stop lab126_gui` any other way.
- **Bluetooth pairs only when asked:** `rossini-btd` makes a link key, and takes a link from a device it doesn't know, only for the address a `pair` / `connect` command named (`pair_allowed`). Nothing is confirmed automatically.
- **Read-only rootfs:** Writes to `/` (`mntroot rw`, `/etc/upstart/…`) only for user-requested features (`autostart.sh`), always reversible.
- **No single-tap delete anywhere:** Every destructive delete/reset opens a popup confirmation card in the opposite vertical half from the trigger tap (never a second tap in the same spot):
  - C apps: `ui_confirm()` (`src/toolkit/ui.h`, `.blur = 1`)
  - Python apps: `kit.Confirm.ask()` + `kit.trash_button()` (`py/kit.py`)
- **Tap highlight matches drawn button shape:** Use `hot_shape()` whenever a touch rect exceeds the drawn border.
- **Glibc helpers (`src/daemons/`, `src/audio/`, `src/sidecars/`):** Target `arm-linux-gnueabihf.2.20` and must never import stdio data symbols (`stdout`, `stderr`, `stdin`) — `tools/build-rossini.sh` enforces this with `strings`.
- **Zero compiler warnings** on both `--host` and ARM builds.
- **Target BusyBox `ash`** (not bash) for all scripts in `device/`. Validate with `sh -n`.
- **Never touch `/mnt/us/rossini/vibe/` user apps on deploy:** `tools/deploy-rossini.sh` never deletes on-device vibe-coded apps or overwrites user-modified files tracked in `.shipped`.

## Build, Test & Guide Loop

- **Host preview build:** `tools/build-rossini.sh --host .build/rossini` → `.build/rossini/rossini-host`
- **Quick check (build + `sh -n` + 152 screenshots):** `tools/check.sh --quick`
- **Full check (+ all tap tests):** `tools/check.sh`
- **Kindle ARM cross-compile:** `tools/build-rossini.sh .build/rossini` → `bin/rossini` + glibc helpers
- **BT headset-mic kernel module (Basic 2024, Docker):** `tools/build-kmod.sh` → `bin/rossini_sco.ko` (fetches `/proc/config.gz` + stock `.ko` CRCs over SSH)
- **SSH server binaries (from source):** `tools/build-sshd.sh .build/sshd` → `bin/sshd/{dropbearmulti,kmdns,pwrkey}`
- **Deploy to Kindle:** `tools/deploy-rossini.sh [--no-build] [--dry] [HOST]`
- **Commit at phase completion:** Once a phase or milestone is finished and verified (tests + `tools/check.sh` green, zero warnings), commit cleanly to `main` without waiting to be asked.
- **User guide & showcase site (release-only):**
  - **Skip updating `docs/guide/` and regenerating screenshots during normal UI/feature changes.**
  - Only regenerate feature pages (`docs/guide/src/APP.md` via `python3 -I tools/guide.py APP`) and rebuild the showcase site manifest (`python3 -I tools/build-site.py`) when cutting a specific release / version bump (or when explicitly requested).
  - When cutting a release, preview the site before pushing (`python3 -m http.server -d site 8765`, then `http://127.0.0.1:8765/`).
- **Adding apps:** See `docs/writing-an-app.md` (C) and `docs/writing-a-python-app.md` (Python). Core apps live in `src/apps/` or `pyapps/` (Apps Page 1, ending with Settings); vibe-coded apps live in `vibe/` (Apps Page 2, after Vibe Code).
