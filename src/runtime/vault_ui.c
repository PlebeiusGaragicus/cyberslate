/*
 * vault_ui.c — minimal trusted C screens for Cashu & Seeds.
 *
 * Every screen here has `.secure = 1, .deghost = 1, .no_home = 1`:
 *   - Screenshots & sleep-screen capture are refused while on the stack (ui.c / screenshot.c).
 *   - PR_SET_DUMPABLE=0 is enforced on Linux; leaving flashes the panel through black.
 *   - All secret buffers (passphrase words, seed words, bearer QR tokens) are wiped on leave.
 *   - Only this file sends `"role": "trusted"` requests to `cyberslate-vault` (vault.c).
 */
#include "vault.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "cyberslate.h"
#include "ui.h"

static void wipe_buf(void *p, size_t n) {
	volatile unsigned char *b = p;
	while (n--) *b++ = 0;
}

static int os_rand_u32(unsigned int *out) {
	FILE *f = fopen("/dev/urandom", "rb");
	if (!f) return -1;
	unsigned int v = 0;
	int ok = fread(&v, sizeof(v), 1, f) == 1 ? 0 : -1;
	fclose(f);
	if (ok == 0) *out = v;
	wipe_buf(&v, sizeof(v));
	return ok;
}

static int os_rand_below(unsigned int bound, unsigned int *out) {
	if (bound == 0) return -1;
	unsigned int limit = UINT_MAX - (UINT_MAX % bound);
	for (int tries = 0; tries < 64; tries++) {
		unsigned int v = 0;
		if (os_rand_u32(&v) != 0) return -1;
		if (v < limit) { *out = v % bound; return 0; }
	}
	return -1;
}

/* ---- BIP-39 English wordlist (loaded once from cyberslate-vault) --------------------------------------------------- */
static char WL[2048][10];
static int nwl, wl_loading;
static void wm_recompute(void);

static void wl_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	wl_loading = 0;
	if (!ok || !l) { logm("vault_ui: wordlist load failed"); return; }
	static jtok t[2200];
	int nt = json_parse(l, strlen(l), t, 2200);
	if (nt < 1) { logm("vault_ui: wordlist parse failed (%d)", nt); return; }
	int res = json_get(l, t, 0, "result");
	int arr = res >= 0 ? json_get(l, t, res, "words") : -1;
	if (arr < 0 || t[arr].type != J_ARR) { logm("vault_ui: wordlist missing words array"); return; }
	nwl = 0;
	for (int i = 0; i < t[arr].size && nwl < 2048; i++)
		json_str(l, t, json_at(t, arr, i), WL[nwl++], sizeof(WL[0]));
	wm_recompute();
	redraw(RD_FAST);
}
static void ensure_wordlist(void) {
	if (nwl > 0 || wl_loading) return;
	wl_loading = 1;
	vault_req("app", "wordlist", "{}", wl_cb, NULL);
}

/* ---- active trusted-screen session callback --------------------------------------------------------------------- */
static vault_cb cur_cb;
static void *cur_ctx;
static int cur_done;

static void finish_trusted(int ok, const char *result_json) {
	vault_cb cb = cur_cb;
	void *ctx = cur_ctx;
	cur_cb = NULL, cur_ctx = NULL, cur_done = 1;
	if (cb) cb(ok, result_json ? result_json : "{}", ctx);
}
static void pop_and_finish(int ok, const char *result_json) {
	cur_done = 1;
	pop();
	finish_trusted(ok, result_json);
}

static void json_err(const char *l, char *out, size_t n) {
	out[0] = 0;
	if (!l) { snprintf(out, n, "vault error"); return; }
	jtok t[128];
	int nt = json_parse(l, strlen(l), t, 128);
	int e = nt > 0 ? json_get(l, t, 0, "error") : -1;
	if (e >= 0) json_str(l, t, e, out, n);
	if (!out[0]) snprintf(out, n, "request failed");
}

/* =================================================================================================================
 * 1. Trusted BIP-39 Word Entry Screen (unlock, init, change_passphrase, restore)
 *    - Filtered keyboard: only letters that continue a valid BIP-39 word are active.
 *    - press_feedback = 0 while drawing so pressed letters never ghost on e-ink.
 * ================================================================================================================= */
enum { WM_UNLOCK, WM_INIT, WM_CHANGE, WM_RESTORE, WM_RESTORE_PASS };
static int wm_mode, wm_busy, wm_show_words, wm_peek_idx = -1;
static char wm_words[12][10];
static char wm_seed_keep[12][10];
static int wm_nwords, wm_nseed_keep;
static char wm_prefix[10];
static char wm_status[180];
static int wm_matches[8], wm_nmatches;
static int wm_next_mask; /* bitmask of valid next letters a..z */

static void wm_recompute(void) {
	size_t pl = strlen(wm_prefix);
	wm_nmatches = 0;
	wm_next_mask = 0;
	for (int i = 0; i < nwl; i++) {
		if (strncmp(WL[i], wm_prefix, pl) == 0) {
			if (pl > 0 && wm_nmatches < 8) wm_matches[wm_nmatches++] = i;
			char nxt = WL[i][pl];
			if (nxt >= 'a' && nxt <= 'z') wm_next_mask |= 1 << (nxt - 'a');
		}
	}
}

static void wm_wipe(void) {
	wipe_buf(wm_words, sizeof(wm_words));
	wipe_buf(wm_seed_keep, sizeof(wm_seed_keep));
	wipe_buf(wm_prefix, sizeof(wm_prefix));
	wipe_buf(wm_status, sizeof(wm_status));
	wm_nwords = 0, wm_nseed_keep = 0, wm_busy = 0, wm_show_words = 0, wm_peek_idx = -1;
}

static void wm_generate_random_passphrase(void) {
	if (nwl < 2048) return;
	unsigned short rnd[6];
	FILE *f = fopen("/dev/urandom", "rb");
	if (!f || fread(rnd, sizeof(rnd[0]), 6, f) != 6) {
		if (f) fclose(f);
		wipe_buf(rnd, sizeof(rnd));
		snprintf(wm_status, sizeof(wm_status), "Error: cannot read OS randomness (/dev/urandom)");
		return;
	}
	fclose(f);
	wm_nwords = 6;
	for (int i = 0; i < 6; i++)
		snprintf(wm_words[i], sizeof(wm_words[0]), "%s", WL[rnd[i] & 2047]);
	wipe_buf(rnd, sizeof(rnd));
	wm_prefix[0] = 0;
	wm_show_words = 1;
	snprintf(wm_status, sizeof(wm_status), "Memorize these 6 words, then tap Create Vault");
	wm_recompute();
}

static void wm_vault_done(int ok, const char *l, void *ctx) {
	(void)ctx;
	wm_busy = 0;
	if (!ok) {
		json_err(l, wm_status, sizeof(wm_status));
		redraw(RD_FAST);
		return;
	}
	const char *tag = wm_mode == WM_UNLOCK ? "{\"action\":\"unlocked\"}"
	                : wm_mode == WM_INIT ? "{\"action\":\"initialized\"}"
	                : wm_mode == WM_CHANGE ? "{\"action\":\"changed\"}"
	                : "{\"action\":\"restored\"}";
	wm_wipe();
	pop_and_finish(1, tag);
}

static void wm_submit(void) {
	int min_w = wm_mode == WM_RESTORE ? 12 : (wm_mode == WM_UNLOCK ? 1 : 5);
	if (wm_nwords < min_w) {
		snprintf(wm_status, sizeof(wm_status), "Enter at least %d words", min_w);
		redraw(RD_FAST);
		return;
	}
	if (wm_mode == WM_RESTORE) {
		memcpy(wm_seed_keep, wm_words, sizeof(wm_seed_keep));
		wm_nseed_keep = wm_nwords;
		wipe_buf(wm_words, sizeof(wm_words));
		wm_nwords = 0, wm_prefix[0] = 0, wm_show_words = 0;
		wm_mode = WM_RESTORE_PASS;
		snprintf(wm_status, sizeof(wm_status), "Now pick a new passphrase (6 random words or 5+ BIP-39 words)");
		wm_recompute();
		redraw(RD_FAST);
		return;
	}
	char *args = NULL;
	size_t al = 0, ac = 0;
	json_put(&args, &al, &ac, "{\"passphrase_words\":[", 21);
	for (int i = 0; i < wm_nwords; i++) {
		if (i) json_put(&args, &al, &ac, ",", 1);
		json_quote(&args, &al, &ac, wm_words[i], strlen(wm_words[i]));
	}
	json_put(&args, &al, &ac, "]", 1);
	if (wm_mode == WM_RESTORE_PASS) {
		json_put(&args, &al, &ac, ",\"seed_words\":[", 15);
		for (int i = 0; i < wm_nseed_keep; i++) {
			if (i) json_put(&args, &al, &ac, ",", 1);
			json_quote(&args, &al, &ac, wm_seed_keep[i], strlen(wm_seed_keep[i]));
		}
		json_put(&args, &al, &ac, "]", 1);
	}
	json_put(&args, &al, &ac, "}", 1);
	wm_busy = 1;
	wm_peek_idx = -1;
	wm_show_words = 0;
	wipe_buf(wm_status, sizeof(wm_status));
	snprintf(wm_status, sizeof(wm_status), wm_mode == WM_UNLOCK ? "Unlocking (Argon2id)…" : "Sealing vault…");
	const char *cmd = wm_mode == WM_UNLOCK ? "unlock"
	                : wm_mode == WM_INIT ? "init"
	                : wm_mode == WM_CHANGE ? "change_passphrase"
	                : "restore_init";
	vault_req("trusted", cmd, args, wm_vault_done, NULL);
	if (args) wipe_buf(args, al), free(args);
	redraw(RD_FAST);
}

enum {
	H_WM_KEY0 = 100, H_WM_DEL = 140, H_WM_BACKWORD = 141, H_WM_MATCH0 = 150,
	H_WM_SUBMIT = 170, H_WM_RAND = 171, H_WM_REVEAL = 172,
};

static void wm_enter(void) {
	ensure_wordlist();
	wm_recompute();
}
static void wm_leave(void) {
	press_feedback = 1;
	wm_wipe();
	if (!cur_done) finish_trusted(0, "{\"cancelled\":true}");
}
static void wm_draw(void) {
	press_feedback = 0; /* No tap highlight on secret keyboard (anti-ghosting) */
	clear_screen(WHITE);
	const char *title = wm_mode == WM_UNLOCK ? "Unlock Cashu"
	                  : wm_mode == WM_INIT ? "New Cashu Passphrase"
	                  : wm_mode == WM_CHANGE ? "Change Passphrase"
	                  : wm_mode == WM_RESTORE_PASS ? "Passphrase for Restored Vault"
	                  : "Restore Wallet Seed";
	header(title, NULL, 0);

	/* Entered words display (previous words masked; most recently added word stays visible until next letter) */
	double y = HEADER_H + 22;
	char line[256] = "";
	int off = 0;
	for (int i = 0; i < wm_nwords; i++) {
		if (i) off += snprintf(line + off, sizeof(line) - (size_t)off, "  ");
		if (wm_show_words || (!wm_busy && i == wm_peek_idx))
			off += snprintf(line + off, sizeof(line) - (size_t)off, "%d.%s", i + 1, wm_words[i]);
		else
			off += snprintf(line + off, sizeof(line) - (size_t)off, "%d.••••", i + 1);
	}
	round_frame(MARGIN, y, DW - 2 * MARGIN, 118, 12, 2, BLACK);
	if (wm_nwords > 0)
		text_wrap(MONO, 10, MARGIN + 18, y + 16, DW - 2 * MARGIN - 36, 4, 0, LEFT, BLACK, line);
	else
		text_wrap(SANS, 10, MARGIN + 18, y + 26, DW - 2 * MARGIN - 36, 2, 0, LEFT, GRAY,
		          wm_mode == WM_INIT ? "Pick 6 random words or type at least 5 BIP-39 words" : "Type your passphrase words");

	/* Current prefix + action buttons */
	y += 136;
	char pbuf[48];
	snprintf(pbuf, sizeof(pbuf), "Word %d: %s_", wm_nwords + 1, wm_prefix);
	text_box(SEMI, 13, MARGIN, y, 290, 44, LEFT, BLACK, pbuf);
	if (!wm_busy) {
		double rx = DW - MARGIN;
		if (wm_mode == WM_INIT || wm_mode == WM_RESTORE_PASS || wm_mode == WM_CHANGE) {
			rx -= 152;
			small_button(H_WM_RAND, rx, y, 152, 44, "Random 6", 0);
			rx -= 8;
		}
		if (wm_nwords > 0) {
			rx -= 136;
			small_button(H_WM_BACKWORD, rx, y, 136, 44, "Drop word", 0);
			rx -= 8;
			rx -= 96;
			small_button(H_WM_REVEAL, rx, y, 96, 44, wm_show_words ? "Hide" : "Show", wm_show_words);
		} else if (wm_mode != WM_UNLOCK) {
			rx -= 96;
			small_button(H_WM_REVEAL, rx, y, 96, 44, wm_show_words ? "Hide" : "Show", wm_show_words);
		}
	}

	/* Matching BIP-39 words */
	y += 58;
	double mx = MARGIN;
	for (int i = 0; i < wm_nmatches && i < 6; i++) {
		double bw = 130;
		if (mx + bw > DW - MARGIN) { mx = MARGIN; y += 54; }
		int exact = (wm_nmatches == 1) || !strcmp(WL[wm_matches[i]], wm_prefix);
		small_button(H_WM_MATCH0 + i, mx, y, bw, 44, WL[wm_matches[i]], exact);
		mx += bw + 10;
	}
	if (wm_nmatches > 0) y += 58; else y += 16;

	/* Status line */
	if (wm_status[0])
		text_wrap(SANS, 9, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, wm_status);

	/* Filtered QWERTY keyboard (only valid next letters enabled), its three rows standing on the submit button at the
	 * screen's foot */
	static const char *ROWS[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
	double kh = 58, krow = kh + 8, sub_h = 60, sub_y = DH - 12 - sub_h;
	double ky = sub_y - 10 - (2 * krow + kh);
	for (int r = 0; r < 3; r++) {
		int len = (int)strlen(ROWS[r]);
		double kw = 64, gap = 6;
		double rw = len * kw + (len - 1) * gap;
		double kx = (DW - rw) / 2;
		for (int c = 0; c < len; c++) {
			char ch = ROWS[r][c];
			int en = (wm_next_mask & (1 << (ch - 'a'))) != 0 && !wm_busy;
			char lbl[2] = {(char)toupper((unsigned char)ch), 0};
			round_rect(kx, ky, kw, kh, 8, WHITE);
			round_frame(kx, ky, kw, kh, 8, en ? 2 : 1, en ? BLACK : LIGHT);
			text_box(SEMI, 13, kx, ky, kw, kh, CENTRE, en ? BLACK : LIGHT, lbl);
			if (en) hot(H_WM_KEY0 + (ch - 'a'), kx, ky, kw, kh, 8);
			kx += kw + gap;
		}
		if (r == 2) {
			double bx = kx + 4;
			small_button(H_WM_DEL, bx, ky, 92, kh, "⌫", 0);
		}
		ky += krow;
	}

	/* Submit button at foot */
	const char *slabel = wm_busy ? "Working…"
	                   : wm_mode == WM_UNLOCK ? "Unlock"
	                   : wm_mode == WM_INIT ? "Create Vault"
	                   : wm_mode == WM_CHANGE ? "Save Passphrase"
	                   : wm_mode == WM_RESTORE ? "Next: Set Passphrase"
	                   : "Restore Wallet";
	int min_w = wm_mode == WM_RESTORE ? 12 : (wm_mode == WM_UNLOCK ? 1 : 5);
	int can_go = !wm_busy && wm_nwords >= min_w;
	button(can_go ? H_WM_SUBMIT : 0, MARGIN, sub_y, DW - 2 * MARGIN, sub_h, slabel, can_go ? 1 : 0);
}
static void wm_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK && !wm_busy) { pop(); return; }
	if (wm_busy) return;
	if (e->hot == H_WM_RAND) { wm_generate_random_passphrase(); wm_peek_idx = -1; redraw(RD_FAST); return; }
	if (e->hot == H_WM_REVEAL) { wm_show_words = !wm_show_words; redraw(RD_FAST); return; }
	if (e->hot == H_WM_BACKWORD && wm_nwords > 0) {
		wm_nwords--;
		wipe_buf(wm_words[wm_nwords], sizeof(wm_words[0]));
		wm_peek_idx = -1;
		wipe_buf(wm_status, sizeof(wm_status));
		redraw(RD_FAST);
		return;
	}
	if (e->hot == H_WM_DEL) {
		size_t pl = strlen(wm_prefix);
		if (pl > 0) wm_prefix[pl - 1] = 0, wm_recompute();
		else if (wm_nwords > 0) {
			wm_nwords--;
			wipe_buf(wm_words[wm_nwords], sizeof(wm_words[0]));
			wm_peek_idx = -1;
			wipe_buf(wm_status, sizeof(wm_status));
		}
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= H_WM_KEY0 && e->hot < H_WM_KEY0 + 26) {
		size_t pl = strlen(wm_prefix);
		if (pl < 8) {
			if (wm_peek_idx >= 0) { wm_peek_idx = -1; wipe_buf(wm_status, sizeof(wm_status)); }
			wm_prefix[pl] = (char)('a' + (e->hot - H_WM_KEY0));
			wm_prefix[pl + 1] = 0;
			wm_recompute();
			/* Auto-accept on the 4th letter (or on an exact unique 3-letter word like "dog") so
			 * 3-letter prefixes of longer words never jump early and steal the user's 4th tap. */
			if (wm_nmatches == 1 && wm_nwords < 12 &&
			    (pl + 1 >= 4 || strcmp(WL[wm_matches[0]], wm_prefix) == 0)) {
				snprintf(wm_words[wm_nwords], sizeof(wm_words[0]), "%s", WL[wm_matches[0]]);
				wm_peek_idx = wm_nwords;
				wm_nwords++;
				snprintf(wm_status, sizeof(wm_status), "Added #%d: %s (tap Drop word if wrong)", wm_nwords, wm_words[wm_peek_idx]);
				wm_prefix[0] = 0;
				wm_recompute();
			}
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot >= H_WM_MATCH0 && e->hot < H_WM_MATCH0 + wm_nmatches) {
		if (wm_nwords < 12) {
			snprintf(wm_words[wm_nwords], sizeof(wm_words[0]), "%s", WL[wm_matches[e->hot - H_WM_MATCH0]]);
			wm_peek_idx = wm_nwords;
			wm_nwords++;
			snprintf(wm_status, sizeof(wm_status), "Added #%d: %s (tap Drop word if wrong)", wm_nwords, wm_words[wm_peek_idx]);
			wm_prefix[0] = 0;
			wm_recompute();
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot == H_WM_SUBMIT) wm_submit();
}
static Screen vault_words_screen = {
	.name = "vault_words", .enter = wm_enter, .draw = wm_draw, .event = wm_event, .leave = wm_leave,
	.deghost = 1, .no_home = 1, .secure = 1,
};

/* =================================================================================================================
 * 2. Trusted Backup / Seed Reveal Screen (backup_words, seeds_show)
 * ================================================================================================================= */
static char bk_words[24][10];
static int bk_nwords, bk_revealed, bk_is_wallet, bk_quiz_idx, bk_quiz_opts[4], bk_in_quiz;
static char bk_status[160], bk_seed_id[64];

enum { H_BK_TOGGLE = 200, H_BK_VERIFY = 201, H_BK_QUIZ0 = 210 };

static void bk_wipe(void) {
	wipe_buf(bk_words, sizeof(bk_words));
	bk_nwords = 0, bk_revealed = 0, bk_in_quiz = 0, bk_status[0] = 0;
}
static void bk_load_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	if (!ok || !l) { json_err(l, bk_status, sizeof(bk_status)); redraw(RD_FAST); return; }
	jtok t[256];
	int nt = json_parse(l, strlen(l), t, 256);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int arr = res >= 0 ? json_get(l, t, res, "words") : -1;
	bk_nwords = 0;
	if (arr >= 0 && t[arr].type == J_ARR)
		for (int i = 0; i < t[arr].size && bk_nwords < 24; i++)
			json_str(l, t, json_at(t, arr, i), bk_words[bk_nwords++], sizeof(bk_words[0]));
	redraw(RD_FAST);
}
static void bk_verified_cb(int ok, const char *l, void *ctx) {
	(void)l, (void)ctx;
	bk_wipe();
	pop_and_finish(ok, ok ? "{\"action\":\"backup_verified\"}" : "{\"error\":\"verify failed\"}");
}
static void bk_enter(void) {
	ensure_wordlist();
	if (bk_is_wallet) vault_req("trusted", "backup_words", "{}", bk_load_cb, NULL);
	else {
		char args[128];
		snprintf(args, sizeof(args), "{\"id\":\"%s\"}", bk_seed_id);
		vault_req("trusted", "seeds_show_words", args, bk_load_cb, NULL);
	}
}
static void bk_leave(void) {
	bk_wipe();
	if (!cur_done) finish_trusted(0, "{\"cancelled\":true}");
}
static void bk_draw(void) {
	clear_screen(WHITE);
	header(bk_is_wallet ? "Wallet Seed Backup" : "Testnet Seed Words", NULL, 0);
	double y = HEADER_H + 24;
	if (bk_in_quiz) {
		char q[96];
		snprintf(q, sizeof(q), "Confirm backup: tap word #%d", bk_quiz_idx + 1);
		text_box(SEMI, 14, MARGIN, y + 30, DW - 2 * MARGIN, 50, CENTRE, BLACK, q);
		double by = y + 130;
		for (int i = 0; i < 4; i++) {
			const char *w = bk_quiz_opts[i] < 0 ? bk_words[bk_quiz_idx] : WL[bk_quiz_opts[i]];
			button(H_BK_QUIZ0 + i, MARGIN + 60, by, DW - 2 * MARGIN - 120, 68, w, 0);
			by += 88;
		}
		if (bk_status[0]) text_box(SANS, 10, MARGIN, by + 10, DW - 2 * MARGIN, 40, CENTRE, DARK, bk_status);
		return;
	}
	text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
	          "Screenshots are blocked on this screen. Write these words on paper and store them safely.");
	y += 72;
	if (!bk_revealed) {
		round_frame(MARGIN, y, DW - 2 * MARGIN, 420, 14, 2, LIGHT);
		text_box(SEMI, 14, MARGIN, y + 170, DW - 2 * MARGIN, 60, CENTRE, GRAY, "Hidden (tap below to reveal)");
	} else {
		round_frame(MARGIN, y, DW - 2 * MARGIN, 420, 14, 2, BLACK);
		for (int i = 0; i < bk_nwords; i++) {
			int col = i >= (bk_nwords + 1) / 2 ? 1 : 0;
			int row = col ? i - (bk_nwords + 1) / 2 : i;
			double wx = MARGIN + 28 + col * ((DW - 2 * MARGIN) / 2);
			double wy = y + 20 + row * 32;
			char wline[32];
			snprintf(wline, sizeof(wline), "%2d. %s", i + 1, bk_words[i]);
			text_box(MONO, 10, wx, wy, 260, 30, LEFT, BLACK, wline);
		}
	}
	if (bk_status[0]) text_box(SANS, 10, MARGIN, y + 436, DW - 2 * MARGIN, 36, LEFT, DARK, bk_status);
	button(H_BK_TOGGLE, MARGIN, DH - 200, DW - 2 * MARGIN, 68, bk_revealed ? "Hide words" : "Reveal words", 0);
	if (bk_is_wallet && bk_nwords > 0)
		button(H_BK_VERIFY, MARGIN, DH - 114, DW - 2 * MARGIN, 68, "I wrote them down — Verify", 1);
}
static void bk_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == H_BK_TOGGLE) { bk_revealed = !bk_revealed; redraw(RD_FAST); return; }
	if (e->hot == H_BK_VERIFY && bk_nwords > 0 && nwl >= 2048) {
		unsigned int qidx = 0, cslot = 0;
		if (os_rand_below((unsigned int)bk_nwords, &qidx) != 0 || os_rand_below(4, &cslot) != 0) {
			snprintf(bk_status, sizeof(bk_status), "Error: cannot read OS randomness (/dev/urandom)");
			redraw(RD_FAST);
			return;
		}
		bk_quiz_idx = (int)qidx;
		int correct_slot = (int)cslot;
		for (int i = 0; i < 4; i++) {
			if (i == correct_slot) { bk_quiz_opts[i] = -1; continue; }
			int picked = -1;
			for (int tries = 0; tries < 64; tries++) {
				unsigned int r = 0;
				if (os_rand_u32(&r) != 0) break;
				int cand = (int)(r & 2047);
				if (strcmp(WL[cand], bk_words[bk_quiz_idx]) == 0) continue;
				int dup = 0;
				for (int j = 0; j < i; j++)
					if (bk_quiz_opts[j] == cand) { dup = 1; break; }
				if (!dup) { picked = cand; break; }
			}
			if (picked < 0) {
				snprintf(bk_status, sizeof(bk_status), "Error: cannot read OS randomness (/dev/urandom)");
				redraw(RD_FAST);
				return;
			}
			bk_quiz_opts[i] = picked;
		}
		bk_in_quiz = 1, bk_status[0] = 0;
		redraw(RD_FAST);
		return;
	}
	if (bk_in_quiz && e->hot >= H_BK_QUIZ0 && e->hot < H_BK_QUIZ0 + 4) {
		int pick = e->hot - H_BK_QUIZ0;
		if (bk_quiz_opts[pick] == -1) {
			vault_req("trusted", "backup_verified", "{}", bk_verified_cb, NULL);
		} else {
			snprintf(bk_status, sizeof(bk_status), "Not word #%d — try again", bk_quiz_idx + 1);
			redraw(RD_FAST);
		}
	}
}
static Screen vault_backup_screen = {
	.name = "vault_backup", .enter = bk_enter, .draw = bk_draw, .event = bk_event, .leave = bk_leave,
	.deghost = 1, .no_home = 1, .secure = 1,
};

/* =================================================================================================================
 * 3. Trusted Payment Confirm Card + Send QR Screen (pay, pay_amount, pending_qr)
 * ================================================================================================================= */
static char py_mint[256], *py_args, py_cmd[32], py_qr[4096], py_err[180], py_tx_id[80];
static long py_amount;
static int py_stage; /* 0 = confirm card, 1 = waiting, 2 = QR screen, 3 = takeback confirm card, 4 = taking back */
static int py_qr_size = 1; /* 0=S, 1=M, 2=L */
static int py_invert, py_taken_back;
static unsigned char *py_bg;

enum {
	H_PY_CANCEL = 300, H_PY_CONFIRM = 301,
	H_PY_S = 310, H_PY_M = 311, H_PY_L = 312, H_PY_DIM = 313, H_PY_BRIGHT = 314,
	H_PY_INV = 315, H_PY_CLEAN = 316, H_PY_TAKEBACK = 317, H_PY_DONE = 318,
	H_PY_TB_NO = 320, H_PY_TB_YES = 321,
};

static void py_wipe(void) {
	wipe_buf(py_qr, sizeof(py_qr));
	if (py_args) wipe_buf(py_args, strlen(py_args)), free(py_args), py_args = NULL;
	free(py_bg), py_bg = NULL;
	py_stage = 0, py_err[0] = 0, py_tx_id[0] = 0, py_invert = 0, py_taken_back = 0;
}
static void py_done_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	if (!ok || !l) {
		json_err(l, py_err, sizeof(py_err));
		py_stage = 0;
		redraw(RD_FAST);
		return;
	}
	jtok t[256];
	int nt = json_parse(l, strlen(l), t, 256);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int qk = res >= 0 ? json_get(l, t, res, "qr") : -1;
	int ak = res >= 0 ? json_get(l, t, res, "amount") : -1;
	int ik = res >= 0 ? json_get(l, t, res, "id") : -1;
	if (qk >= 0) json_str(l, t, qk, py_qr, sizeof(py_qr));
	if (ak >= 0) py_amount = (long)json_int(l, t, ak);
	if (ik >= 0) json_str(l, t, ik, py_tx_id, sizeof(py_tx_id));
	py_err[0] = 0;
	py_stage = 2;
	redraw(RD_FULL);
}
static void py_tb_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	if (!ok) {
		json_err(l, py_err, sizeof(py_err));
		free(py_bg), py_bg = NULL;
		py_stage = 2;
		redraw(RD_FAST);
		return;
	}
	py_taken_back = 1;
	pop();
}
static void py_enter(void) {
	light_read();
	py_bg = blur_take();
	if (!strcmp(py_cmd, "pending_qr")) {
		py_stage = 1;
		vault_req("trusted", "pending_qr", py_args, py_done_cb, NULL);
	}
}
static void py_leave(void) {
	int was_paid = py_stage >= 2 && !py_taken_back;
	int was_tb = py_taken_back;
	long amt = py_amount;
	py_wipe();
	if (!cur_done) {
		char res[96];
		if (was_tb) snprintf(res, sizeof(res), "{\"action\":\"taken_back\",\"amount\":%ld}", amt);
		else if (was_paid) snprintf(res, sizeof(res), "{\"action\":\"paid\",\"amount\":%ld}", amt);
		else snprintf(res, sizeof(res), "{\"cancelled\":true}");
		finish_trusted(was_paid || was_tb, res);
	}
}
static void py_ctl(int id, double x, double y, double w, double h, const char *label, int on) {
	if (on) round_rect(x, y, w, h, 14, BLACK);
	else round_rect(x, y, w, h, 14, WHITE), round_frame(x, y, w, h, 14, 2, BLACK);
	text_box(SEMI, 11, x, y, w, h, CENTRE, on ? WHITE : BLACK, label);
	hot(id, x, y, w, h, 14);
}
static void py_draw(void) {
	if (py_stage < 2) {
		if (py_bg) blur_put(py_bg);
		else clear_screen(WHITE);
		double cw = DW - 2 * MARGIN - 40, ch = 360, cx = (DW - cw) / 2, cy = 280;
		round_rect(cx + 6, cy + 6, cw, ch, 18, DARK);
		round_rect(cx, cy, cw, ch, 18, WHITE);
		round_frame(cx, cy, cw, ch, 18, 2.5, BLACK);
		char head[96];
		snprintf(head, sizeof(head), "Pay %ld sat?", py_amount);
		text_box(SEMI, 18, cx + 24, cy + 36, cw - 48, 56, CENTRE, BLACK, head);
		text_wrap(SANS, 10, cx + 28, cy + 106, cw - 56, 3, 0, CENTRE, DARK, py_mint);
		if (py_err[0]) text_wrap(SANS, 9, cx + 28, cy + 180, cw - 56, 2, 0, CENTRE, BLACK, py_err);
		double bw = (cw - 68) / 2;
		button(H_PY_CANCEL, cx + 24, cy + ch - 94, bw, 66, "Cancel", 0);
		button(py_stage == 0 ? H_PY_CONFIRM : 0, cx + 44 + bw, cy + ch - 94, bw, 66, py_stage == 0 ? "Pay" : "Signing…", 1);
		return;
	}
	if (py_stage == 3 || py_stage == 4) {
		/* Blurred Take back confirm card in upper half (opposite the bottom Take back button) */
		if (py_bg) blur_put(py_bg);
		else clear_screen(WHITE);
		double cw = DW - 2 * MARGIN - 40, ch = 360, cx = (DW - cw) / 2, cy = 220;
		round_rect(cx + 6, cy + 6, cw, ch, 18, DARK);
		round_rect(cx, cy, cw, ch, 18, WHITE);
		round_frame(cx, cy, cw, ch, 18, 2.5, BLACK);
		char head[96];
		snprintf(head, sizeof(head), "Take back %ld sat?", py_amount);
		text_box(SEMI, 17, cx + 24, cy + 34, cw - 48, 52, CENTRE, BLACK, head);
		text_wrap(SANS, 10, cx + 28, cy + 102, cw - 56, 4, 0, CENTRE, DARK,
		          "Check with the mint and reclaim these coins into your purse if nobody has redeemed them yet.");
		double bw = (cw - 68) / 2;
		button(py_stage == 3 ? H_PY_TB_NO : 0, cx + 24, cy + ch - 94, bw, 66, "Cancel", 0);
		button(py_stage == 3 ? H_PY_TB_YES : 0, cx + 44 + bw, cy + ch - 94, bw, 66,
		       py_stage == 3 ? "Take back" : "Reclaiming…", 1);
		return;
	}
	clear_screen(py_invert ? BLACK : WHITE);
	char hdr[64];
	snprintf(hdr, sizeof(hdr), "Send %ld sat", py_amount);
	header(hdr, "Done", H_PY_DONE);
	double area_y = HEADER_H + 12, area_h = 656;
	double sz = py_qr_size == 0 ? 340 : py_qr_size == 1 ? 480 : 640;
	double qx = (DW - sz) / 2, qy = area_y + (area_h - sz) / 2;
	char uri[sizeof(py_qr) + 8];
	if (strncmp(py_qr, "cashu:", 6) == 0) snprintf(uri, sizeof(uri), "%s", py_qr);
	else snprintf(uri, sizeof(uri), "cashu:%s", py_qr);
	int qr_rc = draw_qr_box(qx, qy, sz, uri, py_invert);
	wipe_buf(uri, sizeof(uri));
	if (qr_rc == -2 && py_qr_size < 2)
		text_box(SANS, 12, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, py_invert ? WHITE : DARK, "Too big for this size — try L");
	else if (qr_rc != 0)
		text_box(SANS, 12, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, py_invert ? WHITE : DARK, "Too many coins for one QR");
	else if (py_qr_size < 2)
		text_box(SANS, 9.5, MARGIN, qy + sz + 12, DW - 2 * MARGIN, 32, CENTRE, py_invert ? LIGHT : GRAY,
		         "Bearer ecash — anyone who scans this can claim it");

	/* Controls strip (white band so buttons stay legible even when QR is inverted) */
	double cy = 770, gap = 10, w = 84, wi = 98, wc = 120, h = 66;
	double x0 = MARGIN;
	fill_rect(0, cy - 12, DW, DH - cy + 12, WHITE);
	py_ctl(H_PY_S, x0, cy, w, h, "S", py_qr_size == 0);
	py_ctl(H_PY_M, x0 + (w + gap), cy, w, h, "M", py_qr_size == 1);
	py_ctl(H_PY_L, x0 + 2 * (w + gap), cy, w, h, "L", py_qr_size == 2);
	py_ctl(H_PY_DIM, x0 + 3 * (w + gap), cy, w, h, "\xe2\x88\x92", 0);
	light_icon(x0 + 4 * (w + gap) - gap / 2, cy + h + 32, 42);
	py_ctl(H_PY_BRIGHT, x0 + 4 * (w + gap), cy, w, h, "+", 0);
	py_ctl(H_PY_INV, x0 + 5 * (w + gap), cy, wi, h, "Inv", py_invert);
	py_ctl(H_PY_CLEAN, x0 + 5 * (w + gap) + wi + gap, cy, wc, h, "Clean", 0);
	if (py_err[0])
		text_box(SANS, 9.5, MARGIN, cy + h + 14, DW - 2 * MARGIN, 36, LEFT, BLACK, py_err);
	if (py_tx_id[0])
		button(H_PY_TAKEBACK, MARGIN, DH - 108, DW - 2 * MARGIN, 74, "Take back (not scanned yet)", 0);
	else
		text_box(SANS, 9, MARGIN, DH - 64, DW - 2 * MARGIN, 36, CENTRE, GRAY,
		         "Bearer ecash — anyone who scans this can claim it");
}
static void py_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (py_stage == 3) {
		if (e->hot == HOT_BACK || e->hot == H_PY_TB_NO) {
			free(py_bg), py_bg = NULL;
			py_stage = 2;
			redraw(RD_FAST);
		} else if (e->hot == H_PY_TB_YES) {
			py_stage = 4, py_err[0] = 0;
			char *tb = NULL;
			size_t tl = 0, tc = 0;
			json_put(&tb, &tl, &tc, "{\"mint\":", 8);
			json_quote(&tb, &tl, &tc, py_mint, strlen(py_mint));
			json_put(&tb, &tl, &tc, ",\"id\":", 6);
			json_quote(&tb, &tl, &tc, py_tx_id, strlen(py_tx_id));
			json_put(&tb, &tl, &tc, "}", 1);
			vault_req("trusted", "takeback", tb ? tb : "{}", py_tb_cb, NULL);
			free(tb);
			redraw(RD_FAST);
		}
		return;
	}
	if (py_stage == 4) return;
	if (e->hot == HOT_BACK || e->hot == H_PY_CANCEL || e->hot == H_PY_DONE) { pop(); return; }
	if (py_stage == 0 && e->hot == H_PY_CONFIRM) {
		py_stage = 1, py_err[0] = 0;
		vault_req("trusted", py_cmd, py_args, py_done_cb, NULL);
		redraw(RD_FAST);
		return;
	}
	if (py_stage == 2) {
		int step = light_max() / 8 > 0 ? light_max() / 8 : 1;
		if (e->hot == H_PY_S) py_qr_size = 0, redraw(RD_FULL);
		else if (e->hot == H_PY_M) py_qr_size = 1, redraw(RD_FULL);
		else if (e->hot == H_PY_L) py_qr_size = 2, redraw(RD_FULL);
		else if (e->hot == H_PY_DIM) light_set(light_level() - step), redraw(RD_FAST);
		else if (e->hot == H_PY_BRIGHT) light_set(light_level() + step), redraw(RD_FAST);
		else if (e->hot == H_PY_INV) py_invert = !py_invert, redraw(RD_FLASH);
		else if (e->hot == H_PY_CLEAN) redraw(RD_FLASH);
		else if (e->hot == H_PY_TAKEBACK && py_tx_id[0]) {
			free(py_bg), py_bg = blur_take();
			py_stage = 3;
			redraw(RD_FAST);
		}
	}
}
static Screen vault_pay_screen = {
	.name = "vault_pay", .enter = py_enter, .draw = py_draw, .event = py_event, .leave = py_leave,
	.deghost = 1, .no_home = 1, .secure = 1,
};

/* =================================================================================================================
 * 4. Trusted Action Confirm Card (add_mint, wipe)
 * ================================================================================================================= */
static char cf_cmd[32], cf_title[64], cf_body[320], cf_args[512], cf_err[180];
static int cf_busy;
static unsigned char *cf_bg;
enum { H_CF_CANCEL = 400, H_CF_OK = 401 };

static void cf_done_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	cf_busy = 0;
	if (!ok) { json_err(l, cf_err, sizeof(cf_err)); redraw(RD_FAST); return; }
	pop_and_finish(1, l);
}
static void cf_enter(void) { cf_bg = blur_take(); cf_busy = 0, cf_err[0] = 0; }
static void cf_leave(void) {
	free(cf_bg), cf_bg = NULL;
	if (!cur_done) finish_trusted(0, "{\"cancelled\":true}");
}
static void cf_draw(void) {
	if (cf_bg) blur_put(cf_bg); else clear_screen(WHITE);
	double cw = DW - 2 * MARGIN - 40, ch = 380, cx = (DW - cw) / 2, cy = 270;
	round_rect(cx + 6, cy + 6, cw, ch, 18, DARK);
	round_rect(cx, cy, cw, ch, 18, WHITE);
	round_frame(cx, cy, cw, ch, 18, 2.5, BLACK);
	text_box(SEMI, 16, cx + 24, cy + 32, cw - 48, 48, CENTRE, BLACK, cf_title);
	text_wrap(SANS, 10, cx + 28, cy + 94, cw - 56, 5, 0, CENTRE, DARK, cf_body);
	if (cf_err[0]) text_wrap(SANS, 9, cx + 28, cy + 216, cw - 56, 2, 0, CENTRE, BLACK, cf_err);
	double bw = (cw - 68) / 2;
	button(cf_busy ? 0 : H_CF_CANCEL, cx + 24, cy + ch - 94, bw, 66, "Cancel", 0);
	button(cf_busy ? 0 : H_CF_OK, cx + 44 + bw, cy + ch - 94, bw, 66, cf_busy ? "Checking…" : "Confirm", 1);
}
static void cf_event(const Ev *e) {
	if (e->type != EV_TAP || cf_busy) return;
	if (e->hot == HOT_BACK || e->hot == H_CF_CANCEL) { pop(); return; }
	if (e->hot == H_CF_OK) {
		cf_busy = 1, cf_err[0] = 0;
		vault_req("trusted", cf_cmd, cf_args, cf_done_cb, NULL);
		redraw(RD_FAST);
	}
}
static Screen vault_confirm_screen = {
	.name = "vault_confirm", .enter = cf_enter, .draw = cf_draw, .event = cf_event, .leave = cf_leave,
	.deghost = 1, .no_home = 1, .secure = 1,
};

/* =================================================================================================================
 * 5. Trusted Seeds Creation & Check Screen (Type / Pick+Calc / Dice / Coin Flips / Hardware RNG; mainnet NEVER saved)
 * ================================================================================================================= */
enum { SG_PICK = 0, SG_WORD = 1, SG_FINALS = 2, SG_DICE = 3, SG_FLIPS = 4, SG_REVIEW = 5 };
static int sg_nwords = 12, sg_main = 0, sg_mode = SG_PICK, sg_calc = 0;
static char sg_input[260], sg_words[24][10], sg_typed[10], sg_finals[128][10];
static char sg_fp[20], sg_zpub[140], sg_label[80], sg_err[180];
static int sg_cur, sg_got_nwords, sg_nfinals, sg_final_page, sg_reveal, sg_show_qr, sg_invalid, sg_busy;

enum {
	H_SG_12 = 500, H_SG_24, H_SG_TEST, H_SG_MAIN,
	H_SG_TYPE, H_SG_CALC, H_SG_DICE, H_SG_FLIPS, H_SG_RAND,
	H_SG_D1 = 520, H_SG_UNDO = 530,
	H_SG_REVEAL = 531, H_SG_ZPUB = 532, H_SG_SAVE = 533, H_SG_DONE = 534, H_SG_FIX = 535,
	H_SG_PICK_FINAL = 536, H_SG_DEL = 537,
	H_SG_KEY0 = 540,   /* 26 letters a..z */
	H_SG_MATCH0 = 570, /* up to 8 matches */
	H_SG_FINAL0 = 600, /* up to 128 valid final words */
};

static void sg_wipe(void) {
	wipe_buf(sg_input, sizeof(sg_input));
	wipe_buf(sg_words, sizeof(sg_words));
	wipe_buf(sg_typed, sizeof(sg_typed));
	wipe_buf(sg_finals, sizeof(sg_finals));
	wipe_buf(sg_zpub, sizeof(sg_zpub));
	sg_fp[0] = 0, sg_label[0] = 0, sg_err[0] = 0;
	sg_cur = 0, sg_got_nwords = 0, sg_nfinals = 0, sg_final_page = 0;
	sg_reveal = 0, sg_show_qr = 0, sg_invalid = 0, sg_busy = 0, sg_calc = 0, sg_mode = SG_PICK;
}

static int sg_wl_matches(const char *pre, int *first) {
	size_t l = strlen(pre);
	int n = 0;
	for (int i = 0; i < nwl; i++) {
		if (!strncmp(WL[i], pre, l)) {
			if (!n && first) *first = i;
			n++;
		}
	}
	return n;
}

static void sg_pips(double cx, double cy, double s, int n, int g) {
	static const signed char P[7][7][2] = {
		{{0}},
		{{0, 0}},
		{{-1, -1}, {1, 1}},
		{{-1, -1}, {0, 0}, {1, 1}},
		{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}},
		{{-1, -1}, {1, -1}, {0, 0}, {-1, 1}, {1, 1}},
		{{-1, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {1, 1}},
	};
	for (int i = 0; i < n; i++)
		disc(cx + P[n][i][0] * s * 0.28, cy + P[n][i][1] * s * 0.28, s * 0.10, g);
}

static void sg_gen_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	if (!ok || !l) { json_err(l, sg_err, sizeof(sg_err)); redraw(RD_FAST); return; }
	static jtok t[400];
	int nt = json_parse(l, strlen(l), t, 400);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int arr = res >= 0 ? json_get(l, t, res, "words") : -1;
	int acct = res >= 0 ? json_get(l, t, res, "account") : -1;
	sg_got_nwords = 0;
	if (arr >= 0 && t[arr].type == J_ARR)
		for (int i = 0; i < t[arr].size && sg_got_nwords < 24; i++)
			json_str(l, t, json_at(t, arr, i), sg_words[sg_got_nwords++], sizeof(sg_words[0]));
	sg_fp[0] = 0, sg_zpub[0] = 0;
	if (acct >= 0) {
		int k;
		if ((k = json_get(l, t, acct, "fingerprint")) >= 0) json_str(l, t, k, sg_fp, sizeof(sg_fp));
		if ((k = json_get(l, t, acct, "zpub")) >= 0) json_str(l, t, k, sg_zpub, sizeof(sg_zpub));
	}
	sg_err[0] = 0, sg_invalid = 0, sg_show_qr = 0, sg_reveal = 1, sg_mode = SG_REVIEW;
	redraw(RD_FAST);
}

static void sg_check_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	sg_got_nwords = sg_nwords;
	sg_fp[0] = 0, sg_zpub[0] = 0, sg_show_qr = 0;
	if (!ok || !l) {
		json_err(l, sg_err, sizeof(sg_err));
		sg_invalid = 1, sg_reveal = 1, sg_mode = SG_REVIEW;
		redraw(RD_FAST);
		return;
	}
	static jtok t[256];
	int nt = json_parse(l, strlen(l), t, 256);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int k = res >= 0 ? json_get(l, t, res, "fingerprint") : -1;
	if (k >= 0) json_str(l, t, k, sg_fp, sizeof(sg_fp));
	int acct = res >= 0 ? json_get(l, t, res, "account") : -1;
	if (acct >= 0) {
		if ((k = json_get(l, t, acct, "fingerprint")) >= 0 && !sg_fp[0]) json_str(l, t, k, sg_fp, sizeof(sg_fp));
		if ((k = json_get(l, t, acct, "zpub")) >= 0) json_str(l, t, k, sg_zpub, sizeof(sg_zpub));
	}
	sg_err[0] = 0, sg_invalid = 0, sg_reveal = 1, sg_mode = SG_REVIEW;
	redraw(RD_FAST);
}

static void sg_finals_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	sg_nfinals = 0, sg_final_page = 0;
	if (!ok || !l) { json_err(l, sg_err, sizeof(sg_err)); redraw(RD_FAST); return; }
	static jtok t[300];
	int nt = json_parse(l, strlen(l), t, 300);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int arr = res >= 0 ? json_get(l, t, res, "finals") : -1;
	if (arr >= 0 && t[arr].type == J_ARR)
		for (int i = 0; i < t[arr].size && sg_nfinals < 128; i++)
			json_str(l, t, json_at(t, arr, i), sg_finals[sg_nfinals++], sizeof(sg_finals[0]));
	if (!sg_nfinals) { snprintf(sg_err, sizeof(sg_err), "Could not compute valid last words"); }
	else sg_err[0] = 0;
	redraw(RD_FAST);
}

static void sg_save_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	if (!ok) { json_err(l, sg_err, sizeof(sg_err)); redraw(RD_FAST); return; }
	sg_wipe();
	pop_and_finish(1, "{\"action\":\"seed_saved\"}");
}

static void sg_do_save_testnet(const char *label) {
	if (sg_main || sg_got_nwords <= 0 || sg_busy) return;
	char lab[80];
	if (label && label[0]) snprintf(lab, sizeof(lab), "%s", label);
	else snprintf(lab, sizeof(lab), "Practice %s", sg_fp[0] ? sg_fp : "seed");
	char *args = NULL;
	size_t al = 0, ac = 0;
	json_put(&args, &al, &ac, "{\"label\":", 9);
	json_quote(&args, &al, &ac, lab, strlen(lab));
	json_put(&args, &al, &ac, ",\"net\":\"test\",\"words\":[", 23);
	for (int i = 0; i < sg_got_nwords; i++) {
		if (i) json_put(&args, &al, &ac, ",", 1);
		json_quote(&args, &al, &ac, sg_words[i], strlen(sg_words[i]));
	}
	json_put(&args, &al, &ac, "]}", 2);
	sg_busy = 1, sg_err[0] = 0;
	vault_req("trusted", "seeds_save_testnet", args ? args : "{}", sg_save_cb, NULL);
	if (args) wipe_buf(args, al), free(args);
	redraw(RD_FAST);
}

static void sg_label_done(const char *text) {
	snprintf(sg_label, sizeof(sg_label), "%s", text ? text : "");
	sg_do_save_testnet(sg_label);
}

static void sg_submit_words(void) {
	char *args = NULL;
	size_t al = 0, ac = 0;
	if (sg_calc) {
		json_put(&args, &al, &ac, "{\"mode\":\"finals\",\"words\":[", 26);
		for (int i = 0; i < sg_nwords - 1; i++) {
			if (i) json_put(&args, &al, &ac, ",", 1);
			json_quote(&args, &al, &ac, sg_words[i], strlen(sg_words[i]));
		}
		json_put(&args, &al, &ac, "]}", 2);
		sg_mode = SG_FINALS, sg_nfinals = 0, sg_final_page = 0, sg_busy = 1, sg_err[0] = 0;
		vault_req("trusted", "seeds_generate_ephemeral", args ? args : "{}", sg_finals_cb, NULL);
	} else {
		json_put(&args, &al, &ac, "{\"net\":", 7);
		json_quote(&args, &al, &ac, sg_main ? "main" : "test", 4);
		json_put(&args, &al, &ac, ",\"words\":[", 10);
		for (int i = 0; i < sg_nwords; i++) {
			if (i) json_put(&args, &al, &ac, ",", 1);
			json_quote(&args, &al, &ac, sg_words[i], strlen(sg_words[i]));
		}
		json_put(&args, &al, &ac, "]}", 2);
		sg_busy = 1, sg_err[0] = 0;
		vault_req("trusted", "seeds_check", args ? args : "{}", sg_check_cb, NULL);
	}
	if (args) wipe_buf(args, al), free(args);
	redraw(RD_FAST);
}

static void sg_take_word(const char *w) {
	snprintf(sg_words[sg_cur], sizeof(sg_words[0]), "%s", w);
	int last = sg_calc ? sg_nwords - 2 : sg_nwords - 1;
	if (sg_cur < last) {
		sg_cur++;
		snprintf(sg_typed, sizeof(sg_typed), "%s", sg_words[sg_cur]);
		redraw(RD_FAST);
		return;
	}
	sg_submit_words();
}

static void sg_enter(void) { ensure_wordlist(); }
static void sg_leave(void) {
	press_feedback = 1;
	sg_wipe();
	if (!cur_done) finish_trusted(0, "{\"cancelled\":true}");
}

static void sg_card(int id, double y, double h, const char *title, const char *body) {
	round_frame(MARGIN, y, DW - 2 * MARGIN, h, 16, 2.5, BLACK);
	text_box(BOLD, 12.5, MARGIN + 22, y + 10, DW - 2 * MARGIN - 68, 38, LEFT, BLACK, title);
	text_box(SANS, 9.5, MARGIN + 22, y + 48, DW - 2 * MARGIN - 68, 36, LEFT, DARK, body);
	text_box(SEMI, 15, DW - MARGIN - 38, y, 22, h, RIGHT, GRAY, "\xe2\x80\xba");
	hot(id, MARGIN, y, DW - 2 * MARGIN, h, 16);
}

static void sg_draw_words_grid(double y, double bottom) {
	double w = DW - 2 * MARGIN - 16, cw = (w - 16) / 2;
	int half = (sg_got_nwords + 1) / 2;
	double rh = half > 0 ? (bottom - y) / half : 40;
	if (rh > 52) rh = 52;
	for (int i = 0; i < sg_got_nwords; i++) {
		int col = i >= half ? 1 : 0;
		int row = col ? i - half : i;
		double x = MARGIN + 8 + col * (cw + 16), yy = y + row * rh;
		char n[8];
		snprintf(n, sizeof(n), "%d.", i + 1);
		text_box(SANS, rh > 42 ? 10.5 : 9.0, x, yy, 58, rh, RIGHT, GRAY, n);
		text_box(MONO_BOLD, rh > 42 ? 13.0 : 10.5, x + 66, yy, cw - 66, rh, LEFT, BLACK, sg_words[i]);
		hline(x + 62, x + cw - 4, yy + rh - 3, 1, LIGHT);
	}
}

static void sg_draw(void) {
	press_feedback = (sg_mode == SG_WORD || sg_mode == SG_DICE || sg_mode == SG_FLIPS) ? 0 : 1;
	clear_screen(WHITE);
	double w = DW - 2 * MARGIN;

	if (sg_mode == SG_PICK) {
		header("Bitcoin Seed Tools", NULL, 0);
		double y = HEADER_H + 18, hw = (w - 16) / 2;
		static const char *L[] = {"12 words", "24 words"}, *N[] = {"Testnet", "Mainnet"};
		static const int F[] = {SEMI, SEMI};
		segmented_pill(H_SG_12, MARGIN, y, hw, 58, L, F, 2, sg_nwords == 24);
		segmented_pill(H_SG_TEST, MARGIN + hw + 16, y, hw, 58, N, F, 2, sg_main);
		y += 74;
		if (sg_main) {
			round_rect(MARGIN, y, w, 40, 10, BLACK);
			text_box(SEMI, 9.5, MARGIN + 12, y, w - 24, 40, CENTRE, WHITE,
			         "Mainnet words are never saved on CyberSlate");
			y += 52;
		}
		char b1[120], b2[120], b3[120];
		snprintf(b1, sizeof(b1), "Choose %d words; calculate valid last words.", sg_nwords - 1);
		snprintf(b2, sizeof(b2), "%d rolls (1\xe2\x80\x93" "6): SeedSigner SHA-256.", sg_nwords == 12 ? 50 : 99);
		snprintf(b3, sizeof(b3), "%d flips (Heads=1, Tails=0): SeedSigner.", sg_nwords == 12 ? 128 : 256);
		double ch = 96, gap = 12;
		sg_card(H_SG_TYPE, y, ch, "Type my words", "Check or import a seed you already have."), y += ch + gap;
		sg_card(H_SG_CALC, y, ch, "Pick words, calculate the last", b1), y += ch + gap;
		sg_card(H_SG_DICE, y, ch, "Roll dice", b2), y += ch + gap;
		sg_card(H_SG_FLIPS, y, ch, "Flip a coin", b3), y += ch + gap;
		sg_card(H_SG_RAND, y, ch, "Generate from hardware RNG", "Instant random BIP-39 words from this device.");
		if (sg_busy) text_box(SANS, 10.5, MARGIN, DH - 56, w, 36, CENTRE, GRAY, "Working\xe2\x80\xa6");
		else if (sg_err[0]) text_wrap(SANS, 9.5, MARGIN, DH - 62, w, 2, 0, CENTRE, BLACK, sg_err);
		return;
	}

	if (sg_mode == SG_WORD) {
		char hdr[64];
		snprintf(hdr, sizeof(hdr), "Word %d of %d", sg_cur + 1, sg_nwords);
		header(hdr, NULL, 0);
		double y = HEADER_H + 16;
		if (sg_cur > 0) {
			char prev[48];
			snprintf(prev, sizeof(prev), "after %d. %s", sg_cur, sg_words[sg_cur - 1]);
			text_box(SANS, 10, MARGIN, y, w, 30, LEFT, GRAY, prev);
		}
		round_frame(MARGIN, y + 34, w, 86, 16, 2.5, BLACK);
		char shown[16];
		snprintf(shown, sizeof(shown), "%s_", sg_typed);
		text_box(MONO_BOLD, 22, MARGIN + 22, y + 34, w - 44, 86, LEFT, BLACK, shown);
		int first = 0, nm = sg_typed[0] ? sg_wl_matches(sg_typed, &first) : 0;
		double my = y + 136, mw = (w - 16) / 2, mh = 64;
		if (sg_typed[0]) {
			for (int k = 0; k < nm && k < 8; k++) {
				double mx = MARGIN + (k % 2) * (mw + 16), yy = my + (k / 2) * (mh + 10);
				int exact = (nm == 1) || !strcmp(WL[first + k], sg_typed);
				if (exact) round_rect(mx, yy, mw, mh, 14, BLACK);
				else round_frame(mx, yy, mw, mh, 14, 2.5, BLACK);
				text_box(SEMI, 13.5, mx, yy, mw, mh, CENTRE, exact ? WHITE : BLACK, WL[first + k]);
				hot(H_SG_MATCH0 + k, mx, yy, mw, mh, 14);
			}
		} else {
			text_wrap(SANS, 10.5, MARGIN, my + 24, w, 3, 0, CENTRE, GRAY,
			          "Type the first letters of the BIP-39 word. Only letters that continue a valid word are enabled.");
		}
		if (nm > 8) {
			char more[48];
			snprintf(more, sizeof(more), "+ %d more: type another letter", nm - 8);
			text_box(SANS, 9.5, MARGIN, my + 4 * (mh + 10), w, 28, CENTRE, GRAY, more);
		}
		if (sg_busy) text_box(SANS, 10.5, MARGIN, my + 4 * (mh + 10) + 28, w, 30, CENTRE, DARK, "Checking\xe2\x80\xa6");
		else if (sg_err[0]) text_wrap(SANS, 9.5, MARGIN, my + 4 * (mh + 10) + 28, w, 2, 0, CENTRE, BLACK, sg_err);

		static const char *KB[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
		double kw = (w - 9 * 8) / 10, kh = 84, ky = DH - 3 * (kh + 10) - 22;
		for (int r = 0; r < 3; r++) {
			size_t nk = strlen(KB[r]);
			double x0 = MARGIN + (w - nk * kw - (nk - 1) * 8) / 2 - (r == 2 ? kw * 0.75 : 0);
			for (size_t i = 0; i < nk; i++) {
				char pre[12], lb[2] = {KB[r][i], 0};
				snprintf(pre, sizeof(pre), "%s%c", sg_typed, KB[r][i]);
				int ok = strlen(sg_typed) < 8 && sg_wl_matches(pre, NULL) > 0;
				double kx = x0 + i * (kw + 8), yy = ky + r * (kh + 10);
				round_frame(kx, yy, kw, kh, 12, ok ? 2.5 : 1.5, ok ? BLACK : LIGHT);
				text_box(SEMI, 15.5, kx, yy, kw, kh, CENTRE, ok ? BLACK : LIGHT, lb);
				if (ok) hot(H_SG_KEY0 + (KB[r][i] - 'a'), kx, yy, kw, kh, 12);
			}
			if (r == 2) {
				double bx = x0 + nk * (kw + 8), bw = kw * 1.5 + 8;
				round_rect(bx, ky + 2 * (kh + 10), bw, kh, 12, BLACK);
				text_box(SEMI, 14, bx, ky + 2 * (kh + 10), bw, kh, CENTRE, WHITE, "\xe2\x8c\xab");
				hot(H_SG_DEL, bx, ky + 2 * (kh + 10), bw, kh, 12);
			}
		}
		return;
	}

	if (sg_mode == SG_FINALS) {
		header("The Last Word", NULL, 0);
		double y = HEADER_H + 18;
		char sub[200];
		snprintf(sub, sizeof(sub), "Any of these %d words makes your %d words a valid BIP-39 seed. Pick one, or let CyberSlate choose.",
		         sg_nfinals ? sg_nfinals : (sg_nwords == 12 ? 128 : 8), sg_nwords - 1);
		y = text_wrap(SANS, 10, MARGIN, y, w, 3, 0, LEFT, DARK, sub) + 12;
		if (!sg_nfinals) {
			text_box(SANS, 12, MARGIN, y + 100, w, 50, CENTRE, GRAY, sg_err[0] ? sg_err : "Working it out\xe2\x80\xa6");
			return;
		}
		int per = 32, pages = (sg_nfinals + per - 1) / per;
		double cw = (w - 3 * 10) / 4, ch = 64;
		for (int k = 0; k < per && sg_final_page * per + k < sg_nfinals; k++) {
			int i = sg_final_page * per + k;
			double fx = MARGIN + (k % 4) * (cw + 10), yy = y + (k / 4) * (ch + 10);
			round_frame(fx, yy, cw, ch, 14, 2, BLACK);
			text_box(SEMI, 11, fx, yy, cw, ch, CENTRE, BLACK, sg_finals[i]);
			hot(H_SG_FINAL0 + i, fx, yy, cw, ch, 14);
		}
		button(sg_busy ? 0 : H_SG_PICK_FINAL, MARGIN, DH - 178, w, 74, sg_busy ? "Working\xe2\x80\xa6" : "Pick one for me", 1);
		pager(DH - 76, sg_final_page, pages);
		if (sg_err[0]) text_wrap(SANS, 9.5, MARGIN, DH - 98, w, 2, 0, CENTRE, BLACK, sg_err);
		return;
	}

	if (sg_mode == SG_DICE || sg_mode == SG_FLIPS) {
		int is_dice = sg_mode == SG_DICE;
		int need = is_dice ? (sg_nwords == 12 ? 50 : 99) : (sg_nwords == 12 ? 128 : 256);
		int have = (int)strlen(sg_input);
		char hdr[64];
		snprintf(hdr, sizeof(hdr), "%s: %d of %d", is_dice ? "Dice" : "Coin", have, need);
		header(hdr, NULL, 0);
		double y = HEADER_H + 18;
		text_wrap(SANS, 10, MARGIN, y, w, 3, 0, LEFT, DARK,
		          is_dice ? "Roll a real die and tap its face each time. Words come from SHA-256 of the roll string (SeedSigner)."
		                  : "Flip a real coin and tap Heads (1) or Tails (0). Words come from SHA-256 of the bit string (SeedSigner).");
		y += 88;
		progress_bar(MARGIN, y, w, 14, (double)have / need);
		char shown[420];
		int o = 0;
		for (int i = 0; i < have && o < (int)sizeof(shown) - 3; i++) {
			if (i && i % 10 == 0) shown[o++] = ' ';
			shown[o++] = is_dice ? sg_input[i] : (sg_input[i] == '1' ? 'H' : 'T');
		}
		shown[o] = 0;
		text_wrap(MONO, 10, MARGIN, y + 26, w, 8, 0, LEFT, BLACK, have ? shown : "");

		double by = DH - (is_dice ? 414 : 316);
		if (is_dice) {
			double bw = (w - 2 * 16) / 3, bh = 144;
			for (int k = 0; k < 6; k++) {
				double bx = MARGIN + (k % 3) * (bw + 16), yy = by + (k / 3) * (bh + 16);
				round_frame(bx, yy, bw, bh, 22, 3, BLACK);
				sg_pips(bx + bw / 2, yy + bh / 2, bh * 0.78, k + 1, BLACK);
				hot(H_SG_D1 + k, bx, yy, bw, bh, 22);
			}
		} else {
			double bw = (w - 16) / 2, bh = 186;
			for (int k = 0; k < 2; k++) {
				double bx = MARGIN + k * (bw + 16);
				ring(bx + bw / 2, by + bh / 2, bh / 2 - 8, 4, BLACK);
				text_box(BOLD, 16, bx, by, bw, bh, CENTRE, BLACK, k ? "Tails" : "Heads");
				hot(H_SG_D1 + k, bx, by, bw, bh, bh / 2);
			}
		}
		if (have) small_button(H_SG_UNDO, MARGIN, DH - 84, 180, 56, "Undo", 0);
		if (sg_busy) text_box(SANS, 10.5, MARGIN + 200, DH - 84, w - 200, 56, LEFT, DARK, "Working\xe2\x80\xa6");
		else if (sg_err[0]) text_wrap(SANS, 9.5, MARGIN + 200, DH - 86, w - 200, 2, 0, LEFT, BLACK, sg_err);
		return;
	}

	/* SG_REVIEW */
	if (sg_invalid) {
		header("Not a Valid Seed", NULL, 0);
		double y = HEADER_H + 20;
		y = text_wrap(SANS, 11, MARGIN, y, w, 3, 0, LEFT, BLACK, sg_err[0] ? sg_err : "These words failed the BIP-39 checksum.") + 10;
		y = text_wrap(SANS, 10, MARGIN, y, w, 3, 0, LEFT, DARK,
		              "Usually one word is wrong. Go back to check each word against your paper copy.") + 16;
		sg_draw_words_grid(y, DH - 120);
		button(H_SG_FIX, MARGIN, DH - 98, w, 70, "Go back & edit words", 1);
		return;
	}

	header(sg_main ? "Mainnet Seed" : "Testnet Seed", NULL, 0);
	double y = HEADER_H + 16;
	if (sg_main) {
		round_rect(MARGIN, y, w, 40, 10, BLACK);
		text_box(SEMI, 9.0, MARGIN + 12, y, w - 24, 40, CENTRE, WHITE,
		         "NEVER SAVED \xe2\x80\x94 write down words or scan zpub now");
		y += 48;
	}
	char sub[120];
	snprintf(sub, sizeof(sub), "Fingerprint %s \xc2\xb7 %d words \xc2\xb7 %s", sg_fp, sg_got_nwords, sg_main ? "Mainnet" : "Testnet");
	text_box(SEMI, 10.5, MARGIN, y, w, 32, LEFT, DARK, sub);
	y += 38;

	if (sg_show_qr && sg_zpub[0]) {
		double qsz = 380;
		draw_qr_box((DW - qsz) / 2, y + 6, qsz, sg_zpub, 0);
		text_box(SEMI, 10, MARGIN, y + qsz + 14, w, 28, CENTRE, BLACK,
		         sg_main ? "Account zpub (BIP-84 watch-only)" : "Account vpub (BIP-84 testnet)");
		text_wrap(MONO, 8.5, MARGIN, y + qsz + 46, w, 4, 0, LEFT, DARK, sg_zpub);
	} else {
		double grid_bot = DH - 216;
		round_frame(MARGIN, y, w, grid_bot - y, 12, 2, BLACK);
		if (sg_reveal) sg_draw_words_grid(y + 10, grid_bot - 8);
		else text_box(SEMI, 13, MARGIN, y + (grid_bot - y) / 2 - 25, w, 50, CENTRE, GRAY, "Hidden");
	}
	if (sg_err[0]) text_wrap(SANS, 9.5, MARGIN, DH - 210, w, 2, 0, LEFT, BLACK, sg_err);

	double bw = (w - 16) / 2;
	if (sg_zpub[0]) {
		button(H_SG_REVEAL, MARGIN, DH - 196, bw, 62,
		       sg_show_qr ? "Show words" : (sg_reveal ? "Hide words" : "Reveal words"), 0);
		button(H_SG_ZPUB, MARGIN + bw + 16, DH - 196, bw, 62,
		       sg_show_qr ? "Hide QR" : (sg_main ? "Show zpub QR" : "Show vpub QR"), sg_show_qr);
	} else {
		button(H_SG_REVEAL, MARGIN, DH - 196, w, 62, sg_reveal ? "Hide words" : "Reveal words", 0);
	}
	if (!sg_main)
		button(sg_busy ? 0 : H_SG_SAVE, MARGIN, DH - 114, w, 72, sg_busy ? "Saving\xe2\x80\xa6" : "Save testnet seed to Vault", 1);
	else
		button(H_SG_DONE, MARGIN, DH - 114, w, 72, "Done (discard \xe2\x80\x94 never saved)", 1);
}

static void sg_event(const Ev *e) {
	if (sg_mode == SG_FINALS && sg_nfinals > 32) {
		int pages = (sg_nfinals + 31) / 32;
		if (pager_event(e, &sg_final_page, pages, 0)) return;
	}
	if (e->type != EV_TAP || sg_busy) return;
	if (e->hot == H_SG_DONE) { pop(); return; }

	if (sg_mode == SG_PICK) {
		if (e->hot == HOT_BACK) { pop(); return; }
		if (e->hot == H_SG_12) sg_nwords = 12, redraw(RD_FAST);
		else if (e->hot == H_SG_24) sg_nwords = 24, redraw(RD_FAST);
		else if (e->hot == H_SG_TEST) sg_main = 0, redraw(RD_FAST);
		else if (e->hot == H_SG_MAIN) sg_main = 1, redraw(RD_FAST);
		else if (e->hot == H_SG_TYPE || e->hot == H_SG_CALC) {
			if (!nwl) { ensure_wordlist(); snprintf(sg_err, sizeof(sg_err), "Loading BIP-39 word list\xe2\x80\xa6"); redraw(RD_FAST); return; }
			wipe_buf(sg_words, sizeof(sg_words));
			sg_typed[0] = 0, sg_err[0] = 0, sg_cur = 0;
			sg_calc = (e->hot == H_SG_CALC);
			sg_mode = SG_WORD;
			redraw(RD_FAST);
		} else if (e->hot == H_SG_DICE || e->hot == H_SG_FLIPS) {
			wipe_buf(sg_input, sizeof(sg_input));
			sg_err[0] = 0;
			sg_mode = (e->hot == H_SG_DICE) ? SG_DICE : SG_FLIPS;
			redraw(RD_FAST);
		} else if (e->hot == H_SG_RAND) {
			char args[128];
			snprintf(args, sizeof(args), "{\"mode\":\"random\",\"nwords\":%d,\"net\":\"%s\"}",
			         sg_nwords, sg_main ? "main" : "test");
			sg_busy = 1, sg_err[0] = 0;
			vault_req("trusted", "seeds_generate_ephemeral", args, sg_gen_cb, NULL);
			redraw(RD_FAST);
		}
		return;
	}

	if (sg_mode == SG_WORD) {
		if (e->hot == HOT_BACK) {
			if (sg_cur > 0) {
				sg_cur--;
				snprintf(sg_typed, sizeof(sg_typed), "%s", sg_words[sg_cur]);
				sg_err[0] = 0;
				redraw(RD_FAST);
			} else {
				sg_mode = SG_PICK, sg_err[0] = 0, redraw(RD_FAST);
			}
			return;
		}
		size_t tl = strlen(sg_typed);
		if (e->hot >= H_SG_KEY0 && e->hot < H_SG_KEY0 + 26 && tl < 8) {
			sg_typed[tl] = (char)('a' + (e->hot - H_SG_KEY0));
			sg_typed[tl + 1] = 0;
			int first = 0, nm = sg_wl_matches(sg_typed, &first);
			if (nm == 1 && (tl + 1 >= 4 || !strcmp(WL[first], sg_typed))) { sg_take_word(WL[first]); return; }
			redraw(RD_FAST);
			return;
		}
		if (e->hot == H_SG_DEL) {
			if (tl > 0) sg_typed[tl - 1] = 0, redraw(RD_FAST);
			return;
		}
		if (e->hot >= H_SG_MATCH0 && e->hot < H_SG_MATCH0 + 8) {
			int first = 0, nm = sg_wl_matches(sg_typed, &first), k = e->hot - H_SG_MATCH0;
			if (k < nm) sg_take_word(WL[first + k]);
		}
		return;
	}

	if (sg_mode == SG_FINALS) {
		if (e->hot == HOT_BACK) {
			sg_mode = SG_WORD;
			sg_cur = sg_nwords - 2;
			snprintf(sg_typed, sizeof(sg_typed), "%s", sg_words[sg_cur]);
			redraw(RD_FAST);
			return;
		}
		if (!sg_nfinals) return;
		int idx = -1;
		if (e->hot == H_SG_PICK_FINAL) {
			unsigned int r = 0;
			if (os_rand_below((unsigned int)sg_nfinals, &r) != 0) {
				snprintf(sg_err, sizeof(sg_err), "Error: cannot read OS randomness (/dev/urandom)");
				redraw(RD_FAST);
				return;
			}
			idx = (int)r;
		} else if (e->hot >= H_SG_FINAL0 && e->hot < H_SG_FINAL0 + sg_nfinals) {
			idx = e->hot - H_SG_FINAL0;
		}
		if (idx >= 0) {
			char *args = NULL;
			size_t al = 0, ac = 0;
			json_put(&args, &al, &ac, "{\"mode\":\"finish\",\"net\":", 23);
			json_quote(&args, &al, &ac, sg_main ? "main" : "test", 4);
			json_put(&args, &al, &ac, ",\"pick\":", 8);
			json_quote(&args, &al, &ac, sg_finals[idx], strlen(sg_finals[idx]));
			json_put(&args, &al, &ac, ",\"words\":[", 10);
			for (int i = 0; i < sg_nwords - 1; i++) {
				if (i) json_put(&args, &al, &ac, ",", 1);
				json_quote(&args, &al, &ac, sg_words[i], strlen(sg_words[i]));
			}
			json_put(&args, &al, &ac, "]}", 2);
			sg_busy = 1, sg_err[0] = 0;
			vault_req("trusted", "seeds_generate_ephemeral", args ? args : "{}", sg_gen_cb, NULL);
			if (args) wipe_buf(args, al), free(args);
			redraw(RD_FAST);
		}
		return;
	}

	if (sg_mode == SG_DICE || sg_mode == SG_FLIPS) {
		int is_dice = sg_mode == SG_DICE;
		int need = is_dice ? (sg_nwords == 12 ? 50 : 99) : (sg_nwords == 12 ? 128 : 256);
		size_t have = strlen(sg_input);
		if (e->hot == HOT_BACK) { sg_mode = SG_PICK, sg_err[0] = 0, redraw(RD_FAST); return; }
		if (e->hot == H_SG_UNDO) {
			if (have > 0) sg_input[have - 1] = 0, redraw(RD_FAST);
			else sg_mode = SG_PICK, redraw(RD_FAST);
			return;
		}
		if (e->hot >= H_SG_D1 && e->hot < H_SG_D1 + (is_dice ? 6 : 2) && (int)have < need) {
			char ch = is_dice ? (char)('1' + (e->hot - H_SG_D1)) : (e->hot == H_SG_D1 ? '1' : '0');
			sg_input[have] = ch, sg_input[have + 1] = 0;
			if ((int)have + 1 >= need) {
				char args[400];
				snprintf(args, sizeof(args), "{\"mode\":\"%s\",\"%s\":\"%s\",\"net\":\"%s\"}",
				         is_dice ? "dice" : "flips", is_dice ? "rolls" : "bits", sg_input, sg_main ? "main" : "test");
				sg_busy = 1, sg_err[0] = 0;
				vault_req("trusted", "seeds_generate_ephemeral", args, sg_gen_cb, NULL);
			}
			redraw(RD_FAST);
		}
		return;
	}

	/* SG_REVIEW */
	if (e->hot == HOT_BACK) {
		if (sg_invalid) {
			sg_invalid = 0, sg_mode = SG_WORD, sg_cur = sg_nwords - 1;
			snprintf(sg_typed, sizeof(sg_typed), "%s", sg_words[sg_cur]);
			redraw(RD_FAST);
		} else {
			pop();
		}
		return;
	}
	if (e->hot == H_SG_FIX && sg_invalid) {
		sg_invalid = 0, sg_mode = SG_WORD, sg_cur = sg_nwords - 1;
		snprintf(sg_typed, sizeof(sg_typed), "%s", sg_words[sg_cur]);
		redraw(RD_FAST);
		return;
	}
	if (e->hot == H_SG_REVEAL) {
		if (sg_show_qr) sg_show_qr = 0, sg_reveal = 1;
		else sg_reveal = !sg_reveal;
		redraw(RD_FAST);
		return;
	}
	if (e->hot == H_SG_ZPUB && sg_zpub[0]) {
		sg_show_qr = !sg_show_qr;
		redraw(sg_show_qr ? RD_FULL : RD_FAST);
		return;
	}
	if (e->hot == H_SG_SAVE && !sg_main && sg_got_nwords > 0) {
		char def[64];
		snprintf(def, sizeof(def), "%s", sg_label[0] ? sg_label : (sg_fp[0] ? "Practice" : "Testnet seed"));
		if (!sg_label[0] && sg_fp[0]) snprintf(def, sizeof(def), "Practice %s", sg_fp);
		apps_field("Name this testnet seed", "Shown in your Seeds list (optional).", def, sg_label_done);
	}
}
static Screen vault_seed_gen_screen = {
	.name = "vault_seed_gen", .enter = sg_enter, .draw = sg_draw, .event = sg_event, .leave = sg_leave,
	.deghost = 1, .no_home = 1, .secure = 1,
};

/* =================================================================================================================
 * Entry point called ONLY by pyapp.c on {"c":"secure",...} for a core app with `"vault": 1`
 * ================================================================================================================= */
void vault_ui_open(const char *action, const char *args_json, vault_cb cb, void *ctx) {
	if (cur_cb) { if (cb) cb(0, "{\"error\":\"trusted screen already open\"}", ctx); return; }
	cur_cb = cb, cur_ctx = ctx, cur_done = 0;
	const char *aj = args_json ? args_json : "{}";
	jtok t[128];
	int nt = json_parse(aj, strlen(aj), t, 128);

	if (!strcmp(action, "unlock") || !strcmp(action, "init") || !strcmp(action, "change_passphrase") || !strcmp(action, "restore")) {
		wm_wipe();
		wm_mode = !strcmp(action, "unlock") ? WM_UNLOCK
		        : !strcmp(action, "init") ? WM_INIT
		        : !strcmp(action, "change_passphrase") ? WM_CHANGE : WM_RESTORE;
		push(&vault_words_screen);
		return;
	}
	if (!strcmp(action, "backup_words") || !strcmp(action, "seeds_show")) {
		bk_wipe();
		bk_is_wallet = !strcmp(action, "backup_words");
		bk_seed_id[0] = 0;
		if (!bk_is_wallet && nt > 0) {
			int k = json_get(aj, t, 0, "id");
			if (k >= 0) json_str(aj, t, k, bk_seed_id, sizeof(bk_seed_id));
		}
		push(&vault_backup_screen);
		return;
	}
	if (!strcmp(action, "pay") || !strcmp(action, "pay_amount") || !strcmp(action, "pending_qr")) {
		py_wipe();
		snprintf(py_cmd, sizeof(py_cmd), "%s",
		         !strcmp(action, "pay") ? "pay_confirm"
		         : !strcmp(action, "pay_amount") ? "pay_amount_confirm" : "pending_qr");
		py_mint[0] = 0, py_amount = 0;
		size_t ajlen = strlen(aj);
		int pcap = (int)(ajlen / 2 + 64);
		if (pcap < 128) pcap = 128;
		if (pcap > 4096) pcap = 4096;
		jtok *pt = calloc((size_t)pcap, sizeof(*pt));
		int pnt = pt ? json_parse(aj, ajlen, pt, pcap) : -1;
		if (pnt > 0) {
			int k = json_get(aj, pt, 0, "mint");
			if (k >= 0) json_str(aj, pt, k, py_mint, sizeof(py_mint));
		}
		if (!strcmp(action, "pay")) {
			/* Never trust Python's `amount`: parse and sum `coins[]` directly in trusted C. */
			int ck = pnt > 0 ? json_get(aj, pt, 0, "coins") : -1;
			if (ck < 0 || pt[ck].type != J_ARR || pt[ck].size <= 0) {
				free(pt);
				finish_trusted(0, "{\"error\":\"choose at least one coin\"}");
				return;
			}
			char *clean = NULL;
			size_t cl = 0, cc = 0;
			json_put(&clean, &cl, &cc, "{\"mint\":", 8);
			json_quote(&clean, &cl, &cc, py_mint, strlen(py_mint));
			json_put(&clean, &cl, &cc, ",\"coins\":[", 10);
			long sum = 0;
			int valid = 1;
			for (int i = 0; i < pt[ck].size; i++) {
				int el = json_at(pt, ck, i);
				if (el < 0 || pt[el].type != J_PRIM) { valid = 0; break; }
				long long v = json_int(aj, pt, el);
				if (v <= 0 || v > LONG_MAX - sum) { valid = 0; break; }
				sum += (long)v;
				char num[32];
				int nl = snprintf(num, sizeof(num), "%s%lld", i ? "," : "", v);
				json_put(&clean, &cl, &cc, num, (size_t)nl);
			}
			json_put(&clean, &cl, &cc, "]}", 2);
			free(pt);
			if (!valid || !clean || sum <= 0) {
				if (clean) wipe_buf(clean, cl), free(clean);
				finish_trusted(0, "{\"error\":\"invalid coins list\"}");
				return;
			}
			py_amount = sum;
			py_args = clean;
		} else {
			if (pnt > 0) {
				int k = json_get(aj, pt, 0, "amount");
				if (k >= 0) py_amount = (long)json_int(aj, pt, k);
				k = json_get(aj, pt, 0, "id");
				if (k >= 0) json_str(aj, pt, k, py_tx_id, sizeof(py_tx_id));
			}
			free(pt);
			py_args = strdup(aj);
			if (!py_args) {
				finish_trusted(0, "{\"error\":\"out of memory\"}");
				return;
			}
		}
		push(&vault_pay_screen);
		return;
	}
	if (!strcmp(action, "add_mint") || !strcmp(action, "remove_mint") || !strcmp(action, "restore_mints") || !strcmp(action, "wipe")) {
		snprintf(cf_args, sizeof(cf_args), "%s", aj);
		if (!strcmp(action, "add_mint")) {
			char url[256] = "";
			if (nt > 0) { int k = json_get(aj, t, 0, "url"); if (k >= 0) json_str(aj, t, k, url, sizeof(url)); }
			snprintf(cf_cmd, sizeof(cf_cmd), "add_mint_confirm");
			snprintf(cf_title, sizeof(cf_title), "Add Cashu Mint?");
			snprintf(cf_body, sizeof(cf_body), "Verify NUT-07/09/11/12 capabilities and add:\n\n%s", url);
		} else if (!strcmp(action, "remove_mint")) {
			char url[256] = "";
			if (nt > 0) { int k = json_get(aj, t, 0, "url"); if (k >= 0) json_str(aj, t, k, url, sizeof(url)); }
			snprintf(cf_cmd, sizeof(cf_cmd), "remove_mint_confirm");
			snprintf(cf_title, sizeof(cf_title), "Remove Cashu Mint?");
			snprintf(cf_body, sizeof(cf_body), "Remove this mint from your Cashu wallet:\n\n%s", url);
		} else if (!strcmp(action, "restore_mints")) {
			snprintf(cf_cmd, sizeof(cf_cmd), "restore_mints");
			snprintf(cf_title, sizeof(cf_title), "Restore From Mints?");
			snprintf(cf_body, sizeof(cf_body), "Query every added mint over HTTPS using your NUT-13 seed to recover unspent ecash coins.");
		} else {
			snprintf(cf_cmd, sizeof(cf_cmd), "wipe_vault");
			snprintf(cf_title, sizeof(cf_title), "Wipe Cashu Vault?");
			snprintf(cf_body, sizeof(cf_body), "Erase the encrypted vault and all local coins from this slate. Recoverable only from your paper backup words.");
		}
		push(&vault_confirm_screen);
		return;
	}
	if (!strcmp(action, "seeds_gen")) {
		sg_wipe();
		push(&vault_seed_gen_screen);
		return;
	}
	finish_trusted(0, "{\"error\":\"unknown trusted action\"}");
}
