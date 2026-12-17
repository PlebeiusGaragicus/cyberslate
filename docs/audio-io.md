# Kindle Basic 2024 (rossini): audio in/out beyond A2DP

FW 5.19.6, kernel 4.9.77-lab126. The USB-C finding stands as investigated; the headset microphone is built (below).
Decompiles (gitignored): `firmware/rossini-5.19.6/analysis/` (libbluetooth.so, libacehal_bt.so.1.0,
libbt-vendor.so.1.0).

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

## Bluetooth headset mic (HFP/SCO): what the stock device has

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

### As built

- **HFP:** our own btmanagerd with `cyberslate-hfp.so` preloaded (`src/daemons/cyberslate_hfp.c`): on `init` it takes
  `btif_hf_get_interface()` (Android 7 layout, 0x4c bytes) and runs the Audio Gateway as a phone with no call.
  Commands in through `/tmp/cyberslate/hfp.cmd`, events out in `/tmp/cyberslate/hfp.log`. Started by
  `device/btstack.sh`. Service Level Connection in 0.6 s; call audio opens in 35–61 ms on a link the Kindle
  paged and ~1.2 s on one the headset made (below).
- **Mic PCM:** `rossini_sco.ko` (`src/kmod/`, `tools/build-kmod.sh`): the BSP's `mtk-btcvsd.c` from Amazon's 5.19.6
  GPL release (`Kindle_src_5.19.6_4832540042.tar.gz`, matching `/etc/version.txt` …-483254) ported off ASoC, as
  `/dev/rossini_sco` (read: 32-byte packets, 30 off the air + a valid flag; write: 60-byte packets; `/proc/rossini_sco`:
  counters). Probe: `18050000.mtk-btcvsd-snd`, irq 24, infra_misc 0x01c01224. Opened with no SCO: no interrupts, read
  times out after 1 s, release is clean. The built kernel's Module.symvers agrees with all 437 CRCs of Amazon's
  modules; `module_layout` matches.
- **The chip routes SCO to BT-CVSD with no setup** (confirmed): 44.5 interrupts/s, 96 % of packets valid. Packets
  arrive encoded; `cvsd.c` and `msbc.c` (libsbc) decode. A byte's lowest bit is first. CVSD round trip: 440 Hz in,
  438 Hz out. The headset's mic gain setting changes nothing.
- **Wideband:** Amazon's Bluedroid is built without mSBC (AT+BAC answered ERROR); the shim does the codec exchange
  itself and opens the eSCO transparent. On by default (`config/btstack.conf` `wide=0`: narrowband).
- The interrupt doesn't wake a CPU from `dpidle` (15 % of blocks lost): the module holds a latency request while open.
  A storm guard turns the interrupt off at 400/s. A started A2DP stream silences SCO (`a2dp-suspend` first).
- **Ways back:** nothing persists. A restart drops the module, our btmanagerd and `/var/tmp`; `tools/hfp-lab.sh stop`
  (in kindle-hacking) puts Amazon's btmanagerd back without one. A module bug can panic the kernel: the Kindle
  restarts by itself or after a ~40 s power-button hold. No rootfs write, no upstart change.

### The BT-CVSD block

- One interrupt (SPI 130) every 22.5 ms brings 180 bytes: three 60-byte packets, read as six 30-byte halves, each
  with its own valid flag. CVSD and mSBC alike.
- connsys fills two RX buffers in turn (SRAM offsets 0x3c00 and 0x3cdc; TX 0x3dc0 and 0x3e9c), one every 22.5 ms. A
  block not read within ~22–45 ms is written over, and the control word says so: bit 24 (`BT_CVSD_RX_OVERFLOW`); bit
  23 is TX underflow.
- The data is whole when the interrupt comes: the same SRAM read twice in the handler and once more an interrupt
  later was identical in 398 of 399.
- cpuidle has four states: WFI, mcdi-cpu, mcdi-cluster, `dpidle` (exit latency 1.8 ms on paper). `dpidle` isn't left
  for this interrupt: the CPU wakes for something else and finds it waiting, 1–100 ms after the one before, and the
  next follows within a few ms. In 10.2 s: 386 interrupts where 453 were due, 75 with the overflow flag. With
  `dpidle` ruled out: 455, the longest gap 22.75 ms, one overflow (the block waiting at open).
- Three ways rule it out, with the same result: `disable` in sysfs on states 1–3; 1000 µs written to
  `/dev/cpu_dma_latency`; the module's `pm_qos_add_request(PM_QOS_CPU_DMA_LATENCY, 1000)` from open to release (what
  is built). So there is no deep idle while call audio is open.
- How lost blocks look in a capture: an interrupt's third packet doesn't follow its second (20–40 % of interrupts)
  with every packet marked valid, and a steady tone's phase breaks.
- The module queues 18 TX packets (135 ms) before a write waits, and 64 RX halves. With nothing written in time it
  sends silence (0xAA for CVSD, mSBC's silent frame).

### Wideband: the codec exchange and the link

- The controller's codecs are CVSD and transparent. In Bluedroid `bta_ag_setcodec` is a 4-byte stub and the AG's
  +BRSF is 3431 (0xd67), bit 9 (codec negotiation) clear, so no headset sends `AT+BAC`. With bit 9 set the OpenMove
  (AT+BRSF=959; transparent data and EDR eSCO among its features) sends `AT+BAC=1,2`.
- libbluetooth calls `BTA_AgRegister`, `bta_ag_at_parse` and `btsnd_hcic_setup_esco_conn` through its PLT, so the
  shim's own are found first: bit 9 added; `AT+BAC`, `AT+BCS`, `AT+BCC` renamed in the buffer to `+ZAC`, `+ZCS`,
  `+ZCC`, which the stack hands to `on_unknown`; the link's settings replaced once mSBC is agreed. Only when
  `/tmp/cyberslate/hfp.wbs` exists as Hands-Free registers (`btstack.sh` makes it unless `wide=0`).
- The exchange: `+BCS: 2` out, the headset's `AT+BCS=2` back (waited for 2 s). Once a connection, at its first
  opening; again after the headset's `AT+BAC` or an mSBC link that failed. No answer, or a headset without codec 2:
  `+BCS: 1` and CVSD. An mSBC link that doesn't come up is opened once more as CVSD, and that headset stays on CVSD
  until it reconnects. In the log: `codecs LIST ADDR`, `codec 1|2 ADDR`.
- The link (HFP's T2): Setup Synchronous Connection (0x0428) with 8000/8000, max latency 13, voice setting 0x0063,
  retransmission 2, packet types 0x0388 → eSCO every 12 slots, window 4, 60 bytes, air mode 3 (transparent).
- connsys sends a transparent eSCO to the BT-CVSD block with nothing more asked. A 60-byte packet is one mSBC frame:
  `01`, then `08`, `38`, `c8`, `f8` in turn, the 57-byte frame (it starts `ad`), a pad byte; 120 samples, 7.5 ms at
  16 kHz.
- Tried: the OpenMove and the OpenRun (both Shokz), mSBC both ways. A headset without mSBC stays on CVSD; that path
  was run only with `wide=0`.

### What arrives: level, band, bit order

- The OpenMove's voice, loud frames before any gain: rms 1300–1450 (−28 dBFS) over mSBC, 100–200 (−45 dBFS) over
  CVSD: ~17 dB. Opened as a phone call (`SCO_MODE=call`) or as voice recognition (`SCO_MODE=vr`) it is the same (rms
  1292 / 1447 / 1347).
- Over mSBC: the voice 30–38 dB over the noise between words; the band to 7 kHz (the OpenMove's own mic is ~25 dB
  down above 3.4 kHz); 1–2 % of packets marked bad (CVSD: ~5 %).
- The bit order can't be told by ear or by a transcript. Read highest bit first, low tones survive and the rest is
  noise 0–3 dB under the voice: words can be made out, a transcriber copes, and there is less energy above 2 kHz
  (the voice's own high band is smeared away), so "hisses less" picks the wrong order. What tells: the correlation
  of a bit with the next is −0.71 inside a byte; across a byte's edge it is −0.72 read lowest first, −0.02 highest
  first. Decoded right, CVSD stops at 4 kHz (loud frames, rms at 300–3400 Hz / 4–8 kHz: 160 / 12; wrong: 190 / 43).
  Through the spec's coder: 23–25 dB of signal over noise read right, 6–10 dB backwards.

### Call audio and the music

- A headset sends nothing on SCO while its A2DP stream is started (read-aloud speaking: 210 packets, 0 valid).
- `a2dp-suspend` alone doesn't hold: with a stream open, audiomgrd starts A2DP again 0.24 s later. Bluedroid's A2DP
  control channel asks `btif_hf_is_call_idle()` before a start (one caller, through the PLT); the shim defines it:
  not idle from `a2dp-suspend` to `noaudio` / `endcall`. The start is refused "in call", as on a phone, and the
  music starts again by itself after. With an audiobook playing: 930 of 930 packets valid, 117 starts refused.
- SCO left open leaves the headset in call mode, with no music. `cyberslate-mic` closes it on SIGTERM. After a SIGKILL,
  or the headset's own `AT+BCC` with nobody listening, the shim's `sco_watch` closes it: `/proc/rossini_sco` not
  `open 1` on three looks 2 s apart (5.5 s).

### Two links, and how fast call audio opens

- A headset has a music link (A2DP; Amazon's `acsbtfd` knows only this one: its `BTstate`) and, through the shim, a
  calls link (Hands-Free), both on one ACL. btfd ends the music link after 20 min with nothing playing
  (`PowerSaveTimeout`, 1200 s) and says `BTstate 1` with Hands-Free still up; `radio.c` therefore also asks
  `headset_calls_now()` before turning Bluetooth off.
- acsbtfd's lipc `Disconnect ADDR` then `Connect ADDR` does not end the ACL while Hands-Free is up.
- Amazon's connection manager brings a headset in for A2DP only, and a headset the Kindle paged doesn't ask for
  Hands-Free itself. The shim follows the music: every 5 s, a headset connected for A2DP (`btif_av_is_connected`,
  `btif_av_get_addr`) with none for calls gets `connect`; four tries 15 s apart, then it is left alone until the
  music's headset changes. `connect` with no address does the same on demand (what `sco_open` sends). Hands-Free
  dropped by hand is back in 4 s.
- An acsbtfd started after the headset is already on A2DP never hears of it (it waits for a connection's event and
  doesn't ask who is connected): `BTstate` stays 1 while `ListPaired`, which asks btmanagerd, says connected. The
  OpenRun is back on A2DP 1 s after btmanagerd starts; `btstack.sh` restarts acsbtfd 3 s in. The repair (`in_step`,
  at the end of `start` and `stop`, and `btstack.sh step`, which the players run before they say "out 0"): an audio
  device (major class 4 in its `DevClass`, `/var/local/zbluetooth/bt_config.conf`) connected with BTstate not 2 →
  `com.lab126.btfd` `Disconnect ADDR`, 3 s, `Connect ADDR`.
- `init` written before btmanagerd has loaded the stack fails (`err init: no handsfree interface`): `btstack.sh`
  asks until the log has `init 0`, six tries. A btmanagerd of ours that ends without a `stop` is started again when
  it had run 5 minutes, else Amazon's is.
- **Call audio opens in 35–61 ms on a link made after a start of our stack (the Kindle pages the headset), and in
  ~1.16 s once the headset has called the Kindle**: the controller sits that long on every HCI Setup Synchronous
  Connection. Ruled out on the device: the role (master or slave), the headset's feature list, the codec, who pages.
  Dropping the link and calling back doesn't help (seven tries, 1175–1203 ms each, the same ACL handle 0x32), nor
  does paging a made-up address in between. It is state in the MediaTek controller; only a restart of the stack
  (~10 s without Bluetooth) or an HCI Reset clears it. The shim logs `link ADDR: …` and `audio up in N ms`.
- The OpenRun neither sends nor plays call audio for ~1.3 s after the link opens. Press → beep: ~1.4 s after a start
  of our stack, ~2.6 s once the headset has called the Kindle.
- The OpenMove's microphone sends 0.2 s after the link opens. The OpenRun's wait is the same whether its button or
  the Kindle asked for the audio.
- `sco_open` waits for 16 packets in a row marked valid (60 ms; 3 s at most), then plays one beep (880 Hz, 0.12 s):
  on the OpenRun 1.24–1.36 s after the device opens. The beep comes back through the OpenRun's microphone from 0.10
  to 0.28 s after `sco_open` returns and rings to 0.40 s: the recorder skips 0.38 s (`sco_skip_s`; `rec`: 0.6 s).
- A hold of the headset's voice button sends `AT+BVRA=1` (the log: `button voice 1`); how long the hold must be is
  the headset's firmware. From there to our `a2dp-suspend`: 0.13–0.16 s with the app running, 0.44–0.50 s when it
  starts from the warm Python.

The 1.16 s in HCI, and what doesn't change it:

- It passes between Setup Synchronous Connection and its Command Status (6–8 ms on a fast link); Synchronous
  Connection Complete follows 32–35 ms later on both kinds. ACL traffic (AVRCP) flows meanwhile. The first opening
  after a pause takes 0.17 s more (0.21 s, 1.37 s). The OpenMove and the OpenRun alike.
- A link the Kindle pages after a start of our stack has ACL handle 0x33.
- On a link the headset made the Kindle is slave: Connection Request accepted with role 1, no Role Change. For a
  device it knows, `btm_acl_created` copies the kept features and sends no Read Remote Features on an incoming link.

| Tried (the OpenRun, but for the last) | How | Setup command → `audio 2` |
|---|---|---|
| The Kindle as master of the headset's link | `BTM_SwitchRole` 1 s after `conn 3` (Role Change, master) | 1.20, 1.23 s |
| The Kindle as slave of a link it made | the shim's `role ADDR slave` | 0.11, 0.16 s (master: 0.04–0.07 s) |
| The headset's features asked over HCI on its link | `btm_acl_created`, `btm_establish_continue` wrapped (PLT) | asked and answered (041b, 041c ×2), then 1.16 s |
| The headset's connection accepted as its master | `btsnd_hcic_accept_conn` wrapped: role 0 (Role Change before Connection Complete) | 1.16, 1.16, 1.16 s |
| CVSD in place of mSBC | an OpenMove link with no wideband | 1.37 s |

None of these is in the shim: it wraps `btsnd_hcic_accept_conn` and `btsnd_hcic_create_conn` only to log who called
(`link ADDR: …`), and `role` and `drop` (HCI Disconnect) stay as lab commands. `BTM_GetRole`, `BTM_SwitchRole`,
`BTM_SetPowerMode` and `BTM_ReadPowerMode` are in `libbluetooth.so`; BTM calls belong on the stack's thread, which
`bta_dmexecutecallback(fn, arg)` reaches.

### Off the record

`cyberslate-mic record` with `MIC_STREAM` and `MIC_OFFRECORD` (`App.record(stream=True, offrecord=True)`; Journal's
voice memos) acts on what its live transcript says (`src/audio/record_words.c`, `off_sync` in `cyberslate_mic.c`).

- "Off the record", anywhere in a sentence, in any partial (about a second after it is said): from then on the
  microphone's sound is levelled and streamed but written to neither WAV, and no `partial` or `final` is told. The
  utterance it was said in is committed without the sound still waiting to be sent; its final is told cut before the
  phrase, without word times (`stream_miss`: the app asks the memo for them after Stop), and both WAVs are cut back to
  where the phrase began by that final's token times (3 s before it was heard when there are none: a final that
  didn't come, a pause or the button within that second). RNNoise is started again at the cut, so nothing it held
  comes out into what is written next. Lines: `off`, the final, `cut MS` (the memo's length now).
- Off the record, an utterance is let go (`cancel`) at each pause the transcriber reports (a partial with an empty
  `tail`), so its words don't pile up there; a link that fails lets it go too and the next sound begins another.
  Nothing of it is logged or kept on the Kindle. The sound does go to the Studio's transcriber, which is how the way
  back is heard; the broker's `stt_stream.py` keeps it in memory for the utterance and logs sizes only.
- "On the record" comes back only as a whole sentence after which the speaker paused (the last sentence of a partial
  with an empty `tail`, or of one that is still the last 2.5 s later: the Studio leaves a word it revised at the pause
  in `tail`), so "I'd go on the record as saying" doesn't start the recording under what is said next. It may be led
  in: "okay, we're back on the record". `pause` and `onrecord` on stdin end it too. Line: `on`. The memo goes on
  from the cut: its times stay positions in the WAV, and the app keeps how long the gap was (Journal:
  `NAME.gaps.json`, and a black bar in the words).
- "Can you hear me", "are you still there", "are you recording" and the like, as a whole sentence followed by a
  pause, are answered in the headset over the call audio: `spoken/recording.wav`, or `spoken/off-the-record.wav`
  when off the record (`MIC_SAY_REC`, `MIC_SAY_OFF`; made by `tools/voice-clips.py`), a double note when there is
  no clip. The answer comes back through the headset's microphone into a memo that is on the record.
- The cues over the call audio: three falling notes going off, three rising coming back (push-to-talk's are two).
- With no stream (offline, a server without one) no phrase is heard: "off the record" does nothing and no cue
  plays, and a stretch that is off stays off until a pause or the button.
- `python3 -I tests/offrecord-device.py` runs the recorder's `live` mode on the Kindle against a stand-in transcriber
  on loopback (no headset): what is told, where the cut lands, and that none of the off-the-record sound is in the
  memo. `tests/record-words-test.py` has the phrases; `tests/journal-offrecord-test.py` Journal's side.

### A sleeping link

- The stack asks for sniff 7 s after the last traffic (HCI Sniff Mode max 800 / min 400 slots, attempt 4, timeout 1;
  sniff subrating: max latency 1200 slots). The headset takes 800 slots: the link is heard every 0.5 s.
- Nothing travels on the ACL while SCO carries the sound, so a link can be sniffing 0.2 s after a recording closed.
- An AT exchange (the codec's) takes 0.35–1.1 s across a sniffing link, 0.05 s across one that is awake.
- Bluedroid leaves sniff before SCO by itself (`BTM_CreateSco`, `btm_sco_chk_pend_unpark`): Exit Sniff → Mode Change
  0.34–0.49 s. The shim's `btu_wake` asks for the same (`BTM_SetPowerMode`, active) as the codec exchange goes out,
  so the two waits run together. It is not asked earlier (a keyboard coming up): that would keep the link awake.
- `a2dp-suspend` → the setup command: 0.05–0.08 s at a connection's first opening on a link that is awake,
  0.001–0.008 s at the later ones; on a sleeping link 0.34 s to leave sniff, then 0.05 s.
- Tap → beep for dictation on a sleeping link (OpenRun): 1.8–2.4 s on a link the Kindle made, 3.0–3.6 s on the
  headset's.

### The headset's battery, volume and buttons

- Battery: the headset's `AT+XAPL=…` is answered as an iPhone answers (`+XAPL=iPhone,2`); it then sends
  `AT+IPHONEACCEV=count,key,value,…`, key 1 the level in tenths (0–9), at each connect and as it changes (OpenRun).
- Its own volume for music is AVRCP's absolute volume. Amazon's A2DP source enables AV with features 0x8049
  (remote-control target only) and BTA drops a command sent without the controller role: the shim wraps
  `BTA_AvEnable` → 0x824b. This build's `AVRC_BldCommand` writes only the PDU's head (PDU, 0, a length of 0): the
  shim appends the parameters. The answers are read in `btif_rc_handler` (wrapped; called through the PLT).
- OpenRun: the registration (PDU 0x31, event 0x0d) answers "interim, 68"; a set (PDU 0x50) of 60 / 90 / 70 is
  accepted with that value. It answers in 16 steps of the 0–127.
- Amazon's stack and the headset exchange a "play position" notification every second while connected.
- In the log: `button voice 1|0` (`AT+BVRA`), `button audio` (the headset's `AT+BCC`), `button answer|hangup|redial`,
  `vol speaker|mic N` (0–15), `battery N`, `volume N`.
- `/tmp/cyberslate/hfp.state`, rewritten at each change: `addr`, `calls`, `battery`, `battery_charging`,
  `call_volume`, `volume`, `kind` (the minor device class from bt_config.conf's `DevClass`), `anc`.

### Measuring on the Kindle

- A quiet opening of call audio (nothing heard): `/mnt/us/cyberslate/bin/cyberslate-mic raw /var/tmp/x.raw 1 0 0`, then
  the new lines of `/tmp/cyberslate/hfp.log`: `audio up in N ms` is the setup (`esco:` is written for mSBC only).
- A start as the user hears it: `SCO_DEBUG=1 /mnt/us/cyberslate/bin/cyberslate-mic rec /var/tmp/m.wav 2`.
- `/proc/rossini_sco` after a session: `irqs`, `rx N valid N xrun N`, `tx N silence N`, the last control word and
  pointers, `chip rx_overflow N tx_underflow N gap_us MIN..MAX` (healthy: no overflow past the first, gaps ~22500).
- What connsys does, interrupt by interrupt: `cyberslate-mic raw OUT.raw SECONDS HZ SNAP` (kindle-hacking's
  `tools/hfp-lab.sh raw`). HZ: a steady tone to the headset, whose echo in the mic shows any slip between packets by
  its phase. SNAP (≤ 512): each interrupt's time, control word, pointers and 1 KiB of SRAM, read from
  `/proc/rossini_sco_snap`.
- `SCO_MODE=call|vr` opens the audio as a phone call or as voice recognition (`cyberslate-mic`, by hand).
- On the Mac: `tools/sco-decode.py` (a raw capture to sound), `tests/callaudio-test.py` (both coders, the bit order,
  concealment, on made-up sound and on captures). The captures, in kindle-hacking's `recon/bt-mic/`:
  `sco-nb-2026-11-28-1737.raw` (CVSD), `sco-2026-11-30-090509.raw` (mSBC), `sco-2026-11-30-085431.*` (the late
  interrupt, with its snap), `hci-2026-12-03.txt` (HCI lines of fast and slow links).
- An HCI capture: set `BtSnoopLogOutput=true` in `/var/local/zbluetooth/bt_stack.conf` (keep a copy, put it back),
  restart our stack; the file is `/mnt/us/bt_snoop_log`, started again at each start of the stack. It holds the
  pairing's link key (HCI 0x040b): keep excerpts, never the file.
- A slow link can only be had by the user switching the headset off and on: ask once, with everything else ready.
  Each restart of Bluetooth drops the headset for ~10 s: say when it was done.
