# The Studio's voices on the Kindle Basic 2024: what was measured

The client contract is `docs/abvstudio-voice-api.md`. These numbers were taken on the Kindle Basic 2024 (its Wi-Fi,
through the VPS), with the Kindle's own voices (Joanna, Salli) as the offline fallback; Books' code is
`src/apps/books/` and `src/audio/cyberslate_tts.c`.

| | |
|---|---|
| First request (DNS + TCP + TLS + the answer) | 0.9–1.2 s; the TLS handshake alone 0.35–0.42 s |
| A request on a kept connection | 0.16–0.9 s; 60 real pieces (71 characters, 5.5 s of audio each) in 22.4 s = **0.37 s a piece** |
| MP3 | 16 kB a second of speech (128 kbit/s); a piece ~83 kB |
| Opus | **the same size as MP3** (125,329 against 125,612 bytes for one sentence), so no reason to add a decoder |
| WAV | 3× MP3 |
| The same text twice | the same length, different bytes: not reproducible bit for bit (the saved file is kept, never compared) |
| CPU to play a Studio piece (MP3 decode + trim, 1×) | **23 ms for 4.0 s of audio**; at 1.6× (Sonic) 33 ms for 2.6 s |
| CPU for the on-device voice (Joanna) | 934 ms for 3.4 s of audio: ~45× more |
| The first request's CPU (OpenSSL: the CA bundle, the handshake) | ~0.4 s, once a session |
| The on-device engine's load (now only when first needed) | 0.6–2 s |
| Level (RMS of the speech, the same six sentences) | `bm_george` −23.3 dB, `bf_emma` −22.3 dB; the Kindle's Joanna −20.4, Salli −19.8 |
| A dead route / no such host / a bad key | 4 s (the connect timeout) / 33 ms / 401 in 0.6 s: each falls back to Joanna |
| A whole novel (Neuromancer: 8,864 pieces, ~10 h) | ~55 min to save, ~580 MB |

The Kindle has curl 8.15 / libcurl 4.8 with OpenSSL 3: cyberslate-tts loads `libcurl.so.4` (dlopen) and keeps one handle,
so one TLS handshake serves a whole session.

## Cloned voices, from the Kindle

- A cloned voice's sample (7.0-8.6 s of audio) arrived in **4.3-4.7 s**, George's in 1.2 s; an id that doesn't
  exist answered 404 in 0.7 s and nothing was said.
- Levels after the Kindle's levelling (the same sentence): cloned voices −20.3 to −22.8 dB (the gain stops
  where a recording's peaks would clip), George −20.6. Studio voices are levelled to Joanna's −20.4 dB, so the
  fallback mid-book doesn't jump: George −20.4…−20.7, Emma −20.4…−20.8 after it.

## What the Kindle asks of the Studio (none of it blocks)

1. **Smaller audio.** 128 kbit/s for 24 kHz mono speech is 3–4× more than it needs: a novel is ~580 MB on the Kindle and
   as much over its Wi-Fi. A `bitrate` field (or just a lower default: 32–48 kbit/s MP3) would make that ~150–220 MB.
   MP3 is the format to keep (the Kindle decodes it with minimp3; Opus came out no smaller).
2. **Loudness.** The voices differ (George 1 dB under Emma) and sit 2–3 dB under the Kindle's own. The Kindle levels
   them itself now (above), so nothing is needed; if the Studio ever normalises its output, say so here.
3. **A book made ahead in one request** (as the story voices will be): a list of {voice, text} in, a stream or an archive
   of the pieces out, so Save this book is one long download rather than ~9,000 requests. Only worth it if the Studio's
   side wants fewer requests: the Kindle's side works as it is.
