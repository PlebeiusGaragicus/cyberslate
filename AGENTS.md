# AGENTS.md — CyberSlate Agent Instructions

Welcome! Start by reading `README.md` (repository layout) and `docs/kobo-libra-colour.md` (hardware & OS architecture).

## Target Hardware & OS | Application Architecture

CyberSlate runs natively as a standalone Linux OS layer on the **Kobo Libra Colour (`monza`, N428 / N428B)** over the stock Linux 4.9.77 kernel and `/dev/fb0` (Kaleido 3 color e-ink) — no jailbreak, no X11, and no vendor UI running underneath (historical Kindle/X11/lipc code is preserved at git tag `last-kindle-support`).

- **OS layer (`src/daemons/`, `src/boot/`, `src/shell/`):**
  - Daemons: `cyberslate-powerd` (power, frontlight 0..100 perceptual LUT, warmth, `light.conf` persistence, `gpio-keys` deep-sleep wake gating, bezel LED, built-in `battlog`, `sleep_prepare`/`sleep_ready` handshake), `cyberslate-netd` (Wi-Fi via `wpa_supplicant 2.9` with WPA3→WPA2 hotspot downgrade & radio-mode enforcement), and `cyberslate-btd` (BTstack A2DP/AVRCP/HFP/HID/BLE with `bt_idle_min` and `no-emissions` enforcement).
  - Single-process event bus (`src/shell/watchers.c` + `src/toolkit/ui.c`): `ui_loop()` polls daemon sockets, direct evdev touch, and `gpio-keys` / Bluetooth keyboards directly via `ui_poll_watch()` (zero forked watcher children, zero runtime input FIFO).
  - Single-owner policies: in-shell screensaver & RTC sync (`shell.c`, `power_state.c`, `sleepscreen.c`), declarative layered light & warmth (`src/boot/light.c`), explicit scoped wake leases (`src/boot/awake.c`), and unified `MediaSession` (`src/shell/media_session.c`).
- **Application boundary (`src/shell/os.h`):** C apps under `src/apps/` talk to hardware and daemons strictly through typed `os_*` services in `src/shell/os.h` (never raw `powerd_cmd`/`netd_cmd`/`btd_cmd` strings or `/sys/` files).
- **Never ship or commit binaries** (`bin/`, `.build/`, `ssh/` are gitignored). Build every binary from source with `zig cc`.

## Hard Safety & UX Rules

- **Guaranteed way back to stock Kobo UI:** `device/kobo-startup.sh` holds back stock Nickel/Hindenburg at boot and runs our stack (`docs/own-stack.md`, `docs/kobo-libra-colour.md`). Its boot-once failsafe (`/opt/cyberslate/boot-arming`, cleared only after first live frame + real user input), the `/mnt/onboard/KOBO` USB escape hatch, the 15 s watchdog guard (which never kills itself), `Settings › Kobo`, and untouched `mmcblk0p11` recovery partition are the way back — no change may weaken them.
- **Bluetooth pairs only when asked:** `cyberslate-btd` makes a link key, and takes a link from a device it doesn't know, only for the address a `pair` / `connect` command named (`btd_pair_allowed`). Nothing is confirmed automatically.
- **No single-tap delete anywhere:** Every destructive delete/reset opens a popup confirmation card in the opposite vertical half from the trigger tap (never a second tap in the same spot):
  - C apps: `ui_confirm()` (`src/toolkit/ui.h`, `.blur = 1`)
  - Python apps: `kit.Confirm.ask()` + `kit.trash_button()` (`py/kit.py`)
- **No background audio:** Leaving an audio app for Apps stops playback and saves the position (`pa_media_leave()`, each C app's `.leave`).
- **Tap highlight matches drawn button shape:** Use `hot_shape()` whenever a touch rect exceeds the drawn border.
- **Glibc helpers (`src/audio/`, `src/sidecars/`):** Target `arm-linux-gnueabihf.2.19` with `rel-contig.lds` and must never import stdio data symbols (`stdout`, `stderr`, `stdin`) — `tools/build.sh` enforces this with `strings`.
- **Zero compiler warnings** on both `--host` and Kobo ARM builds.
- **Target BusyBox `ash`** (not bash) for all scripts in `device/`. Validate with `sh -n`.
- **Never touch `/mnt/onboard/cyberslate/vibe/` user apps on deploy:** `tools/deploy.sh` never deletes on-device vibe-coded apps or overwrites user-modified files tracked in `.shipped`.

## Build, Test & Guide Loop

- **Host preview build:** `tools/build.sh --host .build/cyberslate` → `.build/cyberslate/cyberslate-host` + host daemons
- **Quick check (build + vault + `sh -n` + 156 screenshots):** `tools/check.sh --quick`
- **Full check (+ all host & daemon tests):** `tools/check.sh`
- **Kobo ARM cross-compile:** `tools/build.sh .build/cyberslate-kobo` → `bin/cyberslate` + daemons + glibc 2.19 helpers
- **BT headset-mic kernel module (Kobo MT8113T, Docker):** `tools/build-kobo-kmod.sh` → `monza_sco.ko`
- **Deploy to Kobo:** `tools/deploy.sh [--no-build] [--dry] [HOST]`
- **Commit at phase completion:** Once a phase or milestone is finished and verified (tests + `tools/check.sh` green, zero warnings), commit cleanly to `main` without waiting to be asked.
- **User guide & showcase site (release-only):**
  - **Skip updating `docs/guide/` and regenerating screenshots during normal UI/feature changes.**
  - Only regenerate feature pages (`docs/guide/src/APP.md` via `python3 -I tools/guide.py APP`) and rebuild the showcase site manifest (`python3 -I tools/build-site.py`) when cutting a specific release / version bump (or when explicitly requested).
  - When cutting a release, preview the site before pushing (`python3 -m http.server -d site 8765`, then `http://127.0.0.1:8765/`).
- **Adding apps:** See `docs/writing-an-app.md` (C) and `docs/writing-a-python-app.md` (Python). Core apps live in `src/apps/` or `pyapps/` (Apps Page 1, ending with Settings); vibe-coded apps live in `vibe/` (Apps Page 2, after Vibe Code).
