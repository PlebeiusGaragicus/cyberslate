"""
Bubble Level — precision 2D surface bullseye + carpenter's shelf edge spirit level
with live 3-axis KX122 accelerometer telemetry for the 1024x758 landscape CyberSlate.

Works two ways automatically:
  - Flat surface mode (|z| >= 0.58 g): lay the slate flat on a desk, turntable, or deep shelf
    to level both Roll (left/right) and Pitch (front/back) simultaneously.
  - Shelf edge mode (|z| < 0.58 g): stand any straight edge of the slate along a narrow wall
    shelf like a carpenter's spirit level; automatically measures the angle of that resting edge.

Physical bottom buttons:
  - Left button  (pageup)   : Zero / Clear Zero tare calibration
  - Right button (pagedown) : Hold / Live freeze toggle (freeze reading on a high shelf, then inspect)
"""
import json
import math
import os
import time

import kit
from slate import (
    BLACK,
    BOLD,
    CENTRE,
    DARK,
    DH,
    DW,
    GRAY,
    HEADER_H,
    LEFT,
    LIGHT,
    MARGIN,
    MONO,
    MONO_BOLD,
    PALE,
    RD_FAST,
    RIGHT,
    SANS,
    SEMI,
    WHITE,
    Draw,
    Ev,
)

HOT_ZERO, HOT_CLEAR_ZERO, HOT_HOLD = 1, 2, 3
LEVEL_THRESH_DEG = 0.5
BULL_MAX_DEG = 15.0
TUBE_MAX_DEG = 12.0


def clamp(v: float, lo: float, hi: float) -> float:
    return lo if v < lo else hi if v > hi else v


class LevelScreen(kit.KitScreen):
    name = "level"
    ticks = True
    tick_ms = 220
    app: "BubbleLevelApp"

    def enter(self) -> None:
        self.app.last_wake = time.monotonic()
        self.app.keep_awake()
        self.app.sample(force=True)

    def tick(self) -> None:
        now = time.monotonic()
        if now - self.app.last_wake >= 15.0:
            self.app.last_wake = now
            self.app.keep_awake()
        if not self.app.held and self.app.sample(force=False):
            self.app.redraw(RD_FAST)

    def draw(self, d: Draw) -> None:
        a = self.app
        d.clear(WHITE)
        d.header("Bubble Level")

        gx, gy, gz = a.cal_xyz()
        mag = math.sqrt(gx * gx + gy * gy + gz * gz)
        edge_mode = abs(gz) < 0.58 and (abs(gx) > 0.25 or abs(gy) > 0.25)

        if edge_mode:
            # Standing upright on an edge: whichever in-plane axis bears gravity is vertical;
            # the orthogonal in-plane axis measures shelf tilt along the resting edge.
            if abs(gy) >= abs(gx):
                edge_deg = math.degrees(math.atan2(gx, abs(gy)))
                edge_axis = "Top / Bottom edge"
            else:
                edge_deg = math.degrees(math.atan2(gy, abs(gx)))
                edge_axis = "Side edge"
            roll_deg = edge_deg
            pitch_deg = math.degrees(math.atan2(gz, max(0.15, math.hypot(gx, gy))))
            primary_deg = abs(edge_deg)
            tube_deg = edge_deg
        else:
            denom_z = max(0.15, abs(gz))
            roll_deg = math.degrees(math.atan2(gx, denom_z))
            pitch_deg = math.degrees(math.atan2(gy, denom_z))
            primary_deg = math.hypot(roll_deg, pitch_deg)
            tube_deg = roll_deg
            edge_axis = "Flat surface"

        is_level = primary_deg <= LEVEL_THRESH_DEG and a.has_sensor

        # ---- Left Instrument Stage (x = 36 .. 612) ----
        lx, lw = MARGIN, 576.0
        cx = lx + lw / 2.0

        # 1. Circular 2D Bullseye Vial
        by = HEADER_H + 196.0
        br = 154.0
        d.disc(cx, by, br + 8, BLACK)
        d.disc(cx, by, br + 3, PALE)
        d.disc(cx, by, br - 4, WHITE)

        # Degree rings: 15° (outer), 10°, 5°, and center target ring (1.2°)
        for deg_ring, col in ((10.0, LIGHT), (5.0, GRAY)):
            rr = (deg_ring / BULL_MAX_DEG) * (br - 28.0)
            d.ring(cx, by, rr, 1.5, col)

        # Precision crosshairs
        d.line(cx - br + 10, by, cx - 28, by, 1.5, GRAY)
        d.line(cx + 28, by, cx + br - 10, by, 1.5, GRAY)
        d.line(cx, by - br + 10, cx, by - 28, 1.5, GRAY)
        d.line(cx, by + 28, cx, by + br - 10, 1.5, GRAY)

        # Center target zone
        target_r = 25.0
        d.ring(cx, by, target_r, 3.0 if is_level else 2.0, BLACK)

        # Bubble position: like a real air bubble in liquid, tilts toward the HIGH side
        max_travel = br - 30.0
        bx_off = clamp(-roll_deg / BULL_MAX_DEG, -1.0, 1.0) * max_travel
        by_off = clamp(-pitch_deg / BULL_MAX_DEG, -1.0, 1.0) * max_travel
        dist = math.hypot(bx_off, by_off)
        if dist > max_travel and dist > 0:
            bx_off = bx_off / dist * max_travel
            by_off = by_off / dist * max_travel

        bub_x, bub_y = cx + bx_off, by + by_off
        d.disc(bub_x, bub_y, 19.0, BLACK)
        d.disc(bub_x - 5.0, bub_y - 5.0, 4.5, WHITE)

        # Mode & status badge above/beside bullseye
        badge_w = 198.0
        if is_level:
            d.round_rect(lx, HEADER_H + 18, 136.0, 38, 19, BLACK)
            d.text_box(BOLD, 10.0, lx, HEADER_H + 18, 136.0, 38, CENTRE, WHITE, "LEVEL")
        else:
            d.round_frame(lx, HEADER_H + 18, badge_w, 38, 19, 2.0, GRAY)
            d.text_box(SEMI, 9.0, lx + 8, HEADER_H + 18, badge_w - 16, 38, CENTRE, DARK, edge_axis)

        if a.held:
            hw = 112.0
            d.round_rect(lx + lw - hw, HEADER_H + 18, hw, 38, 19, BLACK)
            d.text_box(BOLD, 9.5, lx + lw - hw, HEADER_H + 18, hw, 38, CENTRE, WHITE, "HELD")
        elif a.tared():
            tw = 118.0
            d.round_frame(lx + lw - tw, HEADER_H + 18, tw, 38, 19, 2.0, BLACK)
            d.text_box(SEMI, 9.0, lx + lw - tw, HEADER_H + 18, tw, 38, CENTRE, BLACK, "ZEROED")

        # 2. Carpenter's Horizontal Shelf Spirit Tube
        tx, ty, tw_tube, th_tube = lx + 12.0, HEADER_H + 392.0, lw - 24.0, 74.0
        d.text_box(
            SEMI,
            8.8,
            tx,
            ty - 28,
            tw_tube,
            24,
            CENTRE,
            DARK,
            "SHELF SPIRIT VIAL  (-12° · 0° · +12°)",
        )
        d.round_rect(tx, ty, tw_tube, th_tube, th_tube / 2.0, PALE)
        d.round_frame(tx, ty, tw_tube, th_tube, th_tube / 2.0, 3.5, BLACK)

        # Vial tick marks & center hairlines
        tube_cx = tx + tw_tube / 2.0
        tube_cy = ty + th_tube / 2.0
        usable_half = (tw_tube - th_tube - 24.0) / 2.0
        for deg_tick in (-10, -5, 5, 10):
            kx = tube_cx + (deg_tick / TUBE_MAX_DEG) * usable_half
            d.line(kx, ty + 8, kx, ty + 22, 1.5, GRAY)
            d.line(kx, ty + th_tube - 22, kx, ty + th_tube - 8, 1.5, GRAY)

        # Center target gates
        gate_w = 24.0
        d.line(tube_cx - gate_w, ty + 4, tube_cx - gate_w, ty + th_tube - 4, 2.5, BLACK)
        d.line(tube_cx + gate_w, ty + 4, tube_cx + gate_w, ty + th_tube - 4, 2.5, BLACK)

        # Sliding capsule bubble inside shelf tube
        tb_off = clamp(-tube_deg / TUBE_MAX_DEG, -1.0, 1.0) * usable_half
        cap_w, cap_h = 40.0, th_tube - 22.0
        d.round_rect(tube_cx + tb_off - cap_w / 2.0, tube_cy - cap_h / 2.0, cap_w, cap_h, cap_h / 2.0, BLACK)
        d.disc(tube_cx + tb_off - 8.0, tube_cy - 6.0, 4.0, WHITE)

        # Slope summary under shelf tube (mm/m rise over run)
        slope_mm = math.tan(math.radians(abs(tube_deg))) * 1000.0
        dir_hint = (
            "Dead level"
            if abs(tube_deg) <= LEVEL_THRESH_DEG
            else ("Left side high" if tube_deg < 0 else "Right side high")
        )
        d.text_box(
            SANS,
            9.8,
            tx,
            ty + th_tube + 10,
            tw_tube,
            30,
            CENTRE,
            DARK,
            f"{dir_hint}  ·  Slope {slope_mm:.1f} mm/m",
        )

        # Bottom physical button hints under left stage
        d.text_box(
            SANS,
            8.6,
            lx,
            DH - 42,
            lw,
            28,
            CENTRE,
            GRAY,
            "Left button: Zero   ·   Right button: Hold",
        )

        # ---- Right Telemetry & Controls Column (x = 636 .. 988) ----
        rx = 636.0
        rw = DW - MARGIN - rx
        d.line(rx - 14, HEADER_H + 14, rx - 14, DH - 20, 1.5, LIGHT)

        # Card 1: Big Angle Readout
        cy1, ch1 = HEADER_H + 18.0, 166.0
        d.round_frame(rx, cy1, rw, ch1, 20, 2.5 if is_level else 2.0, BLACK if is_level else LIGHT)
        d.text_box(SEMI, 9.0, rx + 18, cy1 + 12, rw - 36, 26, LEFT, GRAY, "TILT ANGLE")
        if not a.has_sensor:
            d.text_box(BOLD, 16, rx + 18, cy1 + 46, rw - 36, 54, LEFT, DARK, "No sensor")
            d.text_box(SANS, 9.0, rx + 18, cy1 + 104, rw - 36, 44, LEFT, GRAY, "Accelerometer unavailable")
        else:
            d.text_box(BOLD, 34, rx + 18, cy1 + 38, rw - 36, 74, LEFT, BLACK, f"{primary_deg:.1f}°")
            sub = (
                f"Shelf edge {edge_deg:+.1f}°"
                if edge_mode
                else f"Roll {roll_deg:+.1f}°  ·  Pitch {pitch_deg:+.1f}°"
            )
            d.text_box(SANS, 9.2, rx + 18, cy1 + 120, rw - 36, 32, LEFT, DARK, sub)

        # Card 2: Live 3-Axis KX122 Accelerometer Output
        cy2, ch2 = cy1 + ch1 + 16.0, 264.0
        d.round_frame(rx, cy2, rw, ch2, 20, 2.0, LIGHT)
        d.text_box(SEMI, 9.0, rx + 18, cy2 + 12, rw - 36, 26, LEFT, GRAY, "ACCELEROMETER (g)")

        axes = (("X", gx), ("Y", gy), ("Z", gz))
        for idx, (label, val) in enumerate(axes):
            ay = cy2 + 48.0 + idx * 56.0
            d.text_box(BOLD, 11.0, rx + 18, ay, 24, 30, LEFT, BLACK, label)
            d.text_box(MONO_BOLD, 9.6, rx + 44, ay, 134, 30, LEFT, BLACK, f"{val:+.3f}")
            # Signed -1g .. 0 .. +1g bar gauge
            bx0 = rx + 158.0
            bw = rw - 176.0
            bmid = bx0 + bw / 2.0
            d.round_rect(bx0, ay + 9, bw, 12, 6, PALE)
            d.line(bmid, ay + 5, bmid, ay + 25, 1.5, GRAY)
            span = clamp(val, -1.0, 1.0) * (bw / 2.0 - 3.0)
            if abs(span) >= 1.5:
                sx = bmid if span > 0 else bmid + span
                d.round_rect(sx, ay + 9, abs(span), 12, 4, BLACK)

        d.hline(rx + 18, rx + rw - 18, cy2 + 216, 1.0, LIGHT)
        d.text_box(
            SANS,
            9.0,
            rx + 18,
            cy2 + 224,
            rw - 36,
            28,
            LEFT,
            DARK,
            f"Magnitude |G| = {mag:.3f} g",
        )

        # Bottom Controls: Zero / Clear Zero + Hold / Resume
        by_btn = cy2 + ch2 + 18.0
        bh = 68.0
        bw_half = (rw - 14.0) / 2.0
        if a.tared():
            d.button(HOT_CLEAR_ZERO, rx, by_btn, bw_half, bh, "Reset Zero", primary=False)
        else:
            d.button(HOT_ZERO, rx, by_btn, bw_half, bh, "Zero", primary=False)
        d.button(
            HOT_HOLD,
            rx + bw_half + 14.0,
            by_btn,
            bw_half,
            bh,
            "Resume" if a.held else "Hold",
            primary=a.held,
        )

    def tap(self, hot: int, e: Ev) -> None:
        a = self.app
        if hot == HOT_ZERO:
            a.set_zero()
            a.redraw(RD_FAST)
        elif hot == HOT_CLEAR_ZERO:
            a.clear_zero()
            a.redraw(RD_FAST)
        elif hot == HOT_HOLD:
            a.held = not a.held
            if not a.held:
                a.sample(force=True)
            a.redraw(RD_FAST)

    def other(self, e: Ev) -> None:
        a = self.app
        if e.type == "key":
            if e.key == "pageup":
                if a.tared():
                    a.clear_zero()
                else:
                    a.set_zero()
                a.redraw(RD_FAST)
            elif e.key == "pagedown":
                a.held = not a.held
                if not a.held:
                    a.sample(force=True)
                a.redraw(RD_FAST)


class BubbleLevelApp(kit.App):
    id = "level"
    home = LevelScreen

    has_sensor: bool
    held: bool
    raw_x: float
    raw_y: float
    raw_z: float
    filt_x: float
    filt_y: float
    filt_z: float
    tare_x: float
    tare_y: float
    shown_x: float
    shown_y: float
    shown_z: float
    last_wake: float

    def setup(self) -> None:
        self.has_sensor = False
        self.held = False
        self.raw_x, self.raw_y, self.raw_z = 0.0, 0.0, -1.0
        self.filt_x, self.filt_y, self.filt_z = 0.0, 0.0, -1.0
        self.shown_x, self.shown_y, self.shown_z = 0.0, 0.0, -1.0
        self.tare_x, self.tare_y = 0.0, 0.0
        self.last_wake = time.monotonic()
        try:
            with open(os.path.join(self.data, "tare.json")) as f:
                t = json.load(f)
                self.tare_x = float(t.get("x", 0.0))
                self.tare_y = float(t.get("y", 0.0))
        except (OSError, ValueError, TypeError):
            pass
        self.sample(force=True)

    def save_tare(self) -> None:
        try:
            with open(os.path.join(self.data, "tare.json"), "w") as f:
                json.dump({"x": self.tare_x, "y": self.tare_y}, f)
        except OSError:
            pass

    def tared(self) -> bool:
        return abs(self.tare_x) > 1e-4 or abs(self.tare_y) > 1e-4

    def set_zero(self) -> None:
        self.tare_x = self.filt_x
        self.tare_y = self.filt_y
        self.save_tare()

    def clear_zero(self) -> None:
        self.tare_x = 0.0
        self.tare_y = 0.0
        self.save_tare()

    def cal_xyz(self) -> "tuple[float, float, float]":
        return (self.filt_x - self.tare_x, self.filt_y - self.tare_y, self.filt_z)

    def sample(self, force: bool = False) -> bool:
        rd = self.accel()
        if rd is None:
            changed = self.has_sensor or force
            self.has_sensor = False
            return changed
        rx, ry, rz = rd
        self.raw_x, self.raw_y, self.raw_z = rx, ry, rz
        if not self.has_sensor or force:
            self.filt_x, self.filt_y, self.filt_z = rx, ry, rz
        else:
            alpha = 0.48
            self.filt_x += alpha * (rx - self.filt_x)
            self.filt_y += alpha * (ry - self.filt_y)
            self.filt_z += alpha * (rz - self.filt_z)
        self.has_sensor = True
        delta = max(
            abs(self.filt_x - self.shown_x),
            abs(self.filt_y - self.shown_y),
            abs(self.filt_z - self.shown_z),
        )
        if force or delta >= 0.0035:
            self.shown_x, self.shown_y, self.shown_z = self.filt_x, self.filt_y, self.filt_z
            return True
        return False


app = BubbleLevelApp()
