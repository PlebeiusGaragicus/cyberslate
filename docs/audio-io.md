# Audio in and out: Bluetooth headsets and the headset microphone

The slate has no loudspeaker, no microphone and no audio codec: sound goes out to a Bluetooth headset over A2DP, and
comes in from the headset's microphone over HFP. On the Kobo, `cyberslate-btd` is the stack (BTstack: A2DP source,
AVRCP, HFP Audio Gateway; `docs/own-stack.md`, "Bluetooth"). The Kindle's Bluedroid shim, and what was measured
there: `docs/kindle/audio-io.md`.

## The microphone path

- The wireless chip routes SCO to the SoC's BT-CVSD block with no setup. The Kobo Libra Colour and the Kindle Basic
  2024 have the same block (DT `mtk-btcvsd-snd@18050000`: regs 0x18050000+0x1000, SRAM 0x18080000+0x10000, SPI 130,
  `mediatek,offset=<0xf00 0x800 0x140 0x144 0x148>`), and no kernel driver for it.
- `src/kmod/rossini_sco.c` is that driver, ported off ASoC from the BSP's `mtk-btcvsd.c`: built for the Kobo as
  `monza_sco.ko` (`tools/build-kobo-kmod.sh`), for the Kindle as `rossini_sco.ko` (`tools/build-kmod.sh`). Either way
  it is `/dev/rossini_sco`: read gives 32-byte packets (30 off the air + a valid flag), write takes 60-byte packets;
  `/proc/rossini_sco` has the counters. Opened with no SCO: no interrupts, a read times out after 1 s.
- Packets arrive encoded: `cvsd.c` and `msbc.c` (libsbc) decode.

## The BT-CVSD block

- One interrupt (SPI 130) every 22.5 ms brings 180 bytes: three 60-byte packets, read as six 30-byte halves, each
  with its own valid flag. CVSD and mSBC alike.
- connsys fills two RX buffers in turn (SRAM offsets 0x3c00 and 0x3cdc; TX 0x3dc0 and 0x3e9c), one every 22.5 ms. A
  block not read within ~22–45 ms is written over, and the control word says so: bit 24 (`BT_CVSD_RX_OVERFLOW`); bit
  23 is TX underflow.
- The interrupt doesn't wake a CPU from `dpidle`: the CPU wakes for something else and finds it waiting, and blocks
  are lost (15 % in a measured run). So the module holds `pm_qos_add_request(PM_QOS_CPU_DMA_LATENCY, 1000)` from open
  to release: no deep idle while call audio is open. A storm guard turns the interrupt off at 400/s.
- Lost blocks in a capture: an interrupt's third packet doesn't follow its second with every packet marked valid, and
  a steady tone's phase breaks.
- The module queues 18 TX packets (135 ms) before a write waits, and 64 RX halves. With nothing written in time it
  sends silence (0xAA for CVSD, mSBC's silent frame).
- A headset sends nothing on SCO while its A2DP stream is started: music is paused before the microphone opens.

## mSBC

- The link (HFP's T2): Setup Synchronous Connection with 8000/8000, max latency 13, voice setting 0x0063,
  retransmission 2, packet types 0x0388 → eSCO every 12 slots, window 4, 60 bytes, air mode 3 (transparent).
- connsys sends a transparent eSCO to the BT-CVSD block with nothing more asked. A 60-byte packet is one mSBC frame:
  `01`, then `08`, `38`, `c8`, `f8` in turn, the 57-byte frame (it starts `ad`), a pad byte; 120 samples, 7.5 ms at
  16 kHz.
- A headset without codec 2 (mSBC), or an mSBC link that doesn't come up, gets CVSD.

## What arrives: level, band, bit order

- A Shokz OpenMove's voice, loud frames before any gain: −28 dBFS over mSBC, −45 dBFS over CVSD (~17 dB less).
- Over mSBC: the voice 30–38 dB over the noise between words; the band to 7 kHz; 1–2 % of packets marked bad
  (CVSD: ~5 %).
- **A byte's lowest bit is first.** The bit order can't be told by ear or by a transcript: read highest bit first, low
  tones survive and the rest is noise, words can be made out, and a transcriber copes. What tells: the correlation of
  a bit with the next is −0.71 inside a byte; across a byte's edge it is −0.72 read lowest first, −0.02 highest
  first. Decoded right, CVSD stops at 4 kHz.

## Off the record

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
  Nothing of it is logged or kept on the slate. The sound does go to the Studio's transcriber, which is how the way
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

## The headset's battery and buttons

- Battery: the headset's `AT+XAPL=…` is answered as an iPhone answers (`+XAPL=iPhone,2`); it then sends
  `AT+IPHONEACCEV=count,key,value,…`, key 1 the level in tenths (0–9), at each connect and as it changes.
- A hold of the headset's voice button sends `AT+BVRA=1`; `cyberslate-btd` pauses A2DP on it before SCO opens.
- `/tmp/cyberslate/hfp.state`, rewritten at each change: `volume`, `battery`, `battery_charging`, `calls`, `kind`,
  `anc`.

## Checking it

- `/proc/rossini_sco` after a session: `irqs`, `rx N valid N xrun N`, `tx N silence N`, the last control word and
  pointers, `chip rx_overflow N tx_underflow N gap_us MIN..MAX` (healthy: no overflow past the first, gaps ~22500).
- On the Mac: `tools/sco-decode.py` (a raw capture to sound), `tests/callaudio-test.py` (both coders, the bit order,
  concealment, on made-up sound and on captures).
