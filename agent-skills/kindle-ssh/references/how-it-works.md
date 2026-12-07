# How kindle-ssh works

Read this when something in SKILL.md fails in a way the troubleshooting table doesn't cover, or before changing
the scripts. Source of truth: `scripts/kindle-ssh.sh` (it's commented).

## On the Kindle

| Path | What |
|---|---|
| `/mnt/us/documents/kindle-ssh.sh` | The scriptlet and the server manager. A Library tap runs it with no arguments (toggle). Over SSH: `start`, `stop`, `restart` (detached: safe from inside a session), `status`, `sync-keys`. |
| `/mnt/us/kindle-ssh/` | `dropbearmulti`, `kmdns`, `pwrkey`; settings `authorized_keys`, `password.hash`, `keyonly`; `STATUS.txt`, `log.txt`. |
| `/var/local/kssh/ed25519` | The host key, made on the first start. Persistent, so the fingerprint stays the same. |
| `/var/run/kindle-ssh/` | RAM: the binaries' running copies, pids, `port`, the shadow copy, `ctl.sh` (a copy of the script used by the watchdog and the button watcher). |
| `/var/run/kindle-ssh-keys/` or `/dev/kindle-ssh-keys/` | RAM: dropbear's copy of `authorized_keys`. |

## Start, step by step

1. Stops anything left from a previous run; refuses if the port (default 2222, or `KINDLE_SSH_PORT`) is taken.
2. Copies the binaries to RAM and runs them from there: `/mnt/us` may be `noexec` on some firmware, and nothing
   should hold files open on the USB storage (USB drive mode has to unmount it).
3. Wi-Fi: if there's no address, sets `com.lab126.cmd wirelessEnable 1` and waits up to 20 s.
4. Host key: `dropbearkey -t ed25519 -f /var/local/kssh/ed25519` if missing.
5. `authorized_keys`: dropbear refuses keys unless every directory up to `/` is root-owned and not group/other
   writable, and `/mnt/us` is FAT32 (everything writable). So the file is copied to the first of
   `/var/run/kindle-ssh-keys`, `/dev/kindle-ssh-keys` whose whole path passes (`ls -ldnL`, since some BusyBox
   builds lack `stat`).
6. Login mode:
   - `keyonly` present **and** at least one key: `dropbear -s -g` (no passwords). With no keys the flag is
     ignored, so you can't lock yourself out.
   - Otherwise, password: root's hash comes from `password.hash`, or the bootstrap hash below. The stock root
     account is locked (`root:!` in `/etc/shadow`) and `/` is read-only, so the script writes a copy of
     `/etc/shadow` with root's hash replaced into `/var/run/kindle-ssh/shadow` and **bind-mounts it over
     `/etc/shadow`** (or `/etc/passwd` on a device without a shadow file). `stop` unmounts it; a reboot drops it.
     dropbear (static musl) reads it with `getspnam()` and checks with `crypt()` ($1$/$5$/$6$).
7. Starts `dropbear -D <keys dir> -r <host key> -p <port> -P <pid> -K 30`.
8. Firewall: Amazon's iptables policy drops inbound connections, so `iptables -I INPUT -p tcp --dport <port> -j ACCEPT`
   (and UDP 5353 for mDNS) are inserted, and deleted again on stop.
9. `kmdns kindle` answers mDNS for `kindle.local` with wlan0's address.
10. Keeps the Kindle awake (`lipc-set-prop com.lab126.powerd preventScreenSaver 1`): otherwise powerd suspends it
    mid-session. That hold also makes powerd ignore the power button, so a watcher (`pwrkey watch`, which tells a
    tap from Amazon's restart-menu hold) stops SSH on a tap and presses the button for powerd, so the Kindle sleeps.
11. A detached watchdog stops everything after 2 hours (`start-stop-daemon -b`, falling back to `setsid`/`nohup`).
12. Writes `STATUS.txt` and, for a Library tap, draws a card with FBInk for 15 s, then repaints Amazon's UI.

`stop` undoes all of it. If another of the project's SSH servers is running (`/var/run/kssh.pid`), it leaves the
shared keep-awake hold and that server's mDNS rule alone.

## The bootstrap password

`jailbrokenkindle`, stored as `openssl passwd -6 -salt kindlessh jailbrokenkindle`:

```
$6$kindlessh$uxKoRfQHGijiEm/FF7ZzbxaTqcfLyeEtasTe9CotiC0CAWtRv/ffL7VLlpBX2/F3uaoQ3tZR9EvmH.KMGW/I7.
```

It is public on purpose: it only exists so an agent can get in once. `secure.sh` replaces it immediately.
`secure.sh --password` hashes the new password with `openssl passwd -6` on the host (OpenSSL 3; macOS's LibreSSL
lacks `-6`), or with BusyBox `cryptpw`/`mkpasswd -m sha512` on the Kindle.

## Host side

- `connect.sh`: `ssh -p 2222` with `UserKnownHostsFile=$KINDLE_SSH_HOME/known_hosts`,
  `StrictHostKeyChecking=accept-new`, keepalives. With `id_ed25519` present it uses the key (`BatchMode`);
  otherwise it uses `SSH_ASKPASS=askpass.sh` + `SSH_ASKPASS_REQUIRE=force` (OpenSSH 8.4+), which needs no tty.
  `KINDLE_SSH_USE_PASSWORD=1` forces the password even when a key exists.
- `secure.sh`: key → verify → `keyonly`/`password.hash` → `kindle-ssh.sh restart` (detached; the server comes
  back on the same port, remembered in `/var/run/kindle-ssh/port`) → verify.

## The binaries (`assets/`)

| File | SHA-256 | Built from |
|---|---|---|
| `dropbearmulti` | `12990eb4b30aeb4e161dfc924343dc8ecee97aa3cdf1956a4daefdcb72d797d9` | dropbear 2026.94 (tarball SHA-256 `e098034a843699200c8c977a991fff73159735bf795d5f72ef672c41a6b1ae81`, matching https://matt.ucc.asn.au/dropbear/releases/SHA256SUM.asc) |
| `kmdns` | `b06d8fd937726ddeb30e8d4becebe087add602c1b05ba9ffaf53c5fa05e815e6` | the repo's `sshd/kmdns.c` (Cortex-A9 build, 2026-11-05) |
| `pwrkey` | `975b0956f9942cd4d7a5c6aec5b39413b0266afe865cfa058492f9d41d6aede3` | the repo's `sshd/pwrkey.c` (Cortex-A9 build, 2026-11-05) |

Check with `shasum -a 256 assets/*`. dropbear build (zig as the cross compiler, in a scratch directory):

```sh
cat > localoptions.h <<'EOF'
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DROPBEAR_SFTPSERVER 0
#define DROPBEAR_DEFPORT "2222"
EOF
CC="zig cc -target arm-linux-musleabihf -mcpu=cortex_a9" AR="zig ar" RANLIB="zig ranlib" \
  ./configure --host=arm-linux-musleabihf --enable-static --disable-zlib --disable-lastlog --disable-utmp \
  --disable-utmpx --disable-wtmp --disable-wtmpx --disable-pututline --disable-pututxline --disable-pam
make PROGRAMS="dropbear dropbearkey scp" MULTI=1 STATIC=1 LDFLAGS=-s
```

kmdns and pwrkey: `zig cc -target arm-linux-musleabihf -mcpu=cortex_a9 -static -Os -s -Wall -Wextra -o X X.c`.
Build for **Cortex-A9**, not A7: A7 builds use instructions the Paperwhite 4's i.MX6 lacks and die with
"Illegal instruction" (2026-11-05). A9 builds also run on newer Kindles.

## Tested on

- Kindle Paperwhite 4 (10th gen), firmware 5.18.1.1.1, Sanctuary jailbreak, 2026-11-05: password login, wrong
  password refused, `secure.sh` (key-only and `--password`), restart on a non-default port, toggle on/off from a
  tap, stop cleanup (shadow unmounted, firewall rules removed), `kindle.local`. Not yet exercised: a real USB
  install (`install.sh` was tested on a stand-in folder), MTP copying, the power-button tap that stops SSH, and the
  very first start that generates the host key. The bundle's design (firewall,
  keep-awake, path checks) came from the project's key-only server, used on a Paperwhite 2, an Oasis 3 and a
  Kindle Basic 2024.
