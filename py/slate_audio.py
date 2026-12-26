"""
slate_audio.py — App audio, recording, playback, TTS, About/BookChat, tone instrument, voice calls, and transcription mixin.
"""
import json
import os
import time
from typing import Any, Callable

from slate_types import (
    About, HeadsetInfo, Note, SeededChat, TR_PIECE_S, Wave,
    _wave, log, spoken_from, wav_info, wav_quietest, wav_read, wav_write,
)


class _AppAudioMixin:
    # ---- sound: the headset's microphone, a file played, a recording's words ----
    def mic(self):
        """The headset's microphone: 0 none to be had (no recorder on this slate, or the headset mic is switched off),
        1 no headset connected for calls yet (record() asks the one that is here for music), 2 ready."""
        return self._ask("mic", [[]])[0]

    def headsets(self) -> "list[HeadsetInfo]":
        """Connected Bluetooth headsets (up to two simultaneously: slots #1 and #2). Returns a list of HeadsetInfo
        dicts (empty when none are connected). Use slot=1|2 in record() and to="both"|1|2 in play(), speak(), or
        tone_route() to address each headset independently."""
        v = self._ask("headsets", [[]])[0]
        return list(v) if isinstance(v, list) else []

    @staticmethod
    def _route_str(to: "str | int") -> str:
        s = str(to).strip().lower()
        return s if s in ("1", "2", "both") else ""

    def record(self, path: str, on: "Callable[[str, Any], None]", max_s: int = 3600, clean: bool = True, wave: bool = False,
               copy: "str | None" = None, slot: int = 0, stream: bool = False, paused: bool = False,
               offrecord: bool = False) -> None:
        """Record through the Bluetooth headset's microphone into PATH (a 16 kHz mono WAV in app.data, its folder there
        already). It returns at once; ON(what, value) comes later on the app's loop:
          "rec"      it listens (a beep in the headset said so)
          "done"     the file is written: its seconds (after record_stop(); a few seconds for a long one)
          "err"      why not, a sentence to show
          "wave"     (WAVE=True) every 0.18 s while the app is in front: 21 numbers 0–99, the voice's loudness now, then
                     twenty bands low to high (200 Hz–6.4 kHz); draw the meter as a layer: App.layer(fn, wait=False)
          "partial"  (STREAM=True) live text;  "final": "START_MS END_MS TEXT"
          "off" / "cut" (ms, PATH's length now) / "on"   (OFFRECORD=True, see below)
        One recording at a time on the whole slate; every player lets go of the audio first. The app stays up until the
        file is written, so one closed meanwhile still gets it. MAX_S: the longest it records.
        CLEAN False: the noise is not cleaned out. COPY: a second path in app.data: PATH then gets the voice levelled but
        not cleaned (best for the transcriber), COPY the cleaned one to listen to; both the same length.
        SLOT: 1 or 2 (app.headsets()) when two headsets are connected; 0 the default one.
        STREAM: also stream the speech to the Studio's live transcriber ("partial", "final"); offline it just records.
        PAUSED: start paused with the link open; record_resume()/record_pause() then toggle at once (push to talk).
        OFFRECORD (with STREAM): "off the record" said anywhere stops writing PATH/COPY and sending "partial"/"final"
        ("off", then "cut": PATH ends where the phrase began); "on the record" said alone after a pause, record_pause()
        or record_on_the_record() resumes ("on"; later times are still positions in PATH). Offline the phrases can't be
        heard: off stays off until a pause or a tap."""
        if self._rec: on("err", "A recording is on already"); return
        self._rec = on
        self._busy += 1
        m: dict = {"c": "record", "path": path, "max": int(max_s), "clean": 1 if clean else 0, "wave": 1 if wave else 0}
        if copy: m["copy"] = copy
        if stream: m["stream"] = 1
        if paused: m["paused"] = 1
        if offrecord and stream: m["offrecord"] = 1
        if int(slot) in (1, 2): m["slot"] = int(slot)
        self._send(m)

    def record_pause(self) -> None:
        """Pause an active recording while keeping the Bluetooth SCO link warm for instant resume."""
        if self._rec: self._send({"c": "record_pause"})

    def record_resume(self) -> None:
        """Resume a paused recording immediately over the warm SCO link."""
        if self._rec: self._send({"c": "record_resume"})

    def record_on_the_record(self) -> None:
        """Back on the record, by a tap: ends what "off the record" began (record(offrecord=True)); "on" follows."""
        if self._rec: self._send({"c": "record_onrecord"})

    def record_play(self, at_ms: int = 0, end_ms: int = 0) -> None:
        """Play back from AT_MS (stopping at END_MS when > AT_MS) in the active paused recording over the warm SCO link."""
        if not self._rec: return
        msg = {"c": "record_play", "at": max(0, int(at_ms))}
        if end_ms and int(end_ms) > msg["at"]: msg["end"] = int(end_ms)
        self._send(msg)

    def record_play_stop(self) -> None:
        """Stop live SCO playback of the active paused recording."""
        if self._rec: self._send({"c": "record_play_stop"})

    def record_stop(self, discard: bool = False, sent: bool = False):
        """Stop the recording: its "done" follows. DISCARD: nothing is kept. SENT: its words go on to another app that
        listens next (app.hand): the headset hears the "sent" chime in place of the end beeps."""
        if self._rec:
            self._send({"c": "record_stop", "discard": 1} if discard else {"c": "record_stop", "sent": 1} if sent else {"c": "record_stop"})

    def set_capturing(self, on: bool) -> None:
        """Tell the shell whether this screen is actively capturing voice (PTT held or Continuous): while True the
        bezel LED blinks, and a touch is not held back for the screen's answer."""
        self._send({"c": "capturing", "on": 1 if on else 0})

    def recording(self): return self._rec is not None

    def play(self, path: str, on: "Callable[[str, Any], None] | None" = None, at: float = 0, rate: float = 1.0,
             keep: bool = False, to: "str | int" = "") -> None:
        """Play PATH (a WAV, an MP3, an M4A… in app.data) through the headphones, from AT ms, at RATE (0.5–4, the pitch
        kept). TO: optional dual-headset target ("both", 1, or 2; "" uses Settings › Bluetooth's current route).
        ON(what, value) comes on the app's loop, shown or not:
          "pos"     ms, once a second while it plays
          "len"     the file's length in ms, as it begins to be heard
          "button"  a headphone button while it plays or is paused (0 Play, 1 Pause, 2 Stop, 3 Next, 4 Previous):
                    the app decides (toggle, skip); only while the slate is awake
          "end"     0: played to its end (the next song); 1: something else took the headphones (an audiobook, a
                    call, another app's play()): stop, don't go on
          "wait"    non-fatal status while playback waits on headphones (e.g. "Reconnecting headphones…")
          "err"     why not, a sentence to show ("No headphones connected", "It can't be played")
        play_stop() stops it (ON hears nothing more); play_seek(ms), play_pause(), play_resume(), play_rate(r) steer it.
        One player on the whole slate: another app's play() ends this one ("end" 1).
        Playback always stops when the app closes back to Apps (KEEP is accepted for compatibility and ignored)."""
        self._play = on or (lambda what, v: None)
        self._play_keep = False
        m: dict = {"c": "play", "path": path, "at": int(max(0, at)), "rate": float(rate)}
        rt = self._route_str(to)
        if rt: m["to"] = rt
        self._send(m)

    def speak(self, text: str, on: "Callable[[str, object], None] | None" = None, rate: float = 1.0,
              parts: "list[str] | None" = None, chosen: bool = False, append: bool = False,
              marks: "list[tuple[int, int]] | None" = None, to: "str | int" = "", voice: str = "") -> None:
        """Say TEXT aloud through the Bluetooth headphones in the slate's built-in offline voice (no Wi-Fi, AI or key).
        Markdown is read as its words, a sentence at a time; RATE 0.5–3. It returns at once; ON(what, value) comes
        later on the app's loop: "end" (all said, or other sound took over), "wait" (a headphone status to show, e.g.
        "Reconnecting headphones…"), "err" (why not, a sentence to show), "at" k (PARTS), "mark" part (MARKS).
        A new speak() replaces what is being said; speak_stop() stops it; speaking() says if it still talks. Only the
        app in front speaks; it stops when the app closes. The slate has no loudspeaker: always show the words too.
        TO: "both", 1 or 2 (two headsets); "" the current route. VOICE: "kindle:joanna" or "kindle:salli".
        CHOSEN: the read-aloud voice and speed the user chose (voice()) instead of VOICE and RATE.
        PARTS: sentences (plain text) instead of TEXT; ON("at", k) as part k begins (to mark it on the screen).
        APPEND (with PARTS): queued after what this app is saying, numbered on from it (a reader's next page).
        MARKS: [(part, byte)]: ON("mark", part) when the voice reaches the word at that byte of the part's UTF-8."""
        self._speak = on or (lambda what, v: None)
        m: dict = {"c": "speak", "text": str(text), "rate": float(rate)}
        if parts is not None: m["parts"] = [str(p) for p in parts]
        if chosen: m["voice"] = "chosen"
        elif voice: m["voice"] = str(voice)
        if append: m["append"] = 1
        if marks: m["marks"] = [[int(k), int(b)] for k, b in marks]
        rt = self._route_str(to)
        if rt: m["to"] = rt
        if self._speak_btn: m["buttons"] = 1
        self._send(m)

    def speak_buttons(self, on: "Callable[[], None] | None") -> None:
        """The headphones' Play/Pause button for this app's reading aloud: ON() at each press, while this app is the
        last to have spoken (no other sound since) and is in front (pause there, and play on at the next press).
        None: the button goes back to the slate (the last played: a podcast, a book)."""
        self._speak_btn = on
        self._send({"c": "speak_buttons", "on": 1 if on else 0})

    def voice(self) -> "tuple[str, str, int, list[float]]":
        """The read-aloud voice the user chose (the Agent's ▾, the same for every app that reads aloud): (its id, its
        name, its speed's step, the speeds there are: [0.6, 0.8, 1.0, …] ×). speak(chosen=True) speaks so."""
        v = self._ask("voice", [[]])[0]
        return (str(v[0]), str(v[1]), int(v[2]), [float(x) for x in v[3]]) if isinstance(v, list) and len(v) == 4 else ("", "", 2, [1.0])

    def voice_rate(self, step: int) -> None:
        """Another read-aloud speed (a step of voice()'s list): kept, for every app and the Agent."""
        self._send({"c": "voice_rate", "i": int(step)})

    def voice_pick(self, on: "Callable[[str], None] | None" = None) -> None:
        """The slate's voice picker (Books') over the app: the voice chosen there is kept (for every app and the
        Agent) and a sample said; ON(its name) then."""
        self._voice = on
        self._send({"c": "voice_pick"})

    def about(self, names: "str | list[str]", voice: bool = False, whole: bool = False) -> "About | None":
        """What a model is told about things the user has: NAMES (one, or up to four) are their folders in the
        Reader's cache (a book, papers, articles, recordings' transcripts), as other apps handed them over. A book comes
        with its tools (the model looks it up: about_tool runs them on About["book"]), or WHOLE: all of it, when it fits
        (About["fits"], ["tokens"]); the others carry their whole text. VOICE: for a spoken conversation.
        A recording whose transcript is still being made answers {"kind": "recording", "wait": why, "running": 0|1}
        instead: ask again later. Only for the app with the root grant `books=1` (Blank Slate); None when it has none
        or NAME is gone."""
        v = self._ask("about", [[[names] if isinstance(names, str) else list(names), 1 if voice else 0, 1 if whole else 0]])[0]
        return v if isinstance(v, dict) else None

    def about_catalog(self) -> dict:
        """(Core apps with books=1 grant.) Return {'books', 'papers', 'articles', 'listening'} picker lists."""
        r = self._ask("about_catalog", [[]])[0]
        return r if isinstance(r, dict) else {"books": [], "papers": [], "articles": [], "listening": []}

    def about_choose(self, kind: str, item: str, title: str, done: "Callable[[bool, str], None]") -> int:
        """(Core apps with books=1 grant.) Prepare/resolve chosen item and hand it to the chat via chat_add."""
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        self._send({"c": "about_choose", "id": j, "kind": kind, "item": item, "title": title})
        return j

    def about_tool(self, name: str, tool: str, args: dict[str, Any], done: "Callable[[str, bool], None]") -> int:
        """One of a book's tools (about(NAME)["tools"]: ls, read, grep, search) run on it with ARGS, in a process of
        its own. DONE(text, failed) comes later."""
        self._jid += 1
        j = self._jid
        self._jobs[j] = lambda ok, out: done(out.strip() or ("" if ok else "The book couldn't be read"), not ok)
        self._busy += 1
        self._send({"c": "about_tool", "id": j, "name": str(name), "tool": str(tool), "args": json.dumps(args or {}, ensure_ascii=False)})
        return j

    def about_open(self, name: str, at: "float | None" = None) -> None:
        """The thing itself, NAME, opened: a book or a paper in the Reader over this app, a recording in its player
        (from AT seconds; without: where it was)."""
        m: dict[str, Any] = {"c": "about_open", "name": str(name)}
        if at is not None: m["at"] = float(at)
        self._send(m)

    def chat_about(self, title: str, md: str, key: str = "", url: str = "", author: str = "", start: str = "") -> None:
        """Blank Slate (the voice that knows nothing of the owner) opened over the app on a chat about this text (MD:
        an article, a chapter, a note): TITLE shown under its header, the whole text told to the model. The last chat
        about the same KEY comes back; START ("chat"): a new one about it instead. Its ✕ returns here. Spoken with a
        headset, typed without."""
        name = "chat-about.md"
        with open(os.path.join(self.data, name), "w", encoding="utf-8") as f: f.write(md)
        m: dict = {"c": "chat_about", "file": name, "title": title, "key": key or title, "url": url, "author": author}
        if start in ("chat", "voice"): m["start"] = start
        self._send(m)

    def chat_seeded(self, user: str, answer: str, key: str = "", shown: str = "") -> None:
        """Blank Slate opened over the app on a chat that has begun: USER its first message as the model is sent it
        (SHOWN: what its bubble says instead, when USER carries instructions), ANSWER the reply to it (one the app's
        own run made: agentkit.run_turn), the next question the user's. Nothing is sent until they ask. KEY tags the
        chat so chat_seeded_list(KEY) / chat_resume(KEY) find it again. Only from the app in front."""
        name = "chat-seed.json"
        payload: dict[str, str] = {"user": user, "answer": answer}
        if key: payload["key"] = key
        if shown: payload["shown"] = shown
        with open(os.path.join(self.data, name), "w", encoding="utf-8") as f: json.dump(payload, f, ensure_ascii=False)
        self._send({"c": "chat_seed", "file": name})

    def chat_seeded_count(self, key: str) -> int:
        """How many chats begun with KEY by this app are kept (0 when none, or in a sandboxed check)."""
        if not key: return 0
        return int(self._ask("chat_seeded", [[key]])[0] or 0)

    def chat_seeded_list(self, key: str) -> "list[SeededChat]":
        """The chats begun with KEY by this app, newest first ([] when none, or in a sandboxed check)."""
        if not key: return []
        raw = self._ask("chat_seeded_list", [[key]])[0] or []
        return [{"name": str(r[0]), "when": int(r[1]), "title": str(r[2]), "voice": bool(r[3]), "turns": int(r[4])}
                for r in raw if isinstance(r, list) and len(r) >= 5]

    def chat_resume(self, key: str, name: "str | None" = None) -> None:
        """A chat begun with KEY by this app taken up again (NAME None: the newest; else a "name" of
        chat_seeded_list). Only from the app in front."""
        if not key: return
        m: dict[str, Any] = {"c": "chat_resume", "key": key}
        if name is not None: m["name"] = name
        self._send(m)

    def speak_stop(self) -> None:
        """Stop what speak() is saying (its ON is not called)."""
        if self._speak: self._speak = None; self._send({"c": "speak_stop"})

    def speaking(self) -> bool:
        """True while a speak() text is still being said."""
        return self._speak is not None

    # ---- the instrument: notes made as they play, through the headphones (cyberslate-tone) ----
    # Only the app in front plays (notes sent from behind are dropped); its notes stop when it leaves the front, when a
    # recording starts or another app plays; the first note stops a podcast or a book that was playing. The lag from a
    # call to the ear is Bluetooth's (a fifth of a second or so): an instrument plays on the finger's down, not its up.
    def tone_events(self, on: "Callable[[str, Any], None] | None" = None) -> None:
        """Get the instrument ready now (its sound opened, so the first note isn't late: call it in the screen's
        enter()) and say where its news goes. ON(what, v) comes on the app's loop: "step" (v: the loop's step being
        heard now, 0…: a playhead), "err" (v: why nothing is heard, a sentence to show: "No headphones connected",
        "A recording is on: stop it first", "Another sound took the headphones")."""
        self._tone = on
        self._tone_send("warm")

    def tone_route(self, to: "str | int" = "both") -> None:
        """Route subsequent instrument notes to both headsets ("both"), slot #1 (1), slot #2 (2), or default ("")."""
        self._tone_send("route %s" % (self._route_str(to) or "default"))

    def note_on(self, voice: int, hz: float, vol: float = 0.7, wave: Wave = "sine") -> None:
        """Start a held note: VOICE (0–9, yours to number: a finger, a key) sounds HZ (note_hz("A4") = 440) at VOL
        (0–1) in WAVE (WAVES) until note_off(VOICE). Called again while that voice sounds, it glides there: send each
        finger_move's pitch and loudness and the note bends with the finger. Ten voices at once at most."""
        self._tone_send("on %d %.2f %.3f %s" % (int(voice), float(hz), float(vol), _wave(wave)))

    def note_off(self, voice: int) -> None:
        """Let go of the held note VOICE (it fades out as that sound does)."""
        self._tone_send("off %d" % int(voice))

    def note(self, hz: float, ms: int = 300, vol: float = 0.7, wave: Wave = "pluck", at: int = 0) -> None:
        """A note that plays by itself: HZ at VOL (0–1) in WAVE for MS. AT: ms later than now; notes sent together keep
        their spacing exactly (a chord: the same AT; an arpeggio: AT 0, 120, 240…). Many may sound at once."""
        self._tone_send("note %.2f %.3f %s %d %d" % (float(hz), float(vol), _wave(wave), int(ms), max(0, int(at))))

    def loop(self, steps: "list[list[Note]]", step_ms: int) -> None:
        """Play STEPS round and round, one every STEP_MS (a 16th note at 120 BPM is 125 ms), each step its list of Notes
        ([] a rest; 8 notes a step, 64 steps at most). The beat is kept by the instrument, not by the app's timers.
        Called again while it plays (a step changed, the tempo), the new one takes over at the next step, in time.
        tone_events' ON hears "step" as each is heard. loop_stop() ends it."""
        parts = []
        for notes in list(steps)[:64]:
            parts.append(",".join("%.2f:%.3f:%s:%d" % (float(n["hz"]), float(n["vol"]), _wave(n["wave"]), int(n["ms"]))
                                  for n in list(notes)[:8]))
        self._tone_send("loop %d %d|%s" % (int(step_ms), len(parts), "|".join(parts)))

    def loop_stop(self) -> None:
        """The loop stops (what sounds dies away)."""
        self._tone_send("unloop")

    def hush(self) -> None:
        """Every note and the loop stop."""
        self._tone_send("hush")

    def _tone_send(self, line: str) -> None:
        self._send({"c": "tone", "cmd": line})

    # ---- ambient sound mixer (cyberslate-noise) ----
    def noise_events(self, on: "Callable[[str, Any], None] | None" = None) -> None:
        """Register callback ON(what, value) for ambient noise mixer events ('playing', 'out', 'ready', 'err')."""
        self._noise = on

    def noise(self, cmd: str) -> None:
        """Send a command to cyberslate-noise ('mix ID:LEVEL ...', 'gain G', 'play', 'pause', 'stop')."""
        self._send({"c": "noise", "cmd": cmd})

    def noise_stop(self) -> None:
        """Stop the ambient noise mixer if running."""
        if self._noise is not None:
            self._send({"c": "noise", "cmd": "stop"})

    def play_seek(self, ms): self._send({"c": "play_ctl", "op": "seek", "v": int(max(0, ms))})
    def play_pause(self): self._send({"c": "play_ctl", "op": "pause"})
    def play_resume(self): self._send({"c": "play_ctl", "op": "resume"})
    def play_rate(self, r): self._send({"c": "play_ctl", "op": "rate", "v": float(r)})

    # ---- a voice call: Claude through the headset, with this app's instructions (src/runtime/call.c) ----
    def call(self, instructions, on, first=None, opening=None, model=None, voice=None, speed=None, tools=None, can_end=False,
             wave=False, ptt=False, history=None, long_replies=False):
        """Start a spoken call with Claude through the Bluetooth headset; it returns at once. INSTRUCTIONS: who Claude
        is and what the call is for (how to talk on a call it knows already). ON(what, v) comes on the app's loop:
          "state" listening | hearing | thinking | speaking    "you" what was heard    "typed" a call_say() turn
          "heard" a held phrase's words (push to talk: kept for call_send)    "unheard" a held phrase with no voice
          "agent" a sentence as it starts to be said           "cut" the user cut in: what was being said stops
          "tool" {"id", "name", "input"}: do it, answer with call_result(id, text)
          "err" a sentence to show    "ending"    "ended" (always the last)
        FIRST: a first turn as if the user said it; OPENING: a stage direction instead, not shown ("(Greet them and ask
        your first question.)"): Claude speaks first; neither: it starts by listening. MODEL (an id), VOICE (a Studio
        voice id), SPEED (0.5–2): Voice mode's settings when left out. TOOLS: [{"name", "description",
        "input_schema"}]. CAN_END: Claude may hang up itself. WAVE: a d.vglyph() moves with the voice.
        PTT: push to talk from the start: call_talk() as a finger goes down, call_pause() as it lifts ("heard", kept),
        call_send() answers them all. HISTORY: [{"role": "user"|"assistant", "content": "…"}] to resume a conversation.
        LONG_REPLIES: fuller answers than a phone call's short turns.
        One call on the whole slate, started only by the app in front; the headset's button or closing the app ends it.
        Needs Wi-Fi and a headset connected for calls (app.mic() == 2)."""
        if self._call: on("err", "A call is on already"); return
        self._call = on
        self._busy += 1
        os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
        req = os.path.join(self.data, ".jobs", "call.json")
        d = {"instructions": instructions, "can_end": 1 if can_end else 0, "wave": 1 if wave else 0,
             "ptt": 1 if ptt else 0, "long_replies": 1 if long_replies else 0}
        if history:
            hp = os.path.join(self.data, ".jobs", "call-hist.jsonl")
            with open(hp, "w") as f:
                for m in history:
                    if not isinstance(m, dict):
                        continue
                    role = m.get("role")
                    if role == "tool" and m.get("tool_call_id"):
                        f.write(json.dumps({"role": "tool", "tool_call_id": str(m["tool_call_id"]), "content": str(m.get("content", ""))}) + "\n")
                    elif role == "assistant" and isinstance(m.get("tool_calls"), list) and m["tool_calls"]:
                        f.write(json.dumps({"role": "assistant", "content": m.get("content"), "tool_calls": m["tool_calls"]}) + "\n")
                    elif role in ("user", "assistant") and m.get("content"):
                        f.write(json.dumps({"role": role, "content": str(m["content"])}) + "\n")
            d["history"] = hp
        for k, v in (("first", first), ("open", opening), ("model", model), ("voice", voice), ("speed", speed), ("tools", tools)):
            if v: d[k] = v
        with open(req, "w") as f: json.dump(d, f)
        self._send({"c": "call", "req": req})

    def call_say(self, text):
        """A typed turn in the call (a button's "(Hint)"): answered aloud as speech is; it cuts in on what is being said."""
        if self._call: self._send({"c": "call_say", "text": text})

    def call_speed(self, f):
        if self._call: self._send({"c": "call_speed", "v": float(f)})

    def call_voice(self, voice_id: str) -> None:
        """Switch the active voice call's Studio TTS voice from the next sentence onward."""
        if self._call and voice_id: self._send({"c": "call_voice", "text": str(voice_id)})

    def call_ptt(self, on: bool) -> None:
        """Push to talk on or off in the call (the voice alone starts nothing while it is on)."""
        if self._call: self._send({"c": "call_ptt", "v": 1 if on else 0})

    def call_continuous(self, on: bool) -> None:
        """Continuous mode on or off in an explicit-send call (enables 3-word barge-in while assistant speaks)."""
        if self._call: self._send({"c": "call_continuous", "v": 1 if on else 0})

    def call_talk(self) -> None:
        """Push to talk: a phrase begins now (an answer being said stops)."""
        if self._call: self._send({"c": "call_talk"})

    def call_cut(self) -> None:
        """Stop an active reply cleanly back to listening without opening the microphone."""
        if self._call: self._send({"c": "call_cut"})

    def call_pause(self) -> None:
        """… and ends: its words come back as "heard" and are kept, not answered."""
        if self._call: self._send({"c": "call_pause"})

    def call_send(self) -> None:
        """… everything kept (and a phrase being heard) answered, as one turn."""
        if self._call: self._send({"c": "call_send"})

    def call_retry(self) -> None:
        """Retry transcribing any locally saved audio chunks immediately (after Wi-Fi returns)."""
        if self._call: self._send({"c": "call_retry"})

    def call_play_wav(self, path: str) -> None:
        """Play a saved 16 kHz mono WAV under app.data over the active call's SCO link (emits wav_done)."""
        if self._call and path: self._send({"c": "call_play_wav", "path": path})

    def call_play_wav_stop(self) -> None:
        """Stop saved-audio WAV playback over the active call's SCO link."""
        if self._call: self._send({"c": "call_play_wav_stop"})

    def call_context(self, text: str) -> None:
        """Send a silent UI context note (e.g. a visual was hidden) folded into the next user turn."""
        if self._call and text: self._send({"c": "call_context", "text": str(text)})

    def call_reset(self, instructions: str = "") -> None:
        """Reset conversation history in-session without closing the warm Bluetooth SCO link."""
        if not self._call: return
        p = ""
        if instructions:
            os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
            p = os.path.join(self.data, ".jobs", "call-reset-prompt.txt")
            with open(p, "w") as f: f.write(instructions)
        self._send({"c": "call_reset", "text": p})

    def call_result(self, id, text):
        if self._call: self._send({"c": "call_result", "id": id, "text": text})

    def call_end(self, sent: bool = False) -> None:
        if self._call: self._send({"c": "call_end", "sent": 1} if sent else {"c": "call_end"})

    def talk(self, contact: str, on: "Callable[[str, object], None]", engine: "str | None" = None) -> None:
        """Call one of ABVStudio's voices through the Bluetooth headset: a full-duplex speech model that listens and
        talks at once (it can be talked over, it says "mm-hm"), not Claude. CONTACT: a contact's id in the Studio's
        Phone ("haru", "grandma", "pizza", …, or one of the person's own; GET /v1/calls lists them): the Studio knows
        its character, who answers it best and its voice. ENGINE ("haru", "personaplex", "moshi"): who answers
        instead. ON(what, v) comes on the app's loop, as app.call's:
          "state" ringing (the Studio loads the model: a ringback in the headset) | listening | speaking
          "agent" the model's words, a phrase at a time    "err" a sentence to show (a busy line: the Studio's GPU is
          in use, a busy tone in the headset)    "ending"    "ended" (always the last: the call is over)
        These are small conversation models: they chat in character, make things up, and follow no instructions; no
        tools, nothing typed. One call on the whole slate (app.call's and this are the same line): calling(),
        call_end() and call_mute() are this call's too; the headset's button ends it; it ends when the app is
        closed. Needs Wi-Fi and a headset connected for calls (app.mic())."""
        if self._call: on("err", "A call is on already"); return
        self._call = on
        self._busy += 1
        os.makedirs(os.path.join(self.data, ".jobs"), exist_ok=True)
        req = os.path.join(self.data, ".jobs", "call.json")
        with open(req, "w") as f: json.dump({"contact": contact, **({"engine": engine} if engine else {})}, f)
        self._send({"c": "call", "req": req})

    def call_mute(self, muted: bool) -> None:
        """In a talk() call: silence is sent instead of the microphone (the models keep time by the caller's sound),
        until call_mute(False)."""
        if self._call: self._send({"c": "call_mute", "v": 1 if muted else 0})

    def calling(self): return self._call is not None

    def backdrop(self):
        """The screen as it shows now, kept blurred for d.backdrop() (a sheet over the app's own screen)."""
        self._send({"c": "backdrop"})

    def hand(self, to, item, open="", keep=False):
        """Something for another app, on the user's tap: ITEM (a dict, its "kind" what the other app knows) goes in app
        TO's inbox, and TO opens at its screen OPEN (its goto_OPEN) over what was in front. TO "chat" (or "voice"): Blank
        Slate, a new chat with ITEM["text"] as its first message, sent (spoken with a headset, typed without). Nothing
        of the other app's is read or written here.
        No OPEN: nothing opens; TO files it now (its sync runs). KEEP: this app stays under the one that opens and is
        there again when that closes (a chat that goes on); without it an app that was itself opened over another
        closes first (a quick note: back to where the user was)."""
        self._send({"c": "hand", "to": to, "open": open, "item": item, "keep": 1 if keep else 0})

    def play_stop(self):
        if self._play: self._play = None; self._send({"c": "play_stop"})

    def transcribe(self, path: str, done: "Callable[..., None]", times: bool = False) -> "int | None":
        """The words of a recording (PATH, in app.data), by ABVStudio's transcription over Wi-Fi (or, with no
        internet, through a phone's page: piggyback()): DONE(ok, text) later, on the app's loop (ok False: text says
        why). The key is the system's; the app never has it. A 16-bit WAV longer
        than 1.5 × TR_PIECE_S goes in pieces of about TR_PIECE_S, each cut in the quietest 0.1 s near its end (no
        word split), one after another; the words are joined (handles recordings of any length). TIMES: DONE(ok, text,
        sentences) instead, with the sentences (Spoken: each word's start and end in ms from the recording's start) for
        following along as it is played, or a tap on a word to play from there."""
        info = wav_info(path)
        if info and info[2] / float(info[0]) > TR_PIECE_S * 1.5: return self._transcribe_pieces(path, done, info, times)
        if not times: return self._transcribe1(path, done)

        def got(ok, out):
            if not ok: done(False, out, []); return
            text, sents = spoken_from(out)
            done(True, text, sents)
        return self._transcribe1(path, got, True)

    def _transcribe_pieces(self, path, done, info, times=False):
        rate, start, n = info
        cuts, at, step = [], 0, int(TR_PIECE_S * rate)
        while n - at > step * 1.5:
            c = wav_quietest(path, info, at + step - 15 * rate, at + step + 15 * rate)
            cuts.append((at, c)); at = c
        cuts.append((at, n))
        d = os.path.join(self.data, ".tr")
        os.makedirs(d, exist_ok=True)
        base = os.path.splitext(os.path.basename(path))[0]
        words, sents, t0 = [], [], time.monotonic()
        log("transcribe: %s in %d pieces" % (os.path.basename(path), len(cuts)))

        def one(k):
            if k == len(cuts):
                log("transcribe: %s: %d pieces in %.1f s" % (os.path.basename(path), k, time.monotonic() - t0))
                text = " ".join(w for w in words if w)
                if times: done(True, text, sents)
                else: done(True, text)
                return
            p = os.path.join(d, "%s-%d.wav" % (base, k))
            wav_write(p, wav_read(path, info, cuts[k][0], cuts[k][1] - cuts[k][0]), rate)

            def got(ok, out):
                try: os.unlink(p)
                except OSError: pass
                if not ok:
                    if times: done(False, out, [])
                    else: done(False, out)
                    return
                if times:   # (the piece's times from the recording's start)
                    text, ss = spoken_from(out, int(cuts[k][0] * 1000 / rate))
                    sents.extend(ss)
                else: text = out
                words.append((text or "").strip())
                one(k + 1)
            self._transcribe1(p, got, times)
        one(0)

    def _transcribe1(self, path, done, times=False):
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        m: dict = {"c": "transcribe", "id": j, "path": path}
        if times: m["times"] = 1
        self._send(m)
        log("transcribe %d: asked (%s)" % (j, os.path.basename(path)))
        return j

    # ---- SDK Reader Engine & Shared Player UI bridges (pyapp_reader.c) ----
    def books_scan(self) -> list[dict]:
        """(Core apps.) Scan device book folders for DRM-free books, covers, and reading progress."""
        r = self._ask("books_scan", [[]])[0]
        return r if isinstance(r, list) else []

    def book_open(self, cache_dir: str) -> "dict | None":
        """(Core apps.) Load book meta, chapter sizes, and TOC for CACHE_DIR."""
        r = self._ask("book_open", [[cache_dir]])[0]
        return r if isinstance(r, dict) else None

    def book_fonts(self) -> list[dict]:
        """(Core apps.) List bundled OFL reading fonts + user drop-in fonts in $CYBERSLATE_HOME/fonts/."""
        r = self._ask("book_fonts", [[]])[0]
        return r if isinstance(r, list) else []

    def book_layout(self, cache_dir: str, ch: int, pt: float, serif: int, spacing: float,
                    margin_x: float, justify: int, top: float, bottom: float,
                    font_id: str = "", hyphen: int = 1, cols: int = 1,
                    para_gap: int = 0, theme: int = 0) -> "dict | None":
        """(Core apps.) Lay out chapter CH with Knuth-Plass + Liang hyphenation in C."""
        r = self._ask("book_layout", [[cache_dir, int(ch), float(pt), int(serif), float(spacing),
                                       float(margin_x), int(justify), float(top), float(bottom),
                                       str(font_id or ""), int(hyphen), int(cols), int(para_gap), int(theme)]])[0]
        return r if isinstance(r, dict) else None

    def book_words(self, from_i: int = 0, count: int = 500) -> list:
        """(Core apps.) Return positioned words from the active laid-out chapter."""
        r = self._ask("book_words", [[int(from_i), int(count)]])[0]
        return r if isinstance(r, list) else []

    def book_find(self, cache_dir: str, quote: str = "", chapter_title: str = "") -> "tuple[int, int] | None":
        """(Core apps.) Locate (ch, blk) matching QUOTE or CHAPTER_TITLE in CACHE_DIR."""
        r = self._ask("book_find", [[cache_dir, quote or "", chapter_title or ""]])[0]
        return (int(r[0]), int(r[1])) if isinstance(r, list) and len(r) == 2 else None

    def book_voices(self, nar_id: str = "", chr_id: str = "") -> dict:
        """(Core apps.) Return Studio availability, built-in voice count, and display names."""
        r = self._ask("book_voices", [[nar_id or "", chr_id or ""]])[0]
        return r if isinstance(r, dict) else {"studio": 0, "salli": 0, "nar_name": "George", "chr_name": "Emma"}

    def book_ingest(self, path: str, done: "Callable[[bool, str], None]") -> int:
        """(Core apps.) Ingest device book PATH into cache/books/<sha>; DONE(ok, dir_or_error)."""
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        self._send({"c": "book_ingest", "id": j, "path": path})
        return j

    def book_delete(self, path: str, sha: str = "") -> None:
        """(Core apps.) Delete a book file inside device books folders and its reading state."""
        self._send({"c": "book_delete", "path": path, "sha": sha})

    def book_chat(self, cache_dir: str, title: str = "") -> None:
        """(Core apps.) Force Landscape and stack a fresh Blank Slate thread about ingested book CACHE_DIR."""
        self._send({"c": "book_chat", "dir": cache_dir, "title": title})

    def book_store_get(self, name: str) -> str:
        """(Core apps.) Read a settings/state/marks file inside $CYBERSLATE_HOME/books/."""
        r = self._ask("book_store_get", [[name]])[0]
        return r if isinstance(r, str) else ""

    def book_store_set(self, name: str, text: str) -> None:
        """(Core apps.) Write a settings/state/marks file inside $CYBERSLATE_HOME/books/."""
        self._send({"c": "book_store_set", "name": name, "text": text})

    def light_card(self, y: float = 104.0) -> None:
        """Open the system's Light & Dark mode overlay card at vertical position Y."""
        self._send({"c": "light_card", "y": float(y)})

    def voice_pick_ex(self, title: str, cur: str, own: bool, note: str, cb: "Callable[[str, str, str], None]") -> None:
        """Open the system's Studio/built-in voice picker; CB(what, id, name) fires on 'pick' and 'done'."""
        self._vp_cb = cb
        self._send({"c": "voice_pick_ex", "title": title, "cur": cur, "own": 1 if own else 0, "note": note or ""})

    def player_mark(self, when: str, playing: bool, cb: "Callable[[str, str], None]") -> None:
        """Open the system's bookmark card ('Bookmarked at WHEN'); CB(what, text) fires on 'toggle'/'undo'/'note'."""
        self._pm_cb = cb
        self._send({"c": "player_mark", "when": when, "playing": 1 if playing else 0})

    def out_card(self, who: str, lost: bool, paused: str = "", waiting: str = "", name: str = "no-headphones") -> None:
        """Open the system's No-headphones overlay card."""
        m: dict = {"c": "out_card", "who": who, "lost": 1 if lost else 0, "name": name}
        if paused: m["paused"] = paused
        if waiting: m["waiting"] = waiting
        self._send(m)

    def out_card_close(self) -> None:
        self._send({"c": "out_card_close"})

    def now_playing(self, app_id: str, item_id: str, title: str, sub: str = "", cover: str = "",
                    state: int = 0, clear: bool = False, on_button: "Callable[[int], None] | None" = None) -> None:
        """Update MediaSession Now Playing & lastplay and register AVRCP headset button callback."""
        if on_button is not None:
            self._play_btn_cb = on_button
        elif clear:
            self._play_btn_cb = None
        self._send({"c": "now_playing", "app": app_id, "id": item_id, "title": title, "sub": sub,
                    "cover": cover, "state": int(state), "clear": 1 if clear else 0})

    def vol_now(self, fallback: int = 100) -> int:
        r = self._ask("vol_now", [[int(fallback)]])[0]
        return int(r) if isinstance(r, (int, float)) else fallback

    def vol_step(self, d: int, fallback: int = 100) -> None:
        self._send({"c": "vol_step", "d": 1 if d > 0 else -1, "v": int(fallback)})

    def receive_books(self) -> None:
        self._send({"c": "receive_books"})

    def receive_audio(self) -> None:
        self._send({"c": "receive_audio"})

    def tts_start(self, sha: str, studio: bool, narrator: int, voice2: bool, cb: "Callable[[str], None]") -> None:
        """Start cyberslate-tts helper directly; CB(line) receives every stdout line."""
        self._tts_cb = cb
        self._send({"c": "tts_start", "sha": sha, "studio": 1 if studio else 0,
                    "narrator": int(narrator), "voice2": 1 if voice2 else 0})

    def tts_send(self, line: str) -> None:
        self._send({"c": "tts_send", "line": line})

    def tts_stop(self) -> None:
        self._tts_cb = None
        self._send({"c": "tts_stop"})

    # ---- SDK Audio Player, Audiobooks & Podcasts bridges (pyapp_audio.c) ----
    def ab_play_start(self, files: list[str], cb: "Callable[[str], None]", add_mode: bool = False) -> None:
        """Start cyberslate-play with FILES; CB(line) receives every stdout line."""
        self._ab_ply_cb = cb
        self._send({"c": "ab_play_start", "files": list(files), "add": 1 if add_mode else 0})

    def music_scan(self) -> list[dict[str, str]]:
        r = self._ask("music_scan", [[]])[0]
        return r if isinstance(r, list) else []

    def ab_play_send(self, line: str) -> None:
        self._send({"c": "ab_play_send", "line": line})

    def ab_play_stop(self) -> None:
        self._ab_ply_cb = None
        self._send({"c": "ab_play_stop"})

    def ab_play_clip(self, file: str, from_ms: int, to_ms: int, dir_name: str, clip_name: str,
                     done: "Callable[[bool, str], None]") -> int:
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        self._send({"c": "ab_play_clip", "id": j, "file": file, "from_ms": int(from_ms),
                    "to_ms": int(to_ms), "dir": dir_name, "clip": clip_name})
        return j

    def abooks_load(self) -> dict:
        r = self._ask("abooks_load", [[]])[0]
        return r if isinstance(r, dict) else {"stale": 0, "books": []}

    def abook_save_place(self, bid: str, file_idx: int, at_ms: float, finished: int = 0) -> None:
        self._send({"c": "abook_save_place", "id": bid, "file": int(file_idx), "at": float(at_ms), "finished": int(finished)})

    def abook_index(self, done: "Callable[[bool, str], None]") -> int:
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        self._send({"c": "abook_index", "id": j})
        return j

    def pods_load(self) -> dict:
        r = self._ask("pods_load", [[]])[0]
        return r if isinstance(r, dict) else {"saved": 0, "root": "", "shows": []}

    def pod_notes(self, sid: str, eid: str) -> str:
        r = self._ask("pod_notes", [[sid, eid]])[0]
        return r if isinstance(r, str) else ""

    def pod_mutate(self, op: str, **kw: Any) -> None:
        m: dict = {"c": "pod_mutate", "op": op}
        m.update(kw)
        self._send(m)

    def pod_sub(self, kind: str, sid: str, file: str, done: "Callable[[bool, str], None]") -> int:
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        self._send({"c": "pod_sub", "id": j, "kind": kind, "sid": sid, "file": file})
        return j

    def audio_store_list(self, dir_name: str, suffix: str = "") -> list[str]:
        r = self._ask("audio_store_list", [[dir_name, suffix]])[0]
        return r if isinstance(r, list) else []

    def audio_store_get(self, dir_name: str, name: str) -> str:
        r = self._ask("audio_store_get", [[dir_name, name]])[0]
        return r if isinstance(r, str) else ""

    def audio_store_set(self, dir_name: str, name: str, text: str) -> None:
        self._send({"c": "audio_store_set", "dir": dir_name, "name": name, "text": text})

    def audio_clip_drop(self, dir_name: str, clip: str) -> None:
        self._send({"c": "audio_clip_drop", "dir": dir_name, "clip": clip})

    def ownnet(self, on: bool, who: str = "audiobooks") -> None:
        self._send({"c": "ownnet", "on": 1 if on else 0, "who": who})

    def ownnet_get(self) -> dict:
        r = self._ask("ownnet_get", [[]])[0]
        return r if isinstance(r, dict) else {"state": 0, "stations": 0, "ssid": "", "psk": "", "ip": "", "why": ""}

    def ab_serve(self, on: bool, code: str = "0000", port: str = "8088", mode: str = "",
                 cb: "Callable[[str], None] | None" = None) -> None:
        self._ab_srv_cb = cb if on else None
        self._send({"c": "ab_serve", "on": 1 if on else 0, "code": code, "port": port, "mode": mode})

    def transcript_info(self, key: str) -> dict:
        r = self._ask("transcript_info", [[key]])[0]
        return r if isinstance(r, dict) else {}

    def transcript_cmd(self, op: str, **kw: Any) -> None:
        m: dict = {"c": "transcript", "op": op}
        m.update(kw)
        self._send(m)


