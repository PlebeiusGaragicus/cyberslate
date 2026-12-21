# Other Kindle Hardware Differences

Reference of verified hardware and firmware differences across Kindle generations for porting CyberSlate beyond the Kindle Basic 2024 (`rossini`). Runtime device detection (`dev_input`, `batt_dir`, `voice_files`) discovers peripherals dynamically rather than checking model IDs.

## Hardware & Firmware Comparison

| Aspect | Kindle Basic 2024 (`rossini`) | Kindle Oasis 3 (`stinger`) | Paperwhite 4 (`moonshine`, Bitchit) |
|---|---|---|---|
| SoC / RAM | MediaTek MT8110 "Bellatrix" (2× A53 in 32-bit mode, 1 GHz), 1 GB | NXP i.MX7 Dual (2× A7), 494 MB | i.MX6 / Cortex-A9 |
| Panel | 1072×1448 @ 300 dpi, HWTCON | 1264×1680 @ 300 dpi, mxcfb (stride 1280); `fb0` `rotate` follows accelerometer `bma2x2` | 1072×1448 @ 300 dpi (slower panel; popup blur ghosts) |
| Firmware / Kernel | 5.19.6, Linux 4.9.77, glibc 2.20 | 5.18.2.1.1, Linux 4.1.15, glibc 2.20 | Older firmware; `bcmdhd` Wi-Fi driver |
| Inputs | Touch `pt_mt`, power `bd71828-pwrkey` | Touch `cyttsp5_mt`, power `max77796-key`, page buttons `gpio-keys`, cover `hall_sensor_disp`, `bma2x2`, 2× `max44009_als` | Standard touch/power |
| Front light | `flIntensity` 0–24 (cool only) | `flIntensity` 0–24 + warmth `currentAmberLevel` 0–24 | `flIntensity` 0–24 |
| Bluetooth / Audio | ACE BT/BLE (`libace_bt.so`), `btmanagerd` + `cyberslate-hfp.so` + `rossini_sco.ko` (mSBC/CVSD), `libaudioClient` | Broadcom BSA (`libbsa.so` → `bsa_server`, requires `-rdynamic` for `g_lab126_log_mask`); **no ACE**, no `cyberslate-bt` / HFP mic stack | No Bluetooth audio stack |
| Storage / FUSE quirks | `/mnt/us` FUSE (no Unix permissions) | Amazon `fsp` FUSE returns `EACCES` on `access(X_OK)` even for runnable binaries — check `stat` `S_ISREG` + `0111` instead | USB mass storage |
| Sleep screen | `/var/local/custom_screensavers` | No `/var/local/custom_screensavers` on 5.18 | Custom sleep via Bitchit |
| Wi-Fi AP mode | MediaTek `wlan0` (`device/hostnet.sh`) | Broadcom `bcmdhd` (reloads driver on stop) | Broadcom `bcmdhd` |
| Known Oasis porting item | — | `Screensaver › None` framebuffer grab rotation with accelerometer | — |

## Panel & E-Ink Notes

- On the Basic 2024's panel, DU frames drop grey text during drag, so transcript dragging uses GL16 frames capped at ≤ 1 per 250 ms.
