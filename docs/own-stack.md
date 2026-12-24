# The CyberSlate's own Linux stack on Kobo Libra Colour (`monza`)

CyberSlate boots directly onto the Kobo Libra Colour's Linux 4.9.77 kernel and `/dev/fb0` with nothing of Kobo's stock
userland (`nickel`, `hindenburg`) running above the kernel. Stock Kobo binaries are never deleted, only held back by
`device/kobo-startup.sh`, and come back on demand via **Settings › Kobo** or any of the failsafes below.

## What runs

| Area | Ours | Over | Instead of stock Kobo |
|---|---|---|---|
| Screen, touch, buttons, tilt | `cyberslate` (`xfbink.c`, `evdev_input.c`, `hwkbd.c`, `watchers.c`) | `/dev/fb0` (32-bpp Kaleido 3 `hwtcon`), `/dev/input/event1` (`Elan`), `/dev/input/event0` (`gpio-keys` + KX122) | `nickel`, `hindenburg`, Qt |
| Power, frontlight, warmth, battery, LED | `cyberslate-powerd` (`src/daemons/cyberslate_powerd.c`) | `bd71828-pwrkey`, `gpio-keys` Hall + `deepslp_wake_en`, `mxc_msp430.0` (`0..100` LUT), `lm3630a_led/color` (`0..10`), `bd71827_bat`, `rtc0`, `/sys/power/state`, `/sys/class/leds/LED` | Nickel power/light/sleep logic |
| Wi-Fi, DHCP, clock | `cyberslate-netd` (`src/daemons/cyberslate_netd.c`), `device/dhcp.sh` | `/dev/wmtWifi`, `wlan0`, stock `/bin/wpa_supplicant` 2.9 control socket, BusyBox `udhcpc` & `ntpd` | Nickel network manager |
| Bluetooth, audio out, headset mic | `cyberslate-btd` (`src/daemons/cyberslate_btd.c`, BTstack 1.8.3) | `/dev/stpbt` (HCI H4), `/dev/rossini_sco` (`monza_sco.ko`), `/dev/uhid`, `/data/BT_Addr` | Nickel Bluetooth stack |
| Boot, the way back, the watchdog | `device/kobo-startup.sh` (`/etc/init.d/rcS` 2-line hook) | SysV init before `hindenburg &` | – |

Each daemon is a static musl binary with a line-oriented UNIX socket (`/var/run/cyberslate/{powerd,netd,btd}.sock`,
mode 0660; `BINARY --cmd …` is a one-shot client) and logs under `/mnt/onboard/cyberslate/logs/`. `cyberslate` polls
all three subscriber sockets plus evdev touch and `gpio-keys`/keyboard fds directly inside `ui_loop()`
(`src/shell/watchers.c`, zero forked watcher children and zero runtime input FIFO). Applications under `src/apps/`
talk only to typed OS services in `src/shell/os.h`. One owner each: `cyberslate-powerd` has the slate's state and its light,
`src/boot/awake.c` has what stays a standby from sleeping (a job is said by whoever runs it, while it runs:
`awake_working`), and `src/shell/media_session.c` decides which audio plays, AVRCP and Now Playing,
from the rows the players give it (`os_player`).

Still stock while ours runs: `udevd`, `/usr/bin/mdpd -f` (waveform daemon), `nvram_daemon`, `wmt_loader`/`wmt_launcher`
(MT8113T/CONSYS_8512 wireless firmware), `dbus-daemon`, and OpenSSH `/usr/sbin/sshd` (toggled via `kobo-ssh.sh`).

**The slate's name.** While `sshd` runs, `bin/sshd/kmdns` answers mDNS for `NAME.local` (`start_kmdns` in
`device/kobo-startup.sh`: at launch, from the guard, at `ssh start`; it follows the Wi-Fi's address by itself and
stays up under the stock UI). NAME is `config/ssh-name` if the owner set one, else `cyberslate-` and the last four
of the serial number (`.kobo/version`), written there so that Settings › SSH shows the same. `kobo-startup.sh name`
prints it, and a deploy keeps it in the Mac's `ssh/kobo_host` once it reaches the slate by it, so `tools/kssh` and
`tools/deploy.sh` never need an address.

## The way back (the contract every change keeps)

- **Boot once.** `kobo-startup.sh` writes `/opt/cyberslate/boot-arming` before holding Nickel back; `cyberslate`
  removes it only after a live drawn frame *and* a real user touch/key/button. A subsequent boot that finds it stands
  aside and launches stock Kobo Nickel directly.
- **USB escape hatch:** Creating `/mnt/onboard/KOBO` (or `/mnt/onboard/cyberslate/KOBO`) over USB forces stock Nickel
  on next boot.
- **The guard** (`kobo-startup.sh guard`, every 15 s while awake): restarts a crashed daemon or Shell (after >3 crashes
  in a row, or 180 s frozen `/tmp/cyberslate/heartbeat`, stops CyberSlate — skipping its own PID `$$` — and launches
  stock Nickel cleanly with `PATH`/`HOME`/`PRODUCT=monza` restored and `/var/run/dbus/system_bus_socket` ready). The
  shell does not beat asleep, so in the second after a wake the heartbeat is as old as the sleep was: a stall is one
  seen at two looks in a row.
- **The hook with no network** (`tools/usb-hook.py /Volumes/KOBOeReader`): for a Kobo that starts into stock Kobo
  and cannot be reached by SSH, the hook is turned on through the Kobo's own `.kobo/KoboRoot.tgz`, which carries a
  one-time udev rule and `device/hook-once.sh`; that runs `kobo-startup.sh on`, deletes itself and its rule, and
  restarts into CyberSlate. `--startup` sends a mended `kobo-startup.sh` the same way.
- **Settings › Kobo** runs `kobo-startup.sh kobo` after a `ui_confirm()` popup, tearing down CyberSlate daemons and
  starting stock Nickel. **Power menu › Turn off / Restart** runs `kobo-startup.sh poweroff|reboot`: through
  `powerd` while it answers, by the shell itself with none (below).
- **Untouched recovery:** `mmcblk0p11` factory recovery partition is never modified.

## Power, sleep & screensaver (`cyberslate-powerd` + `shell.c` + `power_state.c`)

- States `active → preparing → screenSaver → readyToSuspend → suspended`, broadcast as `sleep_prepare`, `sleep`,
  `readyToSuspend`, `suspending mem`, `resumed N`, `wake WHY`, `rtc_wake`, `charger_wake`.
- **The charger** is the daemon's to read (`bd71827_ac/online`): `charger 0|1` to its subscribers, `chg=` in its
  status. The shell takes "plugged in" from those (`awake_charger`, `src/boot/awake.c`: the hold in the log, Wi-Fi's
  join and the sync at the plug) and reads the gauge's status itself only where no power daemon is heard.
- **Standby** (`docs/device-contract.md`): `standby WHY` from `active` (told as `standby WHY`), left by `wake WHY`
  (told as `awake WHY`, never a sleep's `wake`). Nothing suspends in it, and the light stays at the owner's level (from 0 it is lit at 1 while the slate is handled: `stir`, below). `stay NAME` / `unstay NAME` (`stays` lists them) name what keeps it: once
  none has for 2 minutes, `powerd` sleeps the slate (`sleep standby`). The stays are the shell's to report and are
  dropped when the last `subscribe shell` connection closes. A press of the power button in standby is only told
  (`powerkey`) while a shell listens; with none, `powerd` goes back to `active` itself. The same rule holds awake:
  a shell listening decides what the press means, and with none the press sleeps the slate. Asleep, the press is
  always the wake. A daemon started again under a live shell (an update, a crash) begins `active` and knows nothing it
  was told: the shell, as its connection is made again (`connect_daemons`, `src/shell/watchers.c`), takes the
  daemon's state for its own (`standby_daemon_back`) and says again what is its to say: the LED, a warmth held for
  colour, the night.
- **The shell's part** (`src/shell/standby.c`, `powermenu.c`, `src/boot/awake.c`): a tap of the power button asks
  `standby`, and `wake` from it; so does the time untouched (`config/power.conf` `sleep_min`, 15 minutes unless set),
  except while SSH is in or a player plays (its own sleep screen, still). `awake.c` tells what stays it with
  `stay-set` (`audio`, `job`, `ssh`, `headset`) at each change and every 30 s. In standby the shell's face is on top
  and the screen answers no finger, pen or keyboard (`ui_input_off`, one gate in `src/toolkit/ui.c`); the front
  buttons are the dock's, and all of them ask for the light (below).
- `cyberslate` subscribes with `subscribe shell`. On `sleep_prepare`, Shell locks the Cashu vault, pops `.secure`
  screens, renders the chosen sleep face in-shell (`shell_render_sleepscreen`), saves `last-sleep.png` for wake lock
  blur, holds panel refreshes, and sends `sleep_ready`; `powerd` then cuts frontlight to `0` and enters `screenSaver`.
  If a wake cancels `preparing`, `powerd` broadcasts `wake` so Shell releases its refresh hold.
- **The light is `powerd`'s alone.** Brightness (`0..24` → Kobo perceptual `0..100` LUT) and warmth (`0..10` →
  inverted `lm3630a_led/color`) persist atomically in `light.conf`; user `light=0` is preserved across reboots. Every
  change fades (the daemon's start, from what the panel has to the kept level; `light set`; `light fade LEVEL MS`,
  by the daemon's time when MS is 0; a sleep; a wake: 400 ms) and a set made while it is dark waits for
  the wake. A critical battery's shutdown alone cuts it: the slate is about to power off. In standby the shell says when the slate is handled (`stir`, at most once a second: `standby_handled` in
  `src/shell/standby.c`, from a finger or the pen put down on the closed screen (`ui_closed_touch`), a front button's
  press, the accelerometer's tilt event, and the pull on the accelerometer read every 250 ms and found 0.05 g
  from where it was), and the daemon lights a light that is at 0 at 1 for 30 s from the last `stir`. A tap on the
  slate's side that moves it less than that is not felt: the accelerometer's own tap interrupt is not used. `warmth ref on|off` lights no warmth while an app shows colour, the user's level kept, and is dropped when
  the shell goes. `src/boot/light.c` only asks and remembers what it heard, to draw by.
- **The power button held** (1.2 s): `powerhold`, and `powerup` when it is let go; asleep, a hold is the wake. The
  shell's power pop-up (`src/shell/powermenu.c`: Sleep, Restart, Power off, Return to Kobo) says the button is still
  down and counts, since kept down the hardware restarts the slate by force.
- **Turning off, restarting:** the pop-up's Power off and Restart ask `powerd` (`poweroff`, `reboot`;
  `startup_power`, `src/boot/startup.c`). It tells who listens (`poweroff` | `reboot`), fades the light out, syncs,
  and runs `sh kobo-startup.sh poweroff|reboot` (with no script there, `CYBERSLATE_POWERD_POWEROFF_CMD` |
  `CYBERSLATE_POWERD_REBOOT_CMD`: `/sbin/poweroff`, `/sbin/reboot`) in a session of its own, since the script stops
  the shell and the daemons, `powerd` among them. Asked, it runs its command once, lights nothing and suspends
  nothing; a command that fails leaves the slate up, lit, to be asked again. The shell stays on its "Turning off…"
  screen for the script to stop it. Turning the slate off never waits on a daemon: with no `powerd`, one that does
  not answer, or the shell still running 10 s after one said it would, the shell runs the script itself and ends.
- **The night's hours** are the shell's clock (`src/shell/nightshift.c`: Off, sunset to sunrise, or two
  times; 21:00 to 06:00 unless set) and the daemon's doing: `night on [WARMTH]` | `night off`. In them the light is
  never under 1, awake and in standby (the level told stays the user's), and the warmth is the night's if one is set.
  Dark mode switches with the hours only if Night Shift's own switch is on.
- **Standby's faces** (`src/shell/standby.c`, `StandbyFace` in `src/shell/os.h`): the app in front gives its own (the
  players: a bar of how far along, the artwork, what plays under it); the screen under the face keeps its tick. A voice session (Journal's voice
  notebook, a conversation) is shown as it is in place of a face (`session_top`). At the foot of either is the dock:
  one table (`dock_set`) of what each front button does by a press, two quick presses and a hold is what is drawn
  (`dock_side`) and what a button does (`standby_button`). The buttons themselves are read in one place, awake and
  in standby (`src/shell/buttons.c`), and a hold's filling place is drawn straight onto the dock, never as a screen
  of its own: an app that opens another while a button is down opens it over itself. A Python app is told the state
  with every event (`sb`: `app.standby`), has the front buttons as the keys `sb_left` (the microphone: open, shut)
  and `sb_right` (the turn ends: saved, sent), and draws the dock with `Draw.standby_dock(turn, act)`; a header in
  standby is its title alone (`header_n`, `src/toolkit/ui.c`). The holds over a session are the shell's: the left
  one closes it and begins a new recording once its microphone is let go, the right one puts it away, as two
  minutes with its microphone shut and nothing being answered do (`standby_tick`). A session is the app in front
  only where it says it is one or the microphone is its own (`session_top`): an app a recording was begun over is
  left where it is. Putting away, and a sleep, close every session in front
  (`sessions_close`): each saves what it has. A quick note is shown the same way (`note_top`): the right button
  held on a face opens Scratch at `note` (its `goto_note`: a fresh page of the notebook marked `quick`), and for as
  long as it is in front the pen alone is let through standby's closed input (`ui_pen_standby`, `src/toolkit/ui.c`:
  the paper and the controls beside it; no swipe). Its page draws the dock with `Draw.standby_dock("note")`, its
  presses are the page keys (its `act` says which has a page to turn to), and drawing is told as a job until half a
  minute after the pen's last touch, which with the job's own half minute keeps the daemon's sleep off for about a
  minute past the last stroke (`standby_tick`). A Scratch that was open before the note is sent `note_done` when
  it is put away, and goes back to its page. Awake, a screen draws the dock at its foot
  (`src/shell/os.h`; `Draw.dock…` for a Python app, `kit.Player.dock`), in one of two sizes. Whole, the one standby
  shows (`dock_player`, `dock_cells`): the audio player, Books' Listen, Journal's entries; a place may name a key
  of the screen's own, and a finger on a place is the button's press (`ui_dock_tap`). Marks, half the size and
  answering no finger (`dock_pages`): Apps and its folders, the Audio library, Books' shelf, a book's page, and every
  list, since the toolkit's `pager` at a screen's foot draws them (`ui_dock_pages`, `src/toolkit/ui.c`) and so does a
  Python app's `kit.ListScreen`. A screen has a dock only while its last draw drew one (`ui_before_draw`). A page turned and a screenshot (both
  buttons held 2 s) are heard through the shell's own click to the Bluetooth daemon (`os_click`).
- **Scheduled RTC wakes:** At `readyToSuspend`, Shell arms `rtc +N` when `screensaver_updates() > 0` and Wi-Fi is not
  held off by a radio mode. On `rtc_wake`, Shell takes `hold sleep-sync`, runs `cyberslate sleep-sync` in the background
  (the sleep face's own fetch, which needs no key, and nothing else), draws the face again, and releases
  `unhold sleep-sync`. A charger plugged into a sleeping slate fetches nothing: a sleep has forgotten the keys.
- **The radios across a sleep** are their own daemons' to switch: `cyberslate-netd` and `cyberslate-btd` each `subscribe`
  to `powerd` (`src/daemons/power_hear.h`), whether or not a shell runs. At `readyToSuspend`, 10 s into a sleep and 4 s
  before the suspend, each switches its radio off and remembers whether it was on: a sleep woken in those 10 s has
  switched nothing, and its links are as they were. At `wake` each puts back what the sleep found on. A radio that was
  off (the owner's switch, a radio mode, no network found) stays off, and a mode set in the sleep refuses the way on.
  The sleep face's fetch asks `netd` for Wi-Fi, and the countdown that follows it switches it off again; with Wi-Fi
  switched off by the owner there is no fetch. `powerd` gone in the middle of a sleep, the radios are put back at
  once; started again, it is heard again within a second. With no `powerd` to hear they are left as they are, and the
  daemons' logs say so once. The shell switches neither: at a wake it asks for Wi-Fi if it is off and nothing holds it
  off (`wifi_retry`).
- **Battery watch:** `powerd` wakes silently on its own RTC schedule (6 h; 2 h ≤20%; 30 min ≤10%) to check battery;
  two consecutive readings ≤2% or ≤3460 mV while discharging trigger `sync` + `poweroff`.
- **Bezel LED:** `powerd`'s `led off|on|blink`. The shell (`light_mic_pulse`, `src/boot/light.c`) asks for it blinking
  (350 ms, the kernel's `timer` trigger) while the microphone is hot, steady while a message waits for the owner (White
  Noise's unread count), otherwise off; `powerd` puts it out at a sleep and when the shell goes.
- **Deep-sleep wake gating:** `powerd` always sets `{PageUp,PageDown}.deepslp_wake_en=0` (so bag bumps never wake the
  Kobo) and mirrors `cover=on|off` to `Hall.deepslp_wake_en` (updated live via `cover-sync`).
- **Only the power button wakes it.** The Kobo's kernel has two kinds of suspend, told apart by
  `/sys/power/state-extended` (its drivers' `gSleep_Mode_Suspend`). With 0, the touchscreen (`elan_ktf`), the
  accelerometer (`kx122`: "enable irq wakeup source 45" in `dmesg`) and every key end the suspend; with 1, the kind
  the stock software uses, they do not, and the keys do by their `deepslp_wake_en` alone. `powerd` writes 1 at
  `readyToSuspend` and 0 at every way out, so each suspend is a sleep. And whatever the kernel resumes for, `powerd`
  takes a resume that is no alarm, charger or cover for a wake only if the power button's press follows it within 2 s
  (`CYBERSLATE_POWERD_WAKE_PRESS_MS`; the press's events are read after the resume, as `logs/powerd.txt` showed for
  every wake by the button, and the wake is at the first of them). With none, the slate suspends again: the shell is
  told nothing, the light and the radios stay off. The log names the interrupt that resumed it
  (`/sys/power/pm_wakeup_irq`, `/proc/interrupts`: 48 `elan_ktf` the screen, 45 `kx122` the accelerometer, 90
  `bd71828_irq` the power chip, whose the button is). So that a press whose event is lost cannot leave the slate
  unable to wake, a second resume by the power chip within 15 s of one no press followed is taken for the button.
  Events waiting unread are read before the suspend is written, and a button that is down is waited for, so a
  press in the suspend's last moments is the wake. Seen on the slate: `kx122_suspend(…),sleep=1` with no wakeup
  source armed, `gSleep_Mode_Suspend = 1`, `elants_i2c_power_off`, and the power button resuming it by interrupt 90
  with its key event read right after.

## Wi-Fi (`cyberslate-netd`)

- `/dev/wmtWifi` takes `"1"` (on, a station), `"0"` (off), and for the network the slate hosts `"A"` (an access
  point: the driver makes `ap0`) and `"S"` (a station again); Bluetooth is untouched. Only the daemon writes it.
- **The slate's own network** (`device/hostnet.sh`: Piggyback, Web Config, an app's hotspot) asks the daemon for the
  radio: `ap-pause` (the station side stopped), `ap-start` (`A`; refused unless paused, and under a radio mode),
  `ap-stop` (`S`), `ap-resume 0|1` (Wi-Fi as it was). The script's own part is what runs on `ap0`: hostapd, the
  addresses, DHCP and DNS. With no daemon answering it writes the letter itself, so that the network still comes down.
- Networks live in `/var/local/cyberslate/wpa_supplicant.conf` (0600, sanitized with `ctrl_interface`,
  `update_config=1`, and `country=US` for 5 GHz US channels).
- Targets stock `/bin/wpa_supplicant 2.9` on Linux 4.9.77 (`wlan_drv_gen4m`): omits 2.10-only `sae_pwe`, clears BSSID
  blacklists (`BLACKLIST clear` / `BSSID_IGNORE clear`) and sets `scan_ssid 1` on join/add, deduplicates SSIDs on
  `add-file`, automatically downgrades WPA3-SAE → WPA2-PSK (`ieee80211w=0`) on hotspot `ASSOC-REJECT`/`AUTH-REJECT`/
  `TEMP-DISABLED` before retrying, and emits `event auth_fail <reason>` on persistent failure.
- Radio modes (`config/radio.conf`: `boondocking`, `no-emissions`) are enforced inside the daemon. Across a sleep it
  switches the radio itself (Power, above).
- **What the radio hears** is asked of the daemon: no app has a socket to wpa_supplicant of its own. `scan` scans
  every channel and `scan FREQ,FREQ` those only (`err busy` while one runs); `heard` answers a line an access point up
  to `END`, `B BSSID FREQ LEVEL AGE TSF SSID` (MHz, dBm, seconds since it was heard, its clock at that beacon, its
  name), and `heard BSSID…` those only, one request each. Settings › Wi-Fi lists by `dump`; Hotspot Hunt measures by
  `os_net_scan` and `os_net_heard` (`src/shell/os.h`): a scan of its units' channels every 350 ms, their levels every
  100 ms.
- **A phone's hotspot** stops serving a quiet client: on a network marked as one (`config/wifi-hotspots`, `SSID\t1|0`
  a line, the switch on the network's page in Settings › Wi-Fi; unmarked, by a phone's address range) one byte goes to
  the gateway's discard port every 25 s while connected, in standby as awake. The gateway is the kernel's default
  route.
- **Giving up:** the radio on with no network joined for 15 minutes is switched off and said (`gaveup`). The shell
  (`wifi_retry`, `src/boot/wifi.c`) switches it on again when the charger is plugged in, at a wake, when the slate
  comes back from standby, or when the owner does; never under Boondocking or after the owner switched it off.

## Bluetooth (`cyberslate-btd`)

- `open("/dev/stpbt")` powers Bluetooth on and `close()` powers it off (HCI H4 over MT8113T/CONSYS_8512, BD_ADDR and
  radio table loaded from `/data/BT_Addr` in `btd_stpbt.c`).
- **Who may pair:** Link keys are created and unknown incoming links accepted only for an explicitly requested address
  inside the 2-minute `btd_pair_allowed` window (`incoming_filter`).
- Across a sleep it switches the radio itself (Power, above), and at the wake the headsets that were connected are
  connected again.
- Enforces `mode=no-emissions` in `radio_blocked_by_mode()` and runs built-in `bt_idle_min` auto-off inside
  `housekeep_cb()` (replacing external shell polling).
- Audio in: `/var/run/cyberslate/a2dp.pcm` (framed 48 kHz PCM from `cyberslate-play`, `-tts`, `-noise`, `-tone`), one
  SBC encoder per connected headset. Mic: eSCO over `/dev/rossini_sco` (`monza_sco.ko`).

## Checking it

Host tests (`tools/check.sh`): `os-layer-test.py`, `powerd-test.py`, `netd-test.py`, `hostnet-test.py`, `btd-test.py`,
`btd-profiles-test.py`, `startup-test.py`, `evdev-test.py`, `pagebtn-test.py`, `standby-test.py`, `light-test.py`,
`color-ref-test.py`, `awake-test.py`, and the full app tap/screenshot suite (`tests/mock_daemons.py`).
