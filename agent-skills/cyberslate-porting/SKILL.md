---
name: cyberslate-porting
description: Guide for adapting CyberSlate to a jailbroken Kindle model other than the reference Kindle Basic 2024 (rossini).
---

# CyberSlate Hardware Porting Skill

CyberSlate targets the **Kindle Basic 2024 (`rossini`)** out of the box and discovers most hardware traits at runtime rather than hardcoding model checks. When a user brings another jailbroken ARMv7 Kindle (Oasis 3, Paperwhite 4/5, Scribe, Colorsoft, etc.), follow this checklist:

## 1. Read the Hardware Differences Reference
Read `docs/porting-other-kindles.md` first — it documents every verified difference found across Basic 2024 (`MT8110`), Oasis 3 (`i.MX7`), Paperwhite 4 (`i.MX6`), and Paperwhite 2.

## 2. Collect the Read-Only Hardware Probe
Over `tools/kssh`, inspect:
- CPU architecture & ISA (`grep -E "Hardware|Features" /proc/cpuinfo`) — i.MX6 devices need `-mcpu=cortex_a9` instead of `cortex_a7`.
- Display panel (`fbset`, `/sys/class/graphics/fb0/rotate`, stride vs width, DPI).
- Input devices (`/proc/bus/input/devices`): touch controller name, power key name, optional page-turn buttons / hall sensor / accelerometer.
- Battery fuel gauge (`/sys/class/power_supply/*/{capacity,status}`) and front light (`/sys/class/backlight/*` or `lipc-get-prop com.lab126.powerd flIntensity`, plus optional warmth `currentAmberLevel`).
- Bluetooth stack (`libace_bt.so` vs Broadcom `libbsa.so`, `btfd`/`btmanagerd`, audio via `libaudioClient`).
- Storage & FUSE quirks (some older Kindles return `EACCES` on `access(X_OK)` for executable files on `/mnt/us`; CyberSlate uses `stat()` + `0111`).

## 3. Targeted Code Touchpoints
- **Input discovery:** `src/toolkit/sys.c` (`dev_input()`), `src/system/watch.c` (swipe-up gesture touch mapping + rotation), `src/system/hwkbd.c` (physical buttons).
- **Display & rotation:** `src/system/xfbink.c` and `src/system/sleepscreen.c` (verify `fb0` stride and `rotate` handling).
- **Front light & warmth:** `src/system/light.c`.
- **Deploy gate & Bluetooth helpers:** `tools/deploy-rossini.sh` (device identification check; omit Basic-only ACE Bluetooth / `rossini_sco.ko` helpers if the device lacks `libace_bt.so` or MT8110 BT-CVSD).
- **TTS voices:** `src/apps/books/speak.c` (`voice_files()` searches stock TTS voice paths).

## 4. Safe Testing on Unfamiliar Hardware
- Always test `tools/build-rossini.sh --host .build/rossini` and `tools/check.sh --quick` first.
- Launch with a bounded test or verify `kill` over SSH restores Amazon's UI cleanly before enabling `autostart.sh`.
- Never write to `/` (`mntroot rw`) until interactive launch, touch alignment, sleep/wake, and clean exit back to Kindle UI are all confirmed.
