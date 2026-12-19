# Kobo Libra Colour (`monza`, N428 / N428B): hardware, software stack, and CyberSlate port

Hardware recon and live verification from a retail **Kobo Libra Colour N428B** on firmware **4.45.23655** (Linux `4.9.77`, `armv7l`) booting directly into CyberSlate's own stack with zero stock Kobo UI.

## 1. Hardware (compared with Kindle Basic 2024 `rossini`)

The Libra Colour shares the same MediaTek silicon, PMIC, RTC, wireless combo stack, and BT-CVSD SCO audio block as the Kindle Basic 2024:

| Subsystem | Kobo Libra Colour N428B (`monza`) | Notes / paths |
|---|---|---|
| SoC / ABI | MediaTek MT8113T (`mt8512`), 2× Cortex-A53 (**32-bit `armv7l`**), 965 MB RAM | Static `arm-linux-musleabihf` binaries run unmodified; glibc is **2.19** (`libc-2.11.1.so` symlink) |
| Kernel | Linux `4.9.77 #1 SMP PREEMPT armv7l` (gcc 4.9.1) | `/proc/config.gz` present, `CONFIG_MODULES=y`, `CONFIG_MODVERSIONS=y`, **no `CONFIG_MODULE_SIG`**; vermagic `4.9.77 SMP preempt mod_unload modversions ARMv7 p2v8 `; GPL source in `kobolabs/Kobo-Reader/hw/mt8113-libraC_vision7/kernel.tar.zst.*` |
| Panel | 7" Kaleido 3 color `hwtcon`, **1264×1680 @ 300 dpi**, **32 bpp RGBA** (`R=0, G=8, B=16, A=24`), `stride=5056`, `rotate=1` (right-handed) / `rotate=3` (left-handed) | Waveforms + CFA LUT on `mmcblk0p8` mounted at `/data/init_bin/{wf_lut.gz,cfa_lut.gz}`; requires `/usr/bin/mdpd -f`; `FBIOPUT_VSCREENINFO` switches `rotate` `1`↔`3` live keeping 1264×1680 |
| Touch & stylus | `Elan Touchscreen` (`ekth6`, `/dev/input/event1`), raw `MT_X 0..1680`, `MT_Y 0..1264` | `rot_base=2` in `evdev_input.c`: `fb0/rotate=1` → `rel=3` (`sx=ry, sy=xmax-rx`), `fb0/rotate=3` → `rel=1` (`sx=ymax-ry, sy=rx`), re-read on each touch down |
| Buttons & cover | `gpio-keys` (`/dev/input/event0`): `PageUp` (`KEY_F23`=193, gpio-424), `PageDown` (`KEY_F24`=194, gpio-425), `Hall` (`KEY_H`=35, `TLE4913`, gpio-426, `1`=closed/`0`=open); `bd71828-pwrkey` (`/dev/input/event3`, `KEY_POWER`=116) | Deep-sleep wake enables under `/sys/devices/platform/gpio-keys/{PageUp,PageDown,Hall}.deepslp_wake_en`; `KEY_F23`↔`KEY_F24` swap automatically when `fb0/rotate==3` |
| Accelerometer | `kx122-accel` (I²C `2-001e`, `/dev/input/event2`) | Hardware-debounced tilt IRQ emits `EV_MSC`/`MSC_RAW` directly on `gpio-keys` (`/dev/input/event0`): `0x18` (24) = right-handed portrait (`rotate=1`), `0x17` (23) = left-handed portrait (`rotate=3`); landscape (`0x19`/`0x1a`) and face-up/down (`0x1b`/`0x1c`) are ignored |
| PMIC / Battery / RTC | ROHM `BD71828` (I²C `1-004b`): `/sys/class/power_supply/bd71827_bat` (N428B: `charge_full_design=2189000` µAh, `dcap=2459`), `bd71827_ac`, `/sys/class/rtc/rtc0` (`bd70528-rtc`), `/sys/power/state` (`freeze mem`) | Identical sysfs layout to `rossini` |
| Frontlight & warmth | Unified dual-color LUT at `/sys/class/backlight/mxc_msp430.0/brightness` (`0..100`); warmth at `/sys/class/backlight/lm3630a_led/color` (`0..10`, `max_color=10`) | Inverted polarity (`SingleChannelMixer::calculateTemperatureIndex`): `0` = warmest 1500 K (`leda=194, ledb=0`), `10` = coolest 6400 K (`leda=0, ledb=194`); kernel boots at `0`, `kobo-startup.sh` initializes neutral `6` (~4440 K, warmth level `4/10`) once on cold boot |
| Wi-Fi & Bluetooth | MediaTek `CONSYS_8512`: `/drivers/mt8113t-ntx/mt66xx/{wmt_drv,wmt_chrdev_wifi,wmt_cdev_bt,wlan_drv_gen4m}.ko`, `/usr/bin/wmt_loader`, `/usr/bin/wmt_launcher -p /lib/firmware` | Cold boot order: `insmod wmt_drv.ko` → `/usr/bin/wmt_loader` (initializes `/dev/wmtdetect` and loads child `.ko`s) → `wmt_launcher -p /lib/firmware`; exposes `/dev/wmtWifi` (`"1"`/`"0"`/`"A"`), `/dev/stpbt` (H4), `/dev/uhid`; NVRAM `/data/BT_Addr` (`[0..5]` BD_ADDR, `[0x0C..0x11]` Radio, `[0x24..0x25]` Radio_ext) |
| BT SCO / USB audio | `/proc/device-tree/mtk-btcvsd-snd@18050000` (identical `reg` `0x18050000`+`0x18080000`, IRQ `0x82`, `mediatek,offset` `0xf00/0x800/0x140/0x144/0x148` to `rossini_sco.c`); `CONFIG_SND_USB_AUDIO=y` | Out-of-tree `monza_sco.ko` built from `src/kmod/rossini_sco.c` via `tools/build-kobo-kmod.sh` (386/386 CRC match), exposing `/dev/rossini_sco` (`char 236:0`) and `/proc/rossini_sco` |
| USB-C | Configfs gadget `/sys/kernel/config/usb_gadget/g1` on UDC `11211000.usb` (`CONFIG_USB_CONFIGFS_MASS_STORAGE=y`, `CONFIG_USB_CONFIGFS_RNDIS=y`, `CONFIG_USB_CONFIGFS_SERIAL=y`) | Managed by `/usr/local/Kobo/udev/usb` (FAT32 mass storage; unmounts `/mnt/onboard` while attached) |

## 2. Storage & Partitions (`mmcblk0`, 29 GB eMMC)

No rootfs dm-verity and no fscrypt encryption:

| Partition | Label | Size | Role |
|---|---|---|---|
| `mmcblk0p1..p3` | `bl2`, `UBOOT`, `nvram` | 512 KB – 1 MB | Bootloader & NVRAM |
| `mmcblk0p4`, `p5` | `boot_a`, `tee_a` | 48 MB, 4 MB | Kernel + TEE |
| `mmcblk0p6`, `p7` | `hwcfg`, `ntxfw` | 1 MB each | Netronix board config (`ntx_hwconfig -S 1 -p /dev/mmcblk0p6`) + dual-color frontlight LUT (`E70T04_2fl_tab_231109`) |
| `mmcblk0p8` | `waveform` | 10 MB | ext4 `ro` at `/data/init_bin` (`wf_lut.gz`, `cfa_lut.gz`) |
| `mmcblk0p9` | `vendor` | 48 MB | Vendor partition |
| `mmcblk0p10` | `system_a` | 1 GB | ext4 **`rw`** at `/` (~365 MB used with CyberSlate + CPython 3.14.7, **~595 MB free** — holds `/opt/cyberslate/` and `/opt/python3/`) |
| `mmcblk0p11` | `recovery` | 1 GB | Untouched factory recovery rootfs (U-Boot `BootPartNo 11`) |
| `mmcblk0p12` | `userdata` | 27 GB | FAT32 at `/mnt/onboard` (exposed as `KOBOeReader` over USB) |

## 3. Stock Software Stack, Sideloading, Telemetry & OTA

- **Boot:** BusyBox SysV `/etc/init.d/rcS` mounts filesystems, starts `udevd`, `/usr/bin/mdpd -f`, `/sbin/nvram_daemon`, `/usr/local/Kobo/pickel init`, mounts `/mnt/onboard`, extracts `/mnt/onboard/.kobo/KoboRoot.tgz` directly to `/` as `root` (unsigned on 4.x firmware), runs `/etc/init.d/ssh`, starts `dbus-daemon`, and launches `/usr/local/Kobo/hindenburg &` + `/usr/local/Kobo/nickel &`. `/var/run` is a 128 KB tmpfs (only PID files and sockets go there; `/tmp` is full tmpfs).
- **Userland:** BusyBox 1.31.1 (includes `/usr/bin/wget`, `/bin/ntpd`, `/bin/ip`, `/sbin/udhcpc`, `/sbin/ifconfig`, `/sbin/route`; no `curl` and no `/etc/ssl/certs/ca-certificates.crt`), glibc **2.19**, `/bin/wpa_supplicant` 2.9, OpenSSH `/usr/sbin/sshd`.
- **Offline setup & built-in SSH (FW 4.42+):**
  - Add `SideloadedMode=true` under `[ApplicationPreferences]` (and `ExcludeSyncFolders=(\\.(?!kobo|adobe).+|([^.][^/]*/)+\\..+)` under `[FeatureSettings]`) in `.kobo/Kobo/Kobo eReader.conf` to skip forced Wi-Fi / Kobo account setup.
  - Rename `.kobo/ssh-disabled` → `.kobo/ssh-enabled` and reboot to start built-in OpenSSH (`/etc/init.d/ssh`). `/etc/ssh/sshd_config` sets `Match User root / ForceCommand /etc/ssh/initial_ssh_setup.sh`, which runs `exec /bin/sh` reading stdin (pipe commands via `ssh -T` and wrap binary uploads in heredoc `base64 -d <<'EOF'`). Root home is `/` (`/.ssh/authorized_keys`).
- **Telemetry & OTA:** `libnickel.so` / `strickel` / `hindenburg` own all outbound endpoints (`ssl.google-analytics.com/{collect,g/collect}`, `api.kobobooks.com/1.0/UpgradeCheck/…`, `api.ereaderupgrade.com`, `api.ipinfodb.com`, `storeapi.kobo.com`). Holding back `hindenburg` and `nickel` eliminates 100% of Kobo telemetry and automatic firmware updates (staying off Qt 6 / Kobo OS 5–6).

## 4. Building & Running CyberSlate on Kobo

- **Core binaries (leaves Kindle `cyberslate/bin/` untouched):**
  ```sh
  cyberslate/tools/build.sh --kobo .build/cyberslate-kobo
  ```
  Builds FBInk with `KOBO=1 MINIMAL=1` (Monza ID 390), static musl `cyberslate`, `cyberslate-powerd`, `cyberslate-netd`, `cyberslate-btd`, `kmdns`, and glibc 2.19 audio helpers (`cyberslate-{play,mic,call,tts,duplex,noise,tone}`). Static sidecars `cyberslate-vault` and `cyberslate-texd` from the standard build run unmodified.
- **glibc 2.19 + LLD linker script (`rel-contig.lds`):**
  glibc ≤ 2.21's dynamic loader (`ELF_DYNAMIC_DO_REL`) assumes `.rel.plt` immediately follows `.rel.dyn` during `BIND_NOW` / `RTLD_NOW`, while LLD inserts `.ARM.exidx` between them. Both `tools/build.sh` (`--kobo`) and `tools/build-python.sh` (`GLIBC_TGT=arm-linux-gnueabihf.2.19`) pass `SECTIONS { .rel.plt : { *(.rel.plt) } } INSERT AFTER .rel.dyn;` so all glibc 2.19 helpers and CPython 3.14.7 extension modules load cleanly.
- **CPython 3.14.7 & SCO kernel module:**
  ```sh
  GLIBC_TGT=arm-linux-gnueabihf.2.19 PY_PREFIX=/opt/python3 cyberslate/tools/build-python.sh .build/python-kobo
  cyberslate/tools/build-kobo-kmod.sh .build/kobo-kmod
  ```
  Staged to `/opt/python3` and `/opt/cyberslate/bin/monza_sco.ko` along with `/opt/cyberslate/ca-certificates.crt` (symlinked at `/etc/ssl/certs/ca-certificates.crt` for BearSSL TLS), Vollazee `fonts/clock.ttf`, and the 33 `fonts/cyber/` wordmark fonts.
- **Runtime hardware & kernel/ext4 support:**
  - **Kaleido 3 color (`src/boot/xfbink.c`, `src/toolkit/{draw,image,pixcache}.c`, `src/runtime/{pyapp,pyapp_net}.c`):** When `FBInkState.has_color_panel` is set on a 32-bpp panel, `fb_rgb`/`fb_rgb_tag`/`fb_rgb_luma` composite full RGB photos in painter's order underneath monochrome UI chrome (press highlights, text, badges, blurs), `pixcache.c` caches RGB in `RPX2`, `pyapp` advertises `"color":1` in `hello` (which `pyapps/photos` uses to request `&tone=color` from ABVStudio), and `image-fit` preserves 3-channel RGB for LocalSend.
  - **Mount-namespace sandbox & warm zygote (`py/zygote.py`, `src/toolkit/jail.c`, `src/runtime/{pyapp,pyapp_media,pyapp_net,localsend}.c`):** Kobo's glibc 2.19 `libc.setns()` is a stub returning `ENOSYS` even though Linux 4.9.77 implements ARM EABI `SYS_setns` (375), so `zygote.py` falls back to `libc.syscall(375, ns, CLONE_NEWNS)` on `ENOSYS` (preserving fast warm starts with full mount-namespace isolation). Because `/opt/cyberslate/` lives on ext4 (not FAT32), `pa_own()` gives each app's `jail_uid(id)` ownership of its data, inbox, imports, `__pycache__`, and media folders (`0755` so cross-app RO grants still read), and `pyapp_net.c` matches the data folder's `jail_uid` when dropping privileges.
  - **Android paranoid networking (`src/toolkit/{httpd,jail}.c`, `src/runtime/vault.c`):** Kobo's kernel sets `CONFIG_ANDROID_PARANOID_NETWORK=y`, denying `AF_INET` sockets to non-root processes without supplementary group `AID_INET` (3003). `priv_drop()` (LocalSend, `https-once`, `ws-relay`, Piggyback, Web Config) and `priv_drop_net_to()` (`cyberslate-vault`) retain `gid 3003` on Linux, while sandboxed Python apps (`priv_drop_to()`) keep zero supplementary groups so they remain strictly network-isolated.
  - **Onboard storage, bezel LED & CyberSlate-only books (`device/kobo-startup.sh`, `src/apps/books/{app_books,app_reader}.c`):** `kobo-startup.sh` turns off the boot-blinking white bezel LED (`/sys/class/leds/LED/trigger` → `none`, `brightness` → `0`), remounts `/mnt/onboard` (`27 GB` FAT32) with `fmask=0000,dmask=0000` so sandboxed `jail_uid` apps can write to `CYBERSLATE_HOME=/mnt/onboard/cyberslate`, and points `CYBERSLATE_BOOKS=/mnt/onboard/books`, `CYBERSLATE_RECEIVED`, `AUDIOBOOKS_DIR`, and `PODCASTS_DIR` at CyberSlate-owned folders on `/mnt/onboard` (never scanning Kobo's stock `/mnt/onboard` root or `.kobo/`, and skipping Amazon's `cc.db` in `app_books.c`).
  - **LocalSend text paste & Providers setup (`src/shell/field.c`, `src/runtime/localsend.c`, `src/apps/settings/app_providers.c`, `pyapps/{photos,studio,ocr}/`):** Every text input screen (`apps_field`) has a **Paste via LocalSend** button (`auto_close=1` single-text receive), `Settings › Providers` lets you tap Address, Key (including `abvpair1?` pairing URIs), Anthropic, or Web search to edit or LocalSend-paste keys directly, and unconfigured Studio apps offer a **Set up in Providers** button.
  - **Auto-flip & page-turn button gestures (`src/shell/{hwkbd,shell,powermenu}.c`, `src/toolkit/ui.c`, `src/boot/evdev_input.c`, `src/apps/settings/app_button.c`):** KX122 `EV_MSC`/`MSC_RAW` (`0x18`↔`0x17`) rotates `/dev/fb0` `1`↔`3` live via `ui_set_rotate()`, flips Elan touch (`rot_base=2`), and swaps `KEY_F23`↔`KEY_F24` so physical top/lower stay rotation-aware. `hwkbd.c` emits `pagebtn top|bot 1|0` into `app_button.c`'s hold (~450 ms) and double-press (~320 ms) state machine: by default, hold top opens Shortcuts, hold lower activates a Journal voice memo, outside audio single presses send `pageup`/`pagedown` with 0 ms delay, and during audio playback (Podcasts, Audiobooks, Music, Read Along) single-press lower toggles play/pause, single-press top has no effect, double-press top skips back, and double-press lower skips forward. On devices with page-turn buttons, `Settings › Button` defaults the power button to sleep directly and lets every gesture be reassigned in `config/button.conf`.
  - **Settings consolidation (`src/apps/settings/{app_bluetooth,app_display}.c`, `src/boot/cover.c`):** `Settings › Power` and `Settings › Cover` are retired; Bluetooth idle auto-off, Boondocking, and No emissions live in `Settings › Bluetooth`, while display idle sleep timeout, Auto Sleep while listening, magnetic cover toggle (`cover=on|off`), and active wake holds live in `Settings › Display`.
  - **Frontlight warmth & Hall cover (`src/daemons/cyberslate_powerd.c`, `src/shell/status.c`):** `powerd` exposes `warmth get`/`warmth set` over `lm3630a_led/color` (inverted `0..10`) for Control Center's warmth slider, and listens on `gpio-keys` `KEY_H` when `Hall.deepslp_wake_en` is present.
  - **Stock UI switch & confirmation (`src/boot/startup.c`, `src/shell/app_apps.c`):** Detects Kobo at run time (`/usr/local/Kobo/nickel`), labels `Settings › Kobo` (and `Start up`), and opens a blurred `ui_confirm()` card before switching back to either Kindle or Kobo stock UI.
  - **Networking, SSH & logging (`src/boot/wifi.c`, `src/toolkit/sys.c`, `device/{dhcp,kobo-ssh,kobo-startup}.sh`):** Internet reachability probe and `Providers /health` fall back to BusyBox `wget`, `dhcp.sh` falls back to BusyBox `ntpd -n -q` and writes `0644` `/etc/resolv.conf`, `kobo-ssh.sh` toggles OpenSSH and mirrors `/var/run/sshd.pid` into `/var/run/kssh.pid`, and `storage_present()` allows logging for non-`/mnt/us` homes. Staging a static musl+mbedTLS `armv7l` `curl` in `/opt/cyberslate/bin/curl` (prepended to `PATH` in `kobo-startup.sh`) enables Podcasts downloads, Papers arXiv fetching, Storytime sync, and dictation alongside BearSSL-backed apps.
- **CyberSlate-only boot (`device/kobo-startup.sh`):**
  - `kobo-startup.sh on` backs up `/etc/init.d/rcS` to `/etc/init.d/rcS.stock` and inserts a 2-line hook before `hindenburg &`; `kobo-startup.sh off` restores `rcS.stock`.
  - Verified live cold boot (~7 s from kernel start to first CyberSlate frame): `nickel=down`, `powerd`/`netd`/`btd`/`guard` up, `monza_sco.ko` loaded, Wi-Fi connected and NTP synced, warm Python ready in <2 s.
  - Safety contract matches `docs/own-stack.md`: persistent `/opt/cyberslate/boot-arming` failsafe cleared only after first frame + touch/key, `/mnt/onboard/KOBO` USB escape hatch, 15 s heartbeat/crash watchdog guard, `Settings › Kobo` (`kobo-startup.sh kobo`) to launch stock Nickel on demand, and untouched `mmcblk0p11` recovery partition.
