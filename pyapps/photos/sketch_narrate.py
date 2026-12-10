"""
sketch_narrate.py — Spatio-temporal speech + finger-gesture correlator for Images Sketch Pad.

Correlates word-timestamped transcription (`app.transcribe(..., times=True)`) with timestamped
touch gestures (`stroke`, `point`, `region`, `undo`/`erase`) captured while narrating a sketch.

Two cooperating layers:
  1. Deterministic heuristic engine (`classify_geometry`, `cluster_gestures`, `segment_phrases`,
     `heuristic_correlate`) — fast, pure Python, works offline / as fallback if the LLM fails.
  2. Agent / LLM structured JSON decipherer (`build_llm_messages`, `resolve_narration`) — sends a
     compact chronologically interleaved speech + gesture timeline to `app.llm_turn` and strictly
     validates/anchors the returned `{intent, title, pins}` JSON.
"""
from __future__ import annotations

import json
import math
import re
from typing import Any

# ---- Spatial & geometry helpers -----------------------------------------------------------------

def quadrant_label(x: float, y: float) -> str:
    """Human-readable 3x3 spatial region name for normalized (x, y) in [0, 1]."""
    row = "upper" if y < 0.34 else ("lower" if y > 0.66 else "middle")
    col = "left" if x < 0.34 else ("right" if x > 0.66 else "center")
    if row == "middle" and col == "center":
        return "center"
    return "%s-%s" % (row, col)


def _clamp01(v: float, lo: float = 0.02, hi: float = 0.98) -> float:
    return round(max(lo, min(hi, float(v))), 4)


def _polyline_length(pts: list[list[float]]) -> float:
    total = 0.0
    for i in range(len(pts) - 1):
        total += math.hypot(pts[i + 1][0] - pts[i][0], pts[i + 1][1] - pts[i][1])
    return total


def _polyline_centroid(pts: list[list[float]]) -> tuple[float, float]:
    if not pts:
        return 0.5, 0.5
    if len(pts) == 1:
        return float(pts[0][0]), float(pts[0][1])
    w_sum = 0.0
    cx = 0.0
    cy = 0.0
    for i in range(len(pts) - 1):
        x0, y0 = float(pts[i][0]), float(pts[i][1])
        x1, y1 = float(pts[i + 1][0]), float(pts[i + 1][1])
        seg = math.hypot(x1 - x0, y1 - y0)
        if seg <= 1e-6:
            continue
        cx += (x0 + x1) * 0.5 * seg
        cy += (y0 + y1) * 0.5 * seg
        w_sum += seg
    if w_sum <= 1e-6:
        return float(pts[0][0]), float(pts[0][1])
    return cx / w_sum, cy / w_sum


def classify_geometry(kind: str, pts: list[list[float]]) -> dict[str, Any]:
    """Compute normalized bbox, centroid, start/end, scale, quadrant, and shape hint for a gesture."""
    clean = [[float(p[0]), float(p[1])] for p in (pts or []) if len(p) >= 2]
    if not clean:
        clean = [[0.5, 0.5]]
    xs = [p[0] for p in clean]
    ys = [p[1] for p in clean]
    x0, x1 = min(xs), max(xs)
    y0, y1 = min(ys), max(ys)
    bw, bh = x1 - x0, y1 - y0
    start = [round(clean[0][0], 4), round(clean[0][1], 4)]
    end = [round(clean[-1][0], 4), round(clean[-1][1], 4)]
    path_len = _polyline_length(clean)
    end_dist = math.hypot(end[0] - start[0], end[1] - start[1])

    if kind == "point" or (len(clean) == 1 and kind != "region"):
        shape = "point"
        cx, cy = start[0], start[1]
    elif kind == "region":
        shape = "region"
        cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
    else:
        if path_len < 0.025 and max(bw, bh) < 0.025:
            shape = "point"
            cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
        elif end_dist <= max(0.06, 0.28 * path_len) and max(bw, bh) >= 0.04:
            shape = "closed_loop"
            cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
        elif path_len > 1e-5 and (end_dist / path_len) >= 0.85:
            if bw >= 2.2 * max(bh, 0.01):
                shape = "horizontal_line"
            elif bh >= 2.2 * max(bw, 0.01):
                shape = "vertical_line"
            else:
                shape = "diagonal_line"
            cx, cy = _polyline_centroid(clean)
        elif path_len > 1e-5 and 0.50 <= (end_dist / path_len) < 0.85:
            shape = "arc"
            cx, cy = _polyline_centroid(clean)
        else:
            shape = "contour"
            cx, cy = _polyline_centroid(clean)

    span = max(bw, bh)
    scale = "small" if span < 0.14 else ("medium" if span < 0.42 else "large")
    return {
        "bbox": [round(x0, 4), round(y0, 4), round(x1, 4), round(y1, 4)],
        "center": [round(cx, 4), round(cy, 4)],
        "start": start,
        "end": end,
        "shape": shape,
        "scale": scale,
        "quadrant": quadrant_label(cx, cy),
    }


def _bbox_overlap(a: list[float], b: list[float], pad: float = 0.08) -> bool:
    return not (
        a[2] + pad < b[0]
        or b[2] + pad < a[0]
        or a[3] + pad < b[1]
        or b[3] + pad < a[1]
    )


def _point_to_bbox_dist(px: float, py: float, bbox: list[float]) -> float:
    dx = max(bbox[0] - px, 0.0, px - bbox[2])
    dy = max(bbox[1] - py, 0.0, py - bbox[3])
    return math.hypot(dx, dy)


def _stroke_bbox(st: dict[str, Any]) -> list[float] | None:
    pts = st.get("pts") or []
    clean = [(float(p[0]), float(p[1])) for p in pts if len(p) >= 2]
    if not clean:
        return None
    xs = [p[0] for p in clean]
    ys = [p[1] for p in clean]
    return [min(xs), min(ys), max(xs), max(ys)]


# ---- Clock calibration --------------------------------------------------------------------------

def calibrate_gestures(
    gestures: list[dict[str, Any]],
    t_rec_mono: float,
    t_stop_mono: float,
    audio_ms: int,
) -> list[dict[str, Any]]:
    """Convert monotonic wall-clock gesture times into audio-relative [t0_ms, t1_ms].

    rossini-mic drops ~0.38 s (`sco_skip_s`) of start-beep echo after printing `rec`. Comparing
    wall duration `(t_stop_mono - t_rec_mono)` against actual WAV duration `audio_ms` estimates
    that exact leading offset so gesture times line up tightly with Parakeet word timestamps.
    """
    wall_s = max(0.0, float(t_stop_mono) - float(t_rec_mono))
    wav_s = max(0.0, float(audio_ms) / 1000.0)
    if wall_s > 0.05 and wav_s > 0.05:
        skew_s = max(0.0, min(1.2, wall_s - wav_s))
    else:
        skew_s = 0.38
    audio_t0 = float(t_rec_mono) + skew_s

    out: list[dict[str, Any]] = []
    for raw in gestures or []:
        g = dict(raw)
        if "t0_ms" not in g or g.get("t0_mono") is not None:
            t0_mono = float(g.get("t0_mono", t_rec_mono))
            t1_mono = float(g.get("t1_mono", t0_mono))
            t0_ms = max(0, int(round((t0_mono - audio_t0) * 1000.0)))
            t1_ms = max(t0_ms, int(round((t1_mono - audio_t0) * 1000.0)))
            if audio_ms > 0:
                t0_ms = min(t0_ms, audio_ms + 500)
                t1_ms = min(t1_ms, audio_ms + 500)
            g["t0_ms"] = t0_ms
            g["t1_ms"] = t1_ms
        if g.get("undone_mono") is not None and "undone_ms" not in g:
            um = max(0, int(round((float(g["undone_mono"]) - audio_t0) * 1000.0)))
            g["undone_ms"] = um
        if "bbox" not in g or "center" not in g or "shape" not in g:
            geo = classify_geometry(str(g.get("kind") or "stroke"), g.get("pts") or [])
            for k, v in geo.items():
                g.setdefault(k, v)
        out.append(g)
    return out


# ---- Word-timestamp phrase segmentation ---------------------------------------------------------

_DEICTIC_RE = re.compile(
    r"\b(here|there|this|that|these|those|area|spot|corner|section|region|zone|space|part|"
    r"top|bottom|left|right|middle|center|centre|above|below|under|beside|next to|around|"
    r"connect(?:s|ed|ing)?|arc|line|beam|arrow|outline|circle|box|rectangle)\b",
    re.I,
)

_PIVOT_TWO = {
    ("over", "here"),
    ("right", "here"),
    ("down", "here"),
    ("up", "here"),
    ("over", "there"),
    ("right", "there"),
    ("down", "there"),
    ("up", "there"),
    ("and", "then"),
    ("next", "to"),
    ("on", "the"),
    ("in", "the"),
    ("at", "the"),
    ("up", "in"),
    ("down", "in"),
    ("up", "at"),
    ("down", "at"),
}

_SPATIAL_WORDS: dict[str, tuple[str, ...]] = {
    "upper": ("top", "upper", "sky", "above", "high", "up"),
    "lower": ("bottom", "lower", "ground", "foreground", "down", "floor", "below", "base"),
    "left": ("left",),
    "right": ("right",),
    "center": ("middle", "center", "centre", "central"),
}


def _norm_tok(w: str) -> str:
    return re.sub(r"[^a-z0-9']+", "", (w or "").lower())


def extract_spatial_hints(text: str) -> list[str]:
    low = (text or "").lower()
    toks = set(re.findall(r"[a-z]+", low))
    hints: list[str] = []
    for axis, words in _SPATIAL_WORDS.items():
        if any(w in toks for w in words):
            hints.append(axis)
    return hints


def _is_pivot_start(words: list[tuple[str, int, int]], idx: int) -> bool:
    if idx >= len(words):
        return False
    w0 = _norm_tok(words[idx][0])
    w1 = _norm_tok(words[idx + 1][0]) if idx + 1 < len(words) else ""
    w2 = _norm_tok(words[idx + 2][0]) if idx + 2 < len(words) else ""
    if (w0, w1) in _PIVOT_TWO:
        # "on the left/right", "in the middle/center/sky", "at the top/bottom"
        if w0 in ("on", "in", "at") and w1 == "the":
            return w2 in ("left", "right", "middle", "center", "centre", "top", "bottom", "sky", "corner", "background", "foreground")
        return True
    if w0 in ("and", "then", "also", "now") and idx + 2 < len(words):
        if (w1, w2) in _PIVOT_TWO:
            if w1 in ("on", "in", "at") and w2 == "the":
                w3 = _norm_tok(words[idx + 3][0]) if idx + 3 < len(words) else ""
                return w3 in ("left", "right", "middle", "center", "centre", "top", "bottom", "sky", "corner", "background", "foreground")
            return True
    return False


def segment_phrases(
    sentences: list[dict[str, Any]] | None,
    full_text: str = "",
    audio_ms: int = 0,
) -> list[dict[str, Any]]:
    """Split Parakeet timestamped sentences into gesture-sized spoken phrases."""
    raw_chunks: list[list[tuple[str, int, int]]] = []

    for se in sentences or []:
        ws = [
            (str(w[0]).strip(), int(w[1]), int(w[2]))
            for w in (se.get("words") or [])
            if len(w) >= 3 and str(w[0]).strip()
        ]
        if not ws:
            txt = str(se.get("text") or "").strip()
            if txt:
                st = int(se.get("start") or 0)
                en = max(st, int(se.get("end") or st))
                raw_chunks.append([(txt, st, en)])
            continue

        cur: list[tuple[str, int, int]] = []
        for i, tok in enumerate(ws):
            if cur:
                gap = tok[1] - cur[-1][2]
                cur_txt = " ".join(x[0] for x in cur)
                # Split on substantial silence OR a spatial/deictic transition after a clause.
                if gap >= 550 and len(cur) >= 2:
                    raw_chunks.append(cur)
                    cur = []
                elif _is_pivot_start(ws, i) and (gap >= 220 or (len(cur) >= 4 and _DEICTIC_RE.search(cur_txt))):
                    raw_chunks.append(cur)
                    cur = []
            cur.append(tok)
        if cur:
            raw_chunks.append(cur)

    # Fallback when word timestamps are unavailable (plain text only): distribute proportionally.
    if not raw_chunks and (full_text or "").strip():
        parts = [p.strip() for p in re.split(r"(?<=[.!?])\s+", full_text.strip()) if p.strip()]
        if not parts:
            parts = [full_text.strip()]
        total_chars = max(1, sum(len(p) for p in parts))
        span_ms = audio_ms if audio_ms > 0 else max(2000, total_chars * 65)
        cursor = 0
        for p in parts:
            dur = max(400, int(round(span_ms * len(p) / total_chars)))
            raw_chunks.append([(p, cursor, cursor + dur)])
            cursor += dur

    # Merge tiny 1-word orphan chunks back into a neighbor unless isolated by a long pause.
    merged: list[list[tuple[str, int, int]]] = []
    for ch in raw_chunks:
        if len(ch) == 1 and len(ch[0][0].split()) == 1 and merged:
            gap = ch[0][1] - merged[-1][-1][2]
            if gap < 900:
                merged[-1].extend(ch)
                continue
        merged.append(ch)

    phrases: list[dict[str, Any]] = []
    for idx, ch in enumerate(merged, 1):
        txt = " ".join(w[0] for w in ch).strip()
        if not txt:
            continue
        phrases.append({
            "index": idx,
            "start_ms": int(ch[0][1]),
            "end_ms": max(int(ch[0][1]), int(ch[-1][2])),
            "text": txt,
            "has_deictic": bool(_DEICTIC_RE.search(txt)),
            "spatial_hints": extract_spatial_hints(txt),
        })
    return phrases


# ---- Gesture clustering into logical Gesture Acts -----------------------------------------------

def _has_long_pause_between(phrases: list[dict[str, Any]], t_a: int, t_b: int, min_gap: int = 1200) -> bool:
    for i in range(len(phrases) - 1):
        p0_end = phrases[i]["end_ms"]
        p1_start = phrases[i + 1]["start_ms"]
        if p1_start - p0_end >= min_gap and p0_end >= t_a - 200 and p1_start <= t_b + 200:
            return True
    return False


def cluster_gestures(
    gestures: list[dict[str, Any]],
    phrases: list[dict[str, Any]] | None = None,
    existing_strokes: list[dict[str, Any]] | None = None,
    existing_pins: list[dict[str, Any]] | None = None,
) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """Group temporally and spatially coherent strokes into Gesture Acts, separating undone events."""
    phrases = phrases or []
    active: list[dict[str, Any]] = []
    undone: list[dict[str, Any]] = []
    for g in gestures or []:
        if g.get("active", True):
            active.append(g)
        else:
            undone.append(g)
    active.sort(key=lambda x: (int(x.get("t0_ms", 0)), int(x.get("t1_ms", 0))))

    pre_bboxes: list[tuple[str, list[float], str]] = []
    for idx, st in enumerate(existing_strokes or [], 1):
        if st.get("erase"):
            continue
        bb = _stroke_bbox(st)
        if bb:
            cx, cy = (bb[0] + bb[2]) * 0.5, (bb[1] + bb[3]) * 0.5
            pre_bboxes.append(("prior_stroke_%d" % idx, bb, quadrant_label(cx, cy)))

    groups: list[list[dict[str, Any]]] = []
    for g in active:
        if not groups:
            groups.append([g])
            continue
        prev_grp = groups[-1]
        prev_last = prev_grp[-1]
        gap = int(g.get("t0_ms", 0)) - int(prev_last.get("t1_ms", 0))
        g_kind = str(g.get("kind") or "stroke")
        p_kind = str(prev_last.get("kind") or "stroke")

        # Merge accidental double-taps on the exact same spot.
        if g_kind == "point" and p_kind == "point":
            dist = math.hypot(g["center"][0] - prev_last["center"][0], g["center"][1] - prev_last["center"][1])
            if gap <= 900 and dist <= 0.05:
                prev_grp.append(g)
                continue
            groups.append([g])
            continue

        # Merge consecutive strokes belonging to the same drawn object.
        if g_kind == "stroke" and p_kind == "stroke":
            grp_bb = [
                min(x["bbox"][0] for x in prev_grp),
                min(x["bbox"][1] for x in prev_grp),
                max(x["bbox"][2] for x in prev_grp),
                max(x["bbox"][3] for x in prev_grp),
            ]
            grp_c = [(grp_bb[0] + grp_bb[2]) * 0.5, (grp_bb[1] + grp_bb[3]) * 0.5]
            cdist = math.hypot(g["center"][0] - grp_c[0], g["center"][1] - grp_c[1])
            if (
                gap <= 1600
                and (_bbox_overlap(grp_bb, g["bbox"], pad=0.08) or cdist <= 0.16)
                and not _has_long_pause_between(phrases, int(prev_last.get("t1_ms", 0)), int(g.get("t0_ms", 0)))
            ):
                prev_grp.append(g)
                continue

        groups.append([g])

    acts: list[dict[str, Any]] = []
    for idx, grp in enumerate(groups, 1):
        kind = str(grp[0].get("kind") or "stroke")
        t0 = min(int(x.get("t0_ms", 0)) for x in grp)
        t1 = max(int(x.get("t1_ms", 0)) for x in grp)
        x0 = min(float(x["bbox"][0]) for x in grp)
        y0 = min(float(x["bbox"][1]) for x in grp)
        x1 = max(float(x["bbox"][2]) for x in grp)
        y1 = max(float(x["bbox"][3]) for x in grp)
        if len(grp) == 1:
            cx, cy = float(grp[0]["center"][0]), float(grp[0]["center"][1])
            shape = str(grp[0].get("shape") or kind)
        else:
            cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
            shape = "multi_stroke_shape" if kind == "stroke" else kind
        span = max(x1 - x0, y1 - y0)
        scale = "small" if span < 0.14 else ("medium" if span < 0.42 else "large")
        act: dict[str, Any] = {
            "id": "G%d" % idx,
            "kind": kind,
            "t0_ms": t0,
            "t1_ms": t1,
            "bbox": [round(x0, 4), round(y0, 4), round(x1, 4), round(y1, 4)],
            "center": [round(cx, 4), round(cy, 4)],
            "start": list(grp[0].get("start") or [round(cx, 4), round(cy, 4)]),
            "end": list(grp[-1].get("end") or [round(cx, 4), round(cy, 4)]),
            "shape": shape,
            "scale": scale,
            "quadrant": quadrant_label(cx, cy),
            "stroke_count": len(grp),
            "gesture_ids": [str(x.get("id") or "") for x in grp if x.get("id")],
            "stroke_ids": [str(x.get("stroke_id") or "") for x in grp if x.get("stroke_id")],
            "near_existing_stroke": "",
            "near_existing_pin": "",
        }
        # Note when a point/region lands on top of a stroke or pin drawn before recording started.
        if kind in ("point", "region"):
            best_s, best_sd = "", 0.08
            for sname, sbb, squad in pre_bboxes:
                d = _point_to_bbox_dist(cx, cy, sbb)
                if d < best_sd:
                    best_sd = d
                    best_s = "%s (%s)" % (sname, squad)
            act["near_existing_stroke"] = best_s
            best_p, best_pd = "", 0.09
            for ep in existing_pins or []:
                d = math.hypot(cx - float(ep.get("x", 0.5)), cy - float(ep.get("y", 0.5)))
                if d < best_pd and ep.get("label"):
                    best_pd = d
                    best_p = str(ep["label"])
            act["near_existing_pin"] = best_p
        acts.append(act)

    return acts, undone


# ---- Starred asset matching & label cleanup -----------------------------------------------------

def match_ref(text: str, refs: list[dict[str, Any]] | None) -> dict[str, Any] | None:
    """Match a spoken phrase or label to an attached starred asset by name (case-insensitive)."""
    if not text or not refs:
        return None
    low = text.lower()
    words = set(re.findall(r"[a-z0-9]+", low))
    best = None
    best_len = 0
    for r in refs:
        tid = str(r.get("take_id") or "").strip()
        title = str(r.get("title") or "").strip()
        if not tid or not title:
            continue
        t_low = title.lower()
        # Full title substring match first.
        if len(t_low) >= 3 and re.search(r"\b" + re.escape(t_low) + r"\b", low):
            if len(t_low) > best_len:
                best, best_len = r, len(t_low)
                continue
        # First distinctive word (e.g. "Mara" for "Mara Turnaround") if >= 3 chars.
        toks = [t for t in re.findall(r"[a-z0-9]+", t_low) if len(t) >= 3 and t not in ("the", "asset", "photo", "image", "sheet", "scene", "prop")]
        if toks and toks[0] in words and len(toks[0]) > best_len:
            best, best_len = r, len(toks[0])
    return best


_LEAD_STAGE_RES = [
    re.compile(r"^(?:okay|ok|alright|so|um|uh|well|now|and|then|also|like|just)\b[\s,]*", re.I),
    re.compile(
        r"^(?:(?:up|down|over|right)\s+)?"
        r"(?:(?:in|on|at|to|near|by)\s+the\s+"
        r"(?:upper|lower|middle|top|bottom|left|right|center|centre|sky|corner|foreground|background|distance|horizon|side|area)"
        r"(?:\s+(?:left|right|corner|area|side|part|section|edge))?)\b[\s,]*",
        re.I,
    ),
    re.compile(r"^(?:(?:over|right|up|down)\s+)?(?:here|there)\b[\s,]*", re.I),
    re.compile(
        r"^(?:we\s+(?:have|can\s+(?:put|add|place|draw|have))|there(?:'s|\s+is|\s+are)|"
        r"i(?:'m|\s+am)\s+(?:drawing|putting|placing|sketching|adding)|"
        r"let(?:'s|\s+us)\s+(?:put|add|place|draw|make|have)|"
        r"(?:this|that)\s+(?:is|will\s+be|should\s+be)|(?:this|that)'s|here(?:'s|\s+is)|"
        r"(?:(?:this|that|it)\s+)?(?:connects?|leads?|points?|goes?|shines?)\s+(?:to|toward|towards|into|out\s+to)|"
        r"put|add|place|draw|make|have|is|are|be|becomes?)\b[\s,]*",
        re.I,
    ),
    re.compile(r"^(?:a|an|the|some|very)\b[\s,]*", re.I),
]

_TRAIL_STRIP_RE = re.compile(
    r"[\s,]*(?:(?:right\s+)?(?:over\s+)?(?:here|there)|(?:on|to)\s+the\s+(?:left|right)|"
    r"in\s+the\s+(?:middle|center|sky|corner)|at\s+the\s+(?:top|bottom))[\s.!?]*$",
    re.I,
)

_GLOBAL_FRAME_RE = re.compile(
    r"\b(?:i\s+want|overall|whole\s+(?:scene|image|picture)|oil\s+painting|watercolor|photorealistic|"
    r"cinematic|lighting|mood|atmosphere|color\s+palette|style)\b",
    re.I,
)


def extract_pin_label(phrase_text: str, ref: dict[str, Any] | None = None) -> str:
    """Distill a spoken phrase into a crisp 1-4 word diagram pin label."""
    if ref and ref.get("title"):
        return str(ref["title"]).strip()[:40]
    s = (phrase_text or "").strip()
    for _ in range(10):
        prev = s
        for rx in _LEAD_STAGE_RES:
            s = rx.sub("", s)
        if s == prev:
            break
    s = _TRAIL_STRIP_RE.sub("", s)
    words = [w.strip(".,!?;:\"'()") for w in s.split()]
    words = [w for w in words if w]
    if len(words) > 2:
        cut_words = {
            "with", "that", "which", "who", "where", "looking", "shining", "peeking",
            "sloping", "coming", "going", "into", "onto", "from", "across", "behind", "through",
        }
        for i in range(2, min(len(words), 6)):
            if words[i].lower() in cut_words:
                words = words[:i]
                break
    label = " ".join(words[:4]).strip(" .,!?;:")
    if not label:
        fallback_words = [w.strip(".,!?;:\"'()") for w in (phrase_text or "").split() if len(w.strip(".,!?;:\"'()")) > 2]
        label = " ".join(fallback_words[:3])
    return label[:40]


def _merge_pins(existing: list[dict[str, Any]], added: list[dict[str, Any]], dedup_dist: float = 0.055) -> list[dict[str, Any]]:
    """Combine existing pins with newly extracted pins, updating near-duplicates cleanly."""
    out = [
        {
            "x": _clamp01(p.get("x", 0.5)),
            "y": _clamp01(p.get("y", 0.5)),
            "label": str(p.get("label") or "").strip()[:40],
            "take_id": str(p.get("take_id") or "").strip(),
        }
        for p in (existing or [])
        if isinstance(p, dict) and str(p.get("label") or "").strip()
    ]
    for np in added or []:
        lab = str(np.get("label") or "").strip()[:40]
        if not lab:
            continue
        nx = _clamp01(np.get("x", 0.5))
        ny = _clamp01(np.get("y", 0.5))
        tid = str(np.get("take_id") or "").strip()
        replaced = False
        for cur in out:
            if math.hypot(cur["x"] - nx, cur["y"] - ny) < dedup_dist:
                cur["label"] = lab
                if tid:
                    cur["take_id"] = tid
                replaced = True
                break
        if not replaced:
            out.append({"x": nx, "y": ny, "label": lab, "take_id": tid})
    return out[:24]


# ---- Layer A: Deterministic Spatio-Temporal Heuristic -------------------------------------------

def _spatial_affinity(hints: list[str], act: dict[str, Any]) -> float:
    if not hints:
        return 0.0
    cx, cy = float(act["center"][0]), float(act["center"][1])
    score = 0.0
    for h in hints:
        if h == "upper":
            score += 0.30 if cy < 0.42 else (-0.25 if cy > 0.65 else 0.0)
        elif h == "lower":
            score += 0.30 if cy > 0.58 else (-0.25 if cy < 0.35 else 0.0)
        elif h == "left":
            score += 0.30 if cx < 0.45 else (-0.25 if cx > 0.65 else 0.0)
        elif h == "right":
            score += 0.30 if cx > 0.55 else (-0.25 if cx < 0.35 else 0.0)
        elif h == "center":
            score += 0.25 if (0.28 <= cx <= 0.72 and 0.28 <= cy <= 0.72) else -0.10
    return max(-0.35, min(0.45, score))


def _temporal_affinity(phrase: dict[str, Any], act: dict[str, Any]) -> tuple[float, bool]:
    ps, pe = int(phrase["start_ms"]), int(phrase["end_ms"])
    gs, ge = int(act["t0_ms"]), int(act["t1_ms"])
    # Overlap between speech phrase and gesture interval.
    ov = min(pe, ge) - max(ps, gs)
    if ov > 0:
        denom = max(300.0, float(min(max(300, pe - ps), max(300, ge - gs))))
        return 0.70 + 0.30 * min(1.0, ov / denom), True
    # Asymmetric proximity: speech often leads touch by up to ~1.5 s or trails by up to ~2.4 s,
    # while non-deictic global framing sentences need much closer proximity to attach.
    has_cue = bool(phrase.get("has_deictic") or phrase.get("spatial_hints"))
    lead_lim = 1500 if has_cue else 450
    trail_lim = 2400 if has_cue else 900
    if pe <= gs:
        gap = gs - pe
        if gap > lead_lim:
            return 0.0, False
        return 0.68 * (1.0 - gap / float(lead_lim)), False
    gap = ps - ge
    if gap > trail_lim:
        return 0.0, False
    return 0.65 * (1.0 - gap / float(trail_lim)), False


def heuristic_correlate(
    acts: list[dict[str, Any]],
    phrases: list[dict[str, Any]],
    refs: list[dict[str, Any]] | None = None,
    existing_pins: list[dict[str, Any]] | None = None,
    existing_intent: str = "",
    full_text: str = "",
) -> dict[str, Any]:
    """Deterministic spatio-temporal correlation returning {intent, title, pins, pairings, source}."""
    refs = refs or []
    act_phrases: dict[str, list[tuple[dict[str, Any], bool, float]]] = {a["id"]: [] for a in acts}
    global_phrases: list[dict[str, Any]] = []

    for ph in phrases:
        best_act = None
        best_score = 0.0
        best_ov = False
        is_global_style = bool(_GLOBAL_FRAME_RE.search(ph.get("text") or ""))
        for a in acts:
            t_sc, overlapped = _temporal_affinity(ph, a)
            if t_sc <= 0.0:
                continue
            s_sc = _spatial_affinity(ph.get("spatial_hints") or [], a)
            d_sc = 0.12 if ph.get("has_deictic") else 0.0
            g_pen = -0.35 if (is_global_style and not overlapped and not ph.get("has_deictic")) else 0.0
            tot = t_sc + s_sc + d_sc + g_pen
            if tot > best_score:
                best_score = tot
                best_act = a
                best_ov = overlapped
        if best_act is not None and best_score >= 0.30:
            act_phrases[best_act["id"]].append((ph, best_ov, best_score))
        else:
            global_phrases.append(ph)

    # If an act already has directly overlapping or deictic phrases, push weak non-deictic outsiders back to global.
    for aid, items in act_phrases.items():
        if any(ov or p.get("has_deictic") for p, ov, _ in items):
            kept = []
            for item in items:
                p, ov, _ = item
                if not ov and not p.get("has_deictic") and not p.get("spatial_hints"):
                    global_phrases.append(p)
                else:
                    kept.append(item)
            act_phrases[aid] = kept
    global_phrases.sort(key=lambda p: int(p.get("start_ms", 0)))

    new_pins: list[dict[str, Any]] = []
    pairings: list[dict[str, Any]] = []
    spatial_sentences: list[str] = []

    for a in acts:
        matched_items = act_phrases.get(a["id"]) or []
        if not matched_items:
            continue
        matched = [p for p, _, _ in matched_items]
        combined = " ".join(p["text"] for p in matched).strip()
        ref = match_ref(combined, refs)
        label = extract_pin_label(combined, ref)
        if not label:
            continue
        pin = {
            "x": _clamp01(a["center"][0]),
            "y": _clamp01(a["center"][1]),
            "label": label,
            "take_id": str(ref["take_id"]) if ref else "",
        }
        new_pins.append(pin)
        pairings.append({"gesture_id": a["id"], "label": label, "phrase": combined, "quadrant": a["quadrant"]})
        spatial_sentences.append("%s (%s)" % (combined.rstrip("."), a["quadrant"]))

    merged_pins = _merge_pins(existing_pins or [], new_pins)

    intent_parts: list[str] = []
    if (existing_intent or "").strip():
        intent_parts.append(existing_intent.strip())
    if global_phrases:
        intent_parts.append(" ".join(p["text"] for p in global_phrases).strip())
    if spatial_sentences:
        intent_parts.append(". ".join(spatial_sentences) + ".")
    intent = " ".join(p for p in intent_parts if p).strip()
    if not intent:
        intent = (full_text or "").strip()

    pin_labels = [p["label"] for p in new_pins if p.get("label")][:3]
    if pin_labels:
        title = ", ".join(pin_labels)[:48]
    else:
        title = " ".join(intent.split()[:5]).strip(" .,!?;:")[:48]

    return {
        "intent": intent,
        "title": title,
        "pins": merged_pins,
        "pairings": pairings,
        "source": "heuristic",
        "matched_count": len(new_pins),
    }


# ---- Layer B: Agent / LLM Chronological Timeline & Structured JSON Deciphering ------------------

def _fmt_sec(ms: int) -> str:
    return "%.1fs" % (max(0, int(ms)) / 1000.0)


def build_timeline_text(
    acts: list[dict[str, Any]],
    undone_events: list[dict[str, Any]],
    phrases: list[dict[str, Any]],
) -> str:
    """Format a compact chronologically interleaved timeline of speech and finger gestures."""
    events: list[tuple[int, int, str]] = []
    for p in phrases:
        line = '[%s-%s] SPEECH: "%s"' % (_fmt_sec(p["start_ms"]), _fmt_sec(p["end_ms"]), p["text"])
        events.append((int(p["start_ms"]), 0, line))
    for a in acts:
        desc = "%s, %s, %s, %s" % (a["kind"], a["shape"], a["scale"], a["quadrant"])
        coords = "center=[%.2f,%.2f]" % (a["center"][0], a["center"][1])
        if a["kind"] != "point":
            bb = a["bbox"]
            coords += " bbox=[%.2f,%.2f..%.2f,%.2f]" % (bb[0], bb[1], bb[2], bb[3])
        if a["shape"] in ("arc", "horizontal_line", "vertical_line", "diagonal_line"):
            coords += " from=[%.2f,%.2f]->to=[%.2f,%.2f]" % (
                a["start"][0], a["start"][1], a["end"][0], a["end"][1]
            )
        extra = ""
        if a.get("near_existing_stroke"):
            extra += " near=%s" % a["near_existing_stroke"]
        if a.get("near_existing_pin"):
            extra += ' on_existing_pin="%s"' % a["near_existing_pin"]
        line = "[%s-%s] GESTURE %s (%s; %s%s)" % (
            _fmt_sec(a["t0_ms"]), _fmt_sec(a["t1_ms"]), a["id"], desc, coords, extra
        )
        events.append((int(a["t0_ms"]), 1, line))
    for u in undone_events or []:
        t_u = int(u.get("undone_ms", u.get("t1_ms", 0)))
        q = u.get("quadrant") or quadrant_label(
            float((u.get("center") or [0.5, 0.5])[0]),
            float((u.get("center") or [0.5, 0.5])[1]),
        )
        line = "[%s] UNDO (user erased/undid earlier %s in %s drawn at %s)" % (
            _fmt_sec(t_u), u.get("kind") or "stroke", q, _fmt_sec(int(u.get("t0_ms", 0)))
        )
        events.append((t_u, 2, line))
    events.sort(key=lambda item: (item[0], item[1]))
    return "\n".join(item[2] for item in events)


def build_llm_messages(
    acts: list[dict[str, Any]],
    undone_events: list[dict[str, Any]],
    phrases: list[dict[str, Any]],
    full_text: str,
    width: int,
    height: int,
    refs: list[dict[str, Any]] | None = None,
    existing_pins: list[dict[str, Any]] | None = None,
    existing_intent: str = "",
) -> tuple[str, str]:
    """Build (system_prompt, user_prompt) for fast structured JSON sketch-narration deciphering."""
    system = (
        "You decipher spoken sketch narrations for an AI image generator. "
        "The user spoke aloud while drawing outlines, circling regions, and pointing at spots on a canvas "
        "(normalized coordinates: x=0 left to 1 right, y=0 top to 1 bottom).\n"
        "Correlate speech timestamps with gesture timestamps, remembering that speech naturally leads or "
        "trails finger touch by 0.5 to 2.0 seconds, and honor spatial words like 'left', 'upper right', "
        "'connecting to that', and self-corrections around UNDO events.\n"
        "Return ONLY valid JSON with no markdown or commentary, matching:\n"
        '{"title": "2-5 word title", '
        '"intent": "Cohesive scene composition prompt capturing overall mood, style, lighting, every subject, '
        'and spatial relationships described by the user.", '
        '"pins": [{"gesture_id": "G1", "x": 0.25, "y": 0.45, "label": "1-4 word concise label", "take_id": ""}]}\n'
        "Rules:\n"
        "- Place at most one concise pin (1-4 words) per distinct spatial subject or gesture; never pin purely global mood/style remarks.\n"
        "- Do NOT invent subjects or styles the user never mentioned.\n"
        "- Ignore strokes/phrases the user undid or retracted.\n"
        "- Set take_id ONLY to an exact ID from ATTACHED_ASSETS when the user refers to that asset; otherwise \"\".\n"
        "- If EXISTING_PROMPT is non-empty, merge and enrich it with the narration instead of losing it."
    )

    parts = ["CANVAS: %dx%d" % (int(width or 768), int(height or 1024))]
    if (existing_intent or "").strip():
        parts.append("EXISTING_PROMPT: " + existing_intent.strip())
    if existing_pins:
        ep_lines = [
            '- [%.2f, %.2f] "%s"%s' % (
                float(p.get("x", 0.5)),
                float(p.get("y", 0.5)),
                str(p.get("label") or "").strip(),
                " (take_id=%s)" % p["take_id"] if p.get("take_id") else "",
            )
            for p in existing_pins
            if p.get("label")
        ]
        if ep_lines:
            parts.append("EXISTING_PINS:\n" + "\n".join(ep_lines))
    if refs:
        r_lines = [
            '- take_id="%s" title="%s" kind="%s"%s' % (
                str(r.get("take_id") or ""),
                str(r.get("title") or "Asset"),
                str(r.get("kind") or "reference"),
                (' note="%s"' % r["note"]) if r.get("note") else "",
            )
            for r in refs
            if r.get("take_id")
        ]
        if r_lines:
            parts.append("ATTACHED_ASSETS:\n" + "\n".join(r_lines))

    tl = build_timeline_text(acts, undone_events, phrases)
    if tl:
        parts.append("TIMELINE:\n" + tl)
    if (full_text or "").strip():
        parts.append("FULL_TRANSCRIPT:\n" + full_text.strip())
    return system, "\n\n".join(parts)


def _extract_json_obj(raw: str) -> dict[str, Any] | None:
    s = (raw or "").strip()
    if not s:
        return None
    # Strip markdown code fences if present.
    s = re.sub(r"^```(?:json)?\s*", "", s, flags=re.I)
    s = re.sub(r"\s*```$", "", s)
    try:
        obj = json.loads(s)
        return obj if isinstance(obj, dict) else None
    except ValueError:
        pass
    i = s.find("{")
    j = s.rfind("}")
    if i >= 0 and j > i:
        try:
            obj = json.loads(s[i : j + 1])
            return obj if isinstance(obj, dict) else None
        except ValueError:
            return None
    return None


def resolve_narration(
    llm_raw: str | None,
    acts: list[dict[str, Any]],
    phrases: list[dict[str, Any]],
    refs: list[dict[str, Any]] | None = None,
    existing_pins: list[dict[str, Any]] | None = None,
    existing_intent: str = "",
    full_text: str = "",
) -> dict[str, Any]:
    """Validate and anchor the LLM JSON reply, falling back seamlessly to `heuristic_correlate`."""
    refs = refs or []
    fallback = heuristic_correlate(acts, phrases, refs, existing_pins, existing_intent, full_text)
    parsed = _extract_json_obj(llm_raw or "")
    if not parsed:
        return fallback

    valid_tids = {str(r.get("take_id") or "").strip(): r for r in refs if r.get("take_id")}
    acts_by_id = {str(a.get("id") or ""): a for a in acts}

    raw_intent = str(parsed.get("intent") or "").strip()
    raw_title = str(parsed.get("title") or "").strip()[:48]
    raw_pins = parsed.get("pins") if isinstance(parsed.get("pins"), list) else []

    validated_pins: list[dict[str, Any]] = []
    for item in raw_pins[:24]:
        if not isinstance(item, dict):
            continue
        label = str(item.get("label") or "").strip()[:40]
        if not label:
            continue
        gid = str(item.get("gesture_id") or "").strip()
        act = acts_by_id.get(gid)
        try:
            px = float(item.get("x")) if item.get("x") is not None else (act["center"][0] if act else 0.5)
            py = float(item.get("y")) if item.get("y") is not None else (act["center"][1] if act else 0.5)
        except (TypeError, ValueError):
            px, py = (act["center"][0], act["center"][1]) if act else (0.5, 0.5)
        if px > 1.0 or py > 1.0:
            px, py = px / 1000.0, py / 1000.0
        # Anchor coordinates back onto the matched gesture if the LLM drifted far off its bbox.
        if act is not None and _point_to_bbox_dist(px, py, act["bbox"]) > 0.18:
            px, py = float(act["center"][0]), float(act["center"][1])

        tid = str(item.get("take_id") or "").strip()
        if tid not in valid_tids:
            tid = ""
        if not tid:
            matched_ref = match_ref(label, refs)
            if matched_ref:
                tid = str(matched_ref["take_id"])

        validated_pins.append({
            "x": _clamp01(px),
            "y": _clamp01(py),
            "label": label,
            "take_id": tid,
        })

    if not raw_intent and not validated_pins:
        return fallback

    merged_pins = _merge_pins(existing_pins or [], validated_pins)
    return {
        "intent": raw_intent or fallback["intent"],
        "title": raw_title or fallback["title"],
        "pins": merged_pins,
        "source": "llm",
        "matched_count": len(validated_pins),
    }
