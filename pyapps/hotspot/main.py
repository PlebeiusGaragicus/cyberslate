"""
pyapps/hotspot — Hotspot Hunt: finds the direction to nearby Wi-Fi base stations by body-shadowing
during a timed spin, using cyberslate-netd via app.wifi_scan() and app.wifi_heard().
Replaces src/apps/app_hotspot.c and fixes the landscape spin status bar layout (all on screen within 1024×758).
"""
from __future__ import annotations

import math
import os
import time
from typing import Any

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, HOT_BACK,
    RD_FAST, RD_FULL, RD_FLASH, RD_QUIET,
)

SPIN_S = 24.0
TURNS = 2
COUNT_MS = 3000.0
NSEC = 16
MAXB = 24
MAXU = 4
MAXS = 4000
SCAN_GAP = 350.0
WEAK_DBM = -82

S_WAIT, S_FIND, S_READY, S_COUNT, S_SPIN, S_RESULT = range(6)
HOT_GO, HOT_FIND, HOT_AGAIN = 1, 2, 3

# Landscape-fitted geometry (1024 × 758): compass dial cleanly above the spin status bar
DIAL_CX = DW / 2.0
DIAL_CY = 358.0
DIAL_R = 178.0
STAT_Y = DIAL_CY + DIAL_R + 24.0   # 560..735, completely inside DH=758


def _key_of(mac: str) -> str:
    return "%s:%s" % (mac[3:14], mac[15])


def _heading_at(ms: float) -> float:
    return (360.0 * ms / (SPIN_S * 1000.0)) % 360.0


def _hour_of(ang: float) -> int:
    h = int(round(ang / 30.0)) % 12
    return h if h else 12


def _arrow(d: Draw, cx: float, cy: float, length: float, deg: float, t: float, g: int) -> None:
    a = deg * math.pi / 180.0
    ux, uy = math.sin(a), -math.cos(a)
    nx, ny = -uy, ux
    hl, hw = t * 4.2, t * 2.6
    tx, ty = cx + ux * length, cy + uy * length
    bx, by = tx - ux * hl, ty - uy * hl
    d.line(cx - ux * length * 0.28, cy - uy * length * 0.28, bx, by, t, g)
    d.polygon([tx, ty, bx + nx * hw, by + ny * hw, bx - nx * hw, by - ny * hw], g)


class HotspotScreen(Screen):
    name = "hotspot"

    def __init__(self, app: App):
        super().__init__(app)
        self.st = S_WAIT
        self.msg = "Looking for base stations\u2026"
        self.conn_ssid = ""
        self.units: list[dict[str, Any]] = []
        self.bss: list[dict[str, Any]] = []
        self.freqs: list[int] = []
        self.samp: list[tuple[float, int, int]] = []
        self.t_enter = 0.0
        self.t0 = 0.0
        self.scan_sent = 0.0
        self.last_count = -1
        self.scans_ok = 0
        self.scans_busy = 0
        self.lg = None
        self._tick_gen = 0

    def _now_ms(self) -> float:
        return time.monotonic() * 1000.0

    def _spin_ms(self) -> float:
        return self._now_ms() - self.t0 - COUNT_MS

    def _freq_csv(self) -> str:
        return ",".join(str(f) for f in self.freqs)

    def _scan(self, freqs: str = "") -> bool:
        r = self.app.wifi_scan(freqs)
        if r == 0:
            self.scans_ok += 1
        elif r == 1:
            self.scans_busy += 1
        return r == 0

    def _find_units(self) -> None:
        self.units, self.bss, self.freqs = [], [], []
        self.conn_ssid, heard = self.app.wifi_heard()
        seen = []
        for h in heard:
            mac = h.get("bssid", "")
            if len(mac) != 17 or int(h.get("age", 999)) > 20:
                continue
            seen.append({
                "mac": mac, "ssid": h.get("ssid", ""), "freq": int(h.get("freq", 0)),
                "level": int(h.get("level", -127)), "key": _key_of(mac),
            })
        for p in (0, 1):
            if self.units:
                break
            cap = 3 if p else MAXU
            while len(self.units) < cap:
                bi = None
                taken = {u["key"] for u in self.units}
                for e in seen:
                    if p == 0 and (not self.conn_ssid or e["ssid"] != self.conn_ssid):
                        continue
                    if e["key"] in taken:
                        continue
                    if bi is None or e["level"] > bi["level"]:
                        bi = e
                if bi is None:
                    break
                self.units.append({
                    "key": bi["key"], "ssid": bi["ssid"] or "(hidden)", "level": bi["level"],
                    "nradio": 0, "nread": 0, "best_h": 12, "verdict": 0, "h1": 0, "h2": 0,
                    "rose": [0.0] * NSEC, "ang": 0.0, "spread": 0.0, "sp24": -1.0, "sp5": -1.0, "turns_apart": 0.0,
                })
        for e in seen:
            if len(self.bss) >= MAXB:
                break
            for ui, u in enumerate(self.units):
                if u["key"] == e["key"]:
                    self.bss.append({
                        "mac": e["mac"], "ssid": e["ssid"], "tsf": "",
                        "freq": e["freq"], "unit": ui, "level": e["level"], "live": e["level"],
                    })
                    u["nradio"] += 1
                    if e["freq"] not in self.freqs and len(self.freqs) < 6:
                        self.freqs.append(e["freq"])
        self.app.logm('hotspot: %d units, %d radios, %d channels (connected to "%s")' %
                      (len(self.units), len(self.bss), len(self.freqs), self.conn_ssid))

    def _read_bss(self, t_mid: float) -> None:
        if not self.bss:
            return
        _, heard = self.app.wifi_heard([b["mac"] for b in self.bss])
        by_mac = {h["bssid"]: h for h in heard if h.get("bssid")}
        for i, b in enumerate(self.bss):
            h = by_mac.get(b["mac"])
            if not h:
                continue
            tsf = h.get("tsf", "")
            if not tsf or tsf == b["tsf"]:
                continue
            b["tsf"] = tsf
            level = int(h.get("level", b["live"]))
            b["live"] = level
            if self.st != S_SPIN or t_mid < 0 or len(self.samp) >= MAXS:
                continue
            self.samp.append((t_mid, i, level))
            if self.lg:
                self.lg.write("%.0f\t%.1f\t%s\t%d\t%d\n" % (t_mid, _heading_at(t_mid), b["mac"], b["freq"], level))

    def _rose_of(self, ui: int, band: int, turn: int, rmean: list[float], weak_cut: float) -> tuple[int, list[float]]:
        acc = [0.0] * NSEC
        cnt = [0] * NSEC
        total = 0
        for i, b in enumerate(self.bss):
            if b["unit"] != ui or (band == 1 and b["freq"] >= 3000) or (band == 2 and b["freq"] < 3000):
                continue
            if rmean[i] < weak_cut:
                continue
            s_acc = [0.0] * NSEC
            s_n = [0] * NSEC
            for t_ms, bi, lvl in self.samp:
                if bi != i or (turn >= 0 and int(t_ms / (SPIN_S * 1000.0)) != turn):
                    continue
                sec = int(math.floor((_heading_at(t_ms) + 180.0 / NSEC) / (360.0 / NSEC))) % NSEC
                s_acc[sec] += lvl
                s_n[sec] += 1
                total += 1
            filled = [k for k in range(NSEC) if s_n[k]]
            if len(filled) < NSEC // 2:
                continue
            mean = sum(s_acc[k] / s_n[k] for k in filled) / len(filled)
            for k in filled:
                acc[k] += s_acc[k] / s_n[k] - mean
                cnt[k] += 1
        if not any(cnt):
            return 0, [0.0] * NSEC
        v = [0.0] * NSEC
        for k in range(NSEC):
            if cnt[k]:
                v[k] = acc[k] / cnt[k]
                continue
            a, b_ = 1, 1
            while not cnt[(k - a) % NSEC]: a += 1
            while not cnt[(k + b_) % NSEC]: b_ += 1
            ka, kb = (k - a) % NSEC, (k + b_) % NSEC
            v[k] = (acc[ka] / cnt[ka] * b_ + acc[kb] / cnt[kb] * a) / (a + b_)
        rose = [(v[(k - 1) % NSEC] + 2.0 * v[k] + v[(k + 1) % NSEC]) / 4.0 for k in range(NSEC)]
        return total, rose

    def _ang_of(self, rose: list[float]) -> float:
        lo = min(rose)
        sx = sy = 0.0
        for k in range(NSEC):
            a = k * 2.0 * math.pi / NSEC
            w = rose[k] - lo
            sx += w * math.sin(a)
            sy += w * math.cos(a)
        return (math.atan2(sx, sy) * 180.0 / math.pi + 360.0) % 360.0

    def _compute(self) -> None:
        rmean = []
        for i in range(len(self.bss)):
            vals = [lvl for _, bi, lvl in self.samp if bi == i]
            rmean.append(sum(vals) / len(vals) if vals else -127.0)
        for ui, x in enumerate(self.units):
            weak_cut = WEAK_DBM if any(self.bss[i]["unit"] == ui and rmean[i] >= WEAK_DBM for i in range(len(self.bss))) else -127.0
            nread, rose = self._rose_of(ui, 0, -1, rmean, weak_cut)
            x["nread"], x["rose"] = nread, rose
            x["spread"] = (max(rose) - min(rose)) if nread else 0.0
            n24, r24 = self._rose_of(ui, 1, -1, rmean, weak_cut)
            n5, r5 = self._rose_of(ui, 2, -1, rmean, weak_cut)
            x["sp24"] = (max(r24) - min(r24)) if n24 else -1.0
            x["sp5"] = (max(r5) - min(r5)) if n5 else -1.0
            x["ang"] = self._ang_of(rose)
            x["best_h"] = _hour_of(x["ang"])
            a1 = a2 = -1.0
            x["h1"] = x["h2"] = 0
            x["turns_apart"] = 0.0
            n1, r1 = self._rose_of(ui, 0, 0, rmean, weak_cut)
            if n1:
                a1 = self._ang_of(r1)
                x["h1"] = _hour_of(a1)
            if TURNS > 1:
                n2, r2 = self._rose_of(ui, 0, 1, rmean, weak_cut)
                if n2:
                    a2 = self._ang_of(r2)
                    x["h2"] = _hour_of(a2)
            if a1 >= 0 and a2 >= 0:
                x["turns_apart"] = abs(((a1 - a2 + 540.0) % 360.0) - 180.0)
            x["verdict"] = (0 if not nread else 1 if x["spread"] < 4.0 else
                            4 if x["turns_apart"] > 60.0 else 3 if x["spread"] >= 6.0 else 2)
            if self.lg:
                self.lg.write("# unit %s %s %s: %d readings, %.0f deg (%d o'clock), spread %.1f dB "
                              "(2.4 %.1f, 5 %.1f), turns %d and %d o'clock (%.0f deg apart), weak cut %.0f, verdict %d\n" %
                              (chr(65 + ui), x["key"], x["ssid"], x["nread"], x["ang"], x["best_h"], x["spread"],
                               x["sp24"], x["sp5"], x["h1"], x["h2"], x["turns_apart"], weak_cut, x["verdict"]))
        if self.lg:
            self.lg.flush()

    def _start_find(self) -> None:
        self.st = S_WAIT
        self.scan_sent = 0.0
        self.msg = "Looking for base stations\u2026"
        self._schedule(0.2)

    def _go(self) -> None:
        self.samp = []
        self.t0 = self._now_ms()
        self.scan_sent = 0.0
        self.last_count = -1
        self.st = S_COUNT
        self.scans_ok = self.scans_busy = 0
        for b in self.bss:
            b["tsf"] = ""
        if not self.lg:
            try:
                self.lg = open(os.path.join(self.app.data, "hotspot.tsv"), "a", encoding="utf-8")
            except OSError:
                self.lg = None
        if self.lg:
            self.lg.write('# spin %d: %d s a turn, %d turns, channels %s, connected "%s"\n' %
                          (int(time.time()), int(SPIN_S), TURNS, self._freq_csv(), self.conn_ssid))
            for b in self.bss:
                self.lg.write('# radio %s %d unit %s "%s"\n' % (b["mac"], b["freq"], chr(65 + b["unit"]), b["ssid"]))
            self.lg.flush()
        self.app.logm("hotspot: spin (%d radios)" % len(self.bss))
        self.app.redraw(RD_FULL)
        self._schedule(0.1)

    def _schedule(self, secs: float) -> None:
        self._tick_gen += 1
        gen = self._tick_gen
        def run():
            if gen != self._tick_gen or not self.app.visible or self.app.top() is not self:
                return
            self._tick()
        self.app.after(secs, run)

    def _tick(self) -> None:
        t = self._now_ms()
        if self.st == S_WAIT:
            r = self.app.wifi_scan("")
            if r < 0:
                self.msg = ("Wi-Fi isn't on. Turn it on in the control center (top right), then Back and open this again."
                            if (t - self.t_enter > 30000.0) else "Waiting for Wi-Fi\u2026")
                self.app.redraw(RD_FAST)
                self._schedule(0.25)
                return
            if r == 0 or t - self.t_enter > 6000.0:
                self.st = S_FIND
                self.scan_sent = t
            self._schedule(0.2)
            return
        if self.st == S_FIND:
            if t - self.scan_sent < 2000.0:
                self._schedule(0.2)
                return
            self._find_units()
            self.st = S_READY
            self.app.redraw(RD_FULL)
            return
        if self.st not in (S_COUNT, S_SPIN):
            return
        self.app.working("measuring the hotspot")
        e = self._spin_ms()
        if self.st == S_COUNT and e >= 0:
            self.st = S_SPIN
        if self.st == S_SPIN and e >= TURNS * SPIN_S * 1000.0:
            self._compute()
            self.st = S_RESULT
            self.app.logm("hotspot: spin done, %d readings, %d scans (%d busy)" % (len(self.samp), self.scans_ok, self.scans_busy))
            if self.lg:
                self.lg.write("# done: %d readings, %d scans, %d busy\n" % (len(self.samp), self.scans_ok, self.scans_busy))
                self.lg.flush()
            self.app.redraw(RD_FLASH)
            return
        self._read_bss(t - 50.0 - self.t0 - COUNT_MS)
        if t - self.scan_sent >= SCAN_GAP:
            if self._scan(self._freq_csv()):
                self.scan_sent = t
        c = int(math.ceil(-e / 1000.0)) if self.st == S_COUNT else -2
        if self.st != S_COUNT or c != self.last_count:
            self.last_count = c
            self.app.redraw(RD_QUIET)
            self.app.update(MARGIN, DIAL_CY - DIAL_R - 14, DW - 2 * MARGIN, (STAT_Y + 165) - (DIAL_CY - DIAL_R - 14), wf="DU")
        self._schedule(0.1)

    def enter(self) -> None:
        self.app.wifi_do("auto_on")
        self.t_enter = self._now_ms()
        self.units, self.bss, self.samp = [], [], []
        self._start_find()

    def leave(self) -> None:
        self._tick_gen += 1
        if self.lg:
            try: self.lg.close()
            except OSError: pass
            self.lg = None

    def _draw_dial(self, d: Draw) -> None:
        cx, cy, R, e = DIAL_CX, DIAL_CY, DIAL_R, self._spin_ms()
        d.ring(cx, cy, R, 4, BLACK)
        for k in range(12):
            a = k * math.pi / 6.0
            d.line(cx + math.sin(a) * (R - 18), cy - math.cos(a) * (R - 18),
                   cx + math.sin(a) * (R - 4), cy - math.cos(a) * (R - 4), 2.5 if (k % 3) else 5.0, BLACK)
        if self.st == S_COUNT:
            n = str(max(1, int(math.ceil(-e / 1000.0))))
            _arrow(d, cx, cy, R - 32, 0.0, 14, BLACK)
            d.disc(cx, cy, 56, WHITE)
            d.ring(cx, cy, 56, 4, BLACK)
            d.text_box(BOLD, 30, cx - 56, cy - 56, 112, 112, CENTRE, BLACK, n)
        else:
            _arrow(d, cx, cy, R - 32, -_heading_at(e), 14, BLACK)
            d.disc(cx, cy, 14, BLACK)

    def _draw_stat(self, d: Draw) -> None:
        y, e, total = STAT_Y, self._spin_ms(), TURNS * SPIN_S * 1000.0
        lbl = "Get ready: face your spot" if self.st == S_COUNT else ("Turn %d of %d" % (int(e / (SPIN_S * 1000.0)) + 1, TURNS))
        d.text_box(SEMI, 12.5, MARGIN, y, DW - 2 * MARGIN, 44, CENTRE, BLACK, lbl)
        bw = DW - 2 * MARGIN - 80.0
        frac = min(1.0, max(0.0, e / total)) if self.st == S_SPIN else 0.0
        d.round_frame(MARGIN + 40, y + 52, bw, 20, 10, 2.5, BLACK)
        if frac > 0.02:
            d.round_rect(MARGIN + 40, y + 52, bw * frac, 20, 10, BLACK)
        parts = []
        for ui in range(len(self.units)):
            best = max((b["live"] for b in self.bss if b["unit"] == ui), default=-127)
            parts.append("%s %d" % (chr(65 + ui), best))
        line = "     ".join(parts) + ("  dBm \u00b7 %d readings" % len(self.samp))
        d.text_box(SANS, 10, MARGIN, y + 86, DW - 2 * MARGIN, 38, CENTRE, BLACK, line)

    def _draw_rose(self, d: Draw, x: dict[str, Any], cx: float, cy: float, R: float) -> None:
        lo = min(x["rose"])
        sp = max(x["spread"], 3.0)
        d.ring(cx, cy, R, 1.5, LIGHT)
        pts = []
        for k in range(NSEC):
            a = k * 2.0 * math.pi / NSEC
            r = R * (0.25 + 0.75 * (x["rose"][k] - lo) / sp)
            pts.extend((cx + math.sin(a) * r, cy - math.cos(a) * r))
        d.polygon(pts, LIGHT)
        for k in range(NSEC):
            d.line(pts[2 * k], pts[2 * k + 1], pts[(2 * k + 2) % (2 * NSEC)], pts[(2 * k + 3) % (2 * NSEC)], 3, BLACK)
        if x["verdict"] in (2, 3):
            _arrow(d, cx, cy, R * 0.92, x["ang"], 5, BLACK)
        d.disc(cx, cy, 5, BLACK)
        d.text_box(SEMI, 7.5, cx - 30, cy - R - 24, 60, 22, CENTRE, GRAY, "12")

    def _draw_result(self, d: Draw) -> None:
        verdicts = ("No readings", "Can't tell", "Faint", "Clear", "Turns disagree")
        y = HEADER_H + 12.0
        d.text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "12 o'clock = the spot you faced. A unit reads strongest when you face it: your body blocks it from behind.")
        y += 58.0
        rows_h = DH - y - 110.0
        rh = min(190.0, rows_h / max(1, len(self.units)))
        for ui, x in enumerate(self.units):
            R = max(32.0, rh * 0.45 - 12.0)
            if x["nread"]:
                self._draw_rose(d, x, MARGIN + R + 10, y + rh / 2.0, R)
            tx = MARGIN + 2 * R + 44.0
            tw = DW - MARGIN - tx
            d.text_box(SEMI, 10, tx, y + 6, tw, 30, LEFT, BLACK, "%s \u00b7 %s \u00b7 \u2026%sx" % (chr(65 + ui), x["ssid"], x["key"][6:]))
            hd = ("That way: %d o'clock" % x["best_h"]) if x["verdict"] in (2, 3) else verdicts[x["verdict"]]
            d.text_box(BOLD, 14, tx, y + 36, tw, 44, LEFT, BLACK, hd)
            sub = ("%s \u00b7 %.0f dB \u00b7 turns: %d and %d o'clock" % (verdicts[x["verdict"]], x["spread"], x["h1"], x["h2"])
                   if (x["h1"] and x["h2"]) else
                   "%s \u00b7 %.0f dB stronger facing it" % (verdicts[x["verdict"]], x["spread"]))
            d.text_box(SANS, 9, tx, y + 82, tw, 28, LEFT, DARK, sub)
            bands = []
            if x["sp24"] >= 0: bands.append("2.4 GHz %.0f dB" % x["sp24"])
            if x["sp5"] >= 0: bands.append("5 GHz %.0f dB" % x["sp5"])
            bstr = (" \u00b7 ".join(bands) + " \u00b7 ") if bands else ""
            d.text_box(SANS, 8.5, tx, y + 110, tw, 26, LEFT, GRAY, "%s%d readings" % (bstr, x["nread"]))
            y += rh
        d.button(HOT_AGAIN, MARGIN, DH - 98, DW - 2 * MARGIN, 76, "Spin again", 1)

    def _draw_ready(self, d: Draw) -> None:
        y = HEADER_H + 16.0
        d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 32, LEFT, DARK, "SPIN TO FIND THE DIRECTION")
        y += 38.0
        y = d.text_wrap(
            SANS, 10.5, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, BLACK,
            "1. Stand up and face a spot you'll remember: a door, a window.\n"
            "2. Hold the slate flat in front of your chest, close to your body.\n"
            "3. Tap Go. After 3, 2, 1 the arrow points at your spot and starts turning. "
            "Turn to your right so it stays on the spot: a turn every 24 seconds, twice round.",
        ) + 22.0
        d.text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 32, LEFT, DARK, "BASE STATIONS")
        y += 38.0
        for ui, u in enumerate(self.units):
            d.text_box(SEMI, 12, MARGIN, y, DW - 2 * MARGIN - 160, 40, LEFT, BLACK, "%s  %s" % (chr(65 + ui), u["ssid"]))
            d.text_box(SANS, 8.5, MARGIN + 38, y + 38, DW - 2 * MARGIN - 200, 28, LEFT, GRAY,
                       "%d radio%s \u00b7 \u2026%sx" % (u["nradio"], "" if u["nradio"] == 1 else "s", u["key"][6:]))
            d.text_box(SEMI, 12, DW - MARGIN - 160, y, 160, 40, RIGHT, BLACK, "%d dBm" % u["level"])
            y += 72.0
        if not self.units:
            d.text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "No base stations found.")
        bw = DW - 2 * MARGIN
        d.button(HOT_FIND, MARGIN, DH - 104, bw * 0.38, 78, "Find again", 0)
        if self.units:
            d.button(HOT_GO, MARGIN + bw * 0.42, DH - 104, bw * 0.58, 78, "Go", 1)

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Hotspot Hunt")
        if self.st == S_READY:
            self._draw_ready(d)
        elif self.st in (S_COUNT, S_SPIN):
            d.text_box(SEMI, 11.5, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 38, CENTRE, BLACK,
                       "Turn right \u00b7 keep the arrow on your spot")
            self._draw_dial(d)
            self._draw_stat(d)
        elif self.st == S_RESULT:
            self._draw_result(d)
        else:
            d.text_wrap(SANS, 12, MARGIN + 30, DH / 2 - 50, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, self.msg)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_GO and self.st == S_READY and self.units:
            self._go()
        elif e.hot == HOT_AGAIN and self.st == S_RESULT:
            self._go()
        elif e.hot == HOT_FIND and self.st == S_READY:
            self._start_find()
            self.app.redraw(RD_FAST)


app = App("hotspot", HotspotScreen)
