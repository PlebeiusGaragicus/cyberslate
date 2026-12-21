---
name: cyberslate-setup
description: Step-by-step agent procedure to build and deploy CyberSlate from source onto a user's jailbroken Kindle (BYOK).
---

# CyberSlate Setup Skill (BYOK)

Use this skill when a user asks you to install or deploy CyberSlate onto their jailbroken Kindle.

## Workflow

1. **Check host tools:**
   Verify `zig`, `cc`, `python3`, `curl`, `git`, `ssh-keygen`, `ssh`, and (for Basic 2024 Bluetooth headset mic support) `docker` are available. If `zig` is missing, instruct the user to install Zig 0.13+ (e.g., `brew install zig` on macOS or package manager/tarball on Linux).
2. **Prove host build works first:**
   Run `tools/build.sh --host .build/cyberslate` and `tools/check.sh --quick`. Confirm zero warnings and 0 failed renders.
3. **Generate local SSH key & build SSH binaries from source:**
   - Run `tools/init-ssh.sh` (creates gitignored `ssh/cyberslate_ed25519` + `ssh/authorized_keys`).
   - Run `tools/kindle/build-sshd.sh .build/sshd` (compiles key-only Dropbear, `kmdns`, and `pwrkey` into `bin/sshd/`).
4. **Bring up SSH on the user's jailbroken Kindle:**
   Read `docs/kindle/agent-skills/kindle-ssh/SKILL.md` and guide the user to copy `device/sshd/sshd.sh`, `bin/sshd/{dropbearmulti,kmdns,pwrkey}`, `ssh/authorized_keys` to `/mnt/us/sshd/` and `device/scriptlets/ssh.sh` to `/mnt/us/documents/`. Ask them to tap **SSH** in the Kindle Library, then verify `tools/kssh <host> uname -a`. Save the reachable host in `ssh/host`.
5. **Confirm OTA updates are disabled** and **run the read-only hardware probe** from `INSTALL.md` Step 4.
   - If not a Kindle Basic 2024 (`G6G3` / `MT8110`), load `docs/kindle/agent-skills/cyberslate-porting/SKILL.md` and adapt hardware detection before deploying.
6. **Cross-compile and deploy:**
   - `tools/build.sh .build/cyberslate`
   - `tools/build-hostapd.sh .build/hostapd`
   - `tools/build-python.sh .build/python && tools/deploy-python.sh`
   - **Basic 2024 Bluetooth headset mic (core for Voice Mode, Dictation, Journal memos, Debate, Talk):** `tools/kindle/build-kmod.sh` (requires Docker; fetches `/proc/config.gz` + stock `.ko` from the Kindle over SSH and verifies CRCs)
   - `tools/deploy.sh --no-build --dry` → review with user → `tools/deploy.sh --no-build`
7. **Launch & configure:**
   - `tools/kssh 'sh /mnt/us/cyberslate/launch.sh apps'`
   - Direct the user to **Apps › Settings › Web Config** to set up their self-hosted AI server, Calendar, or optional keys.
