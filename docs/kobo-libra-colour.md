# Kobo Libra Colour (`monza`, N428 / N428B): hardware, software stack, and CyberSlate port

Read-only recon from a retail **Kobo Libra Colour N428B** on firmware **4.45.23655** (Linux `4.9.77`, `armv7l`) and live verification of CyberSlate's own stack running directly on the framebuffer.

## 1. Hardware (compared with Kindle Basic 2024 `rossini`)

The Libra Colour shares the same MediaTek silicon, PMIC, RTC, wireless combo stack, and BT-CVSD SCO audio block as the Kindle Basic 2024:

| Subsystem | Kobo Libra Colour N428B (`monza`) | Notes / paths |
|---|---|---|
| SoC / ABI | MediaTek MT8113T (`mt8512`), 2× Cortex-A53 (**32-bit `armv7l`**), 965 MB RAM | Static `arm-linux-musleabihf` binaries run unmodified |
| Kernel | Linux `4.9.77 #1 SMP PREEMPT armv7l` (gcc 4.9.1) | `/proc/config.gz` present, `CONFIG_MODULES=y`, `CONFIG_MODVERSIONS=y`, **no `CONFIG_MODULE_SIG`**; vermagic `4.9.77 SMP preempt mod_unload modversions ARMv7 p2v8 `; GPL source in `kobolabs/Kobo-Reader/hw/mt8113-libraC_vision7/kernel.tar.zst.*` |
| Panel | 7" Kaleido 3 color `hwtcon`, **1264×1680 @ 300 dpi**, **32 bpp RGBA** (`R=0, G=8, B=16, A=24`), `stride=5056`, `rotate=1` | Waveforms + CFA LUT on `mmcblk0p8` mounted at `/data/init_bin/{wf_lut.gz,cfa_lut.gz}`; requires `/usr/bin/mdpd -f` |
| Touch & stylus | `Elan Touchscreen` (`ekth6`, `/dev/input/event1`), raw `MT_X 0..1680`, `MT_Y 0..1264` | Portrait mapping: swap X/Y with Y mirrored (`rel=3`: `sx=ry`, `sy=xmax-rx`) |
| Buttons & cover | `gpio-keys` (`/dev/input/event0`): `PageUp` (`KEY_F23`=193, gpio-424), `PageDown` (`KEY_F24`=194, gpio-425), `Hall` (`TLE4913`, gpio-426); `bd71828-pwrkey` (`/dev/input/event3`, `KEY_POWER`=116) | Deep-sleep wake enables under `/sys/devices/platform/gpio-keys/{PageUp,PageDown,Hall}.deepslp_wake_en` |
| Accelerometer | `kx122-accel` (`/dev/input/event2`) | I²C `2-001e` |
| PMIC / Battery / RTC | ROHM `BD71828` (I²C `1-004b`): `/sys/class/power_supply/bd71827_bat` (N428B: `charge_full_design=2189000` µAh, `dcap=2459`), `bd71827_ac`, `/sys/class/rtc/rtc0` (`bd70528-rtc`), `/sys/power/state` (`freeze mem`) | Identical sysfs layout to `rossini` |
| Frontlight | Unified dual-color LUT at `/sys/class/backlight/mxc_msp430.0/brightness` (`0..100`); warmth at `/sys/class/backlight/lm3630a_led/color` (`0..10`, inverted) | Writing `mxc_msp430.0/brightness` automatically scales both cool (`lm3630a_leda`) and warm (`lm3630a_ledb`) channels |
| Wi-Fi & Bluetooth | MediaTek `CONSYS_8512`: `/drivers/mt8113t-ntx/mt66xx/{wmt_drv,wmt_chrdev_wifi,wmt_cdev_bt,wlan_drv_gen4m}.ko`, `/usr/bin/wmt_loader`, `/usr/bin/wmt_launcher -p /lib/firmware` | Exposes `/dev/wmtWifi` (`"1"`/`"0"`/`"A"`), `/dev/stpbt` (H4), `/dev/uhid`; NVRAM `/data/BT_Addr` (64-byte `ap_nvram_btradio_struct`: `[0..5]` BD_ADDR, `[0x0C..0x11]` Radio, `[0x24..0x25]` Radio_ext) |
| BT SCO / USB audio | `/proc/device-tree/mtk-btcvsd-snd@18050000` (identical `reg` `0x18050000`+`0x18080000`, IRQ `0x82`, `mediatek,offset` `0xf00/0x800/0x140/0x144/0x148` to `rossini_sco.c`); `CONFIG_SND_USB_AUDIO=y` | `CONFIG_SND_SOC` not set; out-of-tree `monza_sco.ko` can be built from `src/kmod/rossini_sco.c` against Kobo's 4.9.77 kernel tree |
| USB-C | Configfs gadget `/sys/kernel/config/usb_gadget/g1` on UDC `11211000.usb` (`CONFIG_USB_CONFIGFS_MASS_STORAGE=y`, `CONFIG_USB_CONFIGFS_RNDIS=y`, `CONFIG_USB_CONFIGFS_SERIAL=y`) | Managed by `/usr/local/Kobo/udev/usb` (FAT32 mass storage; unmounts `/mnt/onboard` while attached) |

## 2. Storage & Partitions (`mmcblk0`, 29 GB eMMC)

No rootfs dm-verity and no fscrypt encryption:

| Partition | Label | Size | Role |
|---|---|---|---|
| `mmcblk0p1..p3` | `bl2`, `UBOOT`, `nvram` | 512 KB – 1 MB | Bootloader & NVRAM |
| `mmcblk0p4`, `p5` | `boot_a`, `tee_a` | 48 MB, 4 MB | Kernel + TEE |
| `mmcblk0p6`, `p7` | `hwcfg`, `ntxfw` | 1 MB each | Netronix board config (`ntx_hwconfig -S 1 -p /dev/mmcblk0p6`) + dual-color frontlight LUT |
| `mmcblk0p8` | `waveform` | 10 MB | ext4 `ro` at `/data/init_bin` (`wf_lut.gz`, `cfa_lut.gz`) |
| `mmcblk0p9` | `vendor` | 48 MB | Vendor partition |
| `mmcblk0p10` | `system_a` | 1 GB | ext4 **`rw`** at `/` (~286 MB used, **~673 MB free** — ideal home for `/opt/cyberslate/`) |
| `mmcblk0p11` | `recovery` | 1 GB | Untouched factory recovery rootfs (U-Boot `BootPartNo 11`) |
| `mmcblk0p12` | `userdata` | 27 GB | FAT32 at `/mnt/onboard` (exposed as `KOBOeReader` over USB) |

## 3. Stock Software Stack, Sideloading, Telemetry & OTA

- **Boot:** BusyBox SysV `/etc/init.d/rcS` (344 lines) mounts filesystems, starts `udevd`, `/usr/bin/mdpd -f`, `/sbin/nvram_daemon`, `/usr/local/Kobo/pickel init`, mounts `/mnt/onboard`, extracts `/mnt/onboard/.kobo/KoboRoot.tgz` directly to `/` as `root` (unsigned on 4.x firmware; flips `BootPartNo` to `11` during extract and back to `10` on success), runs `/etc/init.d/ssh`, starts `dbus-daemon`, and launches `/usr/local/Kobo/hindenburg &` + `/usr/local/Kobo/nickel &`.
- **Userland:** BusyBox 1.31.1, glibc **2.19** (`libc-2.11.1.so` symlink), `/bin/wpa_supplicant` 2.9, `dhcpcd`, `/sbin/udhcpc`, Qt Embedded (`nickel`, `fontickel`, `sickel` watchdog, `strickel`, `mtkbtd`), ~14 processes total (314 ELFs).
- **Offline setup & built-in SSH (FW 4.42+):**
  - Add `SideloadedMode=true` under `[ApplicationPreferences]` (and `ExcludeSyncFolders=(\\.(?!kobo|adobe).+|([^.][^/]*/)+\\..+)` under `[FeatureSettings]`) in `.kobo/Kobo/Kobo eReader.conf` to skip forced Wi-Fi / Kobo account setup.
  - Rename `.kobo/ssh-disabled` → `.kobo/ssh-enabled` and reboot to start built-in OpenSSH (`/etc/init.d/ssh`). Note `/etc/ssh/sshd_config` sets `Match User root / ForceCommand /etc/ssh/initial_ssh_setup.sh`, which runs `exec /bin/sh` reading stdin (so automated scripts pipe commands via `ssh -T`). Root home is `/` (`/.ssh/authorized_keys`).
- **Telemetry & OTA:** `libnickel.so` / `strickel` / `hindenburg` own all outbound endpoints (`ssl.google-analytics.com/{collect,g/collect}` queued in `Analytics.conf`, `api.kobobooks.com/1.0/UpgradeCheck/…`, `api.ereaderupgrade.com`, `api.ipinfodb.com`, `storeapi.kobo.com`). Holding back `hindenburg` and `nickel` eliminates 100% of Kobo telemetry and automatic firmware updates (critical to stay off Qt 6 / Kobo OS 5–6).

## 4. Building & Running CyberSlate on Kobo

- **Build (leaves Kindle `cyberslate/bin/` untouched):**
  ```sh
  cyberslate/tools/build.sh --kobo .build/cyberslate
  ```
  Builds FBInk with `KOBO=1 MINIMAL=1` (Monza ID 390), static musl `cyberslate`, `cyberslate-powerd`, `cyberslate-netd`, `cyberslate-btd`, `kmdns`, and glibc 2.19 audio helpers into `.build/cyberslate/bin/`.
- **Runtime hardware support:**
  - `src/boot/xfbink.c`: 8-bit greyscale shadow buffer blitted to 32-bpp RGBA `/dev/fb0` on dirty rects (plus software dark mode with `WFM_GCK16`/`WFM_GLKW16`).
  - `src/boot/evdev_input.c`: `Elan Touchscreen` detection and landscape-raw→portrait (`rel=3`) coordinate mapping.
  - `src/shell/hwkbd.c`: `KEY_F23` / `KEY_F24` physical page-turn buttons.
  - `src/daemons/cyberslate_powerd.c`: `mxc_msp430.0` / `lm3630a_led` sysfs frontlight discovery and `max_brightness` scaling.
  - `src/daemons/cyberslate_netd.c`: `/bin/wpa_supplicant` auto-detection; pass `CYBERSLATE_RESOLV_RUN=/etc/resolv.conf` to `dhcp.sh`.
  - `src/daemons/btd_stpbt.c`: `/data/BT_Addr` MT6631 NVRAM fallback (`0xFC1A` BD_ADDR + `0xFC79` radio table).
- **CyberSlate-only boot (`device/kobo-startup.sh`):**
  - `kobo-startup.sh on` backs up `/etc/init.d/rcS` to `/etc/init.d/rcS.stock` and inserts a 2-line hook before `hindenburg &`.
  - `kobo-startup.sh off` restores `rcS.stock`.
  - Safety contract matches `docs/own-stack.md`: persistent `/opt/cyberslate/boot-arming` failsafe cleared only after first frame + touch/key, `/mnt/onboard/KOBO` USB escape hatch, 15 s heartbeat/crash watchdog guard, `kobo-startup.sh kobo` to launch stock Nickel on demand, and untouched `mmcblk0p11` recovery partition.
