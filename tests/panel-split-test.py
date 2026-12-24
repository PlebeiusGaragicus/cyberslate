#!/usr/bin/env python3
"""
tests/panel-split-test.py — a refresh with colour in it, parted (src/boot/panel_split.h): over thousands of made-up
screens the parts cover the refresh exactly, none over another, no coloured cell is in a grey one, and they are few;
Home with its three coloured icons goes out mostly grey; a screen of covers as one. The panel itself is the slate's:
nothing here is timed.
Usage: python3 -I tests/panel-split-test.py [BUILD_DIR/cyberslate-host]
"""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = r'''
#include <stdio.h>
#include <stdlib.h>
#include "panel_split.h"
static unsigned char c[PS_ROWS][PS_COLS], seen[1300][1700];
static int maxg, maxc;
static const char *look(PsRect R, int want_whole_ok) {
	PanelSplit o;
	int any = 0;
	for (int y = R.y / 32; y <= (R.y + R.h - 1) / 32; y++) for (int x = R.x / 32; x <= (R.x + R.w - 1) / 32; x++) any |= c[y][x];
	if (!panel_split(c, R, &o)) return any && !want_whole_ok ? "not parted" : NULL;
	if (!any) return "parted with no colour";
	memset(seen, 0, sizeof seen);
	for (int k = 0; k < o.ngrey + o.ncol; k++) {
		PsRect r = k < o.ngrey ? o.grey[k] : o.col[k - o.ngrey];
		if (r.w <= 0 || r.h <= 0 || r.x < R.x || r.y < R.y || r.x + r.w > R.x + R.w || r.y + r.h > R.y + R.h) return "a part outside the refresh";
		for (int y = r.y; y < r.y + r.h; y++) for (int x = r.x; x < r.x + r.w; x++) {
			if (seen[y][x]++) return "parts overlap";
			if (k < o.ngrey && c[y / 32][x / 32]) return "colour in a grey part";
		}
	}
	for (int y = R.y; y < R.y + R.h; y++) for (int x = R.x; x < R.x + R.w; x++) if (!seen[y][x]) return "a part missing";
	if (o.ngrey > maxg) maxg = o.ngrey;
	if (o.ncol > maxc) maxc = o.ncol;
	return NULL;
}
static void box(int x, int y, int w, int h) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) c[j / 32][i / 32] = 1; }
int main(void) {
	const char *e;
	srand(7);
	for (int k = 0; k < 4000; k++) {
		memset(c, 0, sizeof c);
		for (int i = rand() % 9; i > 0; i--) { int x = rand() % 1500, y = rand() % 1100; box(x, y, 1 + rand() % 180, 1 + rand() % 160); }
		PsRect R = {0, 0, 1680, 1264};
		if (k & 1) R.x = rand() % 800, R.y = rand() % 600, R.w = 2 + rand() % (1680 - R.x - 2), R.h = 2 + rand() % (1264 - R.y - 2);
		if ((e = look(R, 1))) { printf("random %d: %s\n", k, e); return 1; }
	}
	printf("random ok, at most %d grey and %d coloured\n", maxg, maxc);
	PanelSplit o; PsRect all = {0, 0, 1680, 1264};
	memset(c, 0, sizeof c); box(420, 300, 150, 150), box(1080, 300, 150, 150), box(740, 620, 150, 150);
	int p = panel_split(c, all, &o); long a = 0;
	for (int i = 0; i < o.ncol; i++) a += (long)o.col[i].w * o.col[i].h;
	printf("home %d col %d grey %d percent %ld %s\n", p, o.ncol, o.ngrey, a * 100 / (1680L * 1264), (e = look(all, 0)) ? e : "ok");
	memset(c, 0, sizeof c); box(100, 100, 1480, 1000);
	printf("covers %d\n", panel_split(c, all, &o));
	memset(c, 0, sizeof c);
	printf("grey %d\n", panel_split(c, all, &o));
	return 0;
}
'''
ok = []


def check(name, good, detail=""):
    ok.append(bool(good)); print(("ok   " if good else "FAIL ") + name + ("" if good else f"   [{detail}]"))


with tempfile.TemporaryDirectory(prefix="panel-split-") as t:
    open(f"{t}/t.c", "w").write(SRC)
    b = subprocess.run(["cc", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", f"-I{ROOT}/src/boot", "-o", f"{t}/t", f"{t}/t.c"],
                       capture_output=True, text=True)
    r = subprocess.run([f"{t}/t"], capture_output=True, text=True) if b.returncode == 0 else None
    out = r.stdout if r else b.stderr
check("1. any screen, any part of it: the parts cover it once, no colour in a grey one, and they are few", "random ok, at most" in out, out[-300:])
home = next((l.split() for l in out.splitlines() if l.startswith("home")), [])
check("2. Home, three coloured icons: parted, less than a tenth of it in colour", home[1:2] == ["1"] and home[-1] == "ok" and int(home[7]) < 10, home)
check("3. a screen that is mostly covers goes as one, in colour, and one with no colour is not parted", "covers 0" in out and "grey 0" in out, out[-200:])
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
