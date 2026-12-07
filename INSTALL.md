# Installing CyberSlate (Agent-Guided BYOK Procedure)

CyberSlate does not ship prebuilt binaries or an automated installer. This procedure is designed to be followed step-by-step by a **human + coding agent** working together.

---

## Prerequisites

- **Kindle:** Bring Your Own Kindle (**BYOK**), **already jailbroken** (able to run Library scriptlets or KUAL/root shell) with **OTA updates disabled**.
  - **Reference hardware:** Kindle Basic 2024 (`rossini`, MediaTek MT8110, 1072×1448 @ 300 dpi, MTP-only USB).
  - **Other Kindles:** Supported via agent-assisted adaptation in Step 4 ([docs/porting-other-kindles.md](docs/porting-other-kindles.md)).
- **Workstation (macOS or Linux):**
  - `zig` (0.13+ — used as the cross-compiler for static ARMv7 musl and glibc 2.20 binaries)
  - `cc` (Clang or GCC, for local `--host` preview/tests)
  - `python3` (3.11+, for host tests, guide generation, and building cross-CPython)
  - `curl`, `git`, `tar`, `bzip2`, `ssh-keygen`, `ssh`
  - `docker` — required on Kindle Basic 2024 to build the Bluetooth headset-mic kernel module (`src/kmod/rossini_sco.c`, core for Voice Mode, Dictation, Journal voice memos, Debate, and Talk).

---

## Step 1 — Verify Host Build Locally

Confirm your workstation toolchain works before touching the Kindle:

```sh
tools/build-rossini.sh --host .build/rossini
tools/check.sh --quick
```

Expected result: `build --host ok`, all device scripts pass `sh -n`, and 152 screenshots render with `0 failed`.

---

## Step 2 — Generate Your Local SSH Key & Build SSH Server Binaries

Generate a per-workstation Ed25519 keypair (kept locally in gitignored `ssh/`):

```sh
tools/init-ssh.sh
```

Cross-compile key-only Dropbear (`dropbearmulti`), the mDNS responder (`kmdns`), and the power-button watcher (`pwrkey`) from verified upstream sources into `bin/sshd/`:

```sh
tools/build-sshd.sh .build/sshd
```

---

## Step 3 — Establish Key-Only SSH on Your Jailbroken Kindle

Follow `agent-skills/kindle-ssh/SKILL.md` to copy the SSH bundle to your Kindle over USB (mass storage or MTP):

1. Create `/mnt/us/sshd/` on the Kindle and copy into it:
   - `device/sshd/sshd.sh`
   - `bin/sshd/dropbearmulti`
   - `bin/sshd/kmdns`
   - `bin/sshd/pwrkey`
   - `ssh/authorized_keys` (your local public key from Step 2)
2. Copy `device/scriptlets/ssh.sh` (or a minimal start scriptlet `KSSH_CARD=1 sh /mnt/us/sshd/sshd.sh start`) into `/mnt/us/documents/`.
3. Disconnect USB, make sure Wi-Fi is connected, and tap the **SSH** scriptlet in your Kindle Library.
   Each CyberSlate automatically advertises `cyberslate-XXXX.local` (last 4 characters of `/proc/usid`, lowercase — shown on the SSH card and in `/mnt/us/sshd/STATUS.txt`). Save that hostname in `ssh/host` (or override it by writing a custom name to `/mnt/us/sshd/name` on the Kindle).
4. Verify SSH connectivity from your workstation:
   ```sh
   echo cyberslate-XXXX.local > ssh/host
   tools/kssh 'uname -a; cat /etc/version.txt'
   ```
   *(If mDNS `.local` doesn't resolve on your network, save the Kindle's IP from `/mnt/us/sshd/STATUS.txt` in `ssh/host` instead.)*
5. **Confirm OTA updates are blocked** before proceeding (check `/usr/bin/otaupd` / `/usr/bin/otav3` are disabled or renamed by your jailbreak).

---

## Step 4 — Probe Hardware & Adapt If Not Basic 2024

Run a read-only hardware probe over SSH:

```sh
tools/kssh 'echo "=== CPU ==="; grep -E "Hardware|model name" /proc/cpuinfo | head -4; \
echo "=== USID ==="; cut -c1-4 /proc/usid 2>/dev/null; \
echo "=== FB ==="; fbset 2>/dev/null || cat /sys/class/graphics/fb0/virtual_size /sys/class/graphics/fb0/rotate 2>/dev/null; \
echo "=== INPUTS ==="; grep -E "^N:|^H:" /proc/bus/input/devices; \
echo "=== POWER ==="; ls /sys/class/power_supply/ /sys/class/backlight/ 2>/dev/null; \
echo "=== BT ==="; ls /usr/lib/libace_bt.so* /usr/lib/libbsa.so* 2>/dev/null'
```

- **Kindle Basic 2024 (`G6G3`, `MT8110`):** Works out of the box — continue to Step 5.
- **Any other Kindle model:** Have your coding agent read [docs/porting-other-kindles.md](docs/porting-other-kindles.md) and `agent-skills/cyberslate-porting/SKILL.md`. CyberSlate discovers input devices, battery sysfs, and screen rotation at runtime, but non-Basic models may need:
  - CPU target adjustment (`-mcpu=cortex_a9` for older i.MX6 devices)
  - Input device name tokens in `src/toolkit/sys.c` (`dev_input`) and `src/system/watch.c`
  - Panel rotation/stride or front-light/warmth sysfs paths in `src/system/light.c`
  - Skipping Basic-only ACE Bluetooth helpers in `tools/deploy-rossini.sh`

---

## Step 5 — Cross-Compile & Deploy CyberSlate

1. **Build CyberSlate + all helpers** (fetches & checksums FBInk, BearSSL, FAAD2, libsbc, RNNoise once into `.build/rossini`):
   ```sh
   tools/build-rossini.sh .build/rossini
   ```
2. **Build hostapd** (for Web Config / Piggyback / Audiobook upload over the Kindle's own Wi-Fi):
   ```sh
   tools/build-hostapd.sh .build/hostapd
   ```
3. **Build & deploy CPython 3.14.7** (required for Calendar, Journal, Photos, Debate, Talk, Vibe Code, Quizme, Bitcoin, Eyeball):
   ```sh
   tools/build-python.sh .build/python
   tools/deploy-python.sh
   ```
4. **Build the Bluetooth headset-mic kernel module** *(Basic 2024 — core for Voice Mode, Dictation, Journal voice memos, Debate, and Talk; requires Docker)*:
   ```sh
   tools/build-kmod.sh
   ```
   *(Pulls `/proc/config.gz` and stock `.ko` CRCs from your Kindle over SSH once into `.build/kmod/`, fetches Amazon's checksummed 5.19.6 GPL kernel source, compiles `bin/rossini_sco.ko` inside Docker with `gcc-4.9`, and verifies MODVERSIONS CRCs + vermagic before deploying. First kernel build takes ~25 min on Apple Silicon, faster on x86_64 Linux; subsequent module builds take seconds.)*
5. **Deploy CyberSlate over SSH:**
   ```sh
   tools/deploy-rossini.sh --no-build
   ```
   *(First deploy: pass `--dry` first to preview the file list, then deploy.)*
6. **Launch CyberSlate:**
   ```sh
   tools/kssh 'sh /mnt/us/rossini/launch.sh apps'
   ```
   Optional: enable the swipe-up-from-bottom gesture watcher at boot (`Settings › Start up` or `tools/kssh 'sh /mnt/us/rossini/autostart.sh on'`).

---

## Step 6 — Configure AI & Optional Services

Open **Apps › Settings › Web Config** on your Kindle and scan the QR code from your phone (works over home Wi-Fi or the Kindle's own ad-hoc network) to configure:
- **Self-hosted AI / Audio server** (OpenAI-compatible `LLM_URL` + `API_KEY`, plus optional STT/TTS endpoints)
- **Optional Anthropic API key** (`claude.env`, per-chat opt-in only — never the default)
- **Optional Tavily web search key** (`search.env`)
- **Calendar & To-do** (iCal feeds, Google Apps Script, CalDAV)

No secrets live in the repository; all keys are stored root-only under `/var/local/rossini/` on the Kindle.
