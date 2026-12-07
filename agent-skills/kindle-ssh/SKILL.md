---
name: kindle-ssh
description: Install key-only Dropbear SSH + mDNS (kmdns) + power-button sleep watcher (pwrkey) onto an already-jailbroken Kindle from source.
---

# Kindle SSH Bringup (Source-Only)

Sets up key-only SSH on port `2222` on a jailbroken Kindle without modifying the read-only rootfs and without running anything at boot. See `references/how-it-works.md` for architecture details (FAT32 `authorized_keys` staging, iptables rules, powerd wake lock).

## Steps

1. **Generate a local Ed25519 keypair:**
   ```sh
   tools/init-ssh.sh cyberslate.local
   ```
2. **Cross-compile `dropbearmulti`, `kmdns`, and `pwrkey` from source:**
   ```sh
   tools/build-sshd.sh .build/sshd
   ```
   *(Builds static ARMv7 musl binaries into `bin/sshd/` — nothing prebuilt is shipped in git.)*
3. **Copy files onto the Kindle over USB (mass storage or MTP):**
   - Create `/mnt/us/sshd/` and copy:
     - `device/sshd/sshd.sh`
     - `bin/sshd/dropbearmulti`
     - `bin/sshd/kmdns`
     - `bin/sshd/pwrkey`
     - `ssh/authorized_keys`
   - Optional custom hostname: write `mykindle` to `/mnt/us/sshd/name` (default: `cyberslate` → `cyberslate.local`).
   - Copy `device/scriptlets/ssh.sh` into `/mnt/us/documents/`.
4. **Start SSH on the Kindle:**
   Disconnect USB, connect to Wi-Fi, and tap **SSH** in the Kindle Library.
   Status and IP are written to `/mnt/us/sshd/STATUS.txt` and `/mnt/us/sshd/ssh.txt`.
5. **Verify from your workstation:**
   ```sh
   tools/kssh cyberslate.local 'uname -a; id'
   ```
   If `.local` mDNS does not resolve on your network, pass the Kindle's IP directly (`tools/kssh 192.168.x.y`) and save it in `ssh/host`.
6. **Safety:**
   - Password authentication is compiled out (`DROPBEAR_SVR_PASSWORD_AUTH 0`).
   - Firewall opens port 2222 / UDP 5353 only while SSH is running.
   - Auto-stops after 2 hours or on a short power-button tap.
