"""
voiceover.py — narration said in one of the Studio's voices (Micah v1 by default), a passage at a time, through the
headphones (e.g. Logic, Math, Debate, Pray, and the Academy), falling back seamlessly to the Kindle's built-in offline
TTS (Joanna/Salli via app.speak) whenever offline, when a Kindle voice is chosen, or when the Studio isn't reachable.

A passage's Studio audio depends only on its voice and its words, so it is kept: app.data/vo/VOICE-HASH.mp3, asked for
once (POST VOICE_URL {"voice", "response_format": "mp3", "input"}: cyberslate-tts's request, with the system's Studio key
as the app's grant sends it: SECRETS/grants/ID, keys voice.env:API_KEY or llm.env's, host api.abvstudio.net). prepare()
fetches what a lesson needs, in order, while it plays (a cloned voice takes seconds a sentence): the lesson starts once
the first is here, and the player waits at a passage whose audio is still coming (ready()). say() plays cached Studio
audio when present, otherwise speaks via offline app.speak(). What was fetched stays on disk so cached passages still
play in the Studio voice offline while uncached ones fall back cleanly to offline TTS.
"""
import json
import os
import time

VOICE = "mine:0ccfdfea1671"        # Micah v1, the default (the Studio's cache/studio-voices.json)
VOICE_NAME = "Micah v1"
URL = "https://api.abvstudio.net/v1/audio/speech"


class VoiceOver:
    def __init__(self, app, voice: str = VOICE):
        self.app, self.voice = app, voice
        self.dir = os.path.join(app.data, "vo")
        os.makedirs(self.dir, exist_ok=True)
        self.why = ""          # why it can't speak now ("" while it can: the audio doesn't play, no headphones)
        self._auth_why = ""    # unused sticky error (kept for compatibility; offline TTS handles missing Studio auth)
        self._err_at = 0.0     # monotonic timestamp of last transient playback error (auto-clears for later turns)
        self._offline = False  # True once Studio is offline/unreachable so uncached lines use offline TTS immediately
        self._speaking = False # True while using app.speak() offline fallback
        self.on_end = None
        self.pending = set()   # (the texts prepare() or want() are still to fetch)
        self.active = set()    # (want()'s texts currently in flight over HTTPS)
        self.queue: list = []  # (want()'s texts not asked for yet)
        self.flying = 0        # (want()'s requests under way)

    def _is_kindle(self) -> bool:
        return self.voice.startswith("kindle:")

    def _online(self) -> bool:
        try:
            w = self.app.wifi()
            return bool(w and w[1])
        except Exception:
            return True

    def clear_error(self) -> None:
        """Clear a transient playback error (e.g. 'no headphones') before retrying playback."""
        self.why = self._auth_why
        self._err_at = 0.0

    def path(self, text: str) -> str:
        import hashlib
        h = hashlib.sha1(("%s\n%s" % (self.voice, text)).encode()).hexdigest()[:16]
        return os.path.join(self.dir, "%s-%s.mp3" % (self.voice.replace(":", "_"), h))

    def have(self, text: str) -> bool:
        return os.path.exists(self.path(text))

    def ready(self, text: str) -> bool:
        """TEXT can be said now, or never will be this time: it isn't among those still being fetched (its file is
        looked at only once its answer was checked: an error's body is saved under its name for a moment)."""
        return not text or text not in self.pending

    def prepare(self, texts: "list[str]", step, done) -> None:
        """Each of TEXTS' audio fetched in turn (those kept already skipped): STEP(k, n) as each comes, DONE(ok, why).
        When using a built-in Kindle voice or offline (or if Studio fails), completes immediately so uncached lines
        speak via the Kindle's offline TTS while any already-cached MP3s still play."""
        if self._is_kindle():
            self.pending = set()
            done(True, "")
            return
        todo = [t for t in dict.fromkeys(texts) if t and not self.have(t)]
        n = len(todo)
        self.pending = set(todo)
        if not n: done(True, ""); return
        if self._offline or not self._online():
            self._offline = True
            self.pending = set()
            done(True, "")
            return
        url = self.app.secret_env("voice.env", "VOICE_URL") or URL

        def one(k):
            if k >= n: self.pending = set(); done(True, ""); return
            step(k, n)
            t = todo[k]
            body = json.dumps({"voice": self.voice, "response_format": "mp3", "input": t})

            def got(r):
                if not r.ok or not os.path.exists(self.path(t)) or os.path.getsize(self.path(t)) < 200:
                    try: os.remove(self.path(t))
                    except OSError: pass
                    self._offline = True
                    self.pending = set()   # (cached lines stay; uncached lines fall back to offline TTS)
                    done(True, "")
                    return
                self.pending.discard(t)
                one(k + 1)
            self.app.https(url, got, method="POST", headers={"Content-Type": "application/json"}, body=body,
                           save=self.path(t), auth="keys", timeout=int(12 + 0.06 * len(t)) + 8)
        one(0)

    def want(self, texts: "list[str]", parallel: int = 2, front: bool = False) -> None:
        """TEXTS' audio asked for as soon as they're known, PARALLEL at a time, in order, without waiting for a whole
        passage (e.g. Debate's spoken modes: each sentence of a model's answer as it streams in, the next speaker's
        while this one speaks). Those kept already, or already wanted, are skipped; FRONT=True promotes
        TEXTS to the head of the queue (used when the learner opens or jumps to a lesson while background caching runs).
        When offline or using a Kindle voice, skips HTTPS so ready() is True immediately and say() uses offline TTS."""
        if self._is_kindle() or self._offline or not self._online():
            self._offline = not self._is_kindle()
            self.queue.clear()
            self.pending.clear()
            return
        if front:
            add = []
            seen = set()
            for t in texts:
                if not t or t in seen or t in self.active or self.have(t): continue
                seen.add(t)
                if t in self.queue: self.queue.remove(t)
                self.pending.add(t)
                add.append(t)
            if add: self.queue = add + self.queue
        else:
            for t in texts:
                if t and t not in self.pending and t not in self.active and not self.have(t):
                    self.pending.add(t); self.queue.append(t)
        url = self.app.secret_env("voice.env", "VOICE_URL") or URL
        while self.queue and self.flying < parallel:
            t = self.queue.pop(0)
            if t in self.active or self.have(t):
                if t not in self.active: self.pending.discard(t)
                continue
            self.active.add(t)
            self.flying += 1
            body = json.dumps({"voice": self.voice, "response_format": "mp3", "input": t})

            def got(r, t=t):
                self.flying -= 1
                self.active.discard(t)
                if not r.ok or not os.path.exists(self.path(t)) or os.path.getsize(self.path(t)) < 200:
                    try: os.remove(self.path(t))
                    except OSError: pass
                    self._offline = True
                    self.queue.clear()
                    self.pending.clear()
                    return
                self.pending.discard(t)
                self.want([], parallel)
            self.app.https(url, got, method="POST", headers={"Content-Type": "application/json"}, body=body,
                           save=self.path(t), auth="keys", timeout=int(12 + 0.06 * len(t)) + 8)

    def say(self, text: str, done, rate: float = 1.0, pos=None, on_err=None, on_wait=None) -> None:
        """TEXT said (cached Studio audio if present, else offline Kindle TTS via app.speak) at RATE (1.2: a fifth
        faster, the pitch kept): DONE() when it ends, or at once when it can't be. POS(what, ms): the player's "len" as
        it begins, then "pos" once a second (how far in: a long sentence's page turned when its words run off it).
        ON_ERR(why), when given, is called on playback error instead of DONE() so callers don't falsely advance past an
        unspoken sentence. ON_WAIT(note) receives non-fatal headphone status updates (e.g. "Reconnecting headphones…").
        Transient playback errors (e.g. 'No headphones connected') suppress back-to-back retries inside the same
        passage (<2 s) so a multi-sentence turn won't spam headphone cards, then automatically expire so any later
        turn or retry across Debate, Pray, Math, Logic, Ask, or Academy works immediately once headphones reconnect."""
        if self.why and not self._auth_why and self._err_at and (time.monotonic() - self._err_at) >= 2.0:
            self.why = ""
            self._err_at = 0.0
        if not text or self.why:
            if self.why and on_err: on_err(self.why)
            else: done()
            return

        if not self._is_kindle() and self.have(text):
            def on(what, v):
                if what == "end":
                    if not v: done()   # v=0: played to natural end; v=1: interrupted (stop/mic/other player) — do NOT advance!
                elif what == "wait":
                    if on_wait: on_wait(str(v))
                elif what == "err":
                    self.why = str(v)
                    self._err_at = time.monotonic()
                    if on_err: on_err(self.why)
                    else: done()
                elif what in ("pos", "len") and pos:
                    pos(what, v)
            self._speaking = False
            self.app.play(self.path(text), on=on, rate=rate)
            return

        def on_spk(what, v):
            if what == "end":
                self._speaking = False
                if not v: done()
            elif what == "wait":
                if on_wait: on_wait(str(v))
            elif what == "err":
                self._speaking = False
                self.why = str(v)
                self._err_at = time.monotonic()
                if on_err: on_err(self.why)
                else: done()
        self._speaking = True
        self.app.speak(text, on=on_spk, rate=rate, voice=self.voice if self._is_kindle() else "")

    def stop(self) -> None:
        try: self.app.play_stop()
        except Exception: pass
        if self._speaking:
            self._speaking = False
            try: self.app.speak_stop()
            except Exception: pass
