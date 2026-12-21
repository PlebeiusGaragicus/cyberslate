"""
voices_ui.py — Voice cloning screens for CyberSlate Talk (backed by ABVStudio's /voices/mine API).

Screens:
  VoicesScreen       List of the person's cloned voices (+ button to clone a new one, cached offline)
  VoiceDetailScreen  Hear clone (Qwen3-TTS audition), Play original recording, edit name/language/words, safe Delete
  CloneVoiceScreen   Record 10–20 s via Bluetooth headset (reading a curated passage or own words) OR receive an
                     audio clip from a phone/Mac via LocalSend, tidy & upload to ABVStudio
"""
from __future__ import annotations

import json
import os
import shutil
import time
import urllib.parse
from typing import Any, Callable

import kit
import slate
from slate import (BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT, MARGIN, PALE, RD_FAST,
                   RD_QUIET, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen, log)

AUDIO_EXTS = {".wav", ".mp3", ".m4a", ".m4b", ".ogg", ".oga", ".flac", ".aac", ".opus", ".mp4", ".webm"}
DEFAULT_PROMPTS = [
    "Once upon a time, at the edge of a quiet village, there stood a little house with a blue door. Every evening, when the lamps were lit, a story began. Some nights it was a story of ships and storms. Other nights it was only the sound of rain. But it always ended the same way: good night, sleep well, and I will see you in the morning.",
    "The beige hue on the waters of the loch impressed all, including the French queen, before she heard that symphony again, just as young Arthur wanted.",
    "A quick brown fox jumped over the lazy dog, then sat by the warm fire and thought about the long journey home through the quiet, snowy woods.",
    "When the sunlight strikes raindrops in the air, they act as a prism and form a rainbow, a division of white light into many beautiful colours.",
]
DEFAULT_LANGS = ["english", "auto", "spanish", "french", "german", "italian", "portuguese", "chinese", "japanese", "korean", "russian"]
LANG_LABELS = {
    "auto": "Auto-detect", "english": "English", "chinese": "Chinese", "french": "French", "german": "German",
    "italian": "Italian", "japanese": "Japanese", "korean": "Korean", "portuguese": "Portuguese",
    "russian": "Russian", "spanish": "Spanish",
}
PREVIEW_VOICES = [
    {
        "id": "a1b2c3d4e5f6",
        "name": "Grandpa Joe",
        "text": "Once upon a time, at the edge of a quiet village, there stood a little house with a blue door.",
        "language": "english",
        "seconds": 17.4,
        "created": 1766000000.0,
        "denoised": True,
        "advice": [],
    },
    {
        "id": "b2c3d4e5f607",
        "name": "My Voice",
        "text": "The beige hue on the waters of the loch impressed all, including the French queen.",
        "language": "english",
        "seconds": 7.2,
        "created": 1765990000.0,
        "denoised": False,
        "advice": ["It is short: 10 to 20 seconds gives the model more of the voice to hold on to."],
    },
]

# Hotspots (all disjoint from main.py's)
HOT_V_NEW = 6100
HOT_V_REFRESH = 6101
HOT_V_HEAR = 6110
HOT_V_ORIG = 6111
HOT_V_DEL = 6112
HOT_V_EDIT_NAME = 6113
HOT_V_EDIT_LANG = 6114
HOT_V_EDIT_TEXT = 6115
HOT_V_SAVE = 6120
HOT_V_MODE0 = 6121   # 6121 = Record, 6122 = From phone
HOT_V_REC = 6123
HOT_V_PLAY = 6124
HOT_V_NEXT_PROMPT = 6125
HOT_V_PROMPT_MODE = 6126
HOT_V_LOCALSEND = 6127
HOT_V_FIELD_NAME = 6128
HOT_V_FIELD_LANG = 6129
HOT_V_FIELD_DENOISE = 6130
HOT_V_FIELD_TEXT = 6131


def _q(s: str) -> str:
    return urllib.parse.quote(str(s), safe="")


def lang_label(code: str) -> str:
    return LANG_LABELS.get((code or "english").lower(), (code or "English").capitalize())


def is_audio_file(path: str) -> bool:
    _, ext = os.path.splitext(path)
    return ext.lower() in AUDIO_EXTS


def fmt_size(n: int) -> str:
    if n < 1024:
        return "%d B" % n
    if n < 1024 * 1024:
        return "%d KB" % (n // 1024)
    return "%.1f MB" % (n / (1024.0 * 1024.0))


class VoiceClient:
    """Network & cache helper for ABVStudio's /voices/mine… API, attached to Talk."""

    def __init__(self, app) -> None:
        self.app = app
        self.mine: list[dict[str, Any]] = []
        self.prompts: list[str] = list(DEFAULT_PROMPTS)
        self.languages: list[str] = list(DEFAULT_LANGS)
        self.loading = False
        self.err = ""
        self.cache_dir = os.path.join(app.data, "voices-cache")
        os.makedirs(self.cache_dir, exist_ok=True)
        if app.preview:
            self.mine = [dict(v) for v in PREVIEW_VOICES]
        else:
            self._load_cache()

    def base(self) -> str:
        # Derive origin from Talk's CALLS_LIST_URL (so tests pointing CALLS_LIST_URL at localhost work automatically)
        u = self.app.url("")
        if u.endswith("/v1/calls"):
            return u[:-len("/v1/calls")] + "/voices"
        p = urllib.parse.urlsplit(u)
        if p.scheme and p.netloc:
            return "%s://%s/voices" % (p.scheme, p.netloc)
        return "https://api.abvstudio.net/voices"

    def _cache_path(self) -> str:
        return os.path.join(self.app.data, "voices.json")

    def _load_cache(self) -> None:
        try:
            d = json.load(open(self._cache_path(), encoding="utf-8"))
            if isinstance(d.get("mine"), list):
                self.mine = d["mine"]
            if isinstance(d.get("prompts"), list) and d["prompts"]:
                self.prompts = [str(x) for x in d["prompts"]]
            if isinstance(d.get("clone_languages"), list) and d["clone_languages"]:
                self.languages = [str(x) for x in d["clone_languages"]]
        except (OSError, ValueError, TypeError):
            pass

    def _save_cache(self) -> None:
        if self.app.preview:
            return
        p = self._cache_path()
        tmp = p + ".tmp"
        try:
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"mine": self.mine, "prompts": self.prompts, "clone_languages": self.languages}, f, ensure_ascii=False)
            os.replace(tmp, p)
        except OSError:
            pass

    def _sync_studio_voices(self) -> None:
        """Keep Talk's contact editor voice list in lockstep with cloned voices."""
        self.app.studio["voices"] = [{"id": v["id"], "name": v["name"]} for v in self.mine if v.get("id")]
        if not self.app.preview:
            try:
                self.app.keep_list()
            except OSError:
                pass

    def get_local(self, vid: str) -> dict[str, Any] | None:
        return next((v for v in self.mine if v.get("id") == vid), None)

    def _err(self, r, fallback: str) -> str:
        if r.refused or r.status in (401, 403):
            return "The Studio refused this Kindle's key."
        try:
            d = r.json().get("detail") if r.data else None
            if isinstance(d, str) and d:
                return d[:160]
        except Exception:
            pass
        if r.status:
            return "The Studio answered %d: %s." % (r.status, fallback)
        if str(getattr(r, "error", "")).startswith("No key"):
            return "This Kindle has no key for the Studio yet."
        return "Can't reach the Studio."

    def refresh(self, done: Callable[[bool, str], None] | None = None) -> None:
        if self.app.preview or self.loading:
            if done:
                done(True, "")
            return
        self.loading = True

        def got(r) -> None:
            self.loading = False
            if r.ok:
                try:
                    data = r.json()
                except Exception:
                    data = None
                if isinstance(data, dict) and isinstance(data.get("mine"), list):
                    self.mine = data["mine"]
                    if isinstance(data.get("prompts"), list) and data["prompts"]:
                        self.prompts = [str(x) for x in data["prompts"]]
                    if isinstance(data.get("clone_languages"), list) and data["clone_languages"]:
                        self.languages = [str(x) for x in data["clone_languages"]]
                    self.err = ""
                    self._save_cache()
                    self._sync_studio_voices()
                    if done:
                        done(True, "")
                    if self.app.visible:
                        self.app.redraw(RD_FAST)
                    return
            self.err = self._err(r, "couldn't list voices")
            if done:
                done(False, self.err)
            if self.app.visible:
                self.app.redraw(RD_FAST)

        self.app.https(self.base() + "/mine", got, method="GET", auth="keys", timeout=20)

    def create(
        self,
        path: str,
        name: str,
        text: str,
        language: str,
        denoise: bool,
        done: Callable[[dict[str, Any] | None, str], None],
    ) -> None:
        if self.app.preview:
            done(None, "Not in a preview")
            return
        try:
            data = open(path, "rb").read()
        except OSError as exc:
            done(None, str(exc))
            return
        qs = "name=%s&language=%s&denoise=%d" % (_q(name.strip()[:60]), _q(language), 1 if denoise else 0)
        if text.strip():
            qs += "&text=%s" % _q(text.strip()[:2000])

        def got(r) -> None:
            if r.ok:
                try:
                    v = r.json()
                except Exception:
                    v = None
                if isinstance(v, dict) and v.get("id"):
                    self.mine = [x for x in self.mine if x.get("id") != v["id"]] + [v]
                    self._save_cache()
                    self._sync_studio_voices()
                    done(v, "")
                    return
            done(None, self._err(r, "couldn't save voice"))

        self.app.https(self.base() + "/mine?" + qs, got, method="POST", body=data, auth="keys", timeout=120)

    def update(self, vid: str, patch: dict[str, Any], done: Callable[[dict[str, Any] | None, str], None]) -> None:
        if self.app.preview:
            v = self.get_local(vid)
            if v:
                v.update(patch)
            done(v, "")
            return

        def got(r) -> None:
            if r.ok:
                try:
                    v = r.json()
                except Exception:
                    v = None
                if isinstance(v, dict) and v.get("id"):
                    self.mine = [v if x.get("id") == vid else x for x in self.mine]
                    self._save_cache()
                    self._sync_studio_voices()
                    # Invalidate audition cache when reference words or language change
                    if "text" in patch or "language" in patch:
                        try:
                            os.remove(self.audition_path(vid))
                        except OSError:
                            pass
                    done(v, "")
                    return
            done(None, self._err(r, "couldn't update voice"))

        self.app.https(
            self.base() + "/mine/" + _q(vid),
            got,
            method="PATCH",
            headers={"Content-Type": "application/json"},
            body=patch,
            auth="keys",
            timeout=30,
        )

    def delete(self, vid: str, done: Callable[[str], None]) -> None:
        if self.app.preview:
            self.mine = [x for x in self.mine if x.get("id") != vid]
            done("")
            return

        def got(r) -> None:
            if r.ok or r.status == 404:
                self.mine = [x for x in self.mine if x.get("id") != vid]
                self._save_cache()
                self._sync_studio_voices()
                for p in (self.audition_path(vid), self.orig_path(vid)):
                    try:
                        os.remove(p)
                    except OSError:
                        pass
                done("")
            else:
                done(self._err(r, "couldn't delete voice"))

        self.app.https(self.base() + "/mine/" + _q(vid), got, method="DELETE", auth="keys", timeout=30)

    def orig_path(self, vid: str) -> str:
        return os.path.join(self.cache_dir, "orig-%s.wav" % vid)

    def audition_path(self, vid: str) -> str:
        return os.path.join(self.cache_dir, "audition-%s.mp3" % vid)

    def fetch_orig(self, vid: str, done: Callable[[str | None, str], None]) -> None:
        dst = self.orig_path(vid)
        if os.path.isfile(dst) and os.path.getsize(dst) > 0:
            done(dst, "")
            return

        def got(r) -> None:
            if r.ok and os.path.isfile(dst) and os.path.getsize(dst) > 0:
                done(dst, "")
            else:
                done(None, self._err(r, "couldn't load recording"))

        self.app.https(self.base() + "/mine/" + _q(vid) + "/audio", got, method="GET", save=dst, auth="keys", timeout=45, max_bytes=20 << 20)

    def fetch_audition(self, vid: str, done: Callable[[str | None, str], None], text: str = "") -> None:
        dst = self.audition_path(vid)
        if not text and os.path.isfile(dst) and os.path.getsize(dst) > 0:
            done(dst, "")
            return

        def got(r) -> None:
            if r.ok and os.path.isfile(dst) and os.path.getsize(dst) > 0:
                done(dst, "")
            else:
                done(None, self._err(r, "couldn't speak sample"))

        body = {"text": text} if text else {}
        self.app.https(
            self.base() + "/mine/" + _q(vid) + "/audition",
            got,
            method="POST",
            headers={"Content-Type": "application/json"},
            body=body,
            save=dst,
            auth="keys",
            timeout=90,
            max_bytes=16 << 20,
        )


# ---- Screen 1: Cloned Voices list ----


class VoicesScreen(kit.ListScreen):
    name = "talk_voices"
    title = "My voices"
    row_hot = True

    def enter(self) -> None:
        kit.ListScreen.enter(self)
        vc: VoiceClient = self.app.voice_client
        if vc.mine:
            self.app.after_frame(vc.refresh)
        else:
            vc.refresh()

    def resume(self) -> None:
        self.app.voice_client.refresh()

    def buttons(self) -> list[tuple[str, int]]:
        vc: VoiceClient = self.app.voice_client
        return [("+", HOT_V_NEW)] + ([("Retry", HOT_V_REFRESH)] if vc.err and not vc.loading else [])

    def items(self) -> list[dict[str, Any]]:
        return list(self.app.voice_client.mine)

    def row_h(self, item: dict[str, Any]) -> float:
        return 108.0

    def draw_row(self, d: Draw, item: dict[str, Any], y: float, h: float) -> None:
        w = DW - 2 * MARGIN - 44
        name = str(item.get("name") or "Voice")
        secs = float(item.get("seconds") or 0)
        lang = lang_label(str(item.get("language") or "english"))
        adv = item.get("advice") or []
        meta = "%.1f s · %s" % (secs, lang)
        if adv:
            meta += " · tip"
        words = " ".join(str(item.get("text") or "").split())

        d.text_box(BOLD, 12.0, MARGIN, y + 10, w - 268, 34, LEFT, BLACK, name)
        d.text_box(SANS, 9.0, MARGIN + w - 262, y + 12, 262, 30, RIGHT, GRAY, meta)
        d.text_box(SANS, 9.5, MARGIN, y + 50, w, 34, LEFT, DARK, self.app.fit_text('"%s"' % words if words else "", SANS, 9.5, w))
        d.text_box(SEMI, 12.0, DW - MARGIN - 28, y + 32, 26, 36, RIGHT, GRAY, "›")
        d.hline(MARGIN, DW - MARGIN, y + h - 1, 1.0, LIGHT)

    def draw_empty(self, d: Draw) -> None:
        vc: VoiceClient = self.app.voice_client
        w = DW - 2 * MARGIN
        if vc.loading:
            d.text_box(SANS, 11.5, MARGIN, 300, w, 40, CENTRE, GRAY, "Loading your cloned voices…")
            return
        if vc.err:
            d.text_wrap(SANS, 10.5, MARGIN + 20, 280, w - 40, 3, 32, CENTRE, DARK, vc.err)
            d.button(HOT_V_REFRESH, DW / 2 - 130, 410, 260, 74, "Try again", 1)
            return
        d.text_box(BOLD, 13.5, MARGIN, 240, w, 40, CENTRE, BLACK, "No cloned voices yet")
        d.text_wrap(
            SANS, 10.5, MARGIN + 30, 300, w - 60, 5, 34, CENTRE, DARK,
            "Record 10–20 seconds through your headset or LocalSend a voice memo from your phone. Cloned voices work in Talk, Books, and Storytime.",
        )
        d.button(HOT_V_NEW, DW / 2 - 170, 500, 340, 84, "+ Clone a voice", 1)

    def on_row(self, item: dict[str, Any]) -> None:
        self.app.push(VoiceDetailScreen, str(item["id"]))

    def on_button(self, hot: int) -> None:
        if hot == HOT_V_NEW:
            self.app.push(CloneVoiceScreen)
        elif hot == HOT_V_REFRESH:
            self.app.voice_client.refresh()
            self.app.redraw(RD_FAST)


# ---- Screen 2: Cloned Voice detail & audition ----


class VoiceDetailScreen(Screen):
    name = "talk_voice_detail"

    def __init__(self, app, vid: str) -> None:
        super().__init__(app)
        self.vid = vid
        self.playing = ""   # "" | "clone" | "orig"
        self.busy = ""      # "" | "clone" | "orig" | "save" | "del"

    def _voice(self) -> dict[str, Any] | None:
        return self.app.voice_client.get_local(self.vid)

    def leave(self) -> None:
        if self.playing:
            self.app.play_stop()
            self.playing = ""

    def draw(self, d: Draw) -> None:
        v = self._voice()
        d.clear(WHITE)
        if v is None:
            d.header("Voice")
            d.text_box(SANS, 11.5, MARGIN, 300, DW - 2 * MARGIN, 40, CENTRE, GRAY, "This voice was deleted.")
            return

        w = DW - 2 * MARGIN
        d.header(str(v.get("name") or "Voice"))
        y = HEADER_H + 18.0

        # Summary strip
        secs = float(v.get("seconds") or 0)
        lang = lang_label(str(v.get("language") or "english"))
        meta = "%.1f s · %s%s" % (secs, lang, " · Denoised" if v.get("denoised") else "")
        d.text_box(SEMI, 10.5, MARGIN, y, w, 30, LEFT, DARK, meta)
        y += 38.0

        # Advice box if ABVStudio noted quiet/clipping/short
        adv = v.get("advice") or []
        if adv:
            tip = " ".join(str(x) for x in adv)
            th = max(64.0, self.app.text_lines(SANS, 9.5, w - 28, tip) * self.app.line_h(SANS, 9.5) + 24.0)
            d.round_rect(MARGIN, y, w, th, 12, PALE)
            d.text_wrap(SANS, 9.5, MARGIN + 14, y + 12, w - 28, 4, 0, LEFT, DARK, tip)
            y += th + 16.0

        # Editable rows: Name, Language, Reference words
        rows = [
            (HOT_V_EDIT_NAME, "Name", str(v.get("name") or "")),
            (HOT_V_EDIT_LANG, "Language", lang),
        ]
        for hot, label, val in rows:
            d.hline(MARGIN, DW - MARGIN, y, 1.0, LIGHT)
            d.text_box(SEMI, 10.5, MARGIN, y + 2, 220, 74, LEFT, BLACK, label)
            d.text_box(SANS, 10.5, MARGIN + 225, y + 2, w - 260, 74, RIGHT, DARK, self.app.fit_text(val, SANS, 10.5, w - 265))
            d.text_box(SEMI, 12.0, DW - MARGIN - 26, y + 2, 26, 74, RIGHT, GRAY, "›")
            d.hot_plain(hot, MARGIN, y + 2, w, 74)
            y += 78.0

        # Reference words block
        d.hline(MARGIN, DW - MARGIN, y, 1.0, LIGHT)
        y += 12.0
        d.text_box(SEMI, 9.5, MARGIN, y, w - 90, 28, LEFT, DARK, "Reference words")
        d.text_box(SANS, 9.5, DW - MARGIN - 80, y, 80, 28, RIGHT, GRAY, "Edit ›")
        words = str(v.get("text") or "")
        foot_top = DH - 224.0
        max_h = max(80.0, foot_top - (y + 34.0) - 16.0)
        with d.clip(MARGIN, y + 32.0, w, max_h):
            d.text_wrap(SANS, 10.0, MARGIN, y + 34.0, w, 10, 0, LEFT, BLACK, words)
        d.hot_plain(HOT_V_EDIT_TEXT, MARGIN, y - 4, w, max_h + 38.0)

        # Foot actions: Hear clone (Qwen3-TTS), Play original, Delete
        d.fill_rect(0, foot_top, DW, DH - foot_top, WHITE)
        d.hline(0, DW, foot_top, 1.5, LIGHT)

        hear_lbl = "Stop sample" if self.playing == "clone" else ("Speaking sample…" if self.busy == "clone" else "Hear clone (Qwen3-TTS)")
        d.button(-1 if self.busy == "clone" else HOT_V_HEAR, MARGIN, foot_top + 16, w, 84, hear_lbl, 1)

        orig_lbl = "Stop original" if self.playing == "orig" else ("Loading…" if self.busy == "orig" else "Play original recording")
        orig_w = w - kit.TRASH_W - 18.0
        d.button(-1 if self.busy == "orig" else HOT_V_ORIG, MARGIN, foot_top + 114, orig_w, 72, orig_lbl, 0)
        kit.trash_button(d, -1 if self.busy else HOT_V_DEL, DW - MARGIN - kit.TRASH_W, foot_top + 118)

    def _play_file(self, kind: str, path: str) -> None:
        self.playing = kind

        def on_play(what: str, val: Any) -> None:
            if what in ("end", "err"):
                self.playing = ""
                if what == "err" and val:
                    self.app.toast(str(val))
                if self.app.visible and self.app.top() is self:
                    self.app.redraw(RD_FAST)

        self.app.play(path, on_play)
        self.app.redraw(RD_FAST)

    def _save_patch(self, patch: dict[str, Any]) -> None:
        self.busy = "save"
        self.app.redraw(RD_FAST)

        def done(v, err) -> None:
            self.busy = ""
            if err:
                self.app.toast(err)
            if self.app.visible:
                self.app.redraw(RD_FAST)

        self.app.voice_client.update(self.vid, patch, done)

    def _do_delete(self) -> None:
        if self.playing:
            self.app.play_stop()
            self.playing = ""
        self.busy = "del"
        self.app.redraw(RD_FAST)

        def done(err: str) -> None:
            self.busy = ""
            if err:
                self.app.toast(err)
                self.app.redraw(RD_FAST)
            else:
                self.app.toast("Voice deleted")
                self.app.pop()

        self.app.voice_client.delete(self.vid, done)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        v = self._voice()
        if v is None:
            return
        if e.hot == HOT_V_HEAR:
            if self.playing == "clone":
                self.app.play_stop()
                self.playing = ""
                self.app.redraw(RD_FAST)
                return
            if self.playing:
                self.app.play_stop()
                self.playing = ""
            if self.app.preview:
                self.app.toast("Not in a preview")
                return
            self.busy = "clone"
            self.app.redraw(RD_FAST)

            def got_aud(path, err) -> None:
                self.busy = ""
                if path:
                    self._play_file("clone", path)
                else:
                    self.app.toast(err or "Couldn't audition voice")
                    self.app.redraw(RD_FAST)

            self.app.voice_client.fetch_audition(self.vid, got_aud)
        elif e.hot == HOT_V_ORIG:
            if self.playing == "orig":
                self.app.play_stop()
                self.playing = ""
                self.app.redraw(RD_FAST)
                return
            if self.playing:
                self.app.play_stop()
                self.playing = ""
            if self.app.preview:
                self.app.toast("Not in a preview")
                return
            self.busy = "orig"
            self.app.redraw(RD_FAST)

            def got_orig(path, err) -> None:
                self.busy = ""
                if path:
                    self._play_file("orig", path)
                else:
                    self.app.toast(err or "Couldn't load recording")
                    self.app.redraw(RD_FAST)

            self.app.voice_client.fetch_orig(self.vid, got_orig)
        elif e.hot == HOT_V_EDIT_NAME:
            from main import Field
            self.app.push(Field, "Voice name", "How this voice appears in Talk, Books and Storytime.", str(v.get("name") or ""), True,
                          lambda text: self._save_patch({"name": text}) if text.strip() else None)
        elif e.hot == HOT_V_EDIT_TEXT:
            from main import Field
            self.app.push(Field, "Reference words", "Exact words spoken in the recording (helps Qwen3-TTS clone cleanly).", str(v.get("text") or ""), False,
                          lambda text: self._save_patch({"text": text}) if text.strip() else None)
        elif e.hot == HOT_V_EDIT_LANG:
            from main import Pick
            choices = [(code, lang_label(code), "") for code in self.app.voice_client.languages]
            self.app.push(Pick, "Language", choices, str(v.get("language") or "english"),
                          lambda code: self._save_patch({"language": code}))
        elif e.hot == HOT_V_DEL:
            kit.Confirm.ask(
                self.app, e,
                "Delete this voice?",
                "It will be removed from your Studio.",
                self._do_delete,
            )


# ---- Screen 3: Clone a new voice (Record via headset mic OR LocalSend from phone) ----


class CloneVoiceScreen(Screen):
    name = "talk_clone"
    ticks = True

    def __init__(self, app, on_created: Callable[[dict[str, Any]], None] | None = None) -> None:
        super().__init__(app)
        self.on_created = on_created
        self.mode = 0           # 0 = Record (headset mic), 1 = From phone (LocalSend)
        self.prompt_idx = 0
        self.use_passage = True
        self.voice_name = ""
        self.language = "english"
        self.denoise = False
        self.custom_text = ""

        self.recording = False
        self.rec_live = False
        self.rec_started = 0.0
        self.rec_secs = 0.0
        self.rec_mark = 0
        self.audio_path: str | None = None
        self.audio_label = ""
        self.playing = False
        self.saving = False

    def leave(self) -> None:
        if self.recording:
            self.app.record_stop(discard=True)
            self.recording = False
            self.rec_live = False
        if self.playing:
            self.app.play_stop()
            self.playing = False

    def tick(self) -> None:
        if self.recording and self.rec_live:
            self.rec_secs = max(0.0, time.monotonic() - self.rec_started)
            mark = int(self.rec_secs) // 5
            if mark != self.rec_mark:
                self.rec_mark = mark
                self.app.redraw(RD_FAST)

    def _current_prompt(self) -> str:
        prompts = self.app.voice_client.prompts or DEFAULT_PROMPTS
        return prompts[self.prompt_idx % len(prompts)]

    def _effective_text(self) -> str:
        if self.custom_text.strip():
            return self.custom_text.strip()
        if self.mode == 0 and self.use_passage:
            return self._current_prompt()
        return ""

    def _words_summary(self) -> str:
        if self.custom_text.strip():
            return self.custom_text.strip()
        if self.mode == 0 and self.use_passage:
            return "Passage above"
        return "Auto-transcribed"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        can_save = bool(self.audio_path and not self.recording and not self.saving)
        d.header("Clone a voice", "Saving…" if self.saving else ("Save" if can_save else None), HOT_V_SAVE if can_save else 0)

        w = DW - 2 * MARGIN
        y = HEADER_H + 14.0

        # Mode switch: Record | From phone
        d.segmented_pill(HOT_V_MODE0, MARGIN, y, w, 62, ["Record (headset)", "From phone"], self.mode)
        y += 78.0

        if self.mode == 0:
            # Passage card (or own-words note)
            hdr_lbl = "Read aloud (10–20 s)" if self.use_passage else "Speak freely (10–20 s)"
            d.text_box(SEMI, 9.5, MARGIN, y, w - 368, 34, LEFT, DARK, hdr_lbl)
            if self.use_passage:
                d.small_button(HOT_V_NEXT_PROMPT, DW - MARGIN - 360, y - 6, 168, 46, "Next text")
            d.small_button(HOT_V_PROMPT_MODE, DW - MARGIN - 182, y - 6, 182, 46, "Own words" if self.use_passage else "Passage")
            y += 48.0

            if self.use_passage:
                box_h = 224.0
                d.round_rect(MARGIN, y, w, box_h, 14, PALE)
                d.text_wrap(SANS, 10.0, MARGIN + 16, y + 14, w - 32, 7, 28.0, LEFT, BLACK, self._current_prompt())
                y += box_h + 16.0
            else:
                box_h = 92.0
                d.round_rect(MARGIN, y, w, box_h, 14, PALE)
                d.text_wrap(SANS, 10.0, MARGIN + 16, y + 16, w - 32, 3, 28.0, LEFT, DARK,
                            "Speak naturally for 10–20 seconds (between 3 and 45 s). The Studio transcribes what you said automatically.")
                y += box_h + 16.0

            # Record / Stop / Play controls
            if self.recording:
                if self.rec_live:
                    shown_s = self.rec_mark * 5
                    status = "Recording · %ds+ (aim for 10–20 s)" % shown_s if shown_s >= 5 else "Recording · speak now (aim for 10–20 s)"
                else:
                    status = "Starting headset microphone · wait for the beep…"
                d.text_box(SEMI, 9.5, MARGIN, y, w, 28, LEFT, BLACK, status)
                y += 32.0
                stop_w = 186.0
                cols = int((w - stop_w - 16 - 28) / 12)
                gw = cols * 12 + 28
                d.round_frame(MARGIN, y, gw, 112, 22, 5, BLACK)
                d.vglyph(MARGIN + 14, y + 14, 3, cols)
                d.button(HOT_V_REC, DW - MARGIN - stop_w, y, stop_w, 112, "Stop", 1)
                y += 126.0
            elif self.audio_path:
                pw = 210.0
                d.button(HOT_V_PLAY, MARGIN, y, pw, 78, "Stop" if self.playing else "Play (%.1fs)" % self.rec_secs, 0)
                d.button(HOT_V_REC, MARGIN + pw + 16.0, y, w - pw - 16.0, 78, "Re-record", 1)
                y += 94.0
            else:
                has_mic = self.app.preview or self.app.mic() > 0
                d.button(HOT_V_REC, MARGIN, y, w, 80, "Record" if has_mic else "Record (connect headset)", 1)
                y += 96.0
        else:
            # LocalSend audio file card
            card_h = 196.0
            d.round_rect(MARGIN, y, w, card_h, 14, PALE)
            if self.audio_path:
                d.text_box(BOLD, 11.5, MARGIN + 20, y + 24, w - 40, 34, CENTRE, BLACK, self.audio_label or os.path.basename(self.audio_path))
                sz = fmt_size(os.path.getsize(self.audio_path)) if os.path.isfile(self.audio_path) else ""
                d.text_box(SANS, 9.5, MARGIN + 20, y + 62, w - 40, 28, CENTRE, GRAY, "%s · Ready to clone" % sz if sz else "Ready to clone")
                pw = 200.0
                d.button(HOT_V_PLAY, MARGIN + 20, y + 106, pw, 68, "Stop" if self.playing else "Play", 0)
                d.button(HOT_V_LOCALSEND, MARGIN + 20 + pw + 16, y + 106, w - 40 - pw - 16, 68, "Pick another", 1)
            else:
                d.text_wrap(
                    SANS, 10.5, MARGIN + 24, y + 22, w - 48, 3, 30.0, CENTRE, DARK,
                    "Send a 3–45 second voice memo or audio file (WAV, MP3, M4A) from your phone or Mac.",
                )
                d.button(HOT_V_LOCALSEND, MARGIN + 50, y + 108, w - 100, 68, "Receive via LocalSend", 1)
            y += card_h + 20.0

        # Settings rows: Name, Language, Reference words, Reduce noise
        row_h = 72.0
        rows = [
            (HOT_V_FIELD_NAME, "Voice name", self.voice_name or "Tap to name…", not bool(self.voice_name)),
            (HOT_V_FIELD_LANG, "Language", lang_label(self.language), False),
            (HOT_V_FIELD_TEXT, "Words", self._words_summary(), False),
        ]
        for hot, lbl, val, dim in rows:
            d.hline(MARGIN, DW - MARGIN, y, 1.0, LIGHT)
            d.text_box(SEMI, 10.5, MARGIN, y, 210, row_h, LEFT, BLACK, lbl)
            d.text_box(SANS, 10.0, MARGIN + 215, y, w - 250, row_h, RIGHT, GRAY if dim else DARK, self.app.fit_text(val, SANS, 10.0, w - 255))
            d.text_box(SEMI, 12.0, DW - MARGIN - 24, y, 24, row_h, RIGHT, GRAY, "›")
            d.hot_plain(hot, MARGIN, y + 2, w, row_h - 4)
            y += row_h

        # Reduce noise switch row
        d.hline(MARGIN, DW - MARGIN, y, 1.0, LIGHT)
        d.text_box(SEMI, 10.5, MARGIN, y, w - 130, row_h, LEFT, BLACK, "Reduce background noise")
        sx, sy = DW - MARGIN - 112, y + 6
        d.switch_pill(sx, sy, self.denoise)
        d.hot_shape(HOT_V_FIELD_DENOISE, sx - 8, sy - 6, 128, 72, sx, sy, 112, 60, 30)
        d.hline(MARGIN, DW - MARGIN, y + row_h, 1.0, LIGHT)

        if not self.recording:
            d.footer_note("Cloned voices work in Talk, Books, and Storytime.")

    def _start_record(self) -> None:
        if self.app.preview:
            self.app.toast("Not in a preview")
            return
        if self.app.mic() <= 0:
            self.app.toast("Connect a Bluetooth headset first")
            return
        if self.playing:
            self.app.play_stop()
            self.playing = False
        dst = os.path.join(self.app.voice_client.cache_dir, "take-%d.wav" % int(time.time()))
        self.recording = True
        self.rec_live = False
        self.rec_started = time.monotonic()
        self.rec_secs = 0.0
        self.rec_mark = 0
        self.audio_path = None
        self.app.redraw(RD_FAST)

        def on_rec(what: str, val: Any) -> None:
            if what == "rec":
                self.rec_live = True
                self.rec_started = time.monotonic()
                self.rec_mark = 0
                self.app.redraw(RD_FAST)
            elif what == "done":
                self.recording = False
                self.rec_live = False
                try:
                    self.rec_secs = float(val)
                except (TypeError, ValueError):
                    pass
                if os.path.isfile(dst) and os.path.getsize(dst) > 100:
                    self.audio_path = dst
                    self.audio_label = "Recording (%.1f s)" % self.rec_secs
                self.app.redraw(RD_FAST)
            elif what == "err":
                self.recording = False
                self.rec_live = False
                self.app.toast(str(val or "Recording failed"))
                self.app.redraw(RD_FAST)

        # Keep clean=False so raw voice timbre reaches ABVStudio (which denoises on demand)
        self.app.record(dst, on_rec, max_s=45, clean=False, wave=True)

    def _toggle_play(self) -> None:
        if not self.audio_path:
            return
        if self.playing:
            self.app.play_stop()
            self.playing = False
            self.app.redraw(RD_FAST)
            return
        self.playing = True

        def on_play(what: str, val: Any) -> None:
            if what in ("end", "err"):
                self.playing = False
                if what == "err" and val:
                    self.app.toast(str(val))
                if self.app.visible and self.app.top() is self:
                    self.app.redraw(RD_FAST)

        self.app.play(self.audio_path, on_play)
        self.app.redraw(RD_FAST)

    def _do_save(self) -> None:
        if not self.audio_path or self.saving:
            return
        name = self.voice_name.strip()
        if not name:
            from main import Field
            self.app.push(
                Field,
                "Voice name",
                "Give this voice a name before saving (e.g. Grandpa, My Voice).",
                "",
                True,
                self._name_then_save,
            )
            return
        if self.playing:
            self.app.play_stop()
            self.playing = False
        self.saving = True
        self.app.redraw(RD_FAST)

        def done(v, err) -> None:
            self.saving = False
            if v is None:
                self.app.toast(err or "Couldn't save voice")
                if self.app.top() is self:
                    self.app.redraw(RD_FAST)
                return
            self.app.toast("Cloned %s" % v["name"])
            if self.on_created:
                cb = self.on_created
                self.app.pop()
                cb(v)
            else:
                self.app.replace_top(VoiceDetailScreen, str(v["id"]))

        self.app.voice_client.create(self.audio_path, name, self._effective_text(), self.language, self.denoise, done)

    def _name_then_save(self, text: str) -> None:
        if text.strip():
            self.voice_name = text.strip()
            self._do_save()

    def event(self, e: Ev) -> None:
        if e.type == "localsend":
            data = e.data or {}
            files = data.get("files") if isinstance(data, dict) else getattr(data, "files", [])
            picked = None
            for src in files or []:
                if src and os.path.isfile(src) and is_audio_file(src):
                    dst = os.path.join(self.app.voice_client.cache_dir, "ls-%d-%s" % (int(time.time()), os.path.basename(src)))
                    try:
                        shutil.move(src, dst)
                        picked = (dst, os.path.basename(src))
                        break
                    except OSError:
                        pass
            if picked:
                self.audio_path, self.audio_label = picked
                if not self.voice_name:
                    stem = os.path.splitext(picked[1])[0].replace("_", " ").replace("-", " ").strip()
                    if stem:
                        self.voice_name = stem[:40]
                self.app.toast("Received %s" % picked[1])
            elif files:
                self.app.toast("Send a WAV, MP3, or M4A audio clip")
            self.app.redraw(RD_FAST)
            return

        if e.type != "tap" or self.saving:
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot in (HOT_V_MODE0, HOT_V_MODE0 + 1):
            nm = e.hot - HOT_V_MODE0
            if nm != self.mode and not self.recording:
                if self.playing:
                    self.app.play_stop()
                    self.playing = False
                self.mode = nm
                self.audio_path = None
                self.audio_label = ""
                self.app.redraw(RD_FAST)
        elif e.hot == HOT_V_REC:
            if self.recording:
                self.app.record_stop()
            else:
                self._start_record()
        elif e.hot == HOT_V_PLAY:
            self._toggle_play()
        elif e.hot == HOT_V_NEXT_PROMPT and not self.recording:
            self.prompt_idx = (self.prompt_idx + 1) % max(1, len(self.app.voice_client.prompts))
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_V_PROMPT_MODE and not self.recording:
            self.use_passage = not self.use_passage
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_V_LOCALSEND:
            self.app.localsend(kinds="any", max_files=1)
        elif e.hot == HOT_V_FIELD_NAME:
            from main import Field
            self.app.push(Field, "Voice name", "How this voice appears in Talk, Books and Storytime.", self.voice_name, True,
                          lambda text: setattr(self, "voice_name", text.strip()))
        elif e.hot == HOT_V_FIELD_LANG:
            from main import Pick
            choices = [(code, lang_label(code), "") for code in self.app.voice_client.languages]
            self.app.push(Pick, "Language", choices, self.language, lambda code: setattr(self, "language", code))
        elif e.hot == HOT_V_FIELD_TEXT:
            from main import Field
            self.app.push(Field, "Reference words", "Leave empty to let the Studio transcribe what was spoken.", self.custom_text, False,
                          lambda text: setattr(self, "custom_text", text.strip()))
        elif e.hot == HOT_V_FIELD_DENOISE:
            self.denoise = not self.denoise
            self.app.redraw(RD_FAST)
        elif e.hot == HOT_V_SAVE:
            self._do_save()
