# The CyberSlate's own stack on the Kindle Basic 2024

With **Settings › Start up › CyberSlate only**, the Basic boots into our app with nothing of Amazon's above the
kernel in charge of the screen, the touch, power, Wi-Fi or Bluetooth. Amazon's signed kernel and boot chain are kept
(the bootloader is locked); its userland is not deleted, only not started, and comes back on demand. The code is the
spec; this page holds what the code can't say: the kernel's behaviour, the contract, what was measured.

## What runs

| Area | Ours | Over | Instead of Amazon's |
|---|---|---|---|
| Screen, touch | `rossini` (`CYBERSLATE_EVDEV=1`: `xfbink.c`, `evdev_input.c`) | `/dev/fb0` (HWTCON), `/dev/input/event1` (`pt_mt`) | Xorg, awesome, blanket, lab126_gui, the Java framework, KPPMainApp, pillow |
| Power, light, battery | `cyberslate-powerd` (`src/daemons/cyberslate_powerd.c`) | `/dev/input/event0` (`bd71828-pwrkey`), uevents, `/dev/frontlight`, `/sys/class/power_supply/bd71827_bat`, `/sys/class/rtc/rtc0`, `/sys/power/state` | powerd, deviced, systemui |
| Wi-Fi, DHCP, clock | `cyberslate-netd` (`cyberslate_netd.c`), `device/dhcp.sh` | `/dev/wmtWifi`, `wlan0`, the stock `wpa_supplicant` binary's control socket, BusyBox `udhcpc`, `ntpdate` | wifid, cmd, tzd |
| Bluetooth, audio out, headset mic | `cyberslate-btd` (`cyberslate_btd.c`, BTstack 1.8.3) | `/dev/stpbt` (HCI H4), `/dev/rossini_sco` (`rossini_sco.ko`), `/dev/uhid` | btmanagerd, acsbtfd, audiomgrd, broadcastd, ipcservicemanager, playermgr |
| Boot, the way back, the watchdog | `device/startup.sh` (`/etc/upstart/cyberslate-startup.conf`) | Upstart's `starting lab126_gui` / `starting framework` | – |

Each daemon is one static musl binary with a line-oriented UNIX socket (`/var/run/cyberslate/{powerd,netd,btd}.sock`,
mode 0660; `BINARY --cmd …` is a one-shot client) and a log under `/mnt/us/cyberslate/logs/` (`cyberslate-powerd.txt`,
`netd.txt`, `btd.txt`). The app talks to a daemon when its socket exists (`powerd_cli.c`, `netd_cli.c`, `btd_cli.c`) and
to Amazon's over lipc otherwise. `config/netd-legacy` and `config/btd-legacy` keep Amazon's Wi-Fi or Bluetooth daemons.

Still Amazon's while ours runs: `wmt_service` (loads the MT6631's firmware), `tizen-mtp` + `volumd` (USB: books by
drag and drop, and the `KINDLE` file below), `udevd`, `lipc-daemon`, `dbus`, `syslog-ng`, `crond` (`tinyrot` and
`loginfo` every 15 min), `session-keeper`, `mdpd`, `tee-supplicant`, and `libtts_engine.so` inside `cyberslate-tts`.

## The way back (the contract every change keeps)

- **Boot once.** The Upstart hook writes `/var/local/cyberslate/boot-arming` before it holds Amazon back; `rossini`
  removes it only after a drawn frame *and* a real touch or key. A boot that finds it (and no
  `/tmp/cyberslate/startup-armed` from the same boot) removes it and stands aside: Amazon's UI, nothing of ours. So a
  ~40 s power-button hold on a slate that doesn't answer leads to Amazon's UI.
- **Asked for before anything is held back:** `/tmp/cyberslate/kindle-chosen`, `/mnt/us/cyberslate/KINDLE` (a file made
  over USB from any computer), `/mnt/us/emergency.sh` (the jailbreak's), missing binaries.
- **The guard** (`startup.sh guard`, every 15 s while awake): starts a daemon that died, opens the app again if it
  died (more than 3 times in a row: Amazon's UI), and starts Amazon's UI when the app's heartbeat
  (`/tmp/cyberslate/heartbeat`) stands still for 180 s. It stands back only while a deploy's stage
  (`/mnt/us/cyberslate/.deploy`) changed in the last 10 minutes.
- **Settings › Kindle** shows `cyberslate splash "Shutdown…"` (with live console steps) and starts
  Amazon's stack on demand (`startup.sh kindle`); swiping up triggers `startup.sh reclaim` directly from `launch.sh`
  (guarded by `/tmp/cyberslate/reclaim.lock`, streaming live steps on `cyberslate splash "Startup…"` with no
  intermediate X11 window) to tear Amazon's stack back down. **Power menu › Turn off / Restart** runs
  `startup.sh poweroff|reboot`, streaming `cyberslate splash "Shutdown…"` while stopping daemons and syncing before
  powering off or rebooting. Automated fallback never invokes `cyberslate splash`.
- The hook must return at once (Upstart waits for it): no loop, no sleep, no network.
- Amazon's own crash counters must not be fed: `lab126_gui.conf` gives up after 3 restarts or 2 reboots ("contact
  customer service"); a job held by `stop --no-wait` on `starting` counts nothing. `KPPMainAppCrashRecovery` counts a
  run shorter than 300 s (`/tmp/kppmainapp_started`): remove that file before stopping `lab126_gui`.
- The PMIC's long press (`PWRON_LONGPRESS`, ~20–40 s) resets the hardware whatever Linux does.

## Power (`cyberslate-powerd`)

- States `active → screenSaver → readyToSuspend → suspended`, told to subscribers as `sleep`, `readyToSuspend`,
  `suspending mem`, `resumed N`, `wake WHY`, `rtc_wake`, `charger_wake`. 10 s in screenSaver, then 4 s of
  readyToSuspend for the radios and the screen to finish, then `mem` to `/sys/power/state` (the write returns at the
  resume).
- The power key's event arrives *after* the resume it caused; powerd drops a press within 1 s of a resume. While the
  app holds `powerkey`, a short press is only told (the app shows its menu and asks for `sleep`).
- **A client's wake** (`rtc +N`) must be set at each `readyToSuspend`: a wake forgets it, and one already past is
  dropped. **The battery watch** arms the alarm on every suspend on the battery (6 h; 2 h at 20% or less; 30 min at
  10% or less), because the gauge is only read awake: its wake tells nobody, lights nothing, reads the gauge twice
  and suspends again. Two readings in a row at 2% or less, or 3460 mV or less, while discharging: `sync`, `poweroff`.
- `/sys/class/rtc/rtc0/wakealarm` shows a pending alarm's time and reads empty once it fired: that is how a resume
  is known to be the alarm's. It takes the RTC's clock (`since_epoch`), not the system's. "0" clears it.
- The light: `/dev/frontlight` ioctls (`_IOW('L', 1, int)` set, `_IOR('L', 2, int)` get, `_IOR('L', 3, int)` max
  2047); levels 0–24 are the table in the source (from `libfrontlight.so`).
- Uevents on the PMIC (`1-004b`): `online` a short push, `offline` a mid push; `HALLSENSOR=opened|closed` the cover.
- **No hibernation.** Amazon's powerd suspends to RAM, wakes itself after an hour and hibernates (`/usr/sbin/snapshot`,
  Falcon, partitions p6/p7). Ours stays in RAM suspend. What that costs: `docs/plan-our-side-only.md` in the lab repo.

## Wi-Fi (`cyberslate-netd`)

- `/dev/wmtWifi` takes `"1"` (station), `"0"` (off), `"A"` (access point, for `hostnet.sh`'s hostapd); Bluetooth is
  untouched by it. `wmt_service` must be running first.
- Networks live in `/var/local/cyberslate/wpa_supplicant.conf` (0600; wpa_supplicant rewrites it at `SAVE_CONFIG` with
  its own umask, so netd starts it with 077). `netd-migrate.sh` fills it once from Amazon's wifid.
- A passphrase goes to wpa_supplicant as typed between quotes: it reads from the first quote to the last, with no
  escapes. An SSID goes hex-encoded. A 64-hex key goes unquoted.
- `dump` never carries a key. Radio modes (`config/radio.conf`) are enforced in the daemon: Boondocking and No
  emissions refuse `on`, `join`, `ensure`.

## Bluetooth (`cyberslate-btd`)

- `open("/dev/stpbt")` powers the MT6631's Bluetooth on and `close()` powers it off; no ioctl. It carries whole H4
  packets. Before `HCI_Reset` the chip wants its address (`0xFC1A`, from `/proc/idme/bt_mac_addr`) and radio table
  (`0xFC79`, from `/proc/idme/bt_mfg`): `btd_stpbt.c`. Controller: Bluetooth 5.2, ACL 6×1021, SCO 1×184, LE 8×251.
  Wi-Fi keeps its link while Bluetooth scans.
- **Who may pair.** The radio answers pages whenever it is on (a paired headset connects by itself), so anything in
  range can try. A new link key is made only with the address a `pair` / `connect` command named, for two minutes
  (`btd_pair_allowed`); an incoming link is taken only from that address or a device in the paired list
  (`incoming_filter`); a keyboard's reports reach `/dev/uhid` only from a paired keyboard. Nothing is confirmed
  automatically outside that window. A headset that lost its key is paired again from Settings › Bluetooth.
- Keys: `/var/local/cyberslate/btstack.tlv` (0600); the list, the slots and the route: `bt-devices.conf`. Bluedroid's
  keys (`/var/local/zbluetooth/bt_config.conf`) are imported once, byte-reversed (Bluedroid stores them MSB first).
- Layout (`src/daemons/`): `cyberslate_btd.c` (lifecycle, HCI/GAP pairing, persistence, connect queue, control CLI),
  `btd_audio.c` (A2DP ring buffers, SBC encoder, `/var/run/cyberslate/a2dp.pcm` server), `btd_profiles.c` (A2DP,
  AVRCP, HFP AG / SCO, HID/uhid, BLE GATT), and `btd_stpbt.c` (H4 transport + MT6631 quirks). `cyberslate` subscribes
  once (`shell.c:radio_main_daemons`) and dispatches radio state, headset updates, voice buttons, and AVRCP media
  buttons over that single control connection.
- Audio in: `/var/run/cyberslate/a2dp.pcm` (framed PCM from `cyberslate-play`, `-tts`, `-noise`, `-tone`; `btd_pcm.h`), one
  SBC encoder per headset. The mic is one eSCO link at a time over `/dev/rossini_sco`; the MT6631 wants the voice
  setting `0x0063` for mSBC (rewritten in `btd_stpbt.c`). `mic open` signals active HFP call state (`+CIEV:2,1`) by
  default (BTstack's call SM when one HFP headset is linked; per-ACL unsolicited `+CIEV:2,1` / `+CIEV:2,0` when two
  are linked) so headset hardware volume buttons always drive SCO speaker gain (`AT+VGS`); `nocall` opts out for raw
  diagnostics. `btd_hfp_call_sm_handler` intercepts `AT+CHUP` while SCO is active and emits `event media <slot> play`
  without dropping the link.
- `/etc/upstart/acsbtfd.conf`'s `post-stop` calls `lipc-set-prop com.lab126.powerd preventScreenSaver 0`, so `startup.sh`
  stops stock Bluetooth before stopping stock `powerd` (otherwise `initctl stop acsbtfd` stalls on lipc and fails).
  During temporary **Settings › Kindle** visits, `rossini watch` skips starting legacy `btstack.sh` unless
  `config/btd-legacy` is set.

## A sleep

At `sleep` the app notes the radios; at `readyToSuspend` (or 100 s asleep, whichever is first) it turns off Wi-Fi if
it was on and Bluetooth if it was on (`radios_off`, `shell.c`): an open `/dev/stpbt` keeps the chip powered through
the suspend. The wake puts back what was cut unless a radio mode holds it; the headsets that were connected
reconnect by themselves (`g_resume_addr`).

Reading what a sleep cost from `logs/battery.tsv`: the gauge's counter stands still in a suspend and the gauge
corrects itself within a minute of the wake, so the sleep's drain is in the step after the wake
(`tools/power-report.py` counts it there). One wake's correction goes either way by tens of mAh: only a mean over
many sleeps is a number.

## Measured

| | Amazon's stack + our window | Ours |
|---|---|---|
| Power on → Apps | 156 s | 49–61 s |
| `MemAvailable` (of 970 MiB) | 556 MiB | 855 MiB |
| Processes, summed RSS | 276, 955 MB | 47, 121 MB |
| The three daemons' RSS | – | 352 kB |
| Wake → first repaint | ~900 ms | 21–34 ms |
| Asleep (the mean of many sleeps) | 1.7 mA over two weeks (hibernates after 1 h) | not known: 4 and 13 mA on the two nights read |

## Checking it

Host tests (in `tools/check.sh`): `powerd-test.py`, `netd-test.py`, `btd-test.py` (a mock H4 controller),
`btd-profiles-test.py` (HFP/SCO/AVRCP/A2DP state machine unit tests), `startup-test.py`, `evdev-test.py`. On the Kindle, over SSH and undone by themselves (in the lab repo's `tools/`):
`startup-probe.sh`, `fbdirect-probe.sh`, `powerd-probe.sh`, `netd-probe.sh`, `btd-probe.sh`.
