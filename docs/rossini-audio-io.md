# Kindle Basic 2024 (rossini): audio in/out beyond A2DP

Investigated 2026-11-07, FW 5.19.6, kernel 4.9.77-lab126. Nothing built. Details and log lines: NOTES.md, the three
2026-11-07 sections starting "can a USB-C headphone adapter…". Decompiles (gitignored): `firmware/rossini-5.19.6/analysis/`
(libbluetooth.so, libacehal_bt.so.1.0, libbt-vendor.so.1.0).

## USB-C headphone adapter: impossible as wired

- Kernel has it: `SND_USB_AUDIO=y`, `USB_XHCI_MTK=y`, `USB_MTU3_DUAL_ROLE=y`. `usb@11211000` (mtu3) is `dr_mode=otg`
  with an `xhci@11210000` child.
- Board doesn't:
  - `extcon_iddig` has `vbus-gpios` (gpio-427) only, no id-gpio, so `USB_HOST` stays 0 and xHCI never registers.
  - No `enable-manual-drd`, so there's no debugfs mode switch.
  - No 5 V source: no vbus/otg regulator, BD71827 is charger-only, MAX20342 (i2c-0 0x35) is a BC1.2/moisture
    detector. CC ADCs read 0 with the adapter in.
  - No codec, so passive (analog accessory) adapters can't work either.
- Only route: an extcon-forcing kernel module + external 5 V (powered OTG splitter) + an adapter with a DAC.
  Unknown whether the BSP's mtu3 acts on the event. Not pursued.

## Bluetooth headset mic (HFP/SCO): needs a kernel driver

| Layer | State |
|---|---|
| Headset (OpenMove by Shokz) | connects, 6 SDP UUIDs; we only ever use A2DP SRC |
| libbluetooth.so (Bluedroid) | AG present; `btif_hf_get_interface` exported (0x000c6570); CVSD + mSBC |
| libacehal_bt.so.1.0 | `bthal_hfp_hal_init(bt_if)` = `bt_if->get_profile_interface("handsfree")` (+0x58) → `->init(cbs,1)`; `connect` at +8. No importer anywhere in /usr/lib |
| btmanagerd / libace_bt.so | owns the radio; client API has no HFP call ("HFP Not Supported in auto-connect"). acsbtfd is just a client |
| SCO over HCI | dead: built without BTM_SCO_HCI. `btm_route_sco_data` = `osi_free(pkt)`; `bta_ag_ci_sco_data`, `btm_sco_flush_sco_data` empty; no `BTM_ConfigScoPath` |
| Chip SCO route | `BT_InitSCO not support for chipid 0x6631` (PCM setup only for 0x6630); wmt_drv PCM/I2S pins undefined → BT-CVSD |
| BT-CVSD | DT `mtk-btcvsd-snd@18050000`, `mediatek,mtk-btcvsd-snd` (upstream ≥4.19 binding): regs 0x18050000+0x1000, SRAM 0x18080000+0x10000, SPI 130 level, `mediatek,offset=<0xf00 0x800 0x140 0x144 0x148>`. No driver (no SND_SOC), IRQ 130 unclaimed |
| /dev/mem | mmap of both CVSD regions → EPERM (busy `AXI-BUS` 0x18000000-0x180fffff, IO_STRICT_DEVMEM). 0x10001000 allowed |

### What a working path would need

1. **HFP:** our own btmanagerd instance with an LD_PRELOAD shim calling `btif_hf_get_interface()` → init /
   connect / connect_audio. Undo: kill it, `start btmanagerd`. No rootfs write. BT drops briefly.
2. **Mic PCM:** an out-of-tree module porting `sound/soc/mediatek/common/mtk-btcvsd.c` without ASoC. **Built and
   loaded 2026-11-28:** `rossini_sco.ko`, from the BSP's own copy in Amazon's 5.19.6 GPL release (whose kernel builds
   with CRCs identical to Amazon's modules'). The packets are still encoded (CVSD or mSBC); decoding is ours.
3. **App:** 8/16 kHz mono; headset in call mode while recording (Listen pauses).

Unconfirmed until SCO is open: that the chip routes to CVSD with no setup. The steps and where they stand: `docs/plan-bt-mic.md`.
