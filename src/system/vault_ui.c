/*
 * vault_ui.c — minimal trusted C screens for Cashu & Seeds.
 *
 * Every screen here has `.secure = 1, .deghost = 1, .no_home = 1`:
 *   - Screenshots & sleep-screen capture are refused while on the stack (ui.c / screenshot.c).
 *   - PR_SET_DUMPABLE=0 is enforced on Linux; leaving flashes the panel through black.
 *   - All secret buffers (passphrase words, seed words, bearer QR tokens) are wiped on leave.
 *   - Only this file sends `"role": "trusted"` requests to `rossini-vault` (vault.c).
 */
#include "vault.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "rossini.h"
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

/* ---- BIP-39 English wordlist (loaded once from rossini-vault) --------------------------------------------------- */
static char WL[2048][10];
static int nwl, wl_loading;

static void wl_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	wl_loading = 0;
	if (!ok || !l) return;
	static jtok t[2200];
	int nt = json_parse(l, strlen(l), t, 2200);
	if (nt < 1) return;
	int res = json_get(l, t, 0, "result");
	int arr = res >= 0 ? json_get(l, t, res, "words") : -1;
	if (arr < 0 || t[arr].type != J_ARR) return;
	nwl = 0;
	for (int i = 0; i < t[arr].size && nwl < 2048; i++)
		json_str(l, t, json_at(t, arr, i), WL[nwl++], sizeof(WL[0]));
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
static int wm_mode, wm_busy, wm_show_words;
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
			if (wm_nmatches < 8) wm_matches[wm_nmatches++] = i;
			char nxt = WL[i][pl];
			if (nxt >= 'a' && nxt <= 'z') wm_next_mask |= 1 << (nxt - 'a');
		}
	}
}

static void wm_wipe(void) {
	wipe_buf(wm_words, sizeof(wm_words));
	wipe_buf(wm_seed_keep, sizeof(wm_seed_keep));
	wipe_buf(wm_prefix, sizeof(wm_prefix));
	wm_nwords = 0, wm_nseed_keep = 0, wm_busy = 0, wm_show_words = 0, wm_status[0] = 0;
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
	pop();
	finish_trusted(1, tag);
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

	/* Entered words display (masked dots unless user reveals during setup) */
	double y = HEADER_H + 22;
	char line[256] = "";
	int off = 0;
	for (int i = 0; i < wm_nwords; i++) {
		if (i) off += snprintf(line + off, sizeof(line) - (size_t)off, "  ");
		if (wm_show_words) off += snprintf(line + off, sizeof(line) - (size_t)off, "%d.%s", i + 1, wm_words[i]);
		else off += snprintf(line + off, sizeof(line) - (size_t)off, "%d.••••", i + 1);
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
		}
		if (wm_mode != WM_UNLOCK) {
			rx -= 96;
			small_button(H_WM_REVEAL, rx, y, 96, 44, wm_show_words ? "Hide" : "Show", wm_show_words);
		}
	}

	/* Matching BIP-39 words */
	y += 58;
	double mx = MARGIN;
	for (int i = 0; i < wm_nmatches && i < 6; i++) {
		double bw = 110;
		if (mx + bw > DW - MARGIN) { mx = MARGIN; y += 54; }
		small_button(H_WM_MATCH0 + i, mx, y, bw, 44, WL[wm_matches[i]], 0);
		mx += bw + 10;
	}
	if (wm_nmatches > 0) y += 58; else y += 16;

	/* Status line */
	if (wm_status[0])
		text_wrap(SANS, 9, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, wm_status);

	/* Filtered QWERTY keyboard (only valid next letters enabled) */
	static const char *ROWS[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
	double ky = 606;
	for (int r = 0; r < 3; r++) {
		int len = (int)strlen(ROWS[r]);
		double kw = 64, kh = 68, gap = 6;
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
		ky += kh + 10;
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
	button(can_go ? H_WM_SUBMIT : 0, MARGIN, DH - 110, DW - 2 * MARGIN, 72, slabel, can_go ? 1 : 0);
}
static void wm_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK && !wm_busy) { pop(); return; }
	if (wm_busy) return;
	if (e->hot == H_WM_RAND) { wm_generate_random_passphrase(); redraw(RD_FAST); return; }
	if (e->hot == H_WM_REVEAL && wm_mode != WM_UNLOCK) { wm_show_words = !wm_show_words; redraw(RD_FAST); return; }
	if (e->hot == H_WM_BACKWORD && wm_nwords > 0) {
		wm_nwords--;
		wipe_buf(wm_words[wm_nwords], sizeof(wm_words[0]));
		redraw(RD_FAST);
		return;
	}
	if (e->hot == H_WM_DEL) {
		size_t pl = strlen(wm_prefix);
		if (pl > 0) wm_prefix[pl - 1] = 0, wm_recompute();
		else if (wm_nwords > 0) wm_nwords--, wipe_buf(wm_words[wm_nwords], sizeof(wm_words[0]));
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= H_WM_KEY0 && e->hot < H_WM_KEY0 + 26) {
		size_t pl = strlen(wm_prefix);
		if (pl < 8) {
			wm_prefix[pl] = (char)('a' + (e->hot - H_WM_KEY0));
			wm_prefix[pl + 1] = 0;
			wm_recompute();
			/* Auto-accept when uniquely narrowed to 1 word */
			int max_w = wm_mode == WM_RESTORE ? 12 : 12;
			if (wm_nmatches == 1 && wm_nwords < max_w) {
				snprintf(wm_words[wm_nwords++], sizeof(wm_words[0]), "%s", WL[wm_matches[0]]);
				wm_prefix[0] = 0;
				wm_recompute();
			}
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot >= H_WM_MATCH0 && e->hot < H_WM_MATCH0 + wm_nmatches) {
		if (wm_nwords < 12) {
			snprintf(wm_words[wm_nwords++], sizeof(wm_words[0]), "%s", WL[wm_matches[e->hot - H_WM_MATCH0]]);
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
	pop();
	finish_trusted(ok, ok ? "{\"action\":\"backup_verified\"}" : "{\"error\":\"verify failed\"}");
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
static void py_tick(void) {
	if (py_stage == 2) keep_awake();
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
	.name = "vault_pay", .enter = py_enter, .draw = py_draw, .event = py_event, .tick = py_tick, .leave = py_leave,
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
	pop();
	finish_trusted(1, l);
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
 * 5. Trusted Ephemeral Seeds Generator (Random / Dice / Coin flips; mainnet NEVER saved)
 * ================================================================================================================= */
static int sg_nwords = 12, sg_main = 0, sg_mode = 0; /* 0=pick, 1=dice, 2=flips, 3=review */
static char sg_input[260], sg_words[24][10], sg_fp[20], sg_zpub[140], sg_err[160];
static int sg_got_nwords, sg_reveal, sg_busy;

enum {
	H_SG_12 = 500, H_SG_24, H_SG_TEST, H_SG_MAIN, H_SG_RAND, H_SG_DICE, H_SG_FLIPS,
	H_SG_D1 = 510, H_SG_UNDO = 520, H_SG_REVEAL = 521, H_SG_SAVE = 522, H_SG_DONE = 523,
};

static void sg_wipe(void) {
	wipe_buf(sg_input, sizeof(sg_input));
	wipe_buf(sg_words, sizeof(sg_words));
	wipe_buf(sg_zpub, sizeof(sg_zpub));
	sg_got_nwords = 0, sg_reveal = 0, sg_busy = 0, sg_mode = 0, sg_err[0] = 0;
}
static void sg_gen_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	if (!ok || !l) { json_err(l, sg_err, sizeof(sg_err)); redraw(RD_FAST); return; }
	jtok t[300];
	int nt = json_parse(l, strlen(l), t, 300);
	int res = nt > 0 ? json_get(l, t, 0, "result") : -1;
	int arr = res >= 0 ? json_get(l, t, res, "words") : -1;
	int acct = res >= 0 ? json_get(l, t, res, "account") : -1;
	sg_got_nwords = 0;
	if (arr >= 0 && t[arr].type == J_ARR)
		for (int i = 0; i < t[arr].size && sg_got_nwords < 24; i++)
			json_str(l, t, json_at(t, arr, i), sg_words[sg_got_nwords++], sizeof(sg_words[0]));
	if (acct >= 0) {
		int k;
		if ((k = json_get(l, t, acct, "fingerprint")) >= 0) json_str(l, t, k, sg_fp, sizeof(sg_fp));
		if ((k = json_get(l, t, acct, "zpub")) >= 0) json_str(l, t, k, sg_zpub, sizeof(sg_zpub));
	}
	sg_mode = 3, sg_reveal = 1;
	redraw(RD_FAST);
}
static void sg_save_cb(int ok, const char *l, void *ctx) {
	(void)ctx;
	sg_busy = 0;
	if (!ok) { json_err(l, sg_err, sizeof(sg_err)); redraw(RD_FAST); return; }
	sg_wipe();
	pop();
	finish_trusted(1, "{\"action\":\"seed_saved\"}");
}
static void sg_leave(void) {
	sg_wipe();
	if (!cur_done) finish_trusted(0, "{\"cancelled\":true}");
}
static void sg_draw(void) {
	clear_screen(WHITE);
	header("Generate Bitcoin Seed", NULL, 0);
	double y = HEADER_H + 22;
	if (sg_mode == 0) {
		text_box(SEMI, 11, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, DARK, "Length");
		small_button(H_SG_12, MARGIN, y + 42, 160, 52, "12 words", sg_nwords == 12);
		small_button(H_SG_24, MARGIN + 176, y + 42, 160, 52, "24 words", sg_nwords == 24);
		y += 120;
		text_box(SEMI, 11, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, DARK, "Network");
		double nw = (DW - 2 * MARGIN - 16) / 2;
		small_button(H_SG_TEST, MARGIN, y + 42, nw, 52, "Testnet (can save)", !sg_main);
		small_button(H_SG_MAIN, MARGIN + nw + 16, y + 42, nw, 52, "Mainnet (never saved)", sg_main);
		y += 130;
		button(H_SG_RAND, MARGIN, y, DW - 2 * MARGIN, 72, "Generate from hardware RNG", 1);
		button(H_SG_DICE, MARGIN, y + 92, DW - 2 * MARGIN, 72, "Roll dice (SeedSigner 50/99)", 0);
		button(H_SG_FLIPS, MARGIN, y + 184, DW - 2 * MARGIN, 72, "Flip coins (128/256 bits)", 0);
		if (sg_err[0]) text_wrap(SANS, 10, MARGIN, y + 280, DW - 2 * MARGIN, 2, 0, LEFT, BLACK, sg_err);
		return;
	}
	if (sg_mode == 1 || sg_mode == 2) {
		int need = sg_mode == 1 ? (sg_nwords == 12 ? 50 : 99) : (sg_nwords == 12 ? 128 : 256);
		int have = (int)strlen(sg_input);
		char prog[80];
		snprintf(prog, sizeof(prog), "%s: %d / %d", sg_mode == 1 ? "Dice rolls" : "Coin flips", have, need);
		text_box(SEMI, 15, MARGIN, y, DW - 2 * MARGIN, 48, CENTRE, BLACK, prog);
		progress_bar(MARGIN, y + 60, DW - 2 * MARGIN, 12, (double)have / need);
		if (sg_mode == 1) {
			for (int d = 0; d < 6; d++) {
				char lb[4];
				snprintf(lb, sizeof(lb), "%d", d + 1);
				double bx = MARGIN + (d % 3) * 224, by = y + 130 + (d / 3) * 140;
				button(H_SG_D1 + d, bx, by, 204, 118, lb, 0);
			}
		} else {
			button(H_SG_D1, MARGIN, y + 160, (DW - 2 * MARGIN - 20) / 2, 160, "Heads (1)", 0);
			button(H_SG_D1 + 1, MARGIN + (DW - 2 * MARGIN - 20) / 2 + 20, y + 160, (DW - 2 * MARGIN - 20) / 2, 160, "Tails (0)", 0);
		}
		small_button(H_SG_UNDO, MARGIN, DH - 110, 180, 56, "Undo", 0);
		return;
	}
	/* Review generated words (mainnet NEVER saved!) */
	char sub[120];
	snprintf(sub, sizeof(sub), "%s · Fingerprint %s%s", sg_main ? "MAINNET (NOT SAVED)" : "Testnet", sg_fp,
	         sg_main ? " — write down now" : "");
	text_box(SEMI, 11, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, BLACK, sub);
	y += 46;
	round_frame(MARGIN, y, DW - 2 * MARGIN, 400, 12, 2, BLACK);
	if (sg_reveal) {
		for (int i = 0; i < sg_got_nwords; i++) {
			int col = i >= (sg_got_nwords + 1) / 2 ? 1 : 0;
			int row = col ? i - (sg_got_nwords + 1) / 2 : i;
			char wline[32];
			snprintf(wline, sizeof(wline), "%2d. %s", i + 1, sg_words[i]);
			text_box(MONO, 10, MARGIN + 24 + col * ((DW - 2 * MARGIN) / 2), y + 16 + row * 31, 260, 28, LEFT, BLACK, wline);
		}
	} else {
		text_box(SEMI, 13, MARGIN, y + 170, DW - 2 * MARGIN, 50, CENTRE, GRAY, "Hidden");
	}
	if (sg_err[0]) text_wrap(SANS, 9, MARGIN, y + 414, DW - 2 * MARGIN, 2, 0, LEFT, BLACK, sg_err);
	button(H_SG_REVEAL, MARGIN, DH - 200, DW - 2 * MARGIN, 64, sg_reveal ? "Hide words" : "Reveal words", 0);
	if (!sg_main) button(H_SG_SAVE, MARGIN, DH - 116, DW - 2 * MARGIN, 68, sg_busy ? "Saving…" : "Save testnet seed to Vault", 1);
	else button(H_SG_DONE, MARGIN, DH - 116, DW - 2 * MARGIN, 68, "Done (discard — never saved)", 1);
}
static void sg_event(const Ev *e) {
	if (e->type != EV_TAP || sg_busy) return;
	if (e->hot == HOT_BACK || e->hot == H_SG_DONE) { pop(); return; }
	if (sg_mode == 0) {
		if (e->hot == H_SG_12) sg_nwords = 12, redraw(RD_FAST);
		else if (e->hot == H_SG_24) sg_nwords = 24, redraw(RD_FAST);
		else if (e->hot == H_SG_TEST) sg_main = 0, redraw(RD_FAST);
		else if (e->hot == H_SG_MAIN) sg_main = 1, redraw(RD_FAST);
		else if (e->hot == H_SG_DICE) sg_input[0] = 0, sg_mode = 1, redraw(RD_FAST);
		else if (e->hot == H_SG_FLIPS) sg_input[0] = 0, sg_mode = 2, redraw(RD_FAST);
		else if (e->hot == H_SG_RAND) {
			char args[128];
			snprintf(args, sizeof(args), "{\"mode\":\"random\",\"nwords\":%d,\"net\":\"%s\"}", sg_nwords, sg_main ? "main" : "test");
			sg_busy = 1;
			vault_req("trusted", "seeds_generate_ephemeral", args, sg_gen_cb, NULL);
			redraw(RD_FAST);
		}
		return;
	}
	if (sg_mode == 1 || sg_mode == 2) {
		int need = sg_mode == 1 ? (sg_nwords == 12 ? 50 : 99) : (sg_nwords == 12 ? 128 : 256);
		size_t have = strlen(sg_input);
		if (e->hot == H_SG_UNDO) {
			if (have > 0) sg_input[have - 1] = 0, redraw(RD_FAST);
			else sg_mode = 0, redraw(RD_FAST);
			return;
		}
		if (e->hot >= H_SG_D1 && e->hot < H_SG_D1 + 6 && (int)have < need) {
			char ch = sg_mode == 1 ? (char)('1' + (e->hot - H_SG_D1)) : (e->hot == H_SG_D1 ? '1' : '0');
			sg_input[have] = ch, sg_input[have + 1] = 0;
			if ((int)have + 1 >= need) {
				char args[400];
				snprintf(args, sizeof(args), "{\"mode\":\"%s\",\"%s\":\"%s\",\"net\":\"%s\"}",
				         sg_mode == 1 ? "dice" : "flips", sg_mode == 1 ? "rolls" : "bits", sg_input, sg_main ? "main" : "test");
				sg_busy = 1;
				vault_req("trusted", "seeds_generate_ephemeral", args, sg_gen_cb, NULL);
			}
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot == H_SG_REVEAL) { sg_reveal = !sg_reveal; redraw(RD_FAST); return; }
	if (e->hot == H_SG_SAVE && !sg_main && sg_got_nwords > 0) {
		char *args = NULL;
		size_t al = 0, ac = 0;
		const char *pre = "{\"label\":\"Testnet seed\",\"net\":\"test\",\"words\":[";
		json_put(&args, &al, &ac, pre, strlen(pre));
		for (int i = 0; i < sg_got_nwords; i++) {
			if (i) json_put(&args, &al, &ac, ",", 1);
			json_quote(&args, &al, &ac, sg_words[i], strlen(sg_words[i]));
		}
		json_put(&args, &al, &ac, "]}", 2);
		sg_busy = 1;
		vault_req("trusted", "seeds_save_testnet", args, sg_save_cb, NULL);
		if (args) wipe_buf(args, al), free(args);
		redraw(RD_FAST);
	}
}
static Screen vault_seed_gen_screen = {
	.name = "vault_seed_gen", .draw = sg_draw, .event = sg_event, .leave = sg_leave,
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
			snprintf(cf_body, sizeof(cf_body), "Erase the encrypted vault and all local coins from this Kindle. Recoverable only from your paper backup words.");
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
