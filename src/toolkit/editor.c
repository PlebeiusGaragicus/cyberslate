/*
 * editor.c — the text editor: wrapped text in an area of the screen, edited
 * with the on-screen keyboard (keyboard.c) and the dictionary (dict.c). Notes
 * uses it full-screen, BookChat as its message box. One editor at a time.
 *
 * The text wraps at word boundaries; tap it to move the cursor (and to bring
 * the keyboard back), swipe it or use the page keys to scroll. Each keystroke
 * repaints only the lines that changed, with DU (fast, 1-bit); a GL16 refresh
 * of what was touched follows once typing pauses for a second, which brings
 * back the antialiasing. Sentences start with a capital; two spaces after a
 * word make ". ". Words: the strip above the keyboard shows what a space will
 * type (bold: the word as typed, or the dictionary's correction of it, decoded
 * from where the fingers landed) with the typed word in quotes and another
 * candidate or a completion beside it; tap one to take it. A space or
 * punctuation commits the correction; a backspace straight after undoes it and
 * teaches the dictionary the typed word (as does tapping it in quotes). A swipe
 * across the letters types the word its path matches best (dict_swipe), with a
 * space before it after a word or punctuation; the strip offers the next two; a
 * backspace right after deletes the whole word; a letter typed right after
 * starts a new word. Tapping a word (or sliding the cursor onto it along the
 * space bar) fills the strip with other words for it: ones a swipe of it could
 * have meant, and spellings near it; tap one to replace the word. Double-tap or
 * hold a word to select it: the selection is inverted, with handles to drag at
 * both ends; the strip then has Cut, Copy, Paste; typing, a swipe or backspace
 * replaces it. On a blank spot the strip offers Paste.
 * A physical keyboard (EV_TYPE, e.g. over Bluetooth) types as is, with no autocorrect, and
 * the on-screen keyboard steps aside while it's connected. Tab switches between typing (the cursor) and reading,
 * where Up and Down scroll (the text, or the host's view: BookChat's transcript); any other key types again.
 * An editor opened over another screen's keeps the covered one's text and state, and restores
 * them when it closes (keep_covered, back_to_covered).
 */
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "dict.h"
#include "editor.h"
#include "keyboard.h"

#define CAP ED_CAP

static EdOpts eo;
static char *buf;
static int hide_asked;   /* (KB_HIDE came: the keyboard goes once the batch is applied) */
static int len, cur, dirty, readonly;
static double last_edit;

/* ---- layout: wrapped lines as byte ranges ------------------------------------------------------- */
typedef struct { int s, e; } Line;
static Line *lines;
static int nlines, lcap, vtop, kb_on;
static double LH;

#define TXT_X (eo.x)
#define TXT_Y (eo.y)
#define TXT_W (eo.w)
#define PT (eo.pt)
/* kb_on: editing (the cursor shows); osk(): the on-screen keyboard with it, unless a physical keyboard is connected */
static int osk(void) { return kb_on && !hw_keyboard; }
static double txt_bottom(void) { return osk() ? eo.bottom_kb : eo.bottom; }
/* + a little: an area made exactly N lines tall (BookChat's box) can divide to N - 0.0000001 on a scaled
 * canvas (when LH isn't a whole number), so a 1-line box would otherwise show no text at all */
static int nvis(void) { return (int)((txt_bottom() - TXT_Y) / LH + 0.01); }

static double wsub(int s, int e) {
	static char t[4096];
	int n = e - s < (int)sizeof(t) - 1 ? e - s : (int)sizeof(t) - 1;
	memcpy(t, buf + s, n);
	t[n] = 0;
	return text_w(SANS, PT, t);
}
static int next_char(int i) {
	i++;
	while (i < len && ((unsigned char)buf[i] & 0xC0) == 0x80) i++;
	return i;
}
static int prev_char(int i) {
	if (i <= 0) return 0;
	i--;
	while (i > 0 && ((unsigned char)buf[i] & 0xC0) == 0x80) i--;
	return i;
}
static int lay_valid, lay_lo = -1, lay_hi = -1, lay_delta;
static double lay_w, lay_pt;

static void wrap_into(int s, int e, Line **out, int *no, int *cap) {   /* one paragraph into OUT */
	int ls = s, p = s;
	double x = 0, sp = text_w(SANS, PT, " ");
#define PUSH_LINE(a, b) do { \
	if (*no == *cap) { *cap = *cap ? *cap * 2 : 64; *out = realloc(*out, sizeof(Line) * (size_t)*cap); } \
	(*out)[(*no)++] = (Line){(a), (b)}; \
} while (0)
	while (p < e) {
		int we = p, se;
		while (we < e && buf[we] != ' ') we++;
		se = we;
		while (se < e && buf[se] == ' ') se++;
		double ww = wsub(p, we);
		if (x > 0 && x + ww > TXT_W) { PUSH_LINE(ls, p); ls = p; x = 0; }
		if (ww > TXT_W) {   /* a word longer than the line: break it anywhere */
			int q = p;
			while (q < we) {
				int nq = next_char(q);
				if (wsub(ls, nq) > TXT_W && q > ls) { PUSH_LINE(ls, q); ls = q; }
				q = nq;
			}
			x = wsub(ls, we);
		} else x += ww;
		x += (se - we) * sp;
		p = se;
	}
	PUSH_LINE(ls, e);
#undef PUSH_LINE
}
static void layout(void) {
	nlines = 0;
	int i = 0;
	for (;;) {
		int e = i;
		while (e < len && buf[e] != '\n') e++;
		wrap_into(i, e, &lines, &nlines, &lcap);
		if (e >= len) break;
		i = e + 1;
	}
	lay_valid = 1, lay_lo = -1, lay_hi = -1, lay_delta = 0, lay_w = TXT_W, lay_pt = PT;
}
static int line_of(int pos);
static void lay_note_edit(int s, int e, int delta) {   /* record a buffer edit for incremental paragraph re-wrap */
	if (!lay_valid) return;
	if (lay_lo < 0) lay_lo = s, lay_hi = e, lay_delta = delta;
	else lay_valid = 0;   /* (multiple edits before layout_sync: full re-wrap) */
}
static void layout_sync(void) {   /* re-wrap only the edited paragraph(s), or full layout if geometry/state invalidated */
	if (!lay_valid || nlines <= 0 || lay_w != TXT_W || lay_pt != PT) { layout(); return; }
	if (lay_lo < 0) return;
	int a = line_of(lay_lo);
	while (a > 0 && lines[a - 1].e == lines[a].s) a--;
	int b = line_of(lay_hi);
	while (b + 1 < nlines && lines[b].e == lines[b + 1].s) b++;
	int ps = lines[a].s, pe = lines[b].e + lay_delta;
	if (ps < 0 || pe < ps || pe > len) { layout(); return; }
	Line *tmp = NULL;
	int nt = 0, tcap = 0;
	int i = ps;
	for (;;) {
		int e = i;
		while (e < pe && buf[e] != '\n') e++;
		wrap_into(i, e, &tmp, &nt, &tcap);
		if (e >= pe) break;
		i = e + 1;
	}
	int old_n = b - a + 1, new_total = nlines - old_n + nt;
	if (new_total > lcap) {
		while (lcap < new_total) lcap = lcap ? lcap * 2 : 256;
		lines = realloc(lines, sizeof(Line) * (size_t)lcap);
	}
	int tail = nlines - (b + 1);
	if (tail > 0) memmove(&lines[a + nt], &lines[b + 1], sizeof(Line) * (size_t)tail);
	memcpy(&lines[a], tmp, sizeof(Line) * (size_t)nt);
	free(tmp);
	nlines = new_total;
	for (int k = a + nt; k < nlines; k++) lines[k].s += lay_delta, lines[k].e += lay_delta;
	lay_lo = -1, lay_hi = -1, lay_delta = 0;
}
static int line_of(int pos) {   /* the last line starting at or before pos */
	int lo = 0, hi = nlines - 1;
	while (lo < hi) {
		int m = (lo + hi + 1) / 2;
		if (lines[m].s <= pos) lo = m;
		else hi = m - 1;
	}
	return lo;
}
static void keep_cursor_visible(void) {
	int l = line_of(cur), n = nvis();
	if (l < vtop) vtop = l;
	if (l >= vtop + n) vtop = l - n + 1;
	if (vtop > nlines - 1) vtop = nlines - 1;
	if (vtop < 0) vtop = 0;
}

/* ---- drawing: one slot per visible line; only changed slots are repainted -------------------------- */
static int sel_s = -1, sel_e = -1;   /* the selection [s, e) */
#define SEL (sel_s >= 0 && sel_s < sel_e)
static int tapword;                  /* the cursor was put on a word: the strip suggests for that word */
enum { SM_WORDS, SM_SEL, SM_TAPWORD, SM_PASTE };
static int strip_mode;
static int drag_handle, dragged;     /* 1 the start's handle, 2 the end's, while one is dragged */
static double grab_dy;               /* the finger's distance below the middle of the handle's line */
static double last_tap_ms, last_tap_x, last_tap_y;
static void word_around(int p, int *ws, int *we);

#define MAXVIS 40
static uint64_t sig[MAXVIS];
static Rect settle;   /* DU-refreshed since the last GL16 */

static uint64_t slot_sig(int l) {
	uint64_t h = 1469598103934665603ULL;
	if (SEL)   /* a handle's knob hangs out of its line, into this slot */
		for (int i = 0; i < 2; i++) {
			int hl = line_of(i ? sel_e : sel_s);
			if (hl == l - 1 || hl == l + 1) h ^= (uint64_t)((i ? sel_e : sel_s) + 5 + 1000 * i + 99 * (hl - l)) * 0xD6E8FEB86659FD93ULL;
		}
	if (l >= nlines) return h == 1469598103934665603ULL ? 1 : h;
	for (int i = lines[l].s; i < lines[l].e; i++) h = (h ^ (unsigned char)buf[i]) * 1099511628211ULL;
	int lc = kb_on && !SEL && line_of(cur) == l;
	h ^= lc ? (uint64_t)(cur - lines[l].s + 1) * 0x9E3779B97F4A7C15ULL : 0;
	if (SEL && sel_s <= lines[l].e && sel_e >= lines[l].s)   /* the selection's part of this line */
		h ^= ((uint64_t)(sel_s - lines[l].s + 7) * 0xC2B2AE3D27D4EB4FULL) ^ ((uint64_t)(sel_e - lines[l].s + 3) * 0x165667B19E3779F9ULL);
	return h;
}
static double handle_x(int pos) { return TXT_X + wsub(lines[line_of(pos)].s, pos); }
/* a selection handle: a bar through the line and a teardrop knob that hangs out of it, down and away
 * from the selection (up on the last visible line), into the next line's slot; the finger grabs the knob */
#define KNOB_R 17
static int knob_up(int pos) { return line_of(pos) - vtop + 1 >= nvis(); }
static void handle_knob(int pos, int end, double *x, double *y) {
	int k = line_of(pos) - vtop;
	*x = handle_x(pos) + (end ? KNOB_R : -KNOB_R);
	*y = knob_up(pos) ? TXT_Y + k * LH - KNOB_R : TXT_Y + (k + 1) * LH + KNOB_R;
}
/* the parts of the handles that fall in slot K */
static void draw_handles(int k) {
	if (!SEL) return;
	Rect old = current_clip();
	set_clip(drect(eo.fx, TXT_Y + k * LH, eo.fw, LH));
	for (int i = 0; i < 2; i++) {
		int p = i ? sel_e : sel_s, hk = line_of(p) - vtop, up = knob_up(p);
		if (hk < k - 1 || hk > k + 1) continue;
		double x = handle_x(p) + (i ? 1 : -1), kx, ky, edge = TXT_Y + (hk + !up) * LH;
		handle_knob(p, i, &kx, &ky);
		double cx = i ? x : x - KNOB_R, cy = up ? edge - KNOB_R : edge;   /* the corner square, top left */
		line(x, TXT_Y + hk * LH + 3, x, TXT_Y + (hk + 1) * LH - 3, 4, BLACK);
		disc(kx, ky, KNOB_R + 2.5, WHITE);   /* (an outline, seen over an inverted line) */
		fill_rect(cx - (i ? 0 : 2.5), cy - (up ? 2.5 : 0), KNOB_R + 2.5, KNOB_R + 2.5, WHITE);
		disc(kx, ky, KNOB_R, BLACK);
		fill_rect(cx, cy, KNOB_R, KNOB_R, BLACK);
	}
	set_clip(old);
}
static void draw_line(int l, double y);
static void draw_slot(int k) {
	int l = vtop + k;
	double y = TXT_Y + k * LH;
	fill_rect(eo.fx, y, eo.fw, LH, WHITE);
	sig[k] = slot_sig(l);
	if (l < nlines) draw_line(l, y);
	draw_handles(k);
}
static void draw_line(int l, double y) {
	static char t[4096];
	int n = lines[l].e - lines[l].s;
	if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
	memcpy(t, buf + lines[l].s, n);
	t[n] = 0;
	text(SANS, PT, TXT_X, y + 2, BLACK, t);
	if (SEL && sel_s <= lines[l].e && sel_e >= lines[l].s) {   /* inverted (the handles: draw_handles) */
		int a = sel_s > lines[l].s ? sel_s : lines[l].s, b = sel_e < lines[l].e ? sel_e : lines[l].e;
		double x0 = TXT_X + wsub(lines[l].s, a), x1 = TXT_X + wsub(lines[l].s, b);
		if (b > a) {
			fill_rect(x0 - 1, y + 1, x1 - x0 + 2, LH - 2, BLACK);
			static char u[4096];
			snprintf(u, sizeof(u), "%.*s", b - a, buf + a);
			text(SANS, PT, x0, y + 2, WHITE, u);
		}
		return;
	}
	if (kb_on && !SEL && line_of(cur) == l) {
		double cx = TXT_X + wsub(lines[l].s, cur);
		fill_rect(cx - 1, y + 5, 3, LH - 8, BLACK);
	}
}
static void draw_text_area(void) {
	fill_rect(eo.fx, TXT_Y, eo.fw, txt_bottom() - TXT_Y, WHITE);
	int n = nvis();
	for (int k = 0; k < n && k < MAXVIS; k++) draw_slot(k);
}
/* after an edit or a cursor move: repaint the lines that differ, DU */
static void refresh_text(int full) {
	Rect r = {0, 0, 0, 0};
	int n = nvis();
	if (full) {
		draw_text_area();
		r = drect(eo.fx, TXT_Y, eo.fw, txt_bottom() - TXT_Y);
	} else
		for (int k = 0; k < n && k < MAXVIS; k++)
			if (slot_sig(vtop + k) != sig[k]) {
				draw_slot(k);
				r = rect_union(r, drect(eo.fx, TXT_Y + k * LH, eo.fw, LH));
			}
	if (rect_empty(r)) return;
	update(r, WF_DU, 0);
	settle = rect_union(settle, r);
}

/* ---- editing -------------------------------------------------------------------------------------- */
static int sentence_start(void) {   /* autocapitalize here? */
	int i = cur;
	while (i > 0 && buf[i - 1] == ' ') i--;
	if (i == 0) return 1;
	char c = buf[i - 1];
	return c == '\n' || ((c == '.' || c == '!' || c == '?') && i < cur);
}
static void autocap(void) {   /* (a change of shift redraws the whole on-screen keyboard: only while it's up) */
	if (osk()) kb_autocap(!eo.plain && sentence_start());
}
static void insert(const char *s) {
	int n = (int)strlen(s);
	if (len + n > CAP) return;
	int es = cur;
	/* two spaces after a word: ". " */
	if (!strcmp(s, " ") && cur >= 2 && buf[cur - 1] == ' ' &&
	    (isalnum((unsigned char)buf[cur - 2]) || (unsigned char)buf[cur - 2] >= 0x80)) {
		buf[cur - 1] = '.';
		es = cur - 1;
	}
	lay_note_edit(es, cur, n);
	memmove(buf + cur + n, buf + cur, len - cur);
	memcpy(buf + cur, s, n);
	len += n, cur += n, buf[len] = 0;
}
static void backspace(void) {
	if (cur <= 0) return;
	int p = prev_char(cur);
	lay_note_edit(p, cur, -(cur - p));
	memmove(buf + p, buf + cur, len - cur);
	len -= cur - p, cur = p, buf[len] = 0;
}
/* ---- words: suggestions and autocorrect --------------------------------------------------------------- */
#define MAXTAPS 40
static double tapx[MAXTAPS], tapy[MAXTAPS];
static int ntaps = -1;   /* touch points of the current word's letters; -1 = unknown (use key centres) */
static struct { int on, after; char orig[DICT_WORD], corr[DICT_WORD]; } ac;   /* the last autocorrection */
static char sugw[3][DICT_WORD];   /* the words in the strip's slots */
static struct { int on, start, after; char alt[2][DICT_WORD]; } sw;   /* the last swiped word */
static int auto_space = -1;   /* the cursor position right after a space we added (a picked suggestion) */

/* your touch: the average offset of taps from the keys of the words they ended up as (decoding only) */
static double off_x, off_y;
static int off_n, off_loaded;
static void offset_path(char *p, size_t n) { snprintf(p, n, "%s/dict/touch.txt", cs_home); }
static void offset_load(void) {
	if (off_loaded) return;
	off_loaded = 1;
	char p[512], b[128];
	offset_path(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) > 0) sscanf(b, "%lf %lf %d", &off_x, &off_y, &off_n);
	kb_offset(off_x, off_y);
}
static void offset_save(void) {
	char p[512], b[128];
	snprintf(p, sizeof(p), "%s/dict", cs_home);
	mkdir(p, 0755);
	offset_path(p, sizeof(p));
	snprintf(b, sizeof(b), "%.2f %.2f %d\n", off_x, off_y, off_n);
	write_file(p, b);
}
/* a tapped word is done as WORD: learn from its touches (only when every letter has one) */
static void offset_learn(const char *word) {
	double x[MAXTAPS], y[MAXTAPS];
	int n = 0;
	for (const char *c = word; *c && n < MAXTAPS; c++) {
		if (!isalpha((unsigned char)*c)) continue;
		if (!kb_letter_xy((char)tolower((unsigned char)*c), &x[n], &y[n])) return;
		n++;
	}
	if (n < 2 || n != ntaps) return;
	for (int i = 0; i < n; i++) {
		double dx = tapx[i] - x[i], dy = tapy[i] - y[i];
		if (fabs(dx) > 60 || fabs(dy) > 70) return;   /* a different key: a typo, not an offset */
		off_x += 0.03 * (dx - off_x), off_y += 0.03 * (dy - off_y);
	}
	if (off_x > 25) off_x = 25;
	if (off_x < -25) off_x = -25;
	if (off_y > 30) off_y = 30;
	if (off_y < -30) off_y = -30;
	kb_offset(off_x, off_y);
	if (++off_n % 10 == 0) offset_save();
}
static int sug_literal = -1;      /* the slot showing the typed word in quotes */

static int wordch(char c) { return isalpha((unsigned char)c) || c == '\''; }
static int word_start(void) {
	int i = cur;
	while (i > 0 && cur - i < DICT_WORD - 2 && wordch(buf[i - 1])) i--;
	return i;
}
static int letters(int s, int e) {
	int n = 0;
	for (int i = s; i < e; i++) n += isalpha((unsigned char)buf[i]) != 0;
	return n;
}
static void replace(int s, int e, const char *t) {   /* buf[s..e) = t, cursor after it */
	int n = (int)strlen(t);
	if (len - (e - s) + n > CAP) return;
	lay_note_edit(s, e, n - (e - s));
	memmove(buf + s + n, buf + e, len - e);
	memcpy(buf + s, t, n);
	len += n - (e - s), cur = s + n, buf[len] = 0;
}
/* the dictionary word in the typed word's case: "Hello", "HELLO", "I'm" */
static void cased(const char *typed, const char *w, char *o, size_t n) {
	snprintf(o, n, "%s", w);
	int up = 0, lo = 0;
	for (const char *c = typed; *c; c++) up += isupper((unsigned char)*c) != 0, lo += islower((unsigned char)*c) != 0;
	if (up >= 2 && !lo) {
		for (char *c = o; *c; c++) *c = (char)toupper((unsigned char)*c);
	} else if (isupper((unsigned char)typed[0])) o[0] = (char)toupper((unsigned char)o[0]);
}
static int decode_word(int ws, DictCand *c, int max) {
	double tx[MAXTAPS], ty[MAXTAPS];
	int n = 0, have = ntaps == letters(ws, cur);
	for (int i = ws; i < cur && n < MAXTAPS; i++) {
		if (!isalpha((unsigned char)buf[i])) continue;
		if (have) tx[n] = tapx[n] - off_x, ty[n] = tapy[n] - off_y;
		else if (!kb_letter_xy((char)tolower((unsigned char)buf[i]), &tx[n], &ty[n])) return 0;
		n++;
	}
	double t0 = now_ms();
	int got = dict_decode(tx, ty, n, c, max);
	if (now_ms() - t0 > 40) logm("editor: decoding %d letters took %.0f ms", n, now_ms() - t0);
	return got;
}
/* what a space would make of the typed word: itself, or the correction */
#define CORRECT_MAX 13.0   /* a correction costing more than this isn't confident enough */
static void target_of(const char *typed, const DictCand *c, int nc, char *o, size_t n) {
	snprintf(o, n, "%s", typed);
	const char *dw = dict_lookup(typed);
	if (dw) {   /* a word: keep it, but in the dictionary's capitals ("i" → "I", "monday" → "Monday") */
		int proper = 0;
		for (const char *p = dw; *p; p++) proper |= isupper((unsigned char)*p) != 0;
		if (proper) cased(typed, dw, o, n);
		return;
	}
	for (const char *p = typed; *p; p++)
		if (isdigit((unsigned char)*p)) return;
	if (strlen(typed) < 2 || !nc || c[0].cost > CORRECT_MAX) return;
	cased(typed, c[0].word, o, n);
}
static void kb_start(void) {   /* the keyboard as this field wants it (its keys, its strip), on its first page */
	kb_layout(eo.numpad, !eo.nostrip && !eo.numpad);
	kb_reset(!eo.plain && sentence_start());
}
static void suggest(void) {
	if (!osk()) return;   /* (no strip to show them in; hw_changed suggests when it comes back) */
	if (eo.plain) {   /* (a URL, a login: no words offered) */
		const char *none[3] = {"", "", ""};
		kb_suggest(none, 0, 1);
		return;
	}
	const char *slot[3] = {"", "", ""};
	static char shown[3][DICT_WORD + 4];
	int bold = -1;
	for (int i = 0; i < 3; i++) sugw[i][0] = shown[i][0] = 0;
	sug_literal = -1;
	int ws = word_start();
	char typed[DICT_WORD] = "";
	if (cur - ws > 0 && !(cur < len && wordch(buf[cur])) && dict_ready()) snprintf(typed, sizeof(typed), "%.*s", cur - ws, buf + ws);
	if (!letters(ws, cur)) typed[0] = 0;
	strip_mode = SM_WORDS;
	int tws, twe;
	word_around(cur, &tws, &twe);
	if (SEL) {   /* a selection: what to do with it */
		strip_mode = SM_SEL;
		snprintf(shown[0], sizeof(shown[0]), "Cut");
		snprintf(shown[1], sizeof(shown[1]), "Copy");
		if (kb_clip()[0]) snprintf(shown[2], sizeof(shown[2]), "Paste");
	} else if (tapword && twe > tws && twe - tws < DICT_WORD - 1 && letters(tws, twe) && dict_ready()) {
		/* a tapped word: what a swipe of it could have meant, and spellings near it */
		strip_mode = SM_TAPWORD;
		char w[DICT_WORD];
		snprintf(w, sizeof(w), "%.*s", twe - tws, buf + tws);
		snprintf(sugw[1], DICT_WORD, "%s", w);
		double px[512], py[512];
		int np = 0;
		double lx = 0, ly = 0;
		for (int i = tws; i < twe; i++) {   /* the word's ideal swipe, densified so every key it passes is near */
			double kx, ky;
			if (!isalpha((unsigned char)buf[i]) || !kb_letter_xy((char)tolower((unsigned char)buf[i]), &kx, &ky)) continue;
			if (np) {
				int steps = (int)(hypot(kx - lx, ky - ly) / 8) + 1;
				for (int k = 1; k <= steps && np < 512; k++) px[np] = lx + (kx - lx) * k / steps, py[np] = ly + (ky - ly) * k / steps, np++;
			} else px[np] = kx, py[np] = ky, np++;
			lx = kx, ly = ky;
		}
		DictCand a[5], b[3];
		int na = np >= 2 ? dict_swipe(px, py, NULL, np, a, 5) : 0, nb = 0;
		{   /* spellings near it: its letters at their key centres */
			double tx[MAXTAPS], ty[MAXTAPS];
			int n = 0;
			for (int i = tws; i < twe && n < MAXTAPS; i++)
				if (isalpha((unsigned char)buf[i]) && kb_letter_xy((char)tolower((unsigned char)buf[i]), &tx[n], &ty[n])) n++;
			nb = dict_decode(tx, ty, n, b, 3);
		}
		const DictCand *from[2] = {a, b};
		int cnt[2] = {na, nb}, slots[2] = {0, 2};
		for (int pass = 0; pass < 4; pass++) {
			int sl = slots[pass % 2];
			if (sugw[sl][0]) continue;
			for (int i = 0; i < cnt[pass / 2 ? !(pass % 2) : pass % 2]; i++) {
				const DictCand *c = &from[pass / 2 ? !(pass % 2) : pass % 2][i];
				char cw[DICT_WORD];
				cased(w, c->word, cw, sizeof(cw));
				if (strcasecmp(cw, w) && strcmp(cw, sugw[0]) && strcmp(cw, sugw[2])) { snprintf(sugw[sl], DICT_WORD, "%s", cw); break; }
			}
		}
		for (int i = 0; i < 3; i++) snprintf(shown[i], sizeof(shown[i]), "%s", sugw[i]);
		bold = 1;
	} else if (tapword && kb_clip()[0]) {   /* a blank spot */
		strip_mode = SM_PASTE;
		snprintf(shown[1], sizeof(shown[1]), "Paste");
	} else if (sw.on && cur == sw.after) {   /* just swiped: the word (bold) and the next two matches */
		snprintf(sugw[1], DICT_WORD, "%.*s", sw.after - sw.start, buf + sw.start);
		snprintf(sugw[0], DICT_WORD, "%s", sw.alt[0]);
		snprintf(sugw[2], DICT_WORD, "%s", sw.alt[1]);
		for (int i = 0; i < 3; i++) snprintf(shown[i], sizeof(shown[i]), "%s", sugw[i]);
		bold = 1;
	} else if (!typed[0]) {
		if (ac.on && cur == ac.after) {   /* just corrected: offer the typed word back */
			snprintf(sugw[0], DICT_WORD, "%s", ac.orig);
			snprintf(shown[0], sizeof(shown[0]), "\u201c%s\u201d", ac.orig);
			sug_literal = 0;
		}
	} else {
		DictCand c[5], comp[3];
		int nc = decode_word(ws, c, 5), np = dict_complete(typed, comp, 3);
		char target[DICT_WORD];
		target_of(typed, c, nc, target, sizeof(target));
		snprintf(sugw[1], DICT_WORD, "%s", target);
		bold = 1;
		if (strcmp(target, typed)) {   /* "typed"  correction  other */
			snprintf(sugw[0], DICT_WORD, "%s", typed);
			sug_literal = 0;
		}
		/* the free slots: left another candidate, right a completion; else either */
		const DictCand *from[4] = {c, comp, comp, c};
		int count[4] = {nc, np, np, nc}, slot_of[4] = {0, 2, 0, 2};
		for (int pass = 0; pass < 4; pass++)
			for (int i = 0; i < count[pass] && !sugw[slot_of[pass]][0]; i++) {
				char w[DICT_WORD];
				cased(typed, from[pass][i].word, w, sizeof(w));
				if (strcmp(w, target) && strcmp(w, sugw[0]) && strcmp(w, sugw[2])) snprintf(sugw[slot_of[pass]], DICT_WORD, "%s", w);
			}
		for (int i = 0; i < 3; i++) snprintf(shown[i], sizeof(shown[i]), i == sug_literal ? "\u201c%s\u201d" : "%s", sugw[i]);
	}
	for (int i = 0; i < 3; i++) slot[i] = shown[i];
	kb_suggest(slot, bold, 1);
}

static int separator(const KbOut *o) {
	return o->action == KB_ENTER || (o->action == KB_TEXT && o->text[0] && !o->text[1] && strchr(" .,?!;:", o->text[0]));
}
/* before a space or punctuation: the typed word becomes its correction */
static void autocorrect(void) {
	if (eo.plain) return;   /* (a URL, a login: as typed) */
	int ws = word_start();
	if (cur - ws < 1 || (cur < len && wordch(buf[cur])) || !dict_ready()) return;   /* (1 letter: "i" → "I") */
	char typed[DICT_WORD], target[DICT_WORD];
	snprintf(typed, sizeof(typed), "%.*s", cur - ws, buf + ws);
	DictCand c[3];
	int nc = decode_word(ws, c, 3);
	target_of(typed, c, nc, target, sizeof(target));
	offset_learn(target);
	if (!strcmp(target, typed)) return;
	replace(ws, cur, target);
	ac.on = 1;
	snprintf(ac.orig, sizeof(ac.orig), "%s", typed);
	snprintf(ac.corr, sizeof(ac.corr), "%s", target);
	logm("editor: corrected \"%s\" to \"%s\" (cost %.1f; then %s %.1f, %s %.1f)", typed, target, nc ? c[0].cost : 0,
	     nc > 1 ? c[1].word : "-", nc > 1 ? c[1].cost : 0, nc > 2 ? c[2].word : "-", nc > 2 ? c[2].cost : 0);
}
/* undo the last correction (the typed word comes back and is learned); KEEP_SEP: leave the space */
static int undo_correction(int keep_sep) {
	if (!ac.on || cur != ac.after) return 0;
	int cl = (int)strlen(ac.corr), sep = 0;
	while (cur - sep > 0 && sep < 2 && !wordch(buf[cur - sep - 1])) sep++;
	int ws = cur - sep - cl;
	if (ws < 0 || strncmp(buf + ws, ac.corr, cl)) { ac.on = 0; return 0; }
	char tail[4];
	snprintf(tail, sizeof(tail), "%.*s", keep_sep ? sep : 0, buf + cur - sep);
	char t[DICT_WORD + 4];
	snprintf(t, sizeof(t), "%s%s", ac.orig, tail);
	replace(ws, cur, t);
	dict_learn(ac.orig);
	ac.on = 0, ntaps = -1;
	return 1;
}

static void edited(void) {
	dirty = 1;
	kb_set_back_hides(len == 0);
	last_edit = now_ms();
	int old_top = vtop;
	layout_sync();
	int whole = eo.changed && eo.changed();   /* the host moved or resized the area: it redraws everything */
	keep_cursor_visible();
	if (!whole) refresh_text(vtop != old_top);
	autocap();
	suggest();
}
static void swiped(const KbOut *o) {
	DictCand c[3];
	double t0 = now_ms();
	int n = dict_swipe(o->px, o->py, o->pt, o->npath, c, 3);
	logm("editor: swipe of %d points → %s (%s, %s) in %.0f ms", o->npath, n ? c[0].word : "-", n > 1 ? c[1].word : "",
	     n > 2 ? c[2].word : "", now_ms() - t0);
	if (tlog_on)
		for (int i = 0; i < n; i++) tlog("ed swipe cand %d %s %.2f", i, c[i].word, c[i].cost);
	if (!n) return;
	char w[3][DICT_WORD];
	for (int i = 0; i < 3; i++) {
		w[i][0] = 0;
		if (i >= n) continue;
		snprintf(w[i], DICT_WORD, "%s", c[i].word);
		if (o->shift == 2)
			for (char *p = w[i]; *p; p++) *p = (char)toupper((unsigned char)*p);
		else if (o->shift == 1) w[i][0] = (char)toupper((unsigned char)w[i][0]);
	}
	if (cur > 0 && wordch(buf[cur - 1]) && !(sw.on && cur == sw.after)) autocorrect();   /* a tapped word before it */
	if (cur > 0 && (wordch(buf[cur - 1]) || strchr(".,!?;:", buf[cur - 1]))) insert(" ");
	sw.start = cur;
	insert(w[0]);
	sw.on = 1, sw.after = cur;
	snprintf(sw.alt[0], DICT_WORD, "%s", w[1]);
	snprintf(sw.alt[1], DICT_WORD, "%s", w[2]);
	ntaps = -1, ac.on = 0;
	edited();
}
static void paste(void) {
	const char *c = kb_clip();
	if (!c[0]) return;
	if (SEL) replace(sel_s, sel_e, c), sel_s = sel_e = -1;
	else replace(cur, cur, c);
}
static void apply_one(const KbOut *o);
static void apply(const KbOut *o) {   /* (the touch recorder sees each keystroke and the text before the cursor after it) */
	apply_one(o);
	if (!tlog_on || o->action == KB_NONE) return;
	int a = cur > 24 ? cur - 24 : 0;
	char ctx[64];
	int n = 0;
	for (int i = a; i < cur && n < 60; i++) ctx[n++] = buf[i] == '\n' ? '|' : buf[i];
	ctx[n] = 0;
	tlog("ed %s \"%s\" → …%s^", o->action == KB_TEXT ? "text" : o->action == KB_SWIPE ? "swipe" : o->action == KB_BACKSPACE ? "back"
	     : o->action == KB_PICK ? "pick" : o->action == KB_CURSOR ? "cursor" : o->action == KB_ENTER ? "enter" : "other",
	     o->action == KB_TEXT ? o->text : "", ctx);
}
static void apply_one(const KbOut *o) {
	if (readonly || o->action == KB_NONE) return;   /* (a touch that typed nothing must not end the swipe state) */
	if (o->action == KB_HIDE) { hide_asked = 1; return; }   /* (backspace with nothing to delete: after this batch) */
	if (o->action == KB_MIC) {   /* (the microphone key: the program's dictation) */
		if (ed_mic_tap) ed_mic_tap();
		return;
	}
	if (o->action == KB_CURSOR) {   /* a slide along the space bar */
		for (int i = 0; i < abs(o->pick); i++) cur = o->pick > 0 ? (cur < len ? next_char(cur) : len) : prev_char(cur);
		sel_s = sel_e = -1, tapword = 1, ntaps = -1, ac.on = 0, sw.on = 0;
		keep_cursor_visible();
		refresh_text(0);
		autocap();
		suggest();
		return;
	}
	if (o->action == KB_PICK && strip_mode != SM_WORDS) {
		int s = o->pick, ws, we;
		if (strip_mode == SM_SEL) {
			if (s == 2) paste();
			else {
				kb_clip_set(buf + sel_s, sel_e - sel_s);
				if (s == 0) replace(sel_s, sel_e, "");   /* Cut */
				else cur = sel_e;                      /* Copy */
				sel_s = sel_e = -1;
			}
		} else if (strip_mode == SM_PASTE) {
			paste();
		} else {   /* another word for the tapped one */
			if (s < 0 || s > 2 || !sugw[s][0]) return;
			word_around(cur, &ws, &we);
			replace(ws, we, sugw[s]);
		}
		tapword = 0, ntaps = -1, ac.on = 0, sw.on = 0;
		edited();
		return;
	}
	tapword = 0;
	if (SEL) {   /* typing, a swipe or backspace replaces the selection */
		replace(sel_s, sel_e, "");
		sel_s = sel_e = -1, ntaps = 0, ac.on = 0, sw.on = 0;
		if (o->action == KB_BACKSPACE) { edited(); return; }
	}
	int was_ac = ac.on && cur == ac.after, after_swipe = sw.on && cur == sw.after;
	if (o->action != KB_SWIPE && o->action != KB_PICK) sw.on = 0;
	if (o->action == KB_SWIPE) { swiped(o); return; }
	if (o->action == KB_PICK && after_swipe) {   /* another of the swipe's matches */
		int s = o->pick;
		if (s < 0 || s > 2 || !sugw[s][0]) return;
		char alt[DICT_WORD];
		snprintf(alt, sizeof(alt), "%.*s", sw.after - sw.start, buf + sw.start);
		replace(sw.start, sw.after, sugw[s]);
		sw.after = cur;
		if (s != 1) snprintf(sw.alt[s ? 1 : 0], DICT_WORD, "%s", alt);   /* the old word becomes the alternative */
		edited();
		return;
	}
	sw.on = 0;
	if (o->action == KB_BACKSPACE && after_swipe) {   /* the whole swiped word */
		replace(sw.start, cur, "");
		ntaps = 0;
		edited();
		return;
	}
	if (o->action == KB_TEXT && after_swipe && isalpha((unsigned char)o->text[0])) insert(" ");   /* a new word */
	if (o->action == KB_PICK) {
		int s = o->pick;
		if (s < 0 || s > 2 || !sugw[s][0]) return;
		if (!letters(word_start(), cur) && s == sug_literal) {   /* the typed word back, after a correction */
			undo_correction(1);
		} else {
			if (s == sug_literal) dict_learn(sugw[s]);
			replace(word_start(), cur, sugw[s]);
			insert(" ");
			auto_space = cur;
			ac.on = 0;
		}
		ntaps = 0;
		edited();
		return;
	}
	if (o->action == KB_BACKSPACE) {
		if (was_ac && undo_correction(0)) { edited(); return; }
		int wl = letters(word_start(), cur);
		backspace();
		ntaps = ntaps > 0 && ntaps == wl ? wl - 1 : -1;
		if (!letters(word_start(), cur)) ntaps = 0;
		ac.on = 0;
		edited();
		return;
	}
	int after_auto = auto_space == cur && cur > 0 && buf[cur - 1] == ' ';
	auto_space = -1;
	if (separator(o) && after_auto && o->action == KB_TEXT && strchr(".,?!;:", o->text[0])) {   /* "word ." → "word. " */
		replace(cur - 1, cur, o->text);
		insert(" ");
		ntaps = 0, ac.on = 0;
		edited();
		return;
	}
	if (separator(o)) {
		ac.on = 0;
		autocorrect();
		insert(o->action == KB_ENTER ? "\n" : o->text);
		if (ac.on) ac.after = cur;
		ntaps = 0;
		edited();
		return;
	}
	if (o->action != KB_TEXT) return;
	int wl = letters(word_start(), cur), letter = isalpha((unsigned char)o->text[0]) && !o->text[1];
	insert(o->text);
	if (letter && ntaps == wl && ntaps < MAXTAPS) tapx[ntaps] = o->x, tapy[ntaps] = o->y, ntaps++;
	else if (!letter && o->text[0] != '\'') ntaps = 0;
	else if (letter) ntaps = -1;
	ac.on = 0;
	edited();
}
static void set_kb(int on) {
	kb_on = on && !readonly;
	if (kb_on) kb_start(), suggest(), kb_set_back_hides(len == 0);
	if (eo.kb_changed) eo.kb_changed(kb_on);
	redraw(RD_FAST);
}
static int pos_in_line(int l, double x) {   /* the position on line L nearest X */
	int best = lines[l].s;
	double bd = 1e9;
	for (int i = lines[l].s;; i = next_char(i)) {
		double d = fabs(TXT_X + wsub(lines[l].s, i) - x);
		if (d < bd) bd = d, best = i;
		if (i >= lines[l].e) break;
	}
	return best;
}
static int pos_at(double x, double y) {   /* the text position nearest a point */
	int l = vtop + (int)((y - TXT_Y) / LH);
	if (l >= nlines) return len;
	if (l < 0) l = 0;
	return pos_in_line(l, x);
}
static void word_around(int p, int *ws, int *we) {
	*ws = *we = p;
	while (*ws > 0 && wordch(buf[*ws - 1])) (*ws)--;
	while (*we < len && wordch(buf[*we])) (*we)++;
}
static void select_word_at(double x, double y) {
	int ws, we;
	word_around(pos_at(x, y), &ws, &we);
	if (ws == we) return;
	sel_s = ws, sel_e = we, cur = we, tapword = 0;
	ntaps = -1, ac.on = 0, sw.on = 0;
	if (!kb_on) { set_kb(1); return; }
	refresh_text(0);
	suggest();
}
static void tap_text(double x, double y) {
	cur = pos_at(x, y);
	sel_s = sel_e = -1, tapword = 1;
	ntaps = -1, ac.on = 0, sw.on = 0;
	if (!kb_on) { set_kb(1); return; }
	refresh_text(0);
	autocap();
	suggest();
}
static void scroll(int d) {
	int n = nvis(), t = vtop + d * (n > 2 ? n - 2 : 1);
	if (t > nlines - n) t = nlines - n;
	if (t < 0) t = 0;
	if (t == vtop) return;
	vtop = t;
	if (kb_on && (line_of(cur) < vtop || line_of(cur) >= vtop + n)) cur = lines[vtop].s;   /* the cursor comes along */
	refresh_text(1);
}

/* ---- a physical keyboard (EV_TYPE): typed as is (no autocorrect, no capitals added); shift + a move selects ---- */
static int sel_anchor;   /* the end of a shift selection that stays put */
static int word_left(int p) {
	while (p > 0 && !wordch(buf[p - 1])) p = prev_char(p);
	while (p > 0 && wordch(buf[p - 1])) p--;
	return p;
}
static int word_right(int p) {
	while (p < len && !wordch(buf[p])) p = next_char(p);
	while (p < len && wordch(buf[p])) p++;
	return p;
}
static int line_step(int p, int d) {   /* a line up or down, near the same x */
	int l = line_of(p), t = l + d;
	if (t < 0) return 0;
	if (t >= nlines) return len;
	int to = pos_in_line(t, TXT_X + wsub(lines[l].s, p));
	if (to == lines[t].e && t + 1 < nlines && lines[t + 1].s == to && to > lines[t].s) to = prev_char(to);   /* (a wrapped
		line's end is the next one's start) */
	return to;
}
/* where a move key takes position P, or -1 if K isn't one */
static int moved(const char *k, int p) {
	int c = !strncmp(k, "c+", 2), a = !strncmp(k, "a+", 2);
	if (c || a) k += 2;
	int l = line_of(p);
	if (!strcmp(k, "left")) return c ? lines[l].s : a ? word_left(p) : prev_char(p);
	if (!strcmp(k, "right")) return c ? lines[l].e : a ? word_right(p) : p < len ? next_char(p) : len;
	if (!strcmp(k, "up")) return c ? 0 : line_step(p, -1);
	if (!strcmp(k, "down")) return c ? len : line_step(p, 1);
	if (!strcmp(k, "home")) return c ? 0 : lines[l].s;
	if (!strcmp(k, "end")) return c ? len : lines[l].e;
	return -1;
}
static void hw_edited(void) {
	tapword = 0, ntaps = -1, ac.on = 0, sw.on = 0, auto_space = -1;
	edited();
}
static void hw_put(const char *s) {   /* S over the selection, or at the cursor */
	if (SEL) replace(sel_s, sel_e, s), sel_s = sel_e = -1;
	else replace(cur, cur, s);
	hw_edited();
}
/* 0: not the editor's (reading: Up and Down are the host's, e.g. BookChat's transcript) */
static int hw_key(const char *k) {
	int shift = !strncmp(k, "s+", 2), to;
	if (!strcmp(k, "tab") || !strcmp(k, "s+tab")) { set_kb(!kb_on); return 1; }   /* typing ⇄ reading */
	if (!kb_on) {   /* reading: the arrows scroll; anything else starts typing (the cursor where it was) */
		if (!strcmp(k, "up") || !strcmp(k, "down")) {
			if (!eo.page_keys) return 0;
			scroll(k[0] == 'u' ? -1 : 1);
			return 1;
		}
		if (moved(k + 2 * shift, cur) >= 0 || !strcmp(k, "esc")) return 0;
		set_kb(1);
	}
	if (shift) k += 2;
	if ((to = moved(k, cur)) >= 0) {
		if (shift) {
			sel_anchor = !SEL ? cur : cur == sel_s ? sel_e : sel_s;
			cur = to;
			sel_s = cur < sel_anchor ? cur : sel_anchor, sel_e = cur < sel_anchor ? sel_anchor : cur;
			if (sel_s == sel_e) sel_s = sel_e = -1;
		} else {
			if (SEL && (!strcmp(k, "left") || !strcmp(k, "right"))) to = !strcmp(k, "left") ? sel_s : sel_e;
			cur = to, sel_s = sel_e = -1;
		}
		tapword = 0;
		keep_cursor_visible();
		refresh_text(0);
		return 1;
	}
	if (!strcmp(k, "esc")) { set_kb(0); return 1; }
	if (!strcmp(k, "enter")) {
		if (!shift && eo.enter && eo.enter()) return 1;
		hw_put("\n");
		return 1;
	}
	if (!strcmp(k, "backspace") || !strcmp(k, "c+backspace") || !strcmp(k, "a+backspace")) {
		if (!SEL && cur > 0) sel_e = cur, sel_s = k[1] == '+' ? word_left(cur) : prev_char(cur);
		if (SEL) hw_put("");
		return 1;
	}
	if (!strcmp(k, "delete")) {
		if (!SEL && cur < len) sel_s = cur, sel_e = next_char(cur);
		if (SEL) hw_put("");
		return 1;
	}
	if (!strcmp(k, "c+a")) {
		if (!len) return 1;
		sel_s = 0, sel_e = cur = len;
		keep_cursor_visible();
		refresh_text(0);
		return 1;
	}
	if (!strcmp(k, "c+c") || !strcmp(k, "c+x")) {
		if (!SEL) return 1;
		kb_clip_set(buf + sel_s, sel_e - sel_s);
		if (k[2] == 'x') hw_put("");
		return 1;
	}
	if (!strcmp(k, "c+v")) {
		if (kb_clip()[0]) hw_put(kb_clip());
		return 1;
	}
	if (!strncmp(k, "c+", 2) || !strncmp(k, "a+", 2) || !k[0]) return 1;   /* (other shortcuts: nothing) */
	hw_put(k);   /* a character */
	return 1;
}
/* a physical keyboard connected or went: the text area grows or shrinks by the on-screen keyboard */
static int ed_is_open;
/* Only one editor is active at a time, but another screen with an editor can open on top of it (e.g. a modal input
 * over a chat screen). Save the covered editor's text and state on ed_open and restore them on ed_close. */
#define ED_DEPTH 4
typedef struct { EdOpts eo; char *text; int len, cur, dirty, readonly, vtop, kb_on; double last_edit; } Kept;
static Kept kept[ED_DEPTH];
static int nkept;
static void keep_covered(const EdOpts *o) {   /* (ed_open) another screen's editor is open: kept */
	if (!ed_is_open || !buf || eo.screen == o->screen || nkept == ED_DEPTH) return;
	Kept *k = &kept[nkept];
	if (!(k->text = malloc((size_t)len + 1))) return;
	memcpy(k->text, buf, (size_t)len + 1);
	k->eo = eo, k->len = len, k->cur = cur, k->dirty = dirty, k->readonly = readonly, k->vtop = vtop, k->kb_on = kb_on;
	k->last_edit = last_edit;
	nkept++;
}
static void back_to_covered(void) {   /* (ed_close) the one kept last, as it was */
	Kept *k = &kept[--nkept];
	eo = k->eo, LH = line_h(SANS, eo.pt);
	memcpy(buf, k->text, (size_t)k->len + 1);
	free(k->text), k->text = NULL;
	len = k->len, cur = k->cur, dirty = k->dirty, readonly = k->readonly, vtop = k->vtop, kb_on = k->kb_on;
	last_edit = k->last_edit;
	ntaps = 0, ac.on = 0, sw.on = 0, sel_s = sel_e = -1, tapword = 0, drag_handle = dragged = 0, auto_space = -1;
	layout();
	ed_is_open = 1, type_screen = eo.screen;
	if (osk()) kb_start(), suggest();
	kb_set_back_hides(len == 0);
}
static void hw_changed(void) {
	if (!ed_is_open) return;
	if (osk()) kb_start(), suggest();
	if (kb_on && eo.kb_changed) eo.kb_changed(kb_on);
	keep_cursor_visible();
	redraw(RD_FAST);
}

int ed_event(const Ev *e) {
	KbOut o;
	if (e->type == EV_TYPE) return !readonly && hw_key(e->key);
	if (osk() && kb_event(e, &o)) {
		do apply(&o);
		while (kb_next(&o));
		eo.screen->tick_ms = kb_repeating() ? 80 : 0;
		if (hide_asked) hide_asked = 0, logm("keyboard: put away (backspace with nothing to delete)"), set_kb(0);
		return 1;
	}
	int in_text = e->y0 >= TXT_Y && e->y0 < txt_bottom() && e->x0 >= eo.fx && e->x0 < eo.fx + eo.fw && !readonly;
	switch (e->type) {
	case EV_DOWN:   /* on a selection handle: drag it */
		if (!SEL || !in_text) return in_text;
		for (int h = 1; h <= 2; h++) {
			int p = h == 1 ? sel_s : sel_e, l = line_of(p);
			double hx, hy;
			if (l < vtop || l >= vtop + nvis()) continue;
			handle_knob(p, h == 2, &hx, &hy);
			if (fabs(e->x - hx) < 40 && fabs(e->y - hy) < 45) { drag_handle = h, dragged = 1, grab_dy = e->y - (TXT_Y + (l - vtop) * LH + LH / 2); return 1; }
		}
		return 1;
	case EV_MOVE:
		if (drag_handle) {
			int p = pos_at(e->x, e->y - grab_dy);   /* (the finger is below the handle's line) */
			if (drag_handle == 1) sel_s = p;
			else sel_e = p;
			if (sel_s > sel_e) { int t = sel_s; sel_s = sel_e, sel_e = t, drag_handle = 3 - drag_handle; }
			if (sel_s == sel_e) sel_e = next_char(sel_s) <= len ? next_char(sel_s) : sel_s;
			cur = sel_e;
			refresh_text(0);
			return 1;
		}
		return in_text;
	case EV_UP:
		if (drag_handle) { drag_handle = 0; suggest(); return 1; }
		return in_text;
	case EV_HOLD:
		if (in_text && !drag_handle) select_word_at(e->x0, e->y0);
		return in_text;
	case EV_KEY:
		if (!eo.page_keys) return 0;
		scroll(!strcmp(e->key, "pageup") ? -1 : 1);
		return 1;
	case EV_SWIPE:
		if (dragged) { dragged = 0; return 1; }
		if (!in_text) return 0;
		if (e->dir == 'u') scroll(1);
		else if (e->dir == 'd') scroll(-1);
		else return 0;
		return 1;
	case EV_TAP:
		if (e->hot >= 0) return 0;                 /* the host's buttons (Back) come first */
		if (dragged) { dragged = 0; return 1; }   /* (the end of a handle drag) */
		if (!in_text) return 0;
		{
			int dbl = now_ms() - last_tap_ms < 450 && fabs(e->x - last_tap_x) < 40 && fabs(e->y - last_tap_y) < 40;
			last_tap_ms = dbl ? 0 : now_ms(), last_tap_x = e->x, last_tap_y = e->y;
			if (dbl) select_word_at(e->x, e->y);
			else tap_text(e->x, e->y);
		}
		return 1;
	}
	return 0;
}
void ed_tick(void) {
	KbOut o;
	if (kb_repeating()) {
		if (kb_tick(&o)) apply(&o);
		return;
	}
	eo.screen->tick_ms = 0;
	settle = rect_union(settle, kb_dirty());
	if (now_ms() - last_edit > 900 && now_ms() - ui_last_input() > 900 && !rect_empty(settle)) {
		update(settle, WF_GL16, 0);
		settle = (Rect){0, 0, 0, 0};
	}
}

/* ---- the host's side ------------------------------------------------------------------------------- */
void ed_open(const EdOpts *o, const char *text, int n, int ro) {
	keep_covered(o);
	eo = *o;
	if (eo.numpad || eo.nostrip) eo.plain = 1;   /* (no strip: no words to offer in it either) */
	LH = line_h(SANS, eo.pt);
	dict_load_bg();   /* (the screen doesn't wait for it) */
	offset_load();
	if (!buf) buf = malloc(CAP + 1);
	if (n > CAP) n = CAP;
	len = cur = 0;
	if (buf && text) {
		int k = 0;
		for (int i = 0; i < n; i++)
			if (text[i] != '\r') buf[k++] = text[i];   /* Windows line ends */
		len = cur = k;
	}
	if (buf) buf[len] = 0;
	dirty = 0, readonly = ro, vtop = 0, kb_on = 0;
	ntaps = 0, ac.on = 0, sw.on = 0, sel_s = sel_e = -1, tapword = 0, drag_handle = dragged = 0, auto_space = -1;
	layout();
	ed_is_open = 1, type_screen = eo.screen, hw_keyboard_changed = hw_changed;
}
void ed_area(double y, double bottom, double bottom_kb) {
	eo.y = y, eo.bottom = bottom, eo.bottom_kb = bottom_kb;
	keep_cursor_visible();
}
const char *ed_text(int *n) {
	if (n) *n = buf ? len : 0;
	return buf ? buf : "";
}
void ed_clear(void) {
	len = cur = 0;
	if (buf) buf[0] = 0;
	ntaps = 0, ac.on = 0, sw.on = 0, sel_s = sel_e = -1, tapword = 0, auto_space = -1, vtop = 0;
	layout();
	if (osk()) kb_autocap(!eo.plain), suggest();
}
void ed_set_text(const char *s, int n) {
	if (!buf) return;
	if (!s || n < 0) n = 0;
	if (n > ED_CAP - 1) n = ED_CAP - 1;
	if (n > 0) memcpy(buf, s, (size_t)n);
	buf[n] = 0;
	len = cur = n, dirty = 1;
	ntaps = 0, ac.on = 0, sw.on = 0, sel_s = sel_e = -1, tapword = 0, auto_space = -1, vtop = 0;
	layout();
	keep_cursor_visible();
	if (osk()) kb_autocap(!eo.plain && !n), suggest();
}
int ed_dirty(void) { return dirty; }
void ed_saved(void) { dirty = 0; }
double ed_last_edit(void) { return last_edit; }
int ed_lines(void) { return nlines; }
double ed_line_h(void) { return LH; }
int ed_kb_on(void) { return kb_on; }
int ed_osk(void) { return osk(); }
int ed_readonly(void) { return readonly; }
void ed_set_kb(int on) { set_kb(on); }
void ed_draw_text(void) {
	layout_sync();
	keep_cursor_visible();
	draw_text_area();
}
void ed_draw(void) {
	ed_draw_text();
	if (osk()) kb_draw();
	settle = (Rect){0, 0, 0, 0};
}
void ed_flush(void) {
	if (osk()) kb_flush();
}
void ed_close(void) {
	if (off_n) offset_save();
	eo.screen->tick_ms = 0;
	ed_is_open = 0;
	if (type_screen == eo.screen) type_screen = NULL;
	if (nkept) back_to_covered();
}
void (*ed_mic_tap)(void);   /* (editor.h) */
int ed_dictated(const char *s) {
	if (!ed_is_open || readonly || !s) return 0;
	while (*s == ' ' || *s == '\n') s++;
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r')) n--;
	if (!n) return 0;
	char *t = malloc(n + 3);
	if (!t) return 0;
	int at = SEL ? sel_s : cur, lead = at > 0 && buf[at - 1] != ' ' && buf[at - 1] != '\n';
	snprintf(t, n + 3, "%s%.*s ", lead ? " " : "", (int)n, s);
	hw_put(t);
	free(t);
	return 1;
}
void ed_mic_show(void) { if (ed_is_open && osk()) kb_mic_show(); }
void ed_type(const char *s) {   /* previews: type this, as keystrokes */
	for (; *s; s++) {
		char c[2] = {*s, 0};
		insert(*s == '\n' ? "\n" : c);
	}
	dirty = 0, ntaps = -1;
	layout();
	suggest();
}
