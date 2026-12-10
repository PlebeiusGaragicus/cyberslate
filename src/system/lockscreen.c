/*
 * lockscreen.c — what a wake asks for, and Apps › Utilities › Unlock to choose it (2026-11-12). Three modes (the user:
 * "toggle three options... the old method without swipe to unlock, our new swipe to unlock, and a grid security
 * pattern like android has"): none, slide (the default) and pattern; config/startup.conf `lock=none|slide|pattern`
 * (the first version's `on`/`off`: slide/none). Pattern without a pattern stored: slide.
 * PIN, the CyberSlate's fourth (2026-11-14, ticket #22: "add PIN security unlock"; lock_pin, which Bitchit leaves 0):
 * `lock=pin`, 4 to 8 digits on a keypad then OK, kept as the pattern is (salted SHA-256 in "unlock-pin"); a PIN or a
 * pattern set deletes the other.
 *
 * Slide to unlock (the user: "my kindle turns on while in my bag as the button is easy to press … a sideways swipe like
 * the original iPhone so we don't waste battery life or butt tap apps"):
 *   - In Apps mode (Start up › Apps: our app stays through sleep), as the Kindle goes to sleep (power 1) this screen goes
 *     on top of whatever was open, unseen (xfbink.c holds our refreshes while the sleep screen is up), so the wake shows
 *     it, never the app under it; the wake (power 0) starts LOCK_IDLE_MS: not unlocked by then, the Kindle goes back
 *     to sleep (player_sleep_kindle: SSH's hold dropped first, SSH back at the next wake).
 *   - Only a drag that starts on the knob and ends near the track's end unlocks (lifting the finger). Nothing moves
 *     while the finger does (the user: "we don't even per se need a slide animation **at all**": the knob's frames were
 *     slow and left the arrow's trail); the unlock shows the app under it at once (GL16, no flash).
 *   - Behind it, the sleep screen's own frame, blurred as the quick-settings panel's backdrop is (the user: "the today
 *     screen to remain under it … gaussian blur … like we do when the control center is shown"): sleepscreen.c saves
 *     each frame as custom_screensavers/bg_ssNN.png, read again at the wake. Without one (Book cover): time and date.
 *
 * Pattern: 3 × 3 dots, at least 4 joined, as Android's (passing straight over a middle dot takes it too). Each dot
 * reached fills black (its own tiny DU refresh: nothing else moves); a wrong pattern clears them and says so; after
 * FAILS_MAX wrong ones in a row, LOCKOUT_MS to wait. Stored as a salted SHA-256 (BearSSL) in the secrets folder
 * (cfg.h secret_path "unlock-pattern": "SALT HASH"), never the pattern. Forgotten: delete that file over SSH (slide).
 * Leaving Pattern (None or Slide) or changing it asks for the pattern first (unlock_check_screen), and leaving deletes
 * it; choosing Pattern always draws a new one, and a file left while Pattern is off is deleted when Unlock opens (the
 * user, 2026-11-13: "we are required to enter the pattern to disable it, and disabling it deletes the pattern to
 * prevent future lockout": a saved one forgotten and switched back on later would lock the Kindle).
 * A wake that finds our app gone (ourside.c ourside_wake) starts it locked (ROSSINI_LOCK=1). Power-on isn't locked.
 *
 * Always seen (2026-11-13, the user: "a few times where the slide to unlock doesnt appear … sometimes appears and others
 * not … an issue like that will prevent us from unlocking"; the logs had the lock drawn and our frame held in the fb
 * each time, while winmgr pushes two full-screen updates ~1–1.5 s after outOfScreenSaver, after ours): untouched
 * REASSERT_MS after the wake, it is drawn again with a full GC16 (every pixel driven, whatever the panel shows); any
 * touch that isn't the knob's draws it again so (FLASH_GAP_MS apart) and gives it the 10 s again; each touch is logged.
 * Never while X says our window is covered entirely (x_covered, the same day after a forced restart: a window over ours
 * took every touch, and the lock drew itself over it and slept the Kindle each 10 s): not drawn again, no sleep.
 */
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bearssl.h"
#include "cfg.h"
#include "player_ui.h"
#include "rossini.h"
#include "shell.h"

#define LOCK_IDLE_MS 10000.0
#define REASSERT_MS 2500.0   /* untouched this long after the wake: drawn again, GC16 */
#define FLASH_GAP_MS 1500.0  /* a touch off the knob: drawn again, GC16, at most this often */
#define LOCK_FADE 70   /* (the panel's BLUR_FADE: the same wash toward white) */
#define SS_DIR "/var/local/custom_screensavers"
enum { L_NONE, L_SLIDE, L_PATTERN, L_PIN };
int lock_pin;   /* (rossini.h) PIN offered: the CyberSlate's (its prog_init); Bitchit: 0, its three modes as they were */

/* ---- the mode, and what's stored: the pattern's or the PIN's salted hash ----------------------------------------------- */
#define F_PATTERN "unlock-pattern"
#define F_PIN "unlock-pin"
#define FPAT F_PATTERN
#define FPIN F_PIN
static void lk_path(char *p, size_t n, const char *f) {
	secret_path(p, n, f);
}
static const char *kind_name(const char *f) { return strstr(f, "pin") ? "PIN" : "pattern"; }
static int code_stored(const char *f, char *salt, size_t sn, char *hash, size_t hn) {   /* 1: there (SALT, HASH filled if given) */
	char p[1300], b[200] = "", s[64] = "", h[80] = "";
	lk_path(p, sizeof(p), f);
	if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%63s %79s", s, h) != 2 || strlen(h) != 64) return 0;
	if (salt) snprintf(salt, sn, "%s", s);
	if (hash) snprintf(hash, hn, "%s", h);
	return 1;
}
static int pattern_stored(char *salt, size_t sn, char *hash, size_t hn) { return code_stored(FPAT, salt, sn, hash, hn); }
static void code_delete(const char *f, const char *why) {
	char p[1300];
	lk_path(p, sizeof(p), f);
	if (unlink(p) == 0) logm("lock: the %s deleted (%s)", kind_name(f), why);
}
static void pattern_delete(const char *why) { code_delete(FPAT, why); }
static int lock_mode(void) {
	char p[600], v[16] = "";
	const char *e = getenv("KAPPS_LOCK_MODE");   /* (previews and tests) */
	if (e && !strcmp(e, "pattern")) return L_PATTERN;   /* (previews: the grid, with no pattern stored) */
	if (e && !strcmp(e, "pin") && lock_pin) return L_PIN;   /* (… the keypad) */
	if (e) snprintf(v, sizeof(v), "%s", e);
	else cfg_path(p, sizeof(p), "startup.conf"), cfg_get(p, "lock", v, sizeof(v));
	if (!strcmp(v, "none") || !strcmp(v, "off")) return L_NONE;
	if (!strcmp(v, "pattern")) return pattern_stored(NULL, 0, NULL, 0) ? L_PATTERN : L_SLIDE;
	if (!strcmp(v, "pin") && lock_pin) return code_stored(F_PIN, NULL, 0, NULL, 0) ? L_PIN : L_SLIDE;
	return L_SLIDE;
}
int lock_wanted(void) { return lock_mode() != L_NONE; }
static void set_mode(const char *m) {
	char p[600];
	cfg_path(p, sizeof(p), "startup.conf");
	cfg_set(p, "lock", m);
	logm("lock: %s", m);
}

/* ---- the pattern's hash -------------------------------------------------------------------------------------------- */
static void hex(const unsigned char *b, size_t n, char *o) {
	for (size_t i = 0; i < n; i++) snprintf(o + 2 * i, 3, "%02x", b[i]);
}
/* SHA-256 of "SALT:" and the code's digits (a pattern: its dots 0–8 in order; a PIN: itself) */
static void code_hash(const char *salt, const char *s, size_t n, char out[65]) {
	unsigned char d[32];
	br_sha256_context c;
	br_sha256_init(&c);
	br_sha256_update(&c, salt, strlen(salt));
	br_sha256_update(&c, ":", 1);
	br_sha256_update(&c, s, n);
	br_sha256_out(&c, d);
	hex(d, 32, out);
}
static void seq_digits(const int *seq, int n, char *s) {   /* (S: 16 at least) */
	for (int i = 0; i < n && i < 15; i++) s[i] = (char)('0' + seq[i]);
	s[n < 15 ? n : 15] = 0;
}
static int code_save(const char *f, const char *code) {
	unsigned char r[12] = {0};
	char salt[25], h[65], line[120], p[1300];
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0 || read(fd, r, sizeof(r)) != (ssize_t)sizeof(r)) { if (fd >= 0) close(fd); return -1; }
	close(fd);
	hex(r, sizeof(r), salt);
	code_hash(salt, code, strlen(code), h);
	snprintf(line, sizeof(line), "%s %s\n", salt, h);
	lk_path(p, sizeof(p), f);
	int ok = write_file(p, line) == 0;
	if (ok) chmod(p, 0600);
	return ok ? 0 : -1;
}
static int code_ok(const char *f, const char *code) {
	char salt[64], h[80], mine[65];
	if (!code_stored(f, salt, sizeof(salt), h, sizeof(h))) return 0;
	code_hash(salt, code, strlen(code), mine);
	return !strcmp(mine, h);
}
static int pattern_save(const int *seq, int n) {
	char s[16];
	seq_digits(seq, n, s);
	int r = code_save(FPAT, s);
	memset(s, 0, sizeof(s));
	return r;
}
static int pattern_ok(const int *seq, int n) {
	char s[16];
	seq_digits(seq, n, s);
	int r = code_ok(FPAT, s);
	memset(s, 0, sizeof(s));
	return r;
}

/* ---- the 3 × 3 grid (the lock's and the setting's) ------------------------------------------------------------------ */
#define GRID_GAP 165.0
#define DOT_R 24.0
#define HIT_R 62.0
static double grid_cy;   /* the middle dot's y (each screen sets it) */
static int seq[9], nseq;
static double dot_x(int i) { return DW / 2 + (i % 3 - 1) * GRID_GAP; }
static double dot_y(int i) { return grid_cy + (i / 3 - 1) * GRID_GAP; }
static int used(int d) {
	for (int i = 0; i < nseq; i++)
		if (seq[i] == d) return 1;
	return 0;
}
static void dot_draw(int i) {
	double x = dot_x(i), y = dot_y(i);
	disc(x, y, DOT_R + 6, WHITE);
	if (used(i)) disc(x, y, DOT_R + 4, BLACK);
	else ring(x, y, DOT_R, 4, BLACK);
}
static void grid_draw(void) {
	for (int i = 0; i < 9; i++) dot_draw(i);
}
static int dot_at(double x, double y) {
	for (int i = 0; i < 9; i++)
		if (hypot(x - dot_x(i), y - dot_y(i)) <= HIT_R) return i;
	return -1;
}
static void dot_take(int d) {   /* D joined (and the dot between, if it's passed over); each shown at once, DU */
	if (d < 0 || used(d) || nseq >= 9) return;
	if (nseq) {
		int a = seq[nseq - 1], ra = a / 3, ca = a % 3, rd = d / 3, cd = d % 3;
		if ((ra + rd) % 2 == 0 && (ca + cd) % 2 == 0) {
			int m = (ra + rd) / 2 * 3 + (ca + cd) / 2;
			if (m != a && m != d && !used(m)) seq[nseq++] = m, dot_draw(m), update(drect(dot_x(m) - 34, dot_y(m) - 34, 68, 68), WF_DU, 0);
		}
	}
	seq[nseq++] = d;
	dot_draw(d);
	update(drect(dot_x(d) - 34, dot_y(d) - 34, 68, 68), WF_DU, 0);
}
static int grid_event(const Ev *e) {   /* a pattern drawn: 1 at the finger's lift (seq, nseq: it); 0 meanwhile */
	if (e->type == EV_DOWN) nseq = 0, dot_take(dot_at(e->x0, e->y0));
	else if (e->type == EV_MOVE) dot_take(dot_at(e->x, e->y));
	else if (e->type == EV_UP) return dot_take(dot_at(e->x, e->y)), nseq > 0;   /* (the lift's own place: a dot too) */
	return 0;
}

/* ---- the PIN's keypad (the lock's, the check's and the setting's; lock_pin only) ------------------------------------ */
/* (2026-11-14, the user's ticket #22: "add PIN security unlock"): 4 to 8 digits, then OK; Delete takes the last one.
 * Each digit shows as a dot at once (its row's own DU refresh), never the digit */
#define PIN_MIN 4
#define PIN_MAX 8
#define KEY_W 132.0
#define KEY_H 92.0
#define KEY_GAP 20.0
enum { HOT_K0 = 200, HOT_KDEL = 210, HOT_KOK = 211 };
static char pin[PIN_MAX + 1];
static int npin;
static double pin_y;   /* the dots' middle; the keys under it (each screen sets it) */
static void pin_clear(void) { memset(pin, 0, sizeof(pin)), npin = 0; }
static double key_x(int c) { return DW / 2 - KEY_W * 1.5 - KEY_GAP + c * (KEY_W + KEY_GAP); }
static double key_y(int r) { return pin_y + 50 + r * (KEY_H + KEY_GAP); }
static void pin_dots(void) {
	int n = npin > PIN_MIN ? npin : PIN_MIN;
	double gap = 46, x0 = DW / 2 - (n - 1) * gap / 2;
	round_rect(DW / 2 - 200, pin_y - 22, 400, 44, 8, WHITE);
	for (int i = 0; i < n; i++)
		if (i < npin) disc(x0 + i * gap, pin_y, 13, BLACK);
		else ring(x0 + i * gap, pin_y, 12, 3, GRAY);
}
static void key_ok_draw(void) {
	double x = key_x(2), y = key_y(3);
	round_rect(x - 4, y - 4, KEY_W + 8, KEY_H + 8, 24, WHITE);
	if (npin >= PIN_MIN) round_rect(x, y, KEY_W, KEY_H, 20, BLACK);
	else round_frame(x, y, KEY_W, KEY_H, 20, 2.5, LIGHT);
	text_box(SEMI, 13, x, y, KEY_W, KEY_H, CENTRE, npin >= PIN_MIN ? WHITE : GRAY, "OK");
}
static void pad_draw(void) {
	pin_dots();
	for (int k = 0; k < 12; k++) {
		int r = k / 3, c = k % 3;
		double x = key_x(c), y = key_y(r);
		if (k == 11) { key_ok_draw(); hot(HOT_KOK, x, y, KEY_W, KEY_H, 20); continue; }
		char l[8];
		int id = k == 9 ? HOT_KDEL : HOT_K0 + (k == 10 ? 0 : k + 1);
		snprintf(l, sizeof(l), "%d", k == 10 ? 0 : k + 1);
		round_frame(x, y, KEY_W, KEY_H, 20, 2.5, k == 9 ? LIGHT : BLACK);
		text_box(k == 9 ? SEMI : BOLD, k == 9 ? 11 : 17, x, y, KEY_W, KEY_H, CENTRE, BLACK, k == 9 ? "Delete" : l);
		hot(id, x, y, KEY_W, KEY_H, 20);
	}
}
static void pin_show(int ok_too) {   /* the dots (and OK, when it changes): their own DU refresh */
	pin_dots();
	update(drect(DW / 2 - 200, pin_y - 22, 400, 44), WF_DU, 0);
	if (ok_too) key_ok_draw(), update(drect(key_x(2) - 4, key_y(3) - 4, KEY_W + 8, KEY_H + 8), WF_DU, 0);
}
static int pad_event(const Ev *e) {   /* 1: OK with a PIN (pin, npin: it); 0 meanwhile */
	if (e->type != EV_TAP) return 0;
	int was = npin >= PIN_MIN;
	if (e->hot >= HOT_K0 && e->hot < HOT_K0 + 10 && npin < PIN_MAX) pin[npin++] = (char)('0' + e->hot - HOT_K0);
	else if (e->hot == HOT_KDEL && npin) pin[--npin] = 0;
	else if (e->hot == HOT_KOK && npin >= PIN_MIN) return 1;
	else return 0;
	pin_show(was != (npin >= PIN_MIN));
	return 0;
}

/* ---- the lock screen ------------------------------------------------------------------------------------------------ */
#define TRACK_X MARGIN
#define TRACK_W (DW - 2 * MARGIN)
#define TRACK_H 112.0
#define TRACK_Y (DH - 96 - TRACK_H)
#define KNOB_PAD 9.0
#define KNOB_W 150.0
#define KNOB_H (TRACK_H - 2 * KNOB_PAD)
#define REACH (TRACK_W - 2 * KNOB_PAD - KNOB_W)   /* how far the knob would go: a drag of 90% of it unlocks */
#define PLATE_W 560.0
#define PLATE_Y 300.0
#define PLATE_H 540.0
#define FAILS_MAX 5
#define LOCKOUT_MS 30000.0

static unsigned char *bg;   /* the sleep frame, blurred: W × H fb bytes; NULL: the plain lock */
int lock_blur = 1;          /* (rossini.h) */
static double woke_at, woke0;   /* the 10 s's start (0: asleep, not timing; a touch starts it again); the wake */
static int touched, reasserted, covered_said;  /* since the wake: a touch came; drawn again (REASSERT_MS); "covered" logged */
static double flashed_at;
static int drag, mode, fails;
static double locked_until;
static char msg[80];

static int sleep_frame(char *p, size_t n) {   /* our last sleep frame's file (ROSSINI_SLEEP_FRAME in previews) */
	const char *e = getenv("ROSSINI_SLEEP_FRAME");
	if (e) { snprintf(p, n, "%s", e); return exists(p); }
	if (!exists(SS_DIR "/.rossini")) return 0;   /* (not ours: Book cover mode, Amazon's own images) */
	DIR *d = opendir(SS_DIR);
	struct dirent *de;
	int found = 0;
	while (d && !found && (de = readdir(d)))
		if (!strncmp(de->d_name, "bg_ss", 5) && strstr(de->d_name, ".png")) snprintf(p, n, "%s/%s", SS_DIR, de->d_name), found = 1;
	if (d) closedir(d);
	return found;
}
static void bg_make(void) {   /* the sleep frame, blurred (at the wake: it's what the panel showed while asleep) */
	free(bg), bg = NULL;
	if (!lock_blur) return;   /* (Bitchit: the plain lock. The blurred frame ghosts badly on the PW4: the user, 2026-11-13) */
	char p[600];
	if (!sleep_frame(p, sizeof(p))) return;
	double t0 = now_ms();
	Gray g = image_load(p, W, H);
	if (g.px && g.w == W && g.h == H) bg = blur_backdrop(g.px, (size_t)g.w, 0, LOCK_FADE);
	else logm("lock: the sleep frame %s isn't the screen's size: the plain lock", p);
	gray_free(&g);
	if (bg) logm("lock: the sleep frame blurred in %.0f ms", now_ms() - t0);
}
static void time_and_date(void) {
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char hm[16], day[64];
	snprintf(hm, sizeof(hm), "%d:%02d", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_min);
	strftime(day, sizeof(day), "%A, %B %d", &tm);
	char *z = strstr(day, " 0");   /* ("November 05" → "November 5") */
	if (z) memmove(z + 1, z + 2, strlen(z + 2) + 1);
	if (mode == L_PIN) text_box(BOLD, 24, 0, 40, DW, 100, CENTRE, BLACK, hm);
	else if (mode == L_PATTERN) text_box(BOLD, 30, 0, 70, DW, 120, CENTRE, BLACK, hm);
	else text_box(BOLD, 46, 0, 150, DW, 150, CENTRE, BLACK, hm);
	text_box(SANS, 13, 0, mode == L_PIN ? 130 : mode == L_PATTERN ? 180 : 300, DW, 60, CENTRE, DARK, day);
}
#define PIN_PLATE_Y 210.0
#define PIN_PLATE_H 680.0
static void plate_msg(void) {   /* the line over the grid */
	const char *m = msg[0] ? msg : mode == L_PIN ? "Enter your PIN" : "Draw your pattern";
	text_box(SEMI, 12, (DW - PLATE_W) / 2, (mode == L_PIN ? PIN_PLATE_Y : PLATE_Y) + 10, PLATE_W, 60, CENTRE, BLACK, m);
}
static void lk_draw(void) {
	if (bg) for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, bg + (size_t)y * W, (size_t)W);
	else clear_screen(WHITE), time_and_date();
	if (mode == L_PIN) {
		pin_y = PIN_PLATE_Y + 110;
		round_rect((DW - PLATE_W) / 2, PIN_PLATE_Y, PLATE_W, PIN_PLATE_H, 40, WHITE);
		plate_msg();
		pad_draw();
		return;
	}
	if (mode == L_PATTERN) {
		grid_cy = PLATE_Y + 80 + GRID_GAP + 40;
		round_rect((DW - PLATE_W) / 2, PLATE_Y, PLATE_W, PLATE_H, 40, WHITE);
		plate_msg();
		grid_draw();
		return;
	}
	if (bg) round_rect(TRACK_X - 14, TRACK_Y - 14, TRACK_W + 28, TRACK_H + 28, TRACK_H / 2 + 14, WHITE);
	round_frame(TRACK_X, TRACK_Y, TRACK_W, TRACK_H, TRACK_H / 2, 3, BLACK);
	text_box(SEMI, 13, TRACK_X + KNOB_PAD + KNOB_W, TRACK_Y, TRACK_W - 2 * KNOB_PAD - KNOB_W, TRACK_H, CENTRE, BLACK,
		 "slide to unlock");
	double kx = TRACK_X + KNOB_PAD, ky = TRACK_Y + KNOB_PAD, cx = kx + KNOB_W / 2, cy = ky + KNOB_H / 2;
	round_rect(kx, ky, KNOB_W, KNOB_H, KNOB_H / 2, BLACK);
	line(cx - 28, cy, cx + 26, cy, 7, WHITE);   /* → */
	line(cx + 6, cy - 20, cx + 28, cy, 7, WHITE);
	line(cx + 6, cy + 20, cx + 28, cy, 7, WHITE);
}
static void unlock(void) {
	logm("lock: unlocked %.1f s after the wake", woke0 > 0 ? (now_ms() - woke0) / 1000 : 0);
	woke_at = 0, fails = 0, msg[0] = 0, nseq = 0;
	pin_clear();
	free(bg), bg = NULL;
	pop();
	redraw(RD_FAST);   /* (the app under it at once, GL16: no flash, which made ghosting worse here: 2026-11-11) */
}
int lock_open(const char *why) {   /* (rossini.h) */
	if (top() != &lock_screen) return 0;
	logm("lock: opened without unlocking: %s", why);
	unlock();
	return 1;
}
static void plate_refresh(void) {   /* the grid cleared and the line over it: GL16 (the dots' DU leftovers go) */
	nseq = 0;
	if (mode == L_PIN) {
		pin_clear();
		round_rect((DW - PLATE_W) / 2 + 20, PIN_PLATE_Y + 6, PLATE_W - 40, 70, 20, WHITE);
		plate_msg();
		pad_draw();
		update(drect((DW - PLATE_W) / 2, PIN_PLATE_Y, PLATE_W, PIN_PLATE_H), WF_GL16, 0);
		return;
	}
	round_rect((DW - PLATE_W) / 2 + 20, PLATE_Y + 6, PLATE_W - 40, 70, 20, WHITE);
	plate_msg();
	grid_draw();
	update(drect((DW - PLATE_W) / 2, PLATE_Y, PLATE_W, PLATE_H), WF_GL16, 0);
}
static int on_knob(double x, double y) {
	double kx = TRACK_X + KNOB_PAD;
	return x >= kx - 30 && x <= kx + KNOB_W + 30 && y >= TRACK_Y - 40 && y <= TRACK_Y + TRACK_H + 40;
}
static void lk_event(const Ev *e) {
	if (mode == L_PIN) {
		if (e->type == EV_DOWN) touched = 1;
		if (now_ms() < locked_until) return;
		if (e->type == EV_DOWN && woke_at > 0) woke_at = now_ms();   /* (trying: more time) */
		if (!pad_event(e)) return;
		if (code_ok(FPIN, pin)) { unlock(); return; }
		fails++;
		logm("lock: a wrong PIN (%d in a row)", fails);
		if (fails >= FAILS_MAX) locked_until = now_ms() + LOCKOUT_MS, fails = 0, snprintf(msg, sizeof(msg), "Wait 30 seconds");
		else snprintf(msg, sizeof(msg), "Wrong PIN: try again");
		plate_refresh();
		return;
	}
	if (mode == L_PATTERN) {
		if (e->type == EV_DOWN) touched = 1;
		if (now_ms() < locked_until) return;
		if (e->type == EV_DOWN && woke_at > 0) woke_at = now_ms();   /* (trying: more time) */
		if (!grid_event(e)) return;
		if (nseq >= 4 && pattern_ok(seq, nseq)) { unlock(); return; }
		fails++;
		logm("lock: a wrong pattern (%d in a row)", fails);
		if (fails >= FAILS_MAX) locked_until = now_ms() + LOCKOUT_MS, fails = 0, snprintf(msg, sizeof(msg), "Wait 30 seconds");
		else snprintf(msg, sizeof(msg), "Wrong pattern: try again");
		plate_refresh();
		return;
	}
	if (e->type == EV_DOWN) {
		drag = on_knob(e->x0, e->y0);
		touched = 1;
		if (woke_at > 0) woke_at = now_ms();   /* (any touch: the 10 s again) */
		logm("lock: a touch at %.0f,%.0f %.1f s after the wake%s", e->x0, e->y0, woke0 > 0 ? (now_ms() - woke0) / 1000 : 0,
		     drag ? " (the knob)" : ": drawn again");
		if (!drag && now_ms() - flashed_at >= FLASH_GAP_MS) flashed_at = now_ms(), redraw(RD_FLASH);   /* (can't they see it?) */
	} else if (e->type == EV_UP && drag) {
		drag = 0;
		if (e->x - e->x0 < REACH * 0.9 || fabs(e->y - e->y0) > TRACK_H * 1.5) return;   /* (short, or not sideways) */
		unlock();
	}   /* (taps, swipes, holds, keys: nothing; the UP's SWIPE after a pop goes nowhere: ui.c) */
}
static void lk_tick(void) {   /* (each second) the wait over; not unlocked in time after a wake: back to sleep */
	if (locked_until > 0 && now_ms() >= locked_until) {
		locked_until = 0, msg[0] = 0;
		if (top() == &lock_screen && (mode == L_PATTERN || mode == L_PIN)) plate_refresh();
	}
	if (woke_at > 0 && x_obscured()) {   /* (X: a window over ours — fully or a modal dialog like pillowAlert/power-hold —
		so no touch can reach us: never drawn over it, never back to sleep; fully covered closes us via COVERED_WAKE_MS,
		partly covered stays visible and tappable until dismissed, then vis 0 restores the lock cleanly) */
		if (!covered_said && now_ms() - woke0 >= 1500)   /* (each wake: X gives it back ~0.1–0.5 s after power 0) */
			covered_said = 1, logm("lock: our window is %s (X) %.1f s after the wake: not drawn again, no sleep in 10 s",
					       x_covered() ? "covered" : "partly covered", (now_ms() - woke0) / 1000);
		woke_at = now_ms();   /* (seen again: the full 10 s from then) */
		return;
	}
	if (woke_at > 0 && !touched && !reasserted && now_ms() - woke0 >= REASSERT_MS) {
		reasserted = 1, flashed_at = now_ms();
		logm("lock: untouched %.1f s after the wake: drawn again (GC16)", (now_ms() - woke0) / 1000);
		redraw(RD_FULL);
	}
	if (woke_at <= 0 || drag || now_ms() - woke_at < LOCK_IDLE_MS) return;
	woke_at = 0;
	logm("lock: not unlocked in %.0f s: back to sleep", LOCK_IDLE_MS / 1000);
	player_sleep_kindle();
}
/* (player_ui.h; here since 2026-11-12, from player_ui.c) the Kindle to sleep. SSH's hold (preventScreenSaver) makes powerd ignore the button, so SSH stops first, as its own button watcher does
 * (sshd/sshd.sh button); KSSH_SLEEP: back on at the wake (without it SSH stayed off, until 2026-11-12). Only if SSH runs
 * (2026-11-16): the CyberSlate holds the button all the time now (powermenu.c), its hold is let go here, and taken
 * again at the wake (powerkey_rehold). No wait between the two (a `sleep 1` until 2026-11-16: powerd's syslog has
 * the press 80 ms after the hold's end, the sleep screen 10 ms later) */
void player_sleep_kindle(void) {
	powerkey_quiet();   /* (shell.c: the hold isn't taken again while this lets it go) */
	run_bg(env_or("ROSSINI_PAUSE_SLEEP_CMD",
		      "if [ \"$(lipc-get-prop com.lab126.powerd preventScreenSaver)\" = 1 ]; then"
		      " [ -f /var/run/kssh.pid ] && [ -f /mnt/us/sshd/sshd.sh ] && KSSH_SLEEP=1 sh /mnt/us/sshd/sshd.sh stop >/dev/null 2>&1;"
		      " lipc-set-prop com.lab126.powerd preventScreenSaver 0; fi;"
		      " [ \"$(lipc-get-prop -s com.lab126.powerd state)\" = active ] && lipc-set-prop com.lab126.powerd powerButton 1"));
}
static int lock_up;   /* the lock is on the stack (on top, or something pushed over it while asleep) */
static void lk_leave(void) { lock_up = 0, unlink(LOCK_SHOWN); }
int lock_showing(void) { return lock_up; }   /* (rossini.h) */
static void lk_enter(void) {
	lock_up = 1;
	drag = 0, nseq = 0, mode = lock_mode();
	pin_clear();
	if (locked_until <= now_ms()) msg[0] = 0;
	if (getenv("KAPPS_PREVIEW")) bg_make();   /* (previews: ROSSINI_SLEEP_FRAME's) */
}
/* on top again (2026-11-16: the power button's shortcuts were over it; only the top screen ticks, so its 10 s ran out
 * meanwhile and it slept the Kindle as they closed): the 10 s from now */
static void lk_resume(void) {
	if (woke_at > 0) woke_at = now_ms();
}
Screen lock_screen = {.name = "lock", .enter = lk_enter, .leave = lk_leave, .draw = lk_draw, .event = lk_event, .tick = lk_tick,
		      .resume = lk_resume, .moves = 1, .no_home = 1};   /* (no_home: the lock is never left by a swipe up) */

static void lock_to_top(const char *when) {   /* (a card pushed over the lock: closed, the lock on top again; never two locks) */
	for (int n = depth(); lock_up && top() != &lock_screen && n > 1; n--) {
		logm("lock: %s was over the lock %s: closed", top()->name ? top()->name : "a screen", when);
		pop();
	}
}
/* power 1 (going to sleep, Apps mode): on top, unseen till the wake */
void lock_arm(void) {
	if (!lock_wanted()) return;
	lock_to_top("at the sleep");
	woke_at = 0, drag = 0, nseq = 0;
	free(bg), bg = NULL;   /* (the frame of this sleep isn't drawn yet: made again at the wake) */
	if (top() != &lock_screen) push(&lock_screen), logm("lock: armed for the wake");
	else mode = lock_mode();
}
/* power 0 (the wake), or started locked: the time to unlock starts */
void lock_woke(void) {
	lock_to_top("at the wake");   /* (pushed while asleep: a card) */
	if (top() == &lock_screen) {
		bg_make(), woke_at = woke0 = now_ms(), drag = 0, nseq = 0, touched = reasserted = covered_said = 0, redraw(RD_FULL);
		char b[16];
		snprintf(b, sizeof(b), "%d\n", (int)getpid());
		write_file(LOCK_SHOWN, b);   /* (sleepscreen.c: a sleep now keeps the last frame) */
	}
	else if (lock_wanted()) logm("lock: the wake found %s on top, not the lock", top() && top()->name ? top()->name : "?");
}

/* ---- Apps › Utilities › Unlock ----------------------------------------------------------------------------------------- */
static const struct { const char *name, *what; } MODES[] = {
	{"None", "A wake shows what was open, at once."},
	{"Slide", "Slide the knob across to open. A bump in a bag does nothing: back to sleep in 10 s."},
	{"Pattern", "Join at least 4 of 9 dots, as on Android. Wrong 5 times: a 30 s wait."},
	{"PIN", "4 to 8 digits, then OK. Wrong 5 times: a 30 s wait."},
};
static const char *MODE_ID[] = {"none", "slide", "pattern", "pin"};
enum { HOT_MODE0 = 10, HOT_CHANGE = 20 };
enum { CK_CHANGE = 10 };
static int check_for;   /* what the check is for: a mode to go to (the code deleted, or a new one set), CK_CHANGE (a new
			 * one of the same kind) */
static int set_kind;    /* what unlock_set_screen sets: L_PATTERN or L_PIN */
#define CARD_Y (HEADER_H + 90)
#define SET_PLATE_Y (HEADER_H + 140)
#define CARD_H (lock_pin ? 138.0 : 150.0)
static int nmodes(void) { return lock_pin ? 4 : 3; }
static int code_mode(int m) { return m == L_PATTERN || m == L_PIN; }
static void un_draw(void) {
	clear_screen(WHITE);
	header("Unlock", NULL, 0);
	int apps = ourside_on(), cur = lock_mode();
	text_box(SANS, 10.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 56, LEFT, apps ? DARK : GRAY,
		 apps ? "What a wake asks for" : "With Start up › Apps only (Kindle mode: Amazon's)");
	for (int i = 0; i < nmodes(); i++) {
		double y = CARD_Y + i * (CARD_H + 18), x = MARGIN, w = DW - 2 * MARGIN;
		int on = cur == i;
		round_frame(x, y, w, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 46, 16, 3, BLACK);
		if (on) disc(x + 46, y + 46, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 16, w - 110, 60, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + (lock_pin ? 62 : 72), w - 110, lock_pin ? 2 : 3, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, w, CARD_H, 20);
	}
	if (code_mode(cur))
		button(HOT_CHANGE, MARGIN, CARD_Y + nmodes() * (CARD_H + 18) + 10, DW - 2 * MARGIN, 84,
		       cur == L_PIN ? "Change the PIN" : "Change the pattern", 0);
	char forgot[200];   /* (the program's secrets folder, Bitchit's /var/local/chit-lock; not ROSSINI_SECRETS: the Mac's tests) */
	if (lock_pin)
		snprintf(forgot, sizeof(forgot), "Forgot it? Over SSH, delete %s/unlock-pattern or unlock-pin: it's Slide again.",
			 secrets_default);
	else snprintf(forgot, sizeof(forgot), "Forgot the pattern? Over SSH, delete %s/unlock-pattern: it's Slide again.", secrets_default);
	text_wrap(SANS, 9.5, MARGIN, DH - 130, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY, forgot);
}
static void un_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot == HOT_CHANGE) { check_for = CK_CHANGE; push(&unlock_check_screen); }
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + nmodes()) {
		int m = e->hot - HOT_MODE0, cur = lock_mode();
		if (m == cur) return;
		if (code_mode(cur)) { check_for = m; push(&unlock_check_screen); return; }   /* (the pattern or PIN first) */
		if (code_mode(m)) { set_kind = m; push(&unlock_set_screen); return; }   /* (always a new one) */
		set_mode(MODE_ID[m]);
		redraw(RD_FAST);
	}
}
static void un_enter(void) {   /* a pattern (PIN) kept while Pattern (PIN) is off: deleted (it might be forgotten by the next use) */
	int m = lock_mode();
	if (getenv("KAPPS_LOCK_MODE")) return;
	if (m != L_PATTERN && pattern_stored(NULL, 0, NULL, 0)) pattern_delete("Pattern is off");
	if (lock_pin && m != L_PIN && code_stored(F_PIN, NULL, 0, NULL, 0)) code_delete(F_PIN, "PIN is off");
}
Screen unlock_screen = {.name = "unlock", .enter = un_enter, .draw = un_draw, .event = un_event, .no_home = 1};

/* the pattern (PIN) asked for before leaving Pattern (PIN: then deleted) or changing it;
 * wrong FAILS_MAX times: LOCKOUT_MS */
static char ck_msg[80];
static int ck_fails, ck_kind;   /* the code asked for: L_PATTERN or L_PIN */
static double ck_until;
static void ck_draw(void) {
	clear_screen(WHITE);
	const char *k = ck_kind == L_PIN ? "PIN" : "pattern";
	char t[64], ask[64];
	if (check_for == CK_CHANGE) snprintf(t, sizeof(t), "Change the %s", k);
	else if (code_mode(check_for)) snprintf(t, sizeof(t), "Use a %s", check_for == L_PIN ? "PIN" : "pattern");
	else snprintf(t, sizeof(t), "Turn off the %s", k);
	header(t, NULL, 0);
	snprintf(ask, sizeof(ask), ck_kind == L_PIN ? "Enter %sPIN" : "Draw %spattern", "your current ");
	text_box(SEMI, 13, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 60, CENTRE, BLACK, ck_msg[0] ? ck_msg : ask);
	if (!ck_msg[0] && check_for != CK_CHANGE)
		text_box(SANS, 10, MARGIN, HEADER_H + 100, DW - 2 * MARGIN, 40, CENTRE, DARK,
			 check_for == L_NONE ? "Then it's deleted, and a wake asks for nothing"
			 : check_for == L_SLIDE ? "Then it's deleted, and a wake asks for a slide"
			 : "Then a new one, and this one is deleted");
	if (ck_kind == L_PIN) { pin_y = SET_PLATE_Y + 70; pad_draw(); return; }
	grid_cy = SET_PLATE_Y + 60 + GRID_GAP + 40;
	grid_draw();
}
static void ck_passed(void) {
	nseq = 0, ck_fails = 0, memset(seq, 0, sizeof(seq)), pin_clear();
	if (check_for == CK_CHANGE) { set_kind = ck_kind; replace_top(&unlock_set_screen); redraw(RD_FAST); return; }
	if (code_mode(check_for)) { set_kind = check_for; replace_top(&unlock_set_screen); redraw(RD_FAST); return; }   /* (the
		other kind: this one deleted once the new one is saved) */
	code_delete(ck_kind == L_PIN ? FPIN : FPAT, "turned off");
	set_mode(MODE_ID[check_for]);
	pop();
	redraw(RD_FAST);
}
static void ck_wrong(void) {
	const char *k = ck_kind == L_PIN ? "PIN" : "pattern";
	logm("lock: a wrong %s at %s (%d in a row)", k, "Unlock", ++ck_fails);
	if (ck_fails >= FAILS_MAX) ck_until = now_ms() + LOCKOUT_MS, ck_fails = 0, snprintf(ck_msg, sizeof(ck_msg), "Wait 30 seconds");
	else snprintf(ck_msg, sizeof(ck_msg), "Wrong %s: try again", k);
	nseq = 0, pin_clear();
	redraw(RD_FAST);
}
static void ck_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (now_ms() < ck_until) return;
	if (ck_kind == L_PIN) {
		if (!pad_event(e)) return;
		if (code_ok(FPIN, pin)) ck_passed();
		else ck_wrong();
		return;
	}
	if (!grid_event(e)) return;
	if (nseq >= 4 && pattern_ok(seq, nseq)) ck_passed();
	else ck_wrong();
}
static void ck_tick(void) {
	if (ck_until > 0 && now_ms() >= ck_until) ck_until = 0, ck_msg[0] = 0, redraw(RD_FAST);
}
static void ck_enter(void) {
	nseq = 0, pin_clear();
	ck_kind = lock_mode();
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_LOCK_MODE") && !strcmp(getenv("KAPPS_LOCK_MODE"), "pin") && lock_pin) ck_kind = L_PIN;
	if (ck_until <= now_ms()) ck_msg[0] = 0;
}
static void ck_leave(void) { pin_clear(); }
Screen unlock_check_screen = {.name = "unlock-check", .enter = ck_enter, .leave = ck_leave, .draw = ck_draw, .event = ck_event,
			      .tick = ck_tick, .moves = 1, .no_home = 1};   /* (a stroke from the grid's bottom row is the pattern's) */
/* the pattern (PIN) set: drawn (typed) twice, the same; then saved and the mode Pattern (PIN); the other kind's deleted */
static int first[9], nfirst;
static char first_pin[PIN_MAX + 1], set_msg[80];
static void st_draw(void) {
	clear_screen(WHITE);
	header(set_kind == L_PIN ? "PIN" : "Pattern", NULL, 0);
	if (set_kind == L_PIN) {
		text_box(SEMI, 13, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 60, CENTRE, BLACK,
			 set_msg[0] ? set_msg : first_pin[0] ? "Enter it again" : "Choose a PIN: 4 to 8 digits");
		pin_y = SET_PLATE_Y + 70;
		pad_draw();
		return;
	}
	text_box(SEMI, 13, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 60, CENTRE, BLACK,
		 set_msg[0] ? set_msg : nfirst ? "Draw it again" : "Draw a pattern: at least 4 dots");
	grid_cy = SET_PLATE_Y + 60 + GRID_GAP + 40;
	grid_draw();
}
static void st_redo(const char *m) {   /* the message, the grid cleared: GL16 */
	snprintf(set_msg, sizeof(set_msg), "%s", m);
	nseq = 0;
	redraw(RD_FAST);
}
static void st_pin_event(const Ev *e) {
	if (!pad_event(e)) return;
	if (!first_pin[0]) {
		snprintf(first_pin, sizeof(first_pin), "%s", pin), set_msg[0] = 0, pin_clear();
		redraw(RD_FAST);
		return;
	}
	if (strcmp(first_pin, pin)) {
		memset(first_pin, 0, sizeof(first_pin)), pin_clear();
		st_redo("They didn't match: choose a new PIN");
		return;
	}
	int ok = code_save(FPIN, pin) == 0;
	memset(first_pin, 0, sizeof(first_pin)), pin_clear();
	if (!ok) { st_redo("Couldn't save it: try again"); return; }
	pattern_delete("a PIN instead");
	set_mode("pin");
	logm("lock: a new PIN saved");
	pop();
}
static void st_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (set_kind == L_PIN) { st_pin_event(e); return; }
	if (!grid_event(e)) return;
	if (nseq < 4) { st_redo(nfirst ? "At least 4 dots: draw it again" : "At least 4 dots: draw a pattern"); return; }
	if (!nfirst) {
		memcpy(first, seq, sizeof(seq)), nfirst = nseq, set_msg[0] = 0;
		st_redo("Draw it again");
		return;
	}
	if (nseq != nfirst || memcmp(first, seq, sizeof(int) * (size_t)nseq)) {
		nfirst = 0;
		st_redo("They didn't match: draw a new pattern");
		return;
	}
	if (pattern_save(seq, nseq) != 0) { nfirst = 0; st_redo("Couldn't save it: try again"); return; }
	nfirst = 0, nseq = 0;
	memset(first, 0, sizeof(first)), memset(seq, 0, sizeof(seq));
	if (lock_pin) code_delete(FPIN, "a pattern instead");
	set_mode("pattern");
	logm("lock: a new pattern saved");
	pop();
}
static void st_enter(void) {
	nfirst = 0, nseq = 0, set_msg[0] = 0, memset(first_pin, 0, sizeof(first_pin)), pin_clear();
	if (!code_mode(set_kind) || !lock_pin) set_kind = L_PATTERN;
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_LOCK_MODE") && !strcmp(getenv("KAPPS_LOCK_MODE"), "pin") && lock_pin) set_kind = L_PIN;
}
static void st_leave(void) { memset(first_pin, 0, sizeof(first_pin)), pin_clear(); }
Screen unlock_set_screen = {.name = "unlock-set", .enter = st_enter, .leave = st_leave, .draw = st_draw, .event = st_event, .moves = 1,
			    .no_home = 1};

/* the tile: a padlock */
void icon_unlock(double cx, double cy, double s, int g) {
	int bg_ = g == WHITE ? BLACK : WHITE;
	double w = s * 0.50, h = s * 0.38, x = cx - w / 2, y = cy - h / 2 + s * 0.12;
	ring(cx, y, s * 0.16, s * 0.07, g);
	round_rect(x, y, w, h, s * 0.06, g);
	disc(cx, y + h * 0.42, s * 0.05, bg_);
	line(cx, y + h * 0.42, cx, y + h * 0.72, s * 0.04, bg_);
}
