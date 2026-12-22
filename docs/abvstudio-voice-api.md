# ABVStudio's voice API: speech and transcription

The client contract for the Studio's speech and transcription endpoints at `https://api.abvstudio.net`, used by
Books, Journal, calls and other CyberSlate apps. What was measured from the Kindle: `docs/kindle/abvstudio-voice.md`.

Every request carries `Authorization: Bearer KEY` (the slate's Studio key: the system's `voice.env`, else `llm.env`
when it points at the Studio; no app reads it). Tests and Mac builds with a made-up key point at `127.0.0.1`, never
the real Studio: it bans the address after five 401s.

## Speech: `POST /v1/audio/speech`

    POST https://api.abvstudio.net/v1/audio/speech
    Content-Type: application/json

    {"input": "The lantern did not answer, of course.", "voice": "bm_george", "response_format": "mp3"}

The body of the answer is the audio, sent as it is made (chunked, no Content-Length). Closing the connection stops
the work on the Studio. A sentence takes about 0.3-0.4 s on the Studio, plus the network.

| Field | |
|---|---|
| `input` | The text. **At most 5,000 characters** (413 beyond). The server speaks one request at a time, so send a book sentence by sentence or a paragraph at a time, never a chapter. |
| `voice` | A voice id from the list below. Missing or unknown: `bm_george`. |
| `response_format` | `mp3` (the default), `wav`, `pcm`, `opus`, `flac`. Anything else: 400. |
| `speed` | 0.5 to 2 (clamped), default 1. The voice itself speaks faster or slower; pitch does not change. |
| `model` | Ignored: there is one (Kokoro, 82M). |

| `response_format` | What it is |
|---|---|
| `mp3` | MPEG layer III, 24 kHz mono, 128 kbit/s, with an ID3 tag: 16 kB a second |
| `wav` | RIFF, PCM, 24,000 Hz, 16-bit, mono: 48 kB a second |
| `pcm` | The same samples with no header (s16le, 24 kHz, mono) |
| `opus`, `flac` | about 1/3 and 1/2 of WAV |

Errors are JSON, `{"error": {"message": …, "type": …}}`: 401 no or bad key, 400 a bad field, 413 too long, 502/503
the audio server is down or restarting. **The first request after the Studio restarts takes up to 30 s** (the model
loads). There are no word or sentence times in the answer: a request is one piece of text and its audio. The same text
twice gives the same length but different bytes.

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

The voices the key's person saved in the Studio's Voices section are on the API too (a key is for a person, and gets
that person's voices).

- `GET /v1/audio/voices`: they come **first** in `data`, each
  `{"id": "mine:<12 hex>", "name": "what they called it", "kind": "cloned"}`;
  Kokoro's stay `{"id": "bm_george"}` (cloned voices are listed first, followed by Kokoro's 54).
- `POST /v1/audio/speech` with `"voice": "mine:<id>"`: the same answer as for
  Kokoro (MP3 by default; WAV and PCM are 24 kHz mono). `speed` is ignored for
  a cloned voice.
- **An unknown or deleted `mine:` id answers 404**, never the default voice.
  (A voice that is not `mine:…` and not one of Kokoro's still gets `bm_george`.)
- About 2.4× faster than real time (a 3 s sentence takes ~1.5 s); the first use after a restart takes ~12 s.
- One request at a time, as for Kokoro; cloned and Kokoro requests go to different servers, so one does not wait for
  the other. A whole book in a cloned voice is allowed at one request at a time.
- A voice renamed in the Studio keeps its id; one deleted and recorded again gets a new id.

## How Books uses it

- **Format: MP3, always at the voice's own speed** (no `speed` field). The speed is made on the slate (Sonic, pitch
  kept, 0.6–3.4×), so a piece is fetched once and plays at any speed.
- **One request per piece** (a sentence, or a quotation or its tag; a long sentence in parts), the narrator's voice or
  the characters'. Default pair: `bm_george` + `bf_emma`. The Voice panel offers all 28 English voices for either.
- **Never two requests at once.** The voice's own request first; the read-ahead (the next 24 pieces) and Save this
  book share the connection and give way to it (their request in flight is dropped by closing the connection, then
  asked again).
- **Saved** as `CYBERSLATE_HOME/voice/<book sha>/<voice>/<hh>/<fnv1a-64 of the text>.mp3` (a cloned voice's `:` as
  `_`): the key is the voice and the text only. A novel is ~580 MB.
- **Fallback:** 4 s to connect, 6 s + 15 ms a character for the answer (a cloned voice: 12 s + 60 ms a character for
  a piece about to be played, 120 s for one fetched ahead); then the on-device voice says that piece and the Studio
  is left alone for 15 s (30 s if it couldn't connect), doubling to 2 (5) minutes. 400/413: that piece only.
  401/403: left alone for an hour. A book never stops because the Studio did.
- **Word times:** estimated from each word's place in the text, only to turn the page in time.
- **Level:** each Studio voice gets one gain on the slate, from the running mean of its pieces' levels.
- **The voice picker** is the Studio's list: `GET /v1/audio/voices` each time it opens (at most once a minute), kept
  in `CYBERSLATE_HOME/cache/studio-voices.json`. `kind` "cloned" (or an id that isn't Kokoro's shape) = "Your
  voices", shown by `name`; Japanese and Mandarin are left out. A tap on a voice speaks one sentence in it and chooses
  it.

## Transcription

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
  no TCP acknowledgement in that time (`TCP_INFO`'s `tcpi_last_ack_recv`); both work on the 4.9 kernel. A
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

#### Reading ahead (`ahead_note`, `read_ahead` in `src/audio/cyberslate_call.c`; Settings › Providers, "Reads as you talk")

Off unless switched on (`prefill=1` in `config/butler.conf`; the helper's `--prefill`). While a turn is being said in a
call on one of the Studio's models, the words the live transcriber has locked so far are sent to the model as a
request of their own: the call's instructions, its tools, the conversation, then those words as the last thing said,
asking for one token, which is thrown away. The Studio's llama-server keeps what it last read and reuses the longest
beginning a new request shares with it, so the turn's own request, which begins with the same bytes, has only its
last words and the time stamp left to read before it starts to write. Asked at the first word (so the instructions
and the conversation are read while the rest is said) and again every 6 words; one at a time, by the worker between
turns; a turn that comes while one is out waits 1.5 s for it and then cuts it, so the two never run side by side in
two of the server's slots. Each is in the log: `call: read ahead: 18 words, 22 of 3104 tokens new to the model, 310 ms`.

What it saves is the reading alone. Measured from the slate against the Studio's default model with requests made
by hand (1,800 words of instructions, a 65-word turn, one token asked for): read cold, 2,330 tokens took 4.0 s; with
the instructions and the turn's first 6 words read ahead (3.3 s, while the rest would be said), the next readings
and the turn's own request took 0.65 to 0.70 s each, 2,232 of their tokens already read. That is about 700 tokens a
second cold and little but the connection after. In a call that has been going on the conversation is usually
still in the server from the turn before, so the gain is at a call's first turn, after another app has used the
model, and on a long turn. A model that thinks still thinks before its first word, and that is most of the wait. Not
done for Claude's models, whose cache is by marked blocks and is paid for by the
write, nor for a call's first message handed over whole by an app (a recording sent from Journal: nothing of that
call exists while it is being said).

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
sentences are kept 7 days. No speakers. The slate's side: `device/transcribe.sh`, `src/runtime/transcript.c`.

## The Academy's compiler on the Studio

The Studio compiles lessons with a copy of `pyapps/academy/{bookmaker.py,lessonmaker.py,maker.md}` in
`~/Downloads/ABVStudio/server/src/abvstudio/academy/`. After changing one here: copy it there, run
`cd server && uv run pytest tests/test_academy.py tests/test_academy_lessons.py`, copy the academy files alone into
`~/.abvstudio/app/server/src/abvstudio/academy/` on the Studio (`ssh bot@bot.local`) and
`launchctl kickstart -k gui/$(id -u)/net.abvstudio.app` when no Academy job runs. Ask before committing there.

