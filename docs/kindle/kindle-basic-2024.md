# Inside the Kindle Basic 2024 ("rossini"): the whole software stack

A read-only breakdown of firmware **5.19.6** (`042-juno_1906_rossini_bellatrix-483254`), inspected from a
pulled rootfs image and live device probes, compared throughout with the Oasis 3 (`koa3`, 5.18.2.1.1).

The question this answers: *a Kindle is a full computer — so what is actually running on it?*
Short answer: a locked-down **ARM Linux PC** — about 150 boot services, an X11 desktop with a Lua-scripted
window manager, two generations of React Native, a headless Java 21 server, three book-rendering engines,
a Chromium, and a dozen daemons that talk to Amazon. Paths below are on the device (= under `rootfs/`).
"(inf.)" marks an inference rather than something read directly.

---

## 0. The picture

```
 ┌───────────────────────────── what you see ─────────────────────────────┐
 │ Home / Library / Store / Settings / the READER  → KPPMainAppV2 (React   │
 │   Native, Hermes JS, + native C++ "KPPReader")                          │
 │ status bar → JunoStatusBarDriver   dialogs → pillowd (RN, new arch)     │
 │ sleep/boot/USB screens → blanket   keyboard → kb   browser → Chromium 75│
 ├──────────────────────────── book engines ──────────────────────────────┤
 │ kfxreader (KFX: libYJR + libYJSDK + Skia)   webreader (AZW3: WebKitGTK) │
 │ Parker: PDF → KFX on the device (Foxit 9)   KRF: Mobi/Topaz (native)    │
 ├──────────────────────── headless Java 21 "framework" ──────────────────┤
 │ Corretto 21, OSGi (Concierge) + kaf.jar: book model, annotations, sync, │
 │ store/account services. Draws NOTHING — talks lipc to the C++ reader.   │
 ├─────────────── graphics: X.Org 1.20 + awesome (Lua) + ligl ────────────┤
 │ apps draw with GTK2/cairo → X damage → awesome decides the e-ink flash  │
 ├────────────────────── system daemons + three IPC buses ────────────────┤
 │ powerd wifid cmd appmgrd audiomgrd btmanagerd todo tmd dynconfig …      │
 │ lipc (on D-Bus) · Binder ("IPCF4", new) · ACE message queues            │
 ├──────────────── upstart 0.6.6 (147 jobs) · glibc 2.35 · BusyBox 1.35 ───┤
 ├──────────── Linux 4.9.77-lab126 · 40 modules · OP-TEE trusted apps ─────┤
 ├── MediaTek MT8110 · 2×Cortex-A53 (32-bit) · 1 GB · e-ink via HWTCON v2 ─┤
 └── boot ROM → preloader → TEE → LK/u-boot → kernel (+initramfs) ─────────┘
```

**By the numbers**: 1,534 ELF files = 571 programs,
923 shared libraries, 40 kernel modules, ≈ 355 MB of native code (Oasis 3: 1,185 ELF files). The
rootfs is 585 MB of a 752 MB partition, plus 9 squashfs images (≈ 155 MB compressed) mounted at boot.
Biggest single files: `fonts.sqsh` 85 MB, `KPPMainAppV2` 50 MB, `libchromium.so` 46 MB, the Java
module image 26 MB, ICU data 17 MB, `libfsdk_amzn_kindle_armv7.so` (Foxit PDF) 13 MB, `kfxreader` 9 MB,
and — on a retail device — **`gdb`, 6.6 MB**.

---

## 1. The hardware the software drives

| Part | What | Driver / where it shows up |
|---|---|---|
| SoC | MediaTek **MT8110** "Bellatrix" (kernel calls it `mt8512`), 2× Cortex-A53 run in **32-bit ARMv7** mode | `androidboot.hardware=mt8512`, DT model `MT8110 Bellatrix device` |
| RAM / flash | 1 GB (994 MB usable, 256 MB HighMem); eMMC `mmcblk0` | no swap (zram job exists, devcap says no) |
| Screen | 6" ED060KHFC8 e-ink, 1072×1448, 8 bpp | **HWTCON v2** controller (`hwtcon_v2.ko`), FitiPower EPD PMIC (`fiti`), waveform on its own FAT partition |
| Power | ROHM **BD71828** PMIC: charger + fuel gauge, power key, RTC (`rtc0`), cover hall sensor | built into the kernel; I²C `1-004b` |
| Light | white front light only (SGMicro `sgm3756`/`sgm37603a`); **no warm light, no light sensor** | `/dev/frontlight`, powerd `flIntensity` |
| Touch | Parade TrueTouch `pt_mt` (I²C `2-0024`), multi-touch only | `pt.ko` + `pt_i2c.ko`, chosen at boot by `/proc/board_id` |
| Radio | MediaTek CONNSYS Wi-Fi + Bluetooth combo | `wmt_drv`, `wlan_drv_gen4m` (2.8 MB, biggest module), `wmt_cdev_bt` |
| Audio | **no speaker, no codec**: Bluetooth A2DP or USB-C audio only | `snd-usb-audio`, an Android-style A2DP HAL |
| USB-C | device mode, **MTP only**; moisture detection (MAX20342) | configfs gadget + Tizen `mtp-responder` |
| Absent | buttons, accelerometer, haptics, pen | jobs exist but gate off (`whiskey_button`, `haptics`, `stylus`) |

The kernel also builds in a Qi wireless-charging driver (`idtp922x`), four touch-controller families and a
light-sensor module — this one kernel + rootfs serves several Kindles (§13).

---

## 2. Power-on to Home: the boot, step by step

1. **Boot ROM → MediaTek preloader → OP-TEE → LK and/or u-boot → kernel.** These images live in eMMC boot
   partitions (not on the rootfs); the kernel command line names the stages:
   `bootloader_version.lk=3 …tee=2 …u-boot=2 …kernel=1 …quickboot=1`, plus `secure_cpu=1 androidboot.prod=1
   androidboot.unlocked_kernel=false` (secure boot on, kernel locked) and `console=ttynull` (serial console off;
   `/etc/upstart/custom-login` prints "SORRY, LOGIN IS DISABLED ON DEVICE" unless it's a dev unit).
2. **The initramfs** loads `hwtcon_v2.ko` 0.8 s after power-on with the panel's waveform
   (`/mnt/wfm/waveform_to_use/520_VSH188_…_ED060KHFC8_TC.bin.gz`) so the boot splash can draw at 1.7 s, then
   hands over to the real root, `/dev/mmcblk0p8` (inf. — nothing on the rootfs loads hwtcon).
3. **`/sbin/init`** is a 44-line shell stub that `exec`s **`/sbin/init.exe` = upstart 0.6.6** (2010-era Ubuntu
   init). It emits `startup`.
4. **`system`** builds `/dev` (tmpfs + udevd), remounts `/` **read-only**, puts `/var` on a 64 MB tmpfs,
   creates `/mnt/kfxcache` (250 MB tmpfs book cache), sets the CPU governor to `performance` for boot, and
   clamps the clock to no earlier than `/etc/epoch.txt` (2026-04-01).
5. **Squashfs images** are loop-mounted (fonts, keyboard, TTS voices, Chromium, WebKit, xkb, locale, mmseg,
   kdb), then **filesystems**: `tee-supplicant` (OP-TEE) starts first, because `/var/local` and the user store
   are **fscrypt-encrypted** with keys the TEE derives (§11).
6. `mounted_varLocal` → **display, touch**; `mounted_userstore` → **battery** gate (waits for ≥ 4 % / 3460 mV).
7. **system_setup → devcap** (device capabilities) → **ipcservicemanager** (Binder) → **dbus → lipcd**.
8. The **`lab126`** umbrella job starts the hardware daemons: powerd, wifid, cmd, volumd, mtp, audiomgrd,
   btmanagerd/acsbtfd/wmt, appmgrd, dynconfig, todo, OTA (blocked — §10), …
9. **X**: `makexconfig` writes `/var/local/xorg.conf`; `lxinit` starts **Xorg + awesome + blanket** (~26 s).
   Then BootActions (the React Native progress bar), langpicker.
10. **`lab126_gui`** → pillow (dialogs), status bar, keyboard, content packs → `contentpack_font_ready` →
    **framework** (Java) + webreader. Java posts `com.lab126.kaf FrameworkStarted` → **`framework_ready`**.
11. `framework_ready` starts **KPPMainApp** (Home), kfxreader, kfxview, sync, indexer, metrics, … and the
    jailbreak's `kmc` job. `home_wait` sees appmgrd report the app, and drops the governor to `ondemand`.

Watchdogs: `x_monitor` restarts X 5× then reboots; `lab126_gui` counts reboots (max 2) and then falls back to
airplane mode; `system_monitor` hard-reboots in 20 s if a core boot job fails; `pmond` enforces per-process
memory limits from kdb (KPPMainApp 152 MB, Java 122 MB, kfxreader 107 MB, Chromium 227 MB).

---

## 3. Storage: where everything lives

| eMMC part | Mount | What |
|---|---|---|
| `boot1` | – | **IDME**: serial (DSN), board id, MACs, boot mode (`/usr/sbin/idme`) |
| `rpmb` | – | replay-protected area for OP-TEE (inf.) |
| p2 | `/mnt/wfm`, **on demand** | FAT32: e-ink waveforms (`/mnt/wfm` is normally unmounted/empty) |
| p5 | `/pdata` | ext3, persistent data (nearly empty) |
| p6, p7 | – | "Falcon"/QuickBoot hibernation image + its metadata (`/usr/sbin/snapshot`, `falcon.ko`) |
| **p8** | `/` | ext3, **read-only** (752 MB, 585 used). `mntroot rw` to change it. No dm-verity |
| **p9** | `/var/local` | ext4 **fscrypt**: settings, databases (cc.db, appreg.db), tokens, the jailbreak (`/var/local/kmc`) |
| **p10** | `/mnt/base-us` → `/mnt/us` | ext4 **fscrypt** inside a loop device at an offset, behind Lab126's `fsp` FUSE proxy: the "USB drive" (11.7 GB) |
| tmpfs | `/var`, `/dev`, `/mnt/kfxcache` | RAM |
| loop2–10 | squashfs | the 9 read-only images above |

**Why it's MTP, not a USB drive** (unlike the PW2 and Oasis): the user store became ext4 with fscrypt, which
Macs and PCs can't mount, and the Kindle wants it mounted all the time. MTP is file-level, so the device keeps
the filesystem. The loop offset and `fsp` are fossils from the FAT/mass-storage era. Tizen's `mtp-responder`
serves `/mnt/base-us` directly (it bypasses `fsp`), with hidden folders (`.sync`, `.kss*`) filtered out.

---

## 4. Kernel and drivers

- **Linux 4.9.77-lab126**, SMP PREEMPT, built 2026-07-29 with Linaro GCC 4.9.4 (userland: GCC 11.3).
- **40 loadable modules, all with symbols** (not stripped), 11 loaded: e-ink (`hwtcon_v2`), Falcon
  hibernation, Parade touch, USB gadget (configfs/libcomposite/FunctionFS for MTP), MediaTek Wi-Fi/BT (loaded on
  demand by `wmt_service` when Wi-Fi or BT turns on). Shipped but unused: hwtcon v1, Goodix/Cypress touch, the
  `opt3001` light sensor, mass-storage/Ethernet/serial gadgets.
- **Built in** (439): the BD71828 PMIC family, FitiPower e-ink PMIC, **OP-TEE**, MediaTek watchdog/thermal and
  crash-dump (AEE/mrdump, pstore), `zram`, `fuse`, `squashfs`, ext4+**fscrypt**, dm-crypt and dm-verity (both
  unused), full netfilter, `uinput`, USB audio, MediaTek JPEG/PNG decoders.
- **The e-ink driver** (`hwtcon_v2.ko`, 1,418 symbols) speaks the same 'F' ioctl family as the Oasis's
  `mxc_epdc_v2_fb`, with bigger structs (update data 0x58 → 0x60 bytes) and MediaTek extras: update flags,
  halftone ("lightbox"), panel info, a night-mode table, in-kernel REGAL. Modes: `init du gc16 gl16 glr16 gld16 a2
  du4 gck16 glkw16 gc16_partial gck16_partial dunm p2sw auto`. Debug: `/proc/hwtcon/cmd` (`reload <waveform>`),
  `/proc/eink/waveform/human_version`. Panel temperature is read from the **battery thermistor** (kdb
  `DISPLAY/TEMPERATURE_FILE`).
- A userspace **MediaTek MDP daemon** (`mdpd`) opens `/dev/fb0` and the REGAL image devices; it carries colour-
  filter code (`cfa_regal`, `color_swipe`) shared with the Colorsoft (inf.).

---

## 5. The base userland: an embedded Linux distro

- **glibc 2.35**, **BusyBox 1.35.0** (297 applets; `/bin/bash` is BusyBox; a separate setuid BusyBox for `su`,
  `passwd`, `crontab`…), util-linux, procps, e2fsprogs (incl. `e4crypt`), kmod, keyutils. No GNU coreutils.
- **Languages on the device:** ash, **Lua 5.1.4** (also embedded in awesome and the content catalog),
  **Java 21**, **Hermes** (React Native's JS engine, two versions), Chromium's V8 (jitless). No Python.
- **Users:** `root`; **`framework`** (uid 9000) for Java, pillow, the ACE daemons, sync, metrics; `bluetooth`;
  `voicetranscriptiond` (new). The jail of `/var/tmp/chroot` sandboxes the browser.
- Crash handling: `core_pattern=|/usr/bin/system_crash_handler`, Java errors to `/var/local/crash/`. IPv6 is
  disabled by sysctl. Cron runs log rotation, hourly snapshots, a weblab watchdog.

---

## 6. upstart: 147 jobs

`/etc/upstart/` has 147 `.conf` jobs (~91 running at steady state) and ~40 helper scripts (`functions` — logging,
`f_emit`, milestone timing, a libc heap-corruption scanner over each job's stderr; `flagfuncs`; `monitor_functions`;
`bundlefuncs` — update bundles; `shutdown_special` — factory reset and ship mode). Grouped:

| Area | Jobs |
|---|---|
| filesystems / boot | system, system_cramfs_loopbacks, filesystems{,_keys,_pdata,_var_local,_nh,_userstore,_setup}, sys_flags, prereg, reg_apps, cgroups, sysctl, system_setup, shutdown, chroot |
| hardware | modules, display, mdpd, touch, stylus, battery, fuelgauge, devcap, deviced, wfmupdate/delete, wmt, volumd |
| IPC / core | dbus, lipcd, **ipcservicemanager, broadcastd** (Binder), dynconfig, cron, syslog, tzd, lab126, kindle |
| power | powerd, battstressd, perfd |
| network | network (firewall), cmd, wifid, wifim, wifis (wpa_supplicant), wifilocker, odhcp6c, usbnetd |
| audio / BT / speech | audiomgrd, btmanagerd, acsbtfd, playermgr, eink_ttsd, ttsorchestrator, asr/xasr (VoiceView), ffsd |
| UI | x, x_*, systemui, lab126_gui, bootactions, splash, langpicker, pillow, kb, statusbar, framework, kppmainapp, kfxreader, kfxview, webreader, appmgrd, home_wait |
| Amazon cloud + content | todo, tmd, archive, adm, odot, registrationd, ace_*, demd, dpmd, rcm, phd, weblabdaemon, stored, whisperstore, kindlesyncservice, kindledocumentindexerservice, scanner, progressivedownloads, contentpackd |
| metrics / logs | fastmetrics, platformmetricsd, minerva*, logmgr, clickstream_logging, printklogs, iohwlogs, last_debug_info, integrity_listener |
| OTA | ota-update, otaupd, otav3 |
| security | tee-supplicant, session_keeper, chk_enc_errors |
| dev hooks (inert) | sshd, vnc, usbnet-autostart, fqc-log, console — all need `/usr/local`, which retail images don't have |
| jailbreak | **kmc** |

Misleading names worth knowing: **`tmd` is the Transfer Manager** (downloads), not thermal; **`asr` is the
Accessibility Screen Reader** (VoiceView), not speech recognition; **`dpmd` is the Device Policy Manager**;
**`integrity_listener` is stylus/touch telemetry**, not a file-integrity check; **`phd` = phone home**.

---

## 7. The middle layer: daemons and their three buses

**lipc** — the classic Kindle bus — is a thin library (`liblipc.so`) over the **D-Bus system bus**. Each
service claims a D-Bus name `com.lab126.<svc>`; a *property* is a method call whose name encodes the type
(`get<prop>Int`, `set<prop>Str`); an *event* is a D-Bus signal; hash-array properties travel in SysV shared
memory. CLI: `lipc-get-prop`, `-set-prop`, `-probe`, `-send-event`, `-wait-event`, `-hash-prop`. Bindings exist
for Java (`liblipcjni`), Lua and C++. `lipc-daemon` (`com.lab126.system`) maps events to shell scripts and
exposes script-backed properties (screenshot, waveform version, factory reset…). `com.lab126.hal` isn't a
process at all: udev helper scripts send `powerButtonPressed`, `magSensorOpened`, `usbPlugIn` under that name.

**Binder ("IPCF4") — new in 5.19.** Amazon is moving daemons to **Android's Binder IPC**:
`ipcservicemanager` (the context manager), `libipcn` (raw Binder) under `libipcf4` (C++ framework,
namespace `orpheus::framework::ipcf`, generated proxy/skeleton classes, JSON payloads), and `broadcastd`, a
pub/sub broadcaster. powerd, tzd, deviced, tmd, the TTS daemons, the BT front door, MTP, blanket and
KPPMainApp are **dual-stack** (lipc *and* Binder); udev scripts now send both a lipc event and a broadcast.
The Oasis 3 shipped the job file but not the binary.

**ACE** — Amazon's embedded C SDK — has a third channel (POSIX message queues under `/dev/aipc`) and supplies
the cloud plumbing: `ace_eventmgr` (broker + key-value store `/var/local/acs/kvs`), `ace_messaging_service`
(push), `acedropboxd` + `logmgr` (crash/log upload), MAP (device auth), Minerva (metrics), and the Bluetooth
manager.

**Access control: none to speak of.** The D-Bus policy allows everything (`<allow own="*"/>`), and
`libsecurity_manager_client`'s only function `sm_check_access()` is literally `return 1;` (disassembled).

Key services:

| Service | Does |
|---|---|
| **powerd** | power state machine (`active → screenSaver → readyToSuspend → suspended`, hibernate), battery, light, RTC wake-ups |
| **wifid / cmd / wifim / wifis** | Wi-Fi profiles and scans / connection manager / radio on-off (`wmt_cli wifi on`) / wpa_supplicant |
| **appmgrd** | app lifecycle: `lipc-set-prop com.lab126.appmgrd start app://<id>`, history, pause/unload policies; apps found in `/var/local/appreg.db` |
| **volumd** | user-store mounts, USB plug, MTP lock |
| **audiomgrd / playermgr** | audio routing and mixing / GStreamer **1.20.6** player (`audiblesrc`, `ttssrc`, `mixersink` plugins) |
| **btmanagerd + acsbtfd** | ACE Bluetooth manager on a Fluoride/Bluedroid stack (`libbluetooth.so`) + the "front door" API |
| **einkttsdaemon / ttsorchestrator** | IVONA TTS (voices in `tts.sqsh`) / voice-data integrity |
| **asrd / xasr** | VoiceView screen reader / its two-finger-hold gesture |
| **devcap** | device capabilities (screen, memory, features) from an encrypted `/etc/deviceConfig.conf` + board id |
| **dynconfig** | server-pushed config values (§9) |
| **pmond** | per-process memory limits (from kdb) |

**kdb** (`/etc/kdb.src`, a squashfs of 762 small key files under `platform/system/{daemon,driver}`) is the
cleanest hardware map on the device: every sysfs path for battery, charger, hall sensor, moisture, RTC; the
scanner's file-type table; memory limits.

**Wi-Fi daemon quirks (`wifid` / `cmd`):**
- `wpa_supplicant` runs with auto-connect disabled (`wifid` owns network selection). After a roam/deauth glitch whose scan times out (`wscanner:scan:pending_=1:scan timed out`), `cmd` drops `CONNECTED → READY` and stays idle with `wirelessEnable=1` indefinitely; after wake (`wirelessEnable 1`), `wifid` can also stall in `PENDING`. Explicitly sending `lipc-set-prop -s com.lab126.cmd ensureConnection wifi` (or `"wifi:NETID"`) triggers a fresh connection attempt.
- `wifid` exposes `scanState` (`"Scanning"` vs `"idle"`). Sending `ensureConnection` while an `iwmtk` scan is in flight causes `iwmtk:Received error on genericScan socket` and ~20 s retry stalls.
- `lipc-set-prop -s com.lab126.wifid cmDisconnect ''` disconnects Wi-Fi without toggling `wirelessEnable` (preserving Bluetooth). `wifid` `currentEssid` is a hash-array property (`echo '{}' | lipc-hash-prop com.lab126.wifid currentEssid`), while `wifid` `scan`/`cmDisconnect`, `cmd` `ensureConnection`, and `btfd` `BTenable`/`Disconnect`/`Unbond` are string properties (`-s`).

**Combo-chip power daemon (`wmt_service`, `/etc/upstart/wmt.conf`):**
- `wmt_service` sequences MediaTek CONNSYS (`mtk_wmtd`) power transitions for both `acsbtfd` and `wifim` via `wmt_cli`. When `powerd` enters `mem` suspend during `wmt_service`'s ~20 s `BLUETOOTH_OFF` → `STANDBY` (`STATE_INIT → STATE_IDLE`) transition, `state_init_to_idle` completes on resume right as `acsbtfd`'s `OnResume` sends `BLUETOOTH_ON`, leaving `wmt_service` wedged in `Pending to wait for wmt updating…`. Once wedged, both `wmt_cli bluetooth on` (BT refuses to turn on) and `wmt_cli wifi on` (`wifim` hits its 120 s `reboot_on_hang` timeout and `wifid` crashes/respawns) hang until `wmt_service` restarts or the Kindle reboots.

---

## 8. Graphics: how a tap becomes e-ink pixels

```
touch (pt_mt, event1) → Xorg 1.20.14 multitouch.so → awesome (WM) → GTK window of the app
app draws with GTK2/cairo/pango into X  → XDamage → awesome + liblab126IGL ("ligl", Lua policy)
   → ioctl(/dev/fb0, SEND_UPDATE, waveform) → hwtcon_v2.ko → panel
```

- **Xorg 1.20.14** with `mtk_drv.so` (22 KB): a plain fbdev driver. X renders in software straight into the
  framebuffer and **issues no e-ink updates itself**.
- **awesome** (3.4-era; config `/etc/xdg/awesome/rc.lua` + 22 `lab126_*.lua` modules, 11,654 lines) is where the
  e-ink intelligence lives. It collects XDamage, waits for the damage it expects, coalesces it, and asks
  **ligl** (`liblab126IGL.so`) to flash a region with a chosen mode (`FLASH_MODE`, `FAST_MODE`, `flashpages`…).
  It also stacks layers (application, chrome, dialog, keyboard, screensaver), handles rotation, "eat tap while a
  flash is pending", and — new in 5.19 — **system gestures** (swipe-up "pill", X buttons 30–33; the hint bar is
  drawn by `systemuid`). lipc: `com.lab126.winmgr`.
- **Apps steer the flash through their X window *name***: `L:A_N:application_PC:TS_ID:com.lab126.browser_WT:true`
  (layer, name, id, flash-on-show…), parsed by `lab126LayerLogic.lua`, or by explicit requests (`lab126_flash`
  ClientMessage, `liglFlash` over lipc). React Native exposes this as window props (`flashOnShow`, `drawMode`
  NORMAL/FASTEST/KB/PAN_ZOOM/HIGHLIGHT/ANIMATION_BURST).
- **blanket** draws the screens "below" the UI: screensaver, splash, USB, OTA progress, shutdown, language picker
  (modules in `/usr/lib/blanket/`). When X is down, `eips` draws the PNGs in `/opt/amazon/low_level_screens/`.

CyberSlate takes the opposite approach: it drives the e-ink ioctls directly through FBInk.

---

## 9. The UI apps: React Native on GTK

Everything you touch outside a book page is **React Native**, rendered by Kindle's own **GTK2 + cairo + Pango
backend** (no Skia, no OpenGL in the UI path):

| Program | What |
|---|---|
| **`/app/bin/KPPMainAppV2`** (50 MB, root) | Home, Library, Store, Settings, Kids, Notebooks, Audible — **and the reader UI** (§11). JS: `KPPMainApp.js.hbc` (9.7 MB) + `shoppingCore.js.hbc`, Hermes bytecode **v84**, React 18.0-experimental (RN ≈ 0.68, inf.), legacy bridge. ~190 native modules (`KPPLibraryNativeModule`, `EinkDrawingModule`, `XrayNativeModule`, `KPPScribeAINativeModule`…); lipc is wrapped per domain in C++, never exposed raw to JS |
| **`pillowd`** + `KPPPillow.js.hbc` | system dialogs (Wi-Fi wizard, alerts, BT pairing, menus). **Rewritten from WebKit HTML (5.18) to React Native** on a *second, newer* RN runtime: Hermes **v94**, Fabric + TurboModules, bridgeless (`libKPPReactNative.so`) |
| JunoStatusBarDriver | the status bar (clock, battery, Wi-Fi) |
| BootActions, OOBEApplication | boot progress bar; first-run setup (both RN) |
| KPPMainAppCrashRecovery / Watchdog | crash-loop detection and a recovery screen; liveness pings |
| PlugWebView | an out-of-process WebKitGTK view embedded into RN windows (XEMBED) for static HTML |
| Chromium **75.0.3770.143** (`chromium.sqsh`) | only the "Experimental Browser", chrooted, run as `framework`, jitless |

**"Juno"** is the platform program name (`042-juno_1906_…`, manifests "J19.6" = 5.19.6); "KPP" is never spelled
out anywhere in the firmware. Apps are registered in `/var/local/appreg.db` (tables `handlerIds`, `associations`,
`properties`, `mimetypes`) from `*.install` JSON files and launched by URI: `app://com.lab126.KPPMainApp?view=KPP_LIBRARY`.

Most `;` search-bar commands in `/app/kpp_app_cmds.json` point at `/app/tools/*.sh`, which retail units don't
have. The stock ones that work are in `/usr/share/app/kpp_sys_cmds.json` (`;dm` dumps logs, `;311` diagnostics…).

---

## 10. Java: a headless server now

The **Java "framework"** is still the brains behind the books, but it no longer has a screen.

- **JVM: Amazon Corretto 21.0.11** (OpenJDK Server VM, armhf; C1 only; `-Xmx45m`), a jlink'd image of 16
  modules. The Oasis runs Oracle's **Java SE 8 Embedded Minimal VM** named `cvm` (not CDC)
  with Amazon's AGUI toolkit drawing Swing onto X.
- **Headless:** `libawt_xawt.so` is absent, so `GraphicsEnvironment.isHeadless()` is true. Amazon's own comments
  say "Corretto JDK headless mode … use DisplayInfo instead", and a 2025 `AGUIScrubberStubs` class stubs out the
  old toolkit. `agui.jar`, `kafui` (Amazon's Swing look-and-feel), and the settings/discovery/bookwizard booklets
  are gone; `home.jar` went from 971 classes to 39. The framework literally logs "Launching Java home UI should
  never happen anymore with JDK migration."
- **Architecture (unchanged):** an **OSGi** container (Concierge 1.0, ETH Zürich) boots `portability-impl.jar`
  (native services: lipc, filesystem, registry, DHA attestation) and **`kaf.jar`** ("Kindle Application
  Framework"), which loads services from the app registry and posts `FrameworkStarted`. "Booklets" (Reader,
  Periodicals, a 2-class Audible stub) are still loaded and driven by appmgrd over lipc.
- **Java ↔ the C++ reader:** KPPReader sends actions to Java over lipc (`com.lab126.booklet.reader.KPPReaderProxy`:
  `handleTap`, `gotoPosition`, `updateLprPosition`…; `com.lab126.reader.KPPBridge invokeAction <id>`)
  and Java pushes JSON chrome definitions back (`configureChrome`).
- Java's renderer JNIs are **HTTP clients of `kfxreader` on 127.0.0.1** (libsoup), and get pages back as bytes.
- Oddity: **Amazon ships real `.java` source files inside the jars** on 5.19.6 (295 in `ReaderSDK-impl.jar`,
  with comments); 5.18 jars had none.

---

## 11. Books: formats, engines, and the content pipeline

| Format | Engine on 5.19.6 |
|---|---|
| **KFX** (`.kfx/.azw8`) | `kfxreader`: **libYJSDK** (parse the Ion-based container) → **libYJR** (layout: Knuth-Plass-style glue/penalty line breaking, justifiers for CJK/Arabic/Indic, libhyphen patterns, pagination policies, background indexing/preloading) → render with **Skia** (CPU) or cairo |
| **PDF** | **converted on the device into a KFX "YJOP" book** by the *Parker* engine (`libYjopConversionEngine.so` + Foxit PDF SDK 9) lazily, section by section, then read in kfxreader. Kill switch: `/var/local/KPPREADER_YJOP_DIALED_DOWN`. The Java PDF reader is gone |
| **AZW3 / KF8** | `webreader` (WebKitGTK 1.x + `libMobi`), driven by Java's `HTMLReader-impl` |
| **MOBI / AZW / PRC, Topaz** | the old Java engines **and** a new native "KRF" engine inside KPPMainAppV2 (same code family as the phone apps, inf.) |
| TXT | through the Mobi engine (inf.) |
| **EPUB** | **not on the device.** No MIME type, no extractor. (KindleGen's message table, incl. "Unpacking ePub file", sits unused in `libMobi.so`.) Send to Kindle converts EPUB to KFX in the cloud |

**The reader UI is native.** `filesystems_setup.conf` touches `/var/local/ENABLE_KPPREADER` on every boot, which
routes "open book" to **KPPReader** (C++ in KPPMainAppV2) instead of the old Java reading screen.

**Text stack:** ICU 65.1, FreeType 2.9-era, an embedded HarfBuzz, hyphenation for 10 languages. **Fonts**
(`fonts.sqsh`, 114 files): Bookerly, Amazon Ember (+ new Ember Serif), Caecilia, Baskerville, Futura, Helvetica,
Palatino, OpenDyslexic, CJK (STSong/STHeiti, TBMincho/TBGothic, Noto KR), Arabic, Hebrew (new), seven Indic
scripts — plus **seven 2024 handwriting fonts** that no binary references yet (Scribe, inf.). Extra fonts arrive
as signed content packs; user fonts go in `/mnt/us/fonts`.

**A purchased book's journey:** the server queues a `DOWNLOAD.EBOK` item → `todo` polls
`todo-g7g.amazon.com/FionaTodoListProxy/` and routes it by topic (`/etc/todo/handler_registry.conf`) → the
download manager fetches KFX + voucher + sidecars into `documents/Downloads/…` (openable before it finishes:
"ReadNow") → `scanner` runs the type's extractor and writes a row in **`/var/local/cc.db`** (the content
catalog: ~75 columns per entry, Lua-driven, versioned SQL in `/usr/share/cc/cc.sqls`) and a `.sdr/` sidecar folder
appears → **`KindleDocumentIndexerService`** (new, native) builds a SQLite **FTS5** full-text index in
`/mnt/us/system/kdis/` → on tap, KPPReader + kfxreader open it, YJSDK attaches the voucher (DRM — not studied) →
reading position and notes sync through the new **`KindleSyncService`** (Amazon "Datamate"). The old
`whisperstore` (WhisperSync) is now a 14 KB stub whose handlers print "implementation - To Do". A second library
store (`ksdk.asset.db`) is being migrated in alongside cc.db.

**Scribe leftovers on a pen-less Kindle:** the main binaries link `libiink.so` and ten MyScript libraries that are
**5.5 KB mock stubs** exporting only `__myscript_mock_stub`; the pen job is gated off; Scribe-AI strings and
toolbar assets ship anyway. One "Juno" image, many models.

---

## 12. The Amazon connection: what talks home

| Service | Endpoint (from strings/configs) | Does |
|---|---|---|
| ToDo | `todo-g7g.amazon.com/FionaTodoListProxy/` | the server-to-device job queue: downloads, firmware, config, annotations |
| Push | `device-messaging-na.amazon.com`, AWS IoT MQTT, `pins.amazon.com` (UDP, phd) | wake the device to check ToDo |
| Device auth | `api.amazon.com`, `firs-ta-g7g`, … (MAP, "Panda" tokens) | registration; keys attested by an OP-TEE trusted app (DHAv2) |
| Metrics | `device-metrics-us`, `unagi-na.amazon.com` (fastmetrics), Minerva on `*.devices.a2z.com` | performance/battery/connection metrics, ~6-hourly |
| Logs/crashes | `det-ta-g7g.amazon.com` | syslog and crash uploads (logmgr) |
| Weblab | `*.mobile.weblab.a2z.com` | A/B experiment allocations + exposure records (a Rust daemon, `weblabdaemon`) |
| Library/sync/store | `*.kindle.amazon.dev`, `dp-gw-na`, `kd.amazon.com` … | used by KPPMainApp and KindleSyncService |
| Time, Wi-Fi probe | `ntp-g7g.amazon.com`; `spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html` | clock; captive-portal detection |

**In plain language, the Kindle reports:** every power-on; a daily heartbeat (registration state, language,
Audible use, the state of the GDPR marketing toggle); performance/battery/Wi-Fi metrics; which experiments it saw;
crash dumps and logs; touch/stylus hardware stats; plus whatever the apps send about reading and sync.
Credentials live under `/var/local/token/`, `/var/local/java/prefs/`, `/var/local/acs/kvs` (names only; nothing
was read out).

---

## 13. Updates: every way software can change

| Channel | Status on our unit |
|---|---|
| Firmware via ToDo (`otaupd`) | **blocked** — the jailbreak renamed the binary; the job exits 127 |
| Firmware polling, OS/app components (`otav3`, "DSTS") | **blocked** — same |
| Manual `.bin` ("Update Your Kindle") | **blocked** — no trigger without otav3. Packages are `SP01` envelopes (RSA/SHA-256 signed against `/etc/uks/pubprodkey0{1,2}.pem`) around obfuscated (XOR 0x7A + nibble swap) gzip tars |
| EKart app bundles (`ekart-installer` at boot) | live but needs a signed bundle on disk; its downloader is blocked |
| **Store JS bundle** (`KPPStoreApp::BundleUpdateCheckTask`) | **live** — the store app can swap its own JavaScript from the cloud (inf.: checksums seen, signing unknown) |
| dynconfig / weblab | **live** — config values and feature flags, not code |
| font/keyboard content packs, waveforms | signed bundles; delivery path for fonts likely ToDo |

---

## 14. Security model

- **Secure boot** and a locked kernel (cmdline); rootfs **read-only but not integrity-checked** (no dm-verity).
- **OP-TEE** with two Amazon trusted apps: the **DHAv2 device-attestation key** (signs registration JWTs) and the
  **file-encryption key** TA (`derive_fscrypt_key` from the hardware unique key). `/var/local` and the user store
  are ext4 **fscrypt**; a wrong key triggers a "factory reset required" alert.
- Users: Java and most cloud daemons run as `framework`; **KPPMainApp (the whole UI) runs as root**.
- Java policy grants `AllPermission` to everything in `/opt/amazon/ebook/{lib,booklet}` ("should be replaced once
  Amazon's jars are signed"); no jar is signed. The read-only rootfs is the real protection.
- **The firewall probably never loads.** `/etc/sysconfig/iptables` contains an unexpanded build template line,
  `@@SUBST_FIREWALLSSH_CMD@@` (the Oasis copy doesn't), and `network.conf` feeds it to `iptables-restore`
  unmodified; iptables-restore rejects the whole file on a bad line, which would leave INPUT at ACCEPT.
  Unverified — `iptables -S` on the device (read-only) settles it.
- IPC is allow-all (§7). DRM components, named only: YJSDK's book security (KFX vouchers), KRF's
  DocumentSecurity (Mobi/Topaz), Audible's AAX SDK, otav3's "DRMOTA" component.

---

## 15. Where the jailbreak lives

The jailbreak (`jb.sh` v2.2.1) hooks the stock system in a few small
places, mostly on the writable `/var/local`:

1. **`/var/local/kmc/`**: KPM (package manager), FBInk, setuid `gandalf`/`su`, `sh_integration_launcher`.
2. **The app registry** (`appreg.db`): `.sh` files become openable Library items (sh_integration — our
   scriptlets), plus a "Run Hotfix" booklet; a content-catalog extractor `/usr/lib/ccat/sh_integration_extractor.so`
   makes them show up.
3. **Search-bar commands** (`;kpm`, `;log`, `;kmclog`) added to `/app/kpp_app_cmds.json`; `/usr/bin/logThis.sh`
   replaced with a dispatcher.
4. **`/etc/upstart/kmc.conf`**: on `framework_ready`, runs `/mnt/us/emergency.sh` if present — a boot-time
   escape hatch.
5. **Updates off:** `otaupd`/`otav3` renamed `.bck`. It also replaced the developer update key
   (`/etc/uks/pubdevkey01.pem`, byte-identical to the Oasis's) so community-signed hotfix packages can re-apply
   the toolkit (inf.).

---

## 16. One image, many Kindles

The rootfs is assembled from parts shared across the whole "Juno" product line, so it carries plenty of things
this device can't use: Scribe pen/handwriting/AI code with stub libraries; Colorsoft-looking colour code in mdpd;
Qi charging; four touch-controller families; Atheros Wi-Fi config (`WIFID_DRIVER=ath6kl`), an i.MX waveform udev
rule; cellular dial-up scripts; haptics blobs from the Voyage era; a stale `fstab`; `imageViewer.sh` launching a
removed booklet. libmtp even identifies this Basic as a "Kindle Scribe" (shared USB PID).

---

## 17. Oasis 3 (5.18) vs Basic 2024 (5.19), side by side

| | Oasis 3 `stinger` | Basic 2024 `rossini` |
|---|---|---|
| SoC / kernel | i.MX7D / 4.1.15 | MT8110 / 4.9.77 |
| E-ink | `mxc_epdc_v2_fb` (EPDC) | `hwtcon_v2` (HWTCON) + mdpd |
| Root fs | ext3 **rw** | ext3 **ro** |
| User store | FAT, USB mass storage | ext4 + fscrypt, **MTP** |
| Keys | `/keys` partition (DHAv2) | OP-TEE trusted apps (DHAv2-optee) |
| Wi-Fi / BT | Broadcom bcmdhd / btd | MediaTek CONNSYS / ACE + Bluedroid |
| IPC | lipc | lipc **+ Binder** + ACE |
| Java | SE 8 Embedded Minimal VM + AGUI (draws UI) | **Corretto 21, headless** |
| Dialogs (pillow) | WebKit HTML | **React Native (new architecture)** |
| Reader UI | Java booklet (KPPReader behind a flag) | **native KPPReader, always** |
| PDF | Java + Foxit | **on-device PDF→KFX (Parker)** |
| Search / sync | Java Lucene / whisperstore | native FTS5 indexer / Datamate KindleSyncService |
| glibc / BusyBox | 2.20 / 1.34.1 | 2.35 / 1.35.0 |
| Light | white + amber, light sensor | white only |

The direction of travel is clear: **Java and WebKit are being hollowed out, native C++ and React Native take
over, and Android pieces (Binder, Bluedroid, the audio HAL, MediaTek's Android-style boot) move in.**

---

## 18. What this means for us (practical)

- **Never create `/mnt/us/DO_FACTORY_RESTORE`**: `dpmd` factory-resets the device at start if it exists (true on
  the Oasis 3 too). `dpmd` also sideloads `/mnt/us/device.policy`. Other live flag files: `DONT_START_FRAMEWORK`,
  `DEBUG_JVM_JDWP` (Java debugger on port 8000), `WIFI_NO_NET_PROBE`, `SAVE_LOGS` (all under `/mnt/us`).
- `ps` without arguments hides `framework`-user processes (Java, KPPMainApp, kfxreader);
  use `ps -ef` or `/proc/*/cmdline`.
- Display and input: the e-ink ioctl family is FBInk's `mtk-kindle.h` (requires FBInk > 1.25.0),
  `/dev/fb0` is 1072×1448 8 bpp (`rotate` 3), and touch is multi-touch-only (`event1`).
- The stock firewall template bug (§14) may leave `INPUT` at `ACCEPT`; verify with `iptables -S`.

## 19. Open questions (read-only checks)

- `iptables -S` — does the stock firewall load at all?
- `ps -ef` and `cat /proc/$(pidof java)/cmdline` — the real Java flags; which reader process opens which format.
- What `odot` and `kdtserviced` do; ioctl `0x4004464d`; how `/dev/frontlight` maps to the SGM drivers.
- `/opt/var/local.sqsh` holds `prereg.db`, the app-registry seed with every handler and MIME association.
- What happens to a sideloaded EPUB (expected: never appears in the Library).

## How to reproduce

- Pull the rootfs over SSH into a gitignored scratch directory (never commit Amazon's code).
- Unpack squashfs images with `unsquashfs` built with XZ support (`squashfs-tools` 4.6.1+).
- Decompile Hermes bytecode bundles with `hermes-dec` (supports v84 and v94), and JARs with Vineflower (1.10.1+).
- Inspect native ELF binaries with `llvm-readelf`, `llvm-nm`, `llvm-objdump`, and `strings`.
