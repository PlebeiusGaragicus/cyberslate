# Other Kindle Hardware & Old-Kindle Differences (Archived 2026-12-06)

Summary of hardware/firmware differences and old-Kindle (`kapps`) compatibility patterns archived before stripping dead multi-hardware flags from CyberSlate code. Runtime device detection for the Basic 2024 (`dev_input`, `batt_dir`, `voice_files`) remains in place; full PW2/Oasis old code also lives at git tag `before-one-hardware`.

## Hardware & Firmware Comparison

| Aspect | Kindle Basic 2024 (`rossini`) | Kindle Oasis 3 (`stinger`) | Paperwhite 4 (`moonshine`, Bitchit) |
|---|---|---|---|
| SoC / RAM | MediaTek MT8110 "Bellatrix" (2× A53 in 32-bit mode, 1 GHz), 1 GB | NXP i.MX7 Dual (2× A7), 494 MB | i.MX6 / Cortex-A9 |
| Panel | 1072×1448 @ 300 dpi, HWTCON | 1264×1680 @ 300 dpi, mxcfb (stride 1280); `fb0` `rotate` follows accelerometer `bma2x2` | 1072×1448 @ 300 dpi (slower panel; popup blur ghosts) |
| Firmware / Kernel | 5.19.6, Linux 4.9.77, glibc 2.20 | 5.18.2.1.1, Linux 4.1.15, glibc 2.20 | Older firmware; `bcmdhd` Wi-Fi driver |
| Inputs | Touch `pt_mt`, power `bd71828-pwrkey` | Touch `cyttsp5_mt`, power `max77796-key`, page buttons `gpio-keys`, cover `hall_sensor_disp`, `bma2x2`, 2× `max44009_als` | Standard touch/power |
| Front light | `flIntensity` 0–24 (cool only) | `flIntensity` 0–24 + warmth `currentAmberLevel` 0–24 | `flIntensity` 0–24 |
| Bluetooth / Audio | ACE BT/BLE (`libace_bt.so`), `btmanagerd` + `rossini-hfp.so` + `rossini_sco.ko` (mSBC/CVSD), `libaudioClient` | Broadcom BSA (`libbsa.so` → `bsa_server`, requires `-rdynamic` for `g_lab126_log_mask`); **no ACE**, no `rossini-bt` / HFP mic stack | No Bluetooth audio stack |
| Storage / FUSE quirks | `/mnt/us` FUSE (no Unix permissions) | Amazon `fsp` FUSE returns `EACCES` on `access(X_OK)` even for runnable binaries — check `stat` `S_ISREG` + `0111` instead | USB mass storage |
| Sleep screen | `/var/local/custom_screensavers` | No `/var/local/custom_screensavers` on 5.18 | Custom sleep via Bitchit |
| Wi-Fi AP mode | MediaTek `wlan0` (`rossini/hostnet.sh`) | Broadcom `bcmdhd` (`chit/hostnet.sh`, reloads driver on stop) | Broadcom `bcmdhd` (`chit/hostnet.sh`) |
| Open Oasis item when resumed | — | `Screensaver › None` framebuffer grab rotation with accelerometer (`NOTES.md` 2026-11-15) | — |

## Stripped Old-Kindle (`kapps`) Compatibility Flags

These flags originally allowed `app_bookchat.c`, `app_books.c`, and `app_podcasts.c` to behave differently on the old PW2/Oasis `kapps` build versus the CyberSlate. Since CyberSlate is the sole builder of these files (`chit/` does not compile them), they were removed in the 2026-12-06 refactor:

- `bookchat_plain` (always `0` on CyberSlate): hid the book/content bar and book tools on the initial plain-chat prototype.
- `bookchat_home` (always `1`): gated the Agent home screen, history filters (`All · Chats · Reading`), and back-to-home filing.
- `bookchat_papers` (always `1`): gated the multi-tab content picker (`Books · Papers · Articles · Listening`).
- `bookchat_gl16_frames` (always `1`): selected GL16 frames ≤ 1/250 ms during transcript drag (the Basic's DU frames dropped grey text).
- `bookchat_title` (always `"Agent"`): overrode `"BookChat"` / `"Chat"`.
- `books_modal` (always `1`) & `books_title` (always `"Read Along"`): replaced the old full-page book details view and bottom pager band with the cover-grid modal sheet and inline `‹`/`›` grid slots.
- `podcasts_background` (always `1`): allowed podcast downloads to continue after closing the Podcasts screen.
