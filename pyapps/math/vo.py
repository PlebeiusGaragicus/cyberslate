"""
vo.py — the lessons' voice-over: each caption said by one of the Studio's voices (Micah v1, the user's cloned voice:
the user, 2026-12-07, "We can also use the "Micah v1" voice as a voice over for lessons"; the default since then:
"instead of a read aloud toggle we select our voice": the settings' Voice), through the headphones.

A caption's audio depends only on its voice and its words, so it is kept: app.data/vo/VOICE-HASH.mp3, asked for once
(POST VOICE_URL {"voice", "response_format": "mp3", "input"}: rossini-tts's request, with the system's Studio key as
the app's grant sends it: SECRETS/grants/math). prepare() fetches what a lesson needs before it plays (a cloned
voice takes seconds a sentence); say() plays one. Without the grant, Wi-Fi or headphones the lesson plays silent,
its captions on the screen.
"""
import hashlib
import json
import os

VOICE = "mine:0ccfdfea1671"        # Micah v1, the default (the Studio's cache/studio-voices.json)
VOICE_NAME = "Micah v1"
URL = "https://api.abvstudio.net/v1/audio/speech"


class VoiceOver:
    def __init__(self, app, voice: str = VOICE):
        self.app, self.voice = app, voice
        self.dir = os.path.join(app.data, "vo")
        os.makedirs(self.dir, exist_ok=True)
        self.why = ""          # why it can't speak now ("" while it can)
        self.on_end = None

    def path(self, text: str) -> str:
        h = hashlib.sha1(("%s\n%s" % (self.voice, text)).encode()).hexdigest()[:16]
        return os.path.join(self.dir, "%s-%s.mp3" % (self.voice.replace(":", "_"), h))

    def have(self, text: str) -> bool:
        return os.path.exists(self.path(text))

    def prepare(self, texts: "list[str]", step, done) -> None:
        """Each of TEXTS' audio fetched in turn (those kept already skipped): STEP(k, n) as each comes, DONE(ok, why)."""
        todo = [t for t in dict.fromkeys(texts) if t and not self.have(t)]
        n = len(todo)
        if not n: done(True, ""); return
        url = self.app.secret_env("voice.env", "VOICE_URL") or URL

        def one(k):
            if k >= n: done(True, ""); return
            step(k, n)
            t = todo[k]
            body = json.dumps({"voice": self.voice, "response_format": "mp3", "input": t})

            def got(r):
                if not r.ok or not os.path.exists(self.path(t)) or os.path.getsize(self.path(t)) < 200:
                    self.why = "The voice isn't reachable (%s)" % (r.error or r.status)
                    try: os.remove(self.path(t))
                    except OSError: pass
                    done(False, self.why)
                    return
                one(k + 1)
            self.app.https(url, got, method="POST", headers={"Content-Type": "application/json"}, body=body,
                           save=self.path(t), auth="keys", timeout=int(12 + 0.06 * len(t)) + 8)
        one(0)

    def say(self, text: str, done) -> None:
        """TEXT said (its audio kept already): DONE() when it ends, or at once when it can't be."""
        if not text or self.why or not self.have(text): done(); return

        def on(what, v):
            if what == "end": done()
            elif what == "err": self.why = str(v); done()
        self.app.play(self.path(text), on=on)

    def stop(self) -> None:
        try: self.app.play_stop()
        except Exception: pass
