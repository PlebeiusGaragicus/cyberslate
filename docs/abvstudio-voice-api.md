# ABVStudio's voice API: speech and transcription for the Kindle apps

Contract for ABVStudio's speech and transcription endpoints at `https://api.abvstudio.net`, used by
Books and other CyberSlate apps. Books uses two Studio voices
(alternating narrator and characters, defaulting to `bm_george` and `bf_emma`) when Wi-Fi is
available and falls back to the on-device voices (Joanna, Salli) offline.

## The short version

    POST https://api.abvstudio.net/v1/audio/speech
    Authorization: Bearer KEY            (the same key as Storytime and BookChat: config/llm.env's API_KEY)
    Content-Type: application/json

    {"input": "The lantern did not answer, of course.", "voice": "bm_george", "response_format": "wav"}

The answer's body is the audio. A sentence takes about **0.3-0.4 s** on the
Studio (even while generating an image); add network latency. Test from a workstation:

    curl -s https://api.abvstudio.net/v1/audio/speech -H "Authorization: Bearer $API_KEY" \
      -H 'Content-Type: application/json' \
      -d '{"input":"Good night, little lantern.","voice":"bm_george","response_format":"wav"}' -o george.wav

## `POST /v1/audio/speech`

| Field | |
|---|---|
| `input` | The text. **At most 5,000 characters** (413 beyond). The server speaks one request at a time, so send a book sentence by sentence or a paragraph at a time, never a chapter. |
| `voice` | A voice id from the list below. Missing or unknown: `bm_george`. |
| `response_format` | `mp3` (the default), `wav`, `pcm`, `opus`, `flac`. Anything else: 400. |
| `speed` | 0.5 to 2 (clamped), default 1. The voice itself speaks faster or slower; pitch does not change. |
| `model` | Ignored: there is one (Kokoro, 82M). |

What comes back, by format (the same 7-second sentence):

| `response_format` | What it is | Size |
|---|---|---|
| `wav` | RIFF, PCM, **24,000 Hz, 16-bit, mono** | 343 kB (48 kB a second) |
| `pcm` | The same samples with no header (s16le, 24 kHz, mono) | 343 kB |
| `mp3` | MPEG layer III, 24 kHz mono, 128 kbit/s, with an ID3 tag | 115 kB (16 kB a second) |
| `opus`, `flac` | Not measured on a Kindle | about 1/3 and 1/2 of WAV |

The body is sent as it is made (chunked, no Content-Length). For one sentence
that makes no difference; for a long paragraph the first sound arrives in under
a second. Closing the connection stops the work on the Studio.

Errors are JSON, `{"error": {"message": …, "type": …}}`: 401 no or bad key, 400
a bad field, 413 too long, 502/503 the audio server is down or restarting.
**The first request after the Studio restarts takes up to 30 s** (the model
loads); after that it stays loaded.

There are **no word or sentence times** in the answer. A request is one piece
of text and its audio; the caller knows which sentence it asked for.

## The voices

`GET /v1/audio/voices` (same key) gives `{"default": "bm_george", "data": [{"id": …}, …]}`.
The first letter of an id is its language, the second `f` (female) or `m` (male):

| | Voices |
|---|---|
| British English (`b`) | `bm_george` (default), `bm_daniel`, `bm_fable`, `bm_lewis`, `bf_emma`, `bf_alice`, `bf_isabella`, `bf_lily` |
| American English (`a`) | `am_michael`, `am_adam`, `am_echo`, `am_eric`, `am_fenrir`, `am_liam`, `am_onyx`, `am_puck`, `am_santa`, `af_heart`, `af_alloy`, `af_aoede`, `af_bella`, `af_jessica`, `af_kore`, `af_nicole`, `af_nova`, `af_river`, `af_sarah`, `af_sky` |
| Spanish (`e`) | `ef_dora`, `em_alex`, `em_santa` |
| French (`f`) | `ff_siwis` |
| Italian (`i`) | `if_sara`, `im_nicola` |
| Portuguese (`p`) | `pf_dora`, `pm_alex`, `pm_santa` |
| Hindi (`h`) | `hf_alpha`, `hf_beta`, `hm_omega`, `hm_psi` |

The list also names Japanese (`j…`) and Mandarin (`z…`) voices: **they do not
work yet** (their text processing is not installed on the Studio).

A voice reads any text in its own language's pronunciation: an English text
with a French voice is read as French would read it.

## Cloned voices

The voices the key's person saved in ABVStudio's Voices section (a recording of
them reading a sentence) are on the API too. A key is for a person (Settings,
API keys; the household's owner until one is chosen), and it gets that
person's voices.

- `GET /v1/audio/voices`: they come **first** in `data`, each
  `{"id": "mine:<12 hex>", "name": "what they called it", "kind": "cloned"}`;
  Kokoro's stay `{"id": "bm_george"}` (cloned voices are listed first, followed by Kokoro's 54).
- `POST /v1/audio/speech` with `"voice": "mine:<id>"`: the same answer as for
  Kokoro (MP3 by default; WAV and PCM are 24 kHz mono). `speed` is ignored for
  a cloned voice.
- **An unknown or deleted `mine:` id answers 404**, never the default voice.
  (A voice that is not `mine:…` and not one of Kokoro's still gets `bm_george`.)
- **Slower than Kokoro**: about 2.4 times faster than real time, so a sentence
  of 3 s takes about 1.5 s on the Studio (measured through the API: 1.5-1.7 s),
  a 7 s one about 3 s. The model loads at its first use after the Studio
  restarts: that request took 12 s. It then stays loaded (4.7 GB).
- One request at a time, as for Kokoro; cloned and Kokoro requests go to
  different servers, so one does not wait for the other.
- A whole book saved in a cloned voice (about 9,000 pieces, about 4 hours of
  the cloning server) is allowed and needs no pacing from the Kindle beyond one
  request at a time. It slows the family's chats and pictures somewhat while it
  runs (not measured for cloning; Kokoro flat out took a third off the chat
  model's speed), so overnight is the kind time for it.
- A voice renamed in ABVStudio keeps its id; one deleted and recorded again
  gets a new id.

## Books with two voices

Books already cuts the page into pieces at sentence ends and at the edges
of a quotation, and reads each piece as the narrator or as a character
(`app_reader.c`: `narrator()`, `dialog_voice2()`, the `Expr` of a piece). The
server needs nothing more than that: **one request per piece, with that
piece's voice.**

- A suggested pair: narrator `bm_george`, characters `bf_emma` (a clear
  contrast: man and woman, both British). Other pairs worth offering in the
  Voice panel: `bm_george` + `am_michael`, `bf_emma` + `bm_george`,
  `af_heart` + `am_michael`. Nobody has compared pairs by ear yet.
- The requests are independent, so the three pieces Books keeps ahead of
  the voice can be fetched ahead in order. Do not send them at once: the server
  takes them one at a time anyway, and a queue of requests from one Kindle
  holds up another reader's.
- Speed: either send `speed` (the voice re-speaks; changes take a new request)
  or keep the slate's own resampling on the fetched audio. Books' speeds
  go to 3.4x and the server's stop at 2.
- Deep (the lowered pitch): the server has no pitch control; the Kindle's own
  resampling would still work on these voices, but a real man's voice
  (`bm_george`) is the better answer.
- Underlining the sentence heard works as now: the piece being played is the
  sentence. Word marks (deferred on the Kindle anyway) are not available.
- **Fallback:** on no wifi, a timeout (suggest 5 s for a sentence; 35 s once,
  for the cold start above), or any answer but 200, speak that piece with the
  on-device voice and try the server again for a later piece. A book should
  never stop because the Studio did.
- **Saving:** a piece's audio depends only on (text, voice, speed, format), so
  it can be kept on the Kindle under a hash of those and never fetched twice.
  A page read ahead on wifi then plays offline. At 16 kB a second of MP3, an
  hour is about 58 MB; WAV is three times that.

See "The Kindle's side" below for format selection, CPU cost, and measured Kindle Wi-Fi latency.

## Transcription (if an app ever listens)

    POST https://api.abvstudio.net/v1/audio/transcriptions      (multipart/form-data)
    file=@memo.wav        [response_format=json|text|ndjson]

`json` (the default) answers `{"text": "…"}`; `ndjson` adds each sentence and
token with its start and end in seconds. WAV, MP3, FLAC and M4A are taken, up
to 50 MB. 25 European languages, detected by itself, with punctuation. A
7-second clip takes about 1.3 s on the Studio.

### Live streaming transcription (`WSS /v1/audio/transcriptions/stream`)

    WSS https://api.abvstudio.net/v1/audio/transcriptions/stream
    Authorization: Bearer KEY

Used by `cyberslate-call` (voice calls) and `cyberslate-mic` (live Journal memos) to stream words back live every ~1 s while the user speaks:

- **Client → Server:**
  - JSON `{"type": "start", "rate": 16000, "seq": N}` — begins a new utterance.
  - Binary frames — 16 kHz mono signed 16-bit LE PCM audio blocks (~100 ms / 3200 bytes).
  - JSON `{"type": "commit", "seq": N}` — finalizes the utterance and returns the complete transcript.
  - JSON `{"type": "cancel"}` | `{"type": "ping"}` | `{"type": "close"}`.
- **Server → Client:**
  - `{"type": "started", "seq": N}` | `{"type": "pong"}`
  - `{"type": "partial", "text": "…", "locked": "…", "tail": "…", "seq": N, "ms": M}` — live transcript updates (~1 s cadence, only when changed; LocalAgreement-2 freezes confirmed `locked` words in black while the 1–2 word provisional `tail` renders in gray; pauses settle once without flickering; long monologues checkpoint cleanly on Parakeet sentence boundaries after 20 s).
  - `{"type": "final", "text": "…", "seq": N, "ms": M, "sentences": [...]}` — finalized transcript after `commit`. When the optional `"sentences"` array is included (same Parakeet `sentences`/`tokens` structure in seconds as HTTP `ndjson`, or pre-grouped `words` in ms, offset from the start of `seq`), Journal writes `.words.json` directly in a single pass with no second HTTP transcription upload.
  - `{"type": "error", "error": "…", "seq": N}`.

#### On a link that fails (`src/audio/stt_ws.c`, `stt_main` in `src/audio/cyberslate_call.c`, `stream_main` in `src/audio/cyberslate_mic.c`)

A phone's hotspot can stay associated and pass nothing: the socket stays open, sends fill the kernel's queue and no
error comes for minutes. The raw stream is 32 kB/s up, so a weak link falls behind before it fails.

- `stt_ws_stalled()` tells a dead link from a slow server: bytes in the socket's send queue (`TIOCOUTQ`) for 4 s and
  no TCP acknowledgement in that time (`TCP_INFO`'s `tcpi_last_ack_recv`); both work on the Basic's 4.9 kernel. A
  server that takes 7 s over a final acknowledges the commit and is waited for (15 s at most). Both `cyberslate-call`
  and `cyberslate-mic` check `stt_ws_stalled()` while streaming, waiting for a commit final, and after idle pings. The
  handshake itself is capped by `CURLOPT_CONNECTTIMEOUT` (5 s) and `CURLOPT_TIMEOUT` (10 s, covering the HTTP Upgrade
  response only). The socket is closed and opened again after 2 s; a refused key (401, 403) is not tried again for 90 s,
  so a wrong key can't collect the front server's ban.
- In a call, a phrase the link didn't take is a saved clip within about 4 s (`saved_wav FILE SECS`, the file in
  `--save-dir`), and tried again over the WebSocket from memory after 2, 4, 8, then every 15 s, at once when another
  phrase has gone through, when Wi-Fi reconnects, and on `retry`. Never while the socket is carrying active speech
  (`sure > 0` on `live_seq`): a retry would begin that phrase's stream again; silent waiting in Continuous mode does not
  block retries.
- A waiting clip holds up nothing: later phrases stream, and their words are told as they come (`heard`). The clip's
  words fill its bubble when they come (`saved_ok FILE TEXT`). What `send` sends is in the order it was said; if the
  call ends before `send`, open spoken drafts are saved as `unsent` so they are not lost from history. A phrase the
  server itself refuses 5 times in a row is handed off to the app's sync (`saved_giveup FILE`, WAV kept on disk) so
  `send` can proceed with the other phrases.
- While a call lasts, its saved clips are the helper's: both the Assistant's sync (`AssistantApp._call_clips`, running
  at most two uploads at a time) and the Agent's sync (`agent_call_owns_audio`) leave active call clips alone and take
  over what is left on `saved_giveup`, `reset`, or when the call ends. On `reset`, already-reported saved clips stay on
  disk for the archived thread while already-transcribed or unreported temp WAVs are unlinked.
- A server that answers the WebSocket's open with an HTTP status has no streaming: each phrase then goes by the plain
  POST, and nothing is said to be offline.
- `python3 -I tests/call-link-device.py` runs all of this on the Kindle (the helper's own thread, a stand-in server on
  loopback, the link cut with iptables on the test's port); no Mac build has the helper.

## Long recordings: transcripts

A podcast episode or an audiobook is too long for one request (Caddy lets 50 MB through, and the transcription server
takes one request at a time). It goes to `https://api.abvstudio.net/transcripts/…` instead, using the same key:

    POST   uploads {"size", "name"}         → 201 {"id", "size", "got": 0}
    PUT    uploads/ID?offset=O  (≤ 40 MB)   → 200 {"id", "size", "got"}; 409 the same: send from "got"
    GET    uploads/ID                       → {"id", "size", "got"}
    POST   jobs {"upload": ID} | {"url": "https://…"}, "title"   → 202 the job
    GET    jobs/ID                          → {"id", "state", "progress", "seconds", "error", "title"}
                                              state: waiting, fetching, transcribing, done, failed
    GET    jobs/ID/sentences                → {"seconds", "sentences": [{"start", "end", "text"}]}
    DELETE jobs/ID

The Studio cuts it into 10-minute slices for Parakeet (an hour in about 25 s with the GPU free); a job and its
sentences are kept 7 days. No speakers. The Kindle's side: device/transcribe.sh, src/runtime/transcript.c.

## Planned extensions (not live)

- **Story voices** (Fish Audio Drama 3): expressive, multi-speaker narration (sighs
  and whispers) for Storytime's bedtime stories read aloud, generated ahead of time
  like story illustrations rather than sentence by sentence.
- **Music and sound** (Stable Audio 3) to sit under a story.

## The Kindle's side

Implemented on the Kindle Basic 2024 in `cyberslate/src/cyberslate_tts.c` and `cyberslate/src/app_reader.c`
(`studio_*`, `fetch_ahead`, `ofl_*`, the Voice panel, `pick_screen`).

### Measured from the Kindle (its Wi-Fi, through the VPS)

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

### How Books uses it

- **Format: MP3, always at the voice's own speed** (no `speed` field). The speed is made on the Kindle (Sonic, pitch
  kept, 0.6–3.4×), so a piece is fetched once and plays at any speed.
- **One request per piece** (a sentence, or a quotation or its tag; a long sentence in parts: 52 characters on
  average, 344 at most in a novel), the narrator's voice or the characters'. Default pair: `bm_george` + `bf_emma`.
  The Voice panel offers all 28 English voices for either.
- **Never two requests at once.** The voice's own request first; the read-ahead (the next 24 pieces) and Save this
  book (a whole book, one piece after another) share the connection and give way to it (their request in flight is
  dropped by closing the connection, then asked again).
- **Saved** as `/mnt/us/cyberslate/voice/<book sha>/<voice>/<hh>/<fnv1a-64 of the text>.mp3`: the key is the voice and the
  text only.
- **Fallback:** 4 s to connect, 6 s + 15 ms a character for the answer; then the on-device voice says that piece and
  the Studio is left alone for 15 s (30 s if it couldn't connect), doubling to 2 (5) minutes. A cold Studio (30 s to
  load) costs one or two pieces in Joanna's voice. 400/413: that piece only. 401/403: left alone for an hour.
- **Word times:** estimated from each word's place in the text, only to turn the page in time.
- **Level:** each Studio voice gets one gain on the Kindle, from the running mean of its pieces' levels, to Joanna's
  −20.4 dB (so the fallback mid-book doesn't jump). After it: George −20.4…−20.7, Emma −20.4…−20.8.

### Cloned voices on the Kindle

- The voice picker is the Studio's list: `GET /v1/audio/voices` each time it opens (at most once a minute), kept in
  `/mnt/us/cyberslate/cache/studio-voices.json`. `kind` "cloned" (or an id that isn't Kokoro's shape) = "Your voices",
  shown by `name`. Japanese and Mandarin are left out of the picker.
- A tap on a voice speaks one sentence in it ("It was the best of times…", 109 characters) and chooses it. From the
  Kindle a cloned voice's sample (7.0-8.6 s of audio) arrived in **4.3-4.7 s**, George's in 1.2 s; an id that doesn't
  exist answered 404 in 0.7 s and nothing was said.
- Waits for a cloned voice: 12 s + 60 ms a character for a piece about to be played, 120 s for one fetched ahead.
  The Kindle's speeds above ~2× outrun the Studio's 2.4× for a cloned voice: the Voice panel says to save the book.
- Levels after the Kindle's levelling (the same sentence): cloned voices −20.3 to −22.8 dB (the gain stops
  where a recording's peaks would clip), George −20.6.
- Saved under `voice/<book sha>/mine_<12 hex>/` (the id's `:` as `_`).

### What the Kindle asks of the Studio (none of it blocks)

1. **Smaller audio.** 128 kbit/s for 24 kHz mono speech is 3–4× more than it needs: a novel is ~580 MB on the Kindle and
   as much over its Wi-Fi. A `bitrate` field (or just a lower default: 32–48 kbit/s MP3) would make that ~150–220 MB.
   MP3 is the format to keep (the Kindle decodes it with minimp3; Opus came out no smaller).
2. **Loudness.** The voices differ (George 1 dB under Emma) and sit 2–3 dB under the Kindle's own. The Kindle levels
   them itself now (above), so nothing is needed; if the Studio ever normalises its output, say so here.
3. **A book made ahead in one request** (as the story voices will be): a list of {voice, text} in, a stream or an archive
   of the pieces out, so Save this book is one long download rather than ~9,000 requests. Only worth it if the Studio's
   side wants fewer requests: the Kindle's side works as it is.


## The Academy's compiler on the Studio

The Studio compiles lessons with a copy of `pyapps/academy/{bookmaker.py,lessonmaker.py,maker.md}` in
`~/Downloads/ABVStudio/server/src/abvstudio/academy/`. After changing one here: copy it there, run
`cd server && uv run pytest tests/test_academy.py tests/test_academy_lessons.py`, copy the academy files alone into
`~/.abvstudio/app/server/src/abvstudio/academy/` on the Studio (`ssh bot@bot.local`) and
`launchctl kickstart -k gui/$(id -u)/net.abvstudio.app` when no Academy job runs. Ask before committing there.
