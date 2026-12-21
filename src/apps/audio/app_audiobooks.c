/*
 * app_audiobooks.c — Audiobooks cassette library grid, shared audio player UI, and playback sleep screen.
 */
#include "ab_int.h"

/* ---- drawing bits (Books', app_reader.c) --------------------------------------------------------------------------- */
void ab_icon_moon(double cx, double cy, double s, int g) {   /* the sleep timer: a crescent and a small star */
	disc(cx - s * 0.04, cy + s * 0.02, s * 0.34, g);
	disc(cx + s * 0.12, cy - s * 0.1, s * 0.3, g == WHITE ? BLACK : WHITE);   /* (the bite: the ground's colour) */
	disc(cx + s * 0.3, cy - s * 0.3, s * 0.06, g);
}
static void title_card(double x, double y, double w, double h, const char *t, double pt, int lines) {
	round_rect(x, y, w, h, 8, BLACK);
	text_wrap(SEMI, pt, x + 12, y + h * 0.18, w - 24, lines, line_h(SEMI, pt) * 0.95, CENTRE, WHITE, t);
}
static void cover_or_card(const Gray *g, double x, double y, double s, const char *title, double pt, int lines) {
	if (g && g->px) {   /* (fitted in an S square, centred) */
		double cw = g->w / U, ch = g->h / U, cx = x + (s - cw) / 2, cy = y + (s - ch) / 2;
		image_draw(g, (int)lround(X(cx)), (int)lround(Y(cy)));
		round_frame(cx - 1, cy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else if (s < 100) {   /* (too small for a title: headphones) */
		round_rect(x, y, s, s, 8, BLACK);
		player_icon_headphones(x + s / 2, y + s * 0.46, s * 0.56, WHITE);
	} else title_card(x, y, s, s, title, pt, lines);
}
#define SLEEP_W 68.0
#define P_LAND_X0 104.0
#define P_LAND_X1 (DW - 104.0)
static double track_x0(void) { return DW > 900 ? P_LAND_X0 : MARGIN; }
static double track_x1(void) { return DW > 900 ? P_LAND_X1 : (DW - MARGIN); }
static double speed_x(void) { return track_x1() - SLEEP_W - PLAYER_ROW_GAP - PLAYER_SPEED_W; }
static double vol_w(void) { return speed_x() - PLAYER_ROW_GAP - (DW > 900 ? P_LAND_X0 : PLAYER_VOL_X); }
enum {
	HOT_ROW0 = 100, HOT_ADD = AB_HOT_MINI_PLAY + 1, HOT_PLAY, HOT_PAUSE, HOT_BACK30, HOT_FWD30,
	HOT_PREVCH, HOT_NEXTCH, HOT_VOLDOWN, HOT_VOLUP, HOT_SLOWER, HOT_FASTER, HOT_SLEEP, HOT_LIGHT, HOT_AUTO, HOT_MARKS, HOT_MARK,
	HOT_SCRUB, HOT_NOTES, HOT_FX, HOT_RET, HOT_RETPILL, HOT_MARKS_NONE, HOT_CPOP, HOT_AI,
};
static void draw_volume(double ry) { player_volume_at(DW > 900 ? P_LAND_X0 : PLAYER_VOL_X, ry, vol_w(), player_vol_now(ab_as.vol), HOT_VOLDOWN, HOT_VOLUP); }
static void sleep_btn(double ry);
static void bottom_row(double ry) {   /* volume · speed · the sleep timer */
	draw_volume(ry);
	player_speed(speed_x(), ry, ab_as.rate, HOT_SLOWER, HOT_FASTER);
	sleep_btn(ry);
}
/* sleep timer button: filled while active with minutes remaining; repainted in place by prog_repaint each minute */
static double sleep_ry;
static int sleep_shown = -1;
static int sleep_mins(void) { return ab_timer.at > 0 ? player_timer_mins_left(&ab_timer) : ab_sleep_eoc >= 0 ? -2 : 0; }
static void sleep_btn(double ry) {
	sleep_ry = ry, sleep_shown = sleep_mins();
	double tx = track_x1() - SLEEP_W, ty = ry - SLEEP_W / 2;
	int on = ab_timer.at > 0 || ab_sleep_eoc >= 0;
	round_rect(tx, ty, SLEEP_W, SLEEP_W, 16, on ? BLACK : WHITE);
	round_frame(tx, ty, SLEEP_W, SLEEP_W, 16, 2.5, BLACK);
	if (on) {
		char m[16];
		if (ab_sleep_eoc >= 0) snprintf(m, sizeof(m), "end");
		else snprintf(m, sizeof(m), "%d", player_timer_mins_left(&ab_timer));
		ab_icon_moon(tx + 24, ty + 26, 26, WHITE);
		text_box(SEMI, 9, tx, ty + 34, SLEEP_W, 36, CENTRE, WHITE, m);
	} else ab_icon_moon(tx + SLEEP_W / 2, ty + SLEEP_W / 2, 40, BLACK);
	hot_shape(HOT_SLEEP, tx - 6, ty - 6, SLEEP_W + 12, SLEEP_W + 12, tx, ty, SLEEP_W, SLEEP_W, 16);
}

/* ---- the library: a 2-column grid of cassette-tape cards -------------------------------------------------------------
 * Each book is drawn as a cassette tape: the label has the title in marker with a per-book slant, and the window shows
 * the reels wound from left to right according to listening progress. Multi-chapter books stack extra tapes behind the
 * front cassette and show the current chapter count on the label; author and time remaining appear underneath. */
#define L_Y (HEADER_H + 14)
#define L_GAP 24.0                             /* between the columns */
#define L_CW ((DW - 2 * MARGIN - L_GAP) / 2)   /* a card */
#define L_BEHIND 7.0                           /* each tape behind: this much up and to the right */
#define L_TW (L_CW - 2 * L_BEHIND)             /* the cassette */
#define L_TH (L_TW * 0.62)                     /* (a Compact Cassette is 100.4 × 63.8 mm: 0.635) */
#define L_CH (2 * L_BEHIND + L_TH + 62)        /* + the two lines under it */
#define L_RGAP 12.0
#define PAGER_H 64.0
static int lpage;
static int l_per(void) {
	int rows = (int)((DH - L_Y - PAGER_H + L_RGAP) / (L_CH + L_RGAP));
	return 2 * (rows < 1 ? 1 : rows);
}
static int l_pages(void) { return ab_nbk > 0 ? (ab_nbk + l_per() - 1) / l_per() : 1; }
void ab_book_line(const AbBook *b, char *o, size_t n) {   /* "2 h 10 min left · 45%", "Not started · 4 h", "Finished" */
	char t[48];
	if (b->finished) {
		ab_fmt_long(b->ms, t, sizeof(t));
		snprintf(o, n, "Finished · %s", t);
		return;
	}
	double e = abook_elapsed(b);
	if (e < 1000 && !b->when) { ab_fmt_long(b->ms, t, sizeof(t)); snprintf(o, n, "Not started · %s", t); return; }
	ab_fmt_long(b->ms - e, t, sizeof(t));
	snprintf(o, n, "%s left · %d%%", t, b->ms > 0 ? (int)(e * 100 / b->ms) : 0);
}
static void book_line(const AbBook *b, char *o, size_t n) { ab_book_line(b, o, n); }
int ab_is_playing_book(const AbBook *b) { return ab_pb_open && !strcmp(b->id, ab_pb.id); }
/* S in up to MAX lines of W (whole words; a word wider than W alone on its line); *REST: what didn't fit */
static int wrap_words(const char *s, int f, double pt, double w, char ln[][200], int max, const char **rest) {
	int n = 0;
	while (*s == ' ') s++;
	while (*s && n < max) {
		const char *end = s;
		while (*end) {
			const char *e = end;
			while (*e == ' ') e++;
			while (*e && *e != ' ') e++;
			char t[200];
			size_t len = (size_t)(e - s) < sizeof(t) - 1 ? (size_t)(e - s) : sizeof(t) - 1;
			memcpy(t, s, len), t[len] = 0;
			if (end > s && text_w(f, pt, t) > w) break;
			end = e;
		}
		size_t len = (size_t)(end - s) < 199 ? (size_t)(end - s) : 199;
		memcpy(ln[n], s, len), ln[n][len] = 0;
		n++, s = end;
		while (*s == ' ') s++;
	}
	*rest = s;
	return n;
}
/* a line of marker on a slant, as written by hand: each letter upright on a baseline turned about the line's middle
 * (SLOPE: down per across) */
static void scrawl(double pt, double x, double base, double slope, int g, const char *s) {
	char pre[200], one[8];
	double mid = text_w(MARKER, pt, s) / 2, top = base - ascent(MARKER, pt);
	for (const char *p = s; *p;) {
		const char *q = p;
		utf8_decode(&q);
		size_t k = (size_t)(p - s), n = (size_t)(q - p);
		if (k >= sizeof(pre) || n >= sizeof(one)) break;
		memcpy(pre, s, k), pre[k] = 0;
		memcpy(one, p, n), one[n] = 0;
		double dx = text_w(MARKER, pt, pre);
		if (*one != ' ') text(MARKER, pt, x + dx, top + (dx - mid) * slope, g, one);
		p = q;
	}
}
/* the label's writing: the title in marker, as large as fits in two lines (15 pt down, × SC), in the middle of W × H */
static void label_text(const AbBook *b, double x, double y, double w, double h, double sc) {
	unsigned hsh = (unsigned)strtoul(b->id + 8, NULL, 16);
	double slope = ((int)(hsh % 9) - 5) * 0.007;   /* (each tape its own: −2° … +1.2°) */
	char ln[2][200];
	const char *rest = "";
	double pt = 15 * sc, need = 0;
	int n = 0;
	for (;; pt -= 0.5) {
		n = wrap_words(b->title, MARKER, pt, w, ln, 2, &rest);
		need = cap_h(MARKER, pt) * (1 + 1.5 * (n - 1)) + fabs(slope) * w;
		int wide = 0;
		for (int i = 0; i < n; i++) wide |= text_w(MARKER, pt, ln[i]) > w;
		if ((!*rest && !wide && need <= h) || pt <= 8 * sc) break;
	}
	if (*rest && n > 0) {   /* (still too long: the rest on the last line, cut) */
		size_t l = strlen(ln[n - 1]);
		snprintf(ln[n - 1] + l, sizeof(ln[0]) - l, " %s", rest);
	}
	double cap = cap_h(MARKER, pt), indent = (hsh >> 8) % 3 * 4.0 * sc;
	double base = y + (h - need) / 2 + cap + fabs(slope) * w / 2;
	for (int i = 0; i < n; i++, base += cap * 1.5) {
		fit_text(ln[i], sizeof(ln[i]), MARKER, pt, w - indent);
		scrawl(pt, x + indent, base, slope, BLACK, ln[i]);
	}
}
static void tape_shell(double x, double y, double w, double h, int g) {
	double t = 2.5 * w / L_TW;
	round_rect(x, y, w, h, w * 0.04, BLACK);
	round_rect(x + t, y + t, w - 2 * t, h - 2 * t, w * 0.04 - t, g);
}
static void tape_screw(double cx, double cy, double r) {
	disc(cx, cy, r, LIGHT);
	line(cx - r * 0.55, cy, cx + r * 0.55, cy, r * 0.25, BLACK);
	line(cx, cy - r * 0.55, cx, cy + r * 0.55, r * 0.25, BLACK);
}
static void tape_hub(double cx, double cy, double r) {   /* a reel's hub: white, its hole with six teeth */
	disc(cx, cy, r, WHITE);
	ring(cx, cy, r, r * 0.12, BLACK);
	disc(cx, cy, r * 0.58, BLACK);
	for (int k = 0; k < 6; k++) disc(cx + cos(k * M_PI / 3) * r * 0.58, cy + sin(k * M_PI / 3) * r * 0.58, r * 0.17, WHITE);
}
/* a cassette for B: the shell, the head opening's trapezoid along the foot, the label (the band with "A" and the tape
 * this chapter is, the window), the reels: the tape goes from the left to the right as the book is heard. Drawn for
 * the library's width (L_TW); wider ones (a book without a cover: the player's, the sleep screen's) scale up */
static void cassette(const AbBook *b, double x, double y, double w, double h) {
	double f = b->finished ? 1 : b->ms > 0 ? abook_elapsed(b) / b->ms : 0, sc = w / L_TW;
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	tape_shell(x, y, w, h, DARK);
	double fy = y + h * 0.8, tz[] = {x + w * 0.17, y + h - 2 * sc, x + w * 0.22, fy, x + w * 0.78, fy, x + w * 0.83, y + h - 2 * sc};
	polygon(tz, 4, GRAY);
	for (int k = 0; k < 6; k += 2) line(tz[k], tz[k + 1], tz[k + 2], tz[k + 3], 2 * sc, BLACK);
	for (int k = 0; k < 2; k++) {
		disc(x + w * (k ? 0.68 : 0.32), y + h * 0.9, w * 0.022, BLACK);
		round_rect(x + w * (k ? 0.56 : 0.44) - w * 0.016, y + h * 0.875, w * 0.032, w * 0.032, 2 * sc, BLACK);
	}
	double sr = w * 0.017;
	tape_screw(x + w * 0.033, y + w * 0.033, sr), tape_screw(x + w - w * 0.033, y + w * 0.033, sr);
	tape_screw(x + w * 0.033, y + h - w * 0.04, sr), tape_screw(x + w - w * 0.033, y + h - w * 0.04, sr);
	tape_screw(x + w * 0.5, y + h * 0.84, sr);
	double lx = x + w * 0.065, ly = y + h * 0.06, lw = w * 0.87, lh = h * 0.69;
	round_rect(lx, ly, lw, lh, 7 * sc, WHITE);
	double wx = x + w * 0.25, ww = w * 0.5, wy = y + h * 0.49, wh = h * 0.18, by = wy - 7 * sc, bh = wh + 14 * sc;
	fill_rect(lx, by, lw, bh, LIGHT);
	text_box(BOLD, 12 * sc, lx, by, wx - lx, bh, CENTRE, BLACK, "A");
	if (b->nf > 1) {
		char t[24];
		snprintf(t, sizeof(t), "%d/%d", b->file + 1, b->nf);
		text_box(SEMI, 8 * sc, wx + ww, by, lx + lw - wx - ww, bh, CENTRE, BLACK, t);
	}
	round_rect(wx, wy, ww, wh, 5 * sc, PALE);
	Rect was = current_clip(), r = drect(wx, wy, ww, wh);
	int cx0 = r.x > was.x ? r.x : was.x, cy0 = r.y > was.y ? r.y : was.y;
	int cx1 = r.x + r.w < was.x + was.w ? r.x + r.w : was.x + was.w, cy1 = r.y + r.h < was.y + was.h ? r.y + r.h : was.y + was.h;
	if (cx1 > cx0 && cy1 > cy0) {
		set_clip((Rect){cx0, cy0, cx1 - cx0, cy1 - cy0});
		double hr = wh * 0.34, c1 = wx + wh * 0.62, c2 = wx + ww - wh * 0.62, cy = wy + wh / 2;
		double full = (c2 - c1) / 2 - 1.5 * sc, k = full * full - hr * hr;
		disc(c1, cy, sqrt(hr * hr + k * (1 - f)), DARK);
		disc(c2, cy, sqrt(hr * hr + k * f), DARK);
		tape_hub(c1, cy, hr), tape_hub(c2, cy, hr);
		set_clip(was);
	}
	round_frame(wx, wy, ww, wh, 5 * sc, 2 * sc, BLACK);
	label_text(b, lx + 12 * sc, ly + 5 * sc, lw - 24 * sc, by - 4 * sc - (ly + 5 * sc), sc);
}
void ab_cassette(const AbBook *b, double x, double y, double w, double h) { cassette(b, x, y, w, h); }
/* a book's card: its cassette (the tapes of a book of chapters standing behind), under it the author and the time left */
static void draw_card(int i, double x, double y) {
	AbBook *b = &ab_bk[i];
	if (ab_is_playing_book(b)) b->file = ab_pb.file, b->at = ab_pb.at, b->finished = ab_pb.finished, b->when = ab_pb.when;
	for (int k = b->nf > 2 ? 2 : b->nf - 1; k > 0; k--) tape_shell(x + k * L_BEHIND, y + (2 - k) * L_BEHIND, L_TW, L_TH, k == 2 ? LIGHT : GRAY);
	double ty = y + 2 * L_BEHIND;
	cassette(b, x, ty, L_TW, L_TH);
	char l[96];
	book_line(b, l, sizeof(l));
	double sy = ty + L_TH + 4;
	if (b->author[0]) text_box(SEMI, 9, x + 2, sy, L_CW - 2, 30, LEFT, BLACK, b->author), sy += 28;
	if (ab_is_playing_book(b) && ab_playing == 1) {   /* (the one playing: a small speaker) */
		icon_speaking_head(x + 13, sy + 15, 22, BLACK);
		text_box(SANS, 8.5, x + 32, sy, L_CW - 32, 30, LEFT, DARK, l);
	} else text_box(SANS, 8.5, x + 2, sy, L_CW - 2, 30, LEFT, DARK, l);
	hot(HOT_ROW0 + i, x - 8, y - 6, L_CW + 16, L_CH + 10, 16);
}
/* now-playing widget centred in the header on list screens: rounded rectangle nearly as tall as the header, with the
 * cover (or headphones icon) on the left to open the player and ⏯ on the right */
static Gray pill_cover;
static char pill_for[17];
static long pill_mt;
static long cover_sig(const char *path) {   /* non-zero stamp of a cover file's mtime & size (0 if absent) */
	struct stat st;
	if (!path || !path[0] || stat(path, &st) != 0) return 0;
	return ((long)st.st_mtime ^ (long)(st.st_size * 131L)) | 1L;
}
#define NOW_H 74.0
#define NOW_W 156.0
#define NOW_ART 58.0
void ab_draw_now(const char *title) {
	if (!ab_pb_open) return;
	double h = NOW_H, w = NOW_W, x = (DW - w) / 2, tx = 76 + text_w(SEMI, 15, title) + 14;   /* (header_n's title: SEMI 15 at 76) */
	if (x < tx) x = tx;   /* (centred unless the title reaches past that: then just right of it) */
	if (x + w > header_right_x() - 12) x = header_right_x() - 12 - w;
	double y = (HEADER_H - h) / 2, cy = y + h / 2, cx = x + w - 42;
	fill_rect(x - 4, y - 2, w + 8, h + 4, WHITE);
	round_frame(x, y, w, h, 14, 2.5, BLACK);
	long mt = cover_sig(ab_pb.cover);
	if (strcmp(pill_for, ab_pb.id) || pill_mt != mt) {
		gray_free(&pill_cover);
		snprintf(pill_for, sizeof(pill_for), "%s", ab_pb.id);
		pill_mt = mt;
		if (mt && ab_pb.cover[0]) pill_cover = image_load(ab_pb.cover, px(NOW_ART), px(NOW_ART));
	}
	if (pill_cover.px) {
		double cw = pill_cover.w / U, ch = pill_cover.h / U, ix = x + 8 + (NOW_ART - cw) / 2, iy = cy - ch / 2;
		image_draw(&pill_cover, (int)lround(X(ix)), (int)lround(Y(iy)));
		round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 4, 1.5, BLACK);
	} else player_icon_headphones(x + 8 + NOW_ART / 2, cy - 3, 42, BLACK);
	/* (no tap highlight over the cover: inverting a grey image with DU leaves a ghost) */
	hot_plain(HOT_MINI, x - 4, 0, w - 78, HEADER_H);
	disc(cx, cy, 28, BLACK);
	if (ab_playing == 1) round_rect(cx - 10.5, cy - 13, 7.5, 26, 2, WHITE), round_rect(cx + 3, cy - 13, 7.5, 26, 2, WHITE);
	else player_tri(cx - 7, cy, 26, 1, WHITE);
	hot(HOT_MINI_PLAY, x + w - 82, 0, 86, HEADER_H, 14);
}
static void lib_draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{audiobooks_wifi_on ? "+" : NULL, HOT_ADD}};
	header_n("Audiobooks", hb, 1);
	ab_draw_now("Audiobooks");
	if (ab_nbk < 0 || (ab_nbk == 0 && ab_indexing)) {
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "Looking for audiobooks…");
		return;
	}
	if (ab_nbk == 0) {
		text_box(SEMI, 14, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No audiobooks yet");
		text_wrap(SANS, 10.5, MARGIN + 30, 410, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			  audiobooks_wifi_on ? (audiobooks_youtube ? "Tap + to find one on YouTube, or to send books from a computer or phone."
								      : "Tap + to add them over Wi-Fi, or copy book folders of MP3s (or M4B files) into "
									"the \"audiobooks\" folder over USB.")
					      : "Copy book folders of MP3s (or M4B files) into the \"audiobooks\" folder over USB.");
		return;
	}
	if (lpage >= l_pages()) lpage = l_pages() - 1;
	int per = l_per(), i0 = lpage * per;
	for (int i = i0; i < ab_nbk && i < i0 + per; i++)
		draw_card(i, MARGIN + (i - i0) % 2 * (L_CW + L_GAP), L_Y + (i - i0) / 2 * (L_CH + L_RGAP));
	if (l_pages() > 1) pager(DH - PAGER_H, lpage, l_pages());
}
/* target book for the actions card, stored by ID rather than pointer because reload() frees and replaces bk[] when
 * background indexing completes */

static void lib_event(const Ev *e) {
	if (pager_event(e, &lpage, l_pages(), PG_WRAP | PG_POP1 | PG_FULL)) return;
	if (e->type == EV_HOLD && e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + ab_nbk) {
		snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[e->hot - HOT_ROW0].id);
		push(&ab_actions_screen);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_ADD && audiobooks_wifi_on) { push(audiobooks_youtube || audiobooks_ownnet || audiobooks_localsend ? &ab_src_screen : &ab_add_screen); return; }
	if (e->hot == HOT_MINI) { push(&audiobook_screen); return; }
	if (e->hot == HOT_MINI_PLAY) { ab_toggle_tap(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + ab_nbk) {
		AbBook *b = &ab_bk[e->hot - HOT_ROW0];
		if (!ab_is_playing_book(b) || !ab_playing) ab_play_book(b);
		push(&audiobook_screen);
	}
}
static void lib_enter(void) {
	ab_use(NULL);
	lpage = 0;
	ab_reload();
	if (ab_nbk < 0 || abook_stale()) ab_index_start();
	if (getenv("CYBERSLATE_PREVIEW")) ui_run_jobs(8000);
	if (getenv("CYBERSLATE_AB_NOW") && ab_nbk > 0 && !ab_pb_open) ab_copy_book(&ab_pb, &ab_bk[0]), ab_pb_open = 1, ab_playing = 1;   /* (previews: the header's pill) */
	ab_cue_last();
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_PAGE")) lpage = atoi(getenv("CYBERSLATE_PAGE"));   /* (previews: that page) */
	logm("audiobooks: %d books%s", ab_nbk > 0 ? ab_nbk : 0, ab_indexing ? ", indexing" : "");
}
static int lib_added;   /* a book came in (audiobooks_added): looked for at once */
int ab_lib_added_flag(int set) {
	int was = lib_added;
	if (set >= 0) lib_added = set;
	return was;
}
void audiobooks_added(void) {
	if (top() == &audiobooks_screen || top() == &audio_screen) ab_index_start();   /* (one running: it runs again after) */
	else lib_added = 1;
}
static void lib_resume(void) {   /* back from the player, or another screen: the list as it is now */
	/* (throttle staleness walks on resume to at most once a minute so dismissing overlay cards doesn't re-walk the folder) */
	static double looked = -1e9;
	if (lib_added) { lib_added = 0, looked = now_ms(); ab_index_start(); return; }
	if (ab_indexing || now_ms() - looked < 60000) return;
	looked = now_ms();
	if (abook_stale()) ab_index_start();
}
static void lib_leave(void) {   /* (the app closes: the sound stops, the place is kept) */
	ab_close();
	if (ab_bk) abook_free(ab_bk, ab_nbk > 0 ? ab_nbk : 0), ab_bk = NULL;
	ab_nbk = -1;
}

Screen audiobooks_screen = {.name = "audiobooks", .enter = lib_enter, .draw = lib_draw, .event = lib_event, .tick = ab_tick,
			    .resume = lib_resume, .leave = lib_leave, .moves = 1};

/* ---- the player ----------------------------------------------------------------------------------------------------------- */

#define P_TRACK_X0 (track_x0())
#define P_TRACK_X1 (track_x1())
#define P_CUR_PROG_Y (DW > 900 ? 472.0 : P_PROG_Y)
#define P_CUR_ROW_Y (DW > 900 ? 594.0 : P_ROW_Y)
static Gray p_cover;
static char p_cover_for[17];
static long p_cover_mt;
static int scrubbing;
static double scrub_ms, scrub_kx;
static void back_arrow(double cx, double cy, double s, int g) {   /* ↶ (Books' Back to N%'s, app_reader.c) */
	double r = s * 0.32, top = cy - r, x0 = cx - s * 0.1;
	hline(x0, cx + s * 0.12, top, 3, g);
	arc(cx + s * 0.12, cy, r, 3, 270, 450, g);
	hline(cx - s * 0.3, cx + s * 0.12, cy + r, 3, g);
	double head[] = {cx - s * 0.48, top, x0 + 2, top - s * 0.2, x0 + 2, top + s * 0.2};
	polygon(head, 3, g);
}
static long prog_key(void) {   /* the band's times, to the nearest 10 s: drawn again only when they change */
	return ab_pb_open ? (long)(ab_pb.at / 10000) * 1000 + ab_pb.file * 7 + (now_ms() < ab_note_until) + ab_playing * 3 + (ab_ret_file >= 0) * 500 : -1;
}
static void draw_progress(void) {
	double y = P_CUR_PROG_Y, x0 = P_TRACK_X0, x1 = P_TRACK_X1, tw = x1 - x0;
	fill_rect(x0 - 20, y - 30, tw + 40, 104, WHITE);
	ab_prog_shown = prog_key();
	if (!ab_pb_open) return;
	double len = ab_pb.f[ab_pb.file].ms, at = scrubbing ? scrub_ms : ab_pb.at;
	if (len <= 0) {
		line(x0, y, x1, y, 8, BLACK);
		char a[24], c[96];
		fmt_clock(at, a, sizeof(a));
		text_box(SANS, 9, x0, y + 20, 160, 40, LEFT, DARK, a);
		text_box(SEMI, 9, x1 - 160, y + 20, 160, 40, RIGHT, BLACK, "LIVE");
		snprintf(c, sizeof(c), "%s", now_ms() < ab_note_until ? ab_note : "Live internet stream");
		text_box(SANS, 9, x0 + 120, y + 20, tw - 240, 40, CENTRE, now_ms() < ab_note_until ? BLACK : GRAY, c);
		return;
	}
	double f = at / len;
	if (f > 1) f = 1;
	double kx = x0 + tw * f;
	scrub_kx = kx;
	line(x0, y, x1, y, 6, LIGHT);   /* the chapter's bar: the knob can be slid */
	line(x0, y, kx, y, 8, BLACK);
	for (int c = 1; c < ab_pb.nch && len > 0; c++) {   /* (chapter starts: ticks across the bar) */
		double cx = x0 + tw * (ab_pb.ch[c].ms / len > 1 ? 1 : ab_pb.ch[c].ms / len);
		line(cx, y - 12, cx, y + 12, 3, ab_pb.ch[c].ms <= at ? BLACK : GRAY);
	}
	if (ab_ret_file == ab_pb.file && len > 0) {   /* the open circle: back to where it was */
		double rx = x0 + tw * (ab_ret_ms / len > 1 ? 1 : ab_ret_ms / len);
		disc(rx, y, 16, WHITE);
		ring(rx, y, 13, 4, BLACK);
	}
	disc(kx, y, scrubbing ? 18 : 13, BLACK);
	if (scrubbing) disc(kx, y, 11, WHITE);
	char a[24], b[32], c[96];
	fmt_clock(at, a, sizeof(a));
	fmt_clock(len - at, b + 1, sizeof(b) - 1), b[0] = '-';
	text_box(SANS, 9, x0, y + 20, 160, 40, LEFT, scrubbing ? BLACK : DARK, a);
	text_box(SANS, 9, x1 - 160, y + 20, 160, 40, RIGHT, scrubbing ? BLACK : DARK, b);
	int pill = ab_ret_kept && ab_ret_file >= 0 && !scrubbing && now_ms() >= ab_note_until;
	if (now_ms() < ab_note_until) snprintf(c, sizeof(c), "%s", ab_note);
	else if (pill) {
		char t[24];
		fmt_clock(ab_ret_ms, t, sizeof(t));
		if (ab_ret_file != ab_pb.file && ab_pb.nf > 1) snprintf(c, sizeof(c), "Back to %d \xc2\xb7 %s", ab_ret_file + 1, t);
		else snprintf(c, sizeof(c), "Back to %s", t);
	} else {
		double e = abook_elapsed(&ab_pb) - ab_pb.at + at;
		snprintf(c, sizeof(c), "%d%%", ab_pb.ms > 0 ? (int)(e * 100 / ab_pb.ms) : 0);
	}
	double mid = x0 + tw / 2;
	if (pill) {
		double ctw = text_w(SEMI, 9, c), bw = ctw + 64, bx = mid - bw / 2, by = y + 22, bh = 40;
		round_frame(bx, by, bw, bh, bh / 2, 2.5, BLACK);
		back_arrow(bx + 24, by + bh / 2, 22, BLACK);
		text_box(SEMI, 9, bx + 42, by, ctw + 4, bh, LEFT, BLACK, c);
	} else text_box(SANS, 9, x0 + 120, y + 20, tw - 240, 40, CENTRE, now_ms() < ab_note_until ? BLACK : GRAY, c);
	hot_plain(HOT_SCRUB, x0 - 16, y - 30, tw + 32, 64);
	if (ab_ret_file == ab_pb.file && len > 0 && !scrubbing) {
		double rx = x0 + tw * (ab_ret_ms / len > 1 ? 1 : ab_ret_ms / len);
		hot_plain(HOT_RET, rx - 30, y - 30, 60, 64);
	}
	if (pill) {
		double bw = text_w(SEMI, 9, c) + 64;
		hot_plain(HOT_RETPILL, mid - bw / 2 - 10, y + 16, bw + 20, 54);
	}
}
void ab_ret_tick(void) {   /* (ab_tick_all) the circle goes once 5 minutes were listened past the last jump */
	if (ab_ret_file < 0 || !ab_pb_open) return;
	if (ab_ret_kept) {   /* (a bookmark's: kept till tapped, or till listening comes to it) */
		if (ab_pb.file == ab_ret_file && ab_pb.at >= ab_ret_ms - 2000 && ab_pb.at <= ab_ret_ms + 15000 && ab_playing == 1) {
			logm("audiobooks: the way back: reached by listening");
			ab_back_clear();
			redraw(RD_FAST);
		}
		return;
	}
	if (abook_elapsed(&ab_pb) - ab_ret_landed < RET_KEEP_MS) return;
	logm("audiobooks: the way back: dropped (5 min listened since the jump)");
	ab_ret_file = -1;
}
static int p_ch_shown = -1;     /* the chapter the title's line shows */
static int p_file_shown = -1;   /* the file index the title's line shows */

void ab_prog_repaint(void) {   /* (the tick) the band, if its times moved on */
	if (!scrubbing && !redraw_pending() &&
	    ((ab_pb.nch > 0 && ab_ch_now() != p_ch_shown) || (ab_pb.nf > 1 && ab_pb.file != p_file_shown))) {
		redraw(RD_FAST);
		return;
	}
	if (!scrubbing && !redraw_pending() && sleep_ry > 0 && sleep_mins() != sleep_shown) {   /* (the timer's minute) */
		sleep_btn(sleep_ry);
		update(drect(track_x1() - SLEEP_W - 4, sleep_ry - SLEEP_W / 2 - 4, SLEEP_W + 8, SLEEP_W + 8), WF_GL16, 0);
	}
	if (scrubbing || redraw_pending() || prog_key() == ab_prog_shown) return;
	draw_progress();
	update(drect(P_TRACK_X0 - 20, P_CUR_PROG_Y - 30, (P_TRACK_X1 - P_TRACK_X0) + 40, 104), WF_GL16, 0);
}
static void p_draw_landscape(void) {
	double dim_x = player_dim_button(ab_as.dark, HOT_LIGHT);
	double auto_x = player_auto_button(HOT_AUTO, dim_x);
	player_header_title(ab_host ? ab_host->name : "Audio", auto_x);

	/* Centered square cover (or retro cassette when no cover), matching the classic symmetrical layout */
	double cov_s = 232.0, cov_x = (DW - cov_s) / 2.0, cov_y = HEADER_H + 14.0;
	long cmt = cover_sig(ab_pb.cover);
	if (strcmp(p_cover_for, ab_pb.id) || p_cover_mt != cmt) {
		gray_free(&p_cover);
		snprintf(p_cover_for, sizeof(p_cover_for), "%s", ab_pb.id);
		p_cover_mt = cmt;
		if (cmt && ab_pb.cover[0]) p_cover = image_load(ab_pb.cover, px(cov_s), px(cov_s));
	}
	if (!ab_host && !p_cover.px) {
		double tw = 296.0, th = tw * 0.62;
		cassette(&ab_pb, (DW - tw) / 2.0, cov_y + (cov_s - th) / 2.0, tw, th);
	} else {
		cover_or_card(&p_cover, cov_x, cov_y, cov_s, ab_pb.title, 13.5, 5);
	}

	/* Left flanking column: Contents/Bookmarks & Add Bookmark/Clip; ‹ Ch sits cleanly beside the cover */
	double lcx = 124.0;
	int c_none = 0;
	if (!ab_host) player_contents_icon(lcx, cov_y + 66.0, HOT_MARKS);
	else {
		int nm = ab_marks_load();
		c_none = ab_pb.nch <= 0 && nm <= 0;
		player_contents_icon(lcx, cov_y + 66.0, c_none ? HOT_MARKS_NONE : HOT_MARKS);
		if (c_none) line(lcx - 28, cov_y + 90, lcx + 28, cov_y + 42, 9, WHITE), line(lcx - 24, cov_y + 87, lcx + 24, cov_y + 45, 3.5, BLACK);
	}
	player_bookmark_icon(lcx, cov_y + 166.0, HOT_MARK);

	int c = ab_ch_now();
	double chy = cov_y + (cov_s - 38.0) / 2.0;
	if (ab_pb.nch > 1 || ab_pb.nf > 1) {
		small_button(HOT_PREVCH, cov_x - 110.0, chy, 94.0, 38.0, "\xe2\x80\xb9 Ch", 0);
	}

	/* Right flanking column: Episode Notes (if any), Audio Effects, Ask Assistant; Ch › sits beside the cover */
	double rcx = DW - 124.0;
	int has_notes = ab_host && ab_host->notes != NULL;
	double riy = has_notes ? cov_y + 36.0 : cov_y + 66.0, rigap = has_notes ? 80.0 : 100.0;
	if (has_notes) {
		round_frame(rcx - 20, riy - 26, 40, 52, 5, 3, BLACK);
		for (int k = 0; k < 3; k++) hline(rcx - 10, rcx + (k == 2 ? 2 : 10), riy - 11 + k * 11, 3, BLACK);
		hot(HOT_NOTES, rcx - 38, riy - 36, 76, 72, 36);
		riy += rigap;
	}
	static const double KNOB[] = {-10, 12, -2};
	for (int k = 0; k < 3; k++) {
		double sx = rcx + (k - 1) * 14;
		line(sx, riy - 23, sx, riy + 23, 3, BLACK);
		disc(sx, riy + KNOB[k], 7, BLACK);
	}
	if (ab_as.smart || ab_as.boost) disc(rcx + 24, riy - 23, 5.5, BLACK);
	hot(HOT_FX, rcx - 38, riy - 36, 76, 72, 36);
	riy += rigap;
	if (audiobooks_ai) {
		char d[800];
		int pct = 0, st = ab_ai_dir(d, sizeof(d), 0) ? transcript_state(d, &pct, NULL, 0) : TR_NONE, off = wifi_held();
		icon_agent(rcx, riy, 50, off && st != TR_DONE ? GRAY : BLACK);
		if (st == TR_DONE) disc(rcx + 24, riy - 23, 5.5, BLACK);
		else if (st == TR_RUNNING) ring(rcx + 24, riy - 23, 6.5, 2.5, BLACK);
		hot(HOT_AI, rcx - 38, riy - 36, 76, 72, 36);
	}
	if (ab_pb.nch > 1 || ab_pb.nf > 1) {
		int has_next = ab_pb.nch > 0 ? (c + 1 < ab_pb.nch) : (ab_pb.file + 1 < ab_pb.nf);
		if (has_next) small_button(HOT_NEXTCH, cov_x + cov_s + 16.0, chy, 94.0, 38.0, "Ch \xe2\x80\xba", 0);
	}

	/* Centered Episode / Book Title + Show / Author / Chapter below artwork */
	double tx = P_TRACK_X0, tw = P_TRACK_X1 - P_TRACK_X0, ty0 = cov_y + cov_s + 10.0;
	int is_mqueue = !strncmp(ab_pb.id, "musicqueue", 10) && ab_pb.file >= 0 && ab_pb.file < ab_pb.nf;
	const char *main_ttl = (is_mqueue && ab_pb.f[ab_pb.file].name[0]) ? ab_pb.f[ab_pb.file].name : ab_pb.title;
	int tlines = text_lines(BOLD, 12.2, tw, main_ttl);
	text_wrap(BOLD, 12.2, tx, ty0 + (tlines > 1 ? 0 : 12.0), tw, 2, line_h(BOLD, 12.2) * 0.94, CENTRE, BLACK, main_ttl);
	char sub[420];
	if (is_mqueue) {
		snprintf(sub, sizeof(sub), "%s  \xc2\xb7  %d of %d", ab_pb.title, ab_pb.file + 1, ab_pb.nf);
	} else if (c >= 0) {
		char nm[300], tail[32];
		snprintf(tail, sizeof(tail), "  \xc2\xb7  %d of %d", c + 1, ab_pb.nch);
		snprintf(nm, sizeof(nm), "%s%s%s", ab_pb.author, ab_pb.author[0] ? " \xc2\xb7 " : "", ab_pb.ch[c].name);
		fit_text(nm, sizeof(nm), SANS, 9.8, tw - text_w(SANS, 9.8, tail));
		snprintf(sub, sizeof(sub), "%s%s", nm, tail);
	} else if (ab_pb.nf > 1) {
		snprintf(sub, sizeof(sub), "%s%s%s  \xc2\xb7  %d of %d",
			 ab_pb.author, ab_pb.author[0] ? " \xc2\xb7 " : "",
			 ab_pb.f[ab_pb.file].name, ab_pb.file + 1, ab_pb.nf);
	} else {
		snprintf(sub, sizeof(sub), "%s%s%s",
			 ab_pb.author, (ab_pb.author[0] && ab_pb.f[0].name[0]) ? " \xc2\xb7 " : "", ab_pb.f[0].name);
	}
	fit_text(sub, sizeof(sub), SANS, 9.8, tw);
	text_box(c >= 0 ? SEMI : SANS, 9.8, tx, ty0 + 68.0, tw, 34.0, CENTRE, c >= 0 ? BLACK : DARK, sub);
	p_ch_shown = c;
	p_file_shown = ab_pb.file;

	/* Scrubber timeline + Volume/Speed/Sleep row right above the bottom button dock */
	draw_progress();
	bottom_row(P_CUR_ROW_Y);

	SpatialDockHots dh = {HOT_BACK30, HOT_PAUSE, HOT_PLAY, HOT_FWD30, ab_as.back, ab_as.fwd};
	player_spatial_dock(DH - PLAYER_DOCK_H, ab_playing, &dh);

	if (c_none && now_ms() < ab_cpop_until) {
		double bx = lcx + 48, by = cov_y + 10, bw = 360, bh = 116;
		round_rect(bx - 3, by - 3, bw + 6, bh + 6, 18, WHITE);
		round_rect(bx, by, bw, bh, 16, BLACK);
		text_box(SEMI, 10.0, bx + 20, by + 10, bw - 40, 36, LEFT, WHITE, "No chapters or bookmarks");
		text_wrap(SANS, 9.0, bx + 20, by + 48, bw - 40, 2, 0, LEFT, WHITE,
			  "Tap the bookmark + button below to mark this spot.");
		hot(HOT_CPOP, bx, by, bw, bh, 16);
	}
}
static void p_draw(void) {
	clear_screen(WHITE);
	header_n("", NULL, 0);
	if (!ab_pb_open) { text_box(SANS, 12, MARGIN, DH * 0.44, DW - 2 * MARGIN, 60, CENTRE, DARK, "Nothing playing"); return; }
	if (DW > 900) { p_draw_landscape(); return; }
	double dim_x = player_dim_button(ab_as.dark, HOT_LIGHT);   /* (Playback Dimming, in the header: the player's light control) */
	double auto_x = player_auto_button(HOT_AUTO, dim_x);    /* (Auto Sleep beside it: player_ui.h) */
	player_header_title(ab_host ? ab_host->name : "Audiobooks", auto_x);
	/* the cover (reload if the episode changed or its cover file arrived / was replaced in color) */
	long cmt = cover_sig(ab_pb.cover);
	if (strcmp(p_cover_for, ab_pb.id) || p_cover_mt != cmt) {
		gray_free(&p_cover);
		snprintf(p_cover_for, sizeof(p_cover_for), "%s", ab_pb.id);
		p_cover_mt = cmt;
		if (cmt && ab_pb.cover[0]) p_cover = image_load(ab_pb.cover, px(P_COVER), px(P_COVER));
	}
	if (!ab_host && !p_cover.px) cassette(&ab_pb, (DW - P_COVER) / 2, P_COVER_Y + P_COVER * 0.19, P_COVER, P_COVER * 0.62);   /* (no cover: its tape) */
	else cover_or_card(&p_cover, (DW - P_COVER) / 2, P_COVER_Y, P_COVER, ab_pb.title, 15, 6);
	/* left of the cover: Contents | Bookmarks (always shown; struck through with an explanatory popover on tap when
	 * a hosted episode has neither chapters nor bookmarks) and the bookmark+ button */
	double mx = P_SIDE_X, my = P_COVER_Y + 28;
	int c_none = 0;
	if (!ab_host) player_contents_icon(mx, my, HOT_MARKS);
	else {
		int nm = ab_marks_load();
		c_none = ab_pb.nch <= 0 && nm <= 0;
		if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_AB_CPOP")) c_none = 1, ab_cpop_until = now_ms() + CPOP_MS;   /* (previews: struck, its popover) */
		player_contents_icon(mx, my, c_none ? HOT_MARKS_NONE : HOT_MARKS);
		if (c_none) line(mx - 34, my + 30, mx + 34, my - 30, 11, WHITE), line(mx - 30, my + 27, mx + 30, my - 27, 4, BLACK);   /* (struck through) */
	}
	player_bookmark_icon(mx, my + 100, HOT_MARK);
	if (ab_host) {   /* (on the other side: the host's Notes, a page; Effects, three sliders) */
		double rx = DW - P_SIDE_X, ry = PLAYER_SIDE_TOP + 28;   /* (level with Contents) */
		if (ab_host->notes) {
			round_frame(rx - 20, ry - 28, 40, 56, 5, 3, BLACK);
			for (int k = 0; k < 3; k++) hline(rx - 10, rx + (k == 2 ? 2 : 10), ry - 12 + k * 12, 3, BLACK);
			hot(HOT_NOTES, rx - 44, ry - 44, 88, 88, 44);
			ry += 100;
		}
		static const double KNOB[] = {-10, 12, -2};
		for (int k = 0; k < 3; k++) {
			double sx = rx + (k - 1) * 15;
			line(sx, ry - 26, sx, ry + 26, 3, BLACK);
			disc(sx, ry + KNOB[k], 7.5, BLACK);
		}
		if (ab_as.smart || ab_as.boost) disc(rx + 26, ry - 26, 6, BLACK);   /* (a dot: an effect is on) */
		hot(HOT_FX, rx - 44, ry - 44, 88, 88, 44);
	}
	if (audiobooks_ai) {   /* the AI button: under the effects (Audiobooks: level with Contents), the Agent's sign */
		double rx = DW - P_SIDE_X, ry = PLAYER_SIDE_TOP + 28 + (ab_host ? (ab_host->notes ? 200 : 100) : 0);
		char d[800];
		int pct = 0, st = ab_ai_dir(d, sizeof(d), 0) ? transcript_state(d, &pct, NULL, 0) : TR_NONE, off = wifi_held();
		icon_agent(rx, ry, 58, off && st != TR_DONE ? GRAY : BLACK);
		if (st == TR_DONE) disc(rx + 26, ry - 26, 6, BLACK);   /* (a dot: its transcript is here) */
		else if (st == TR_RUNNING) ring(rx + 26, ry - 26, 7, 2.5, BLACK);   /* (being made) */
		hot(HOT_AI, rx - 44, ry - 44, 88, 88, 44);
	}
	/* while playing, draw the bottom-edge LOCK tab over the power button (pressing opens the sleep screen); hide it
	 * when paused, since power then belongs to powerd and puts the Kindle to sleep */
	if ((!ab_host || ab_host->doze) && ab_playing == 1) player_power_tab("LOCK");
	/* the title, the author, the chapter (a host's episode: its title on two lines, the show · its date) */
	if (ab_host && ab_pb.nf == 1) {
		text_wrap(BOLD, 12.5, MARGIN, P_INFO_Y + (text_lines(BOLD, 12.5, DW - 2 * MARGIN, ab_pb.title) > 1 ? 0 : 22), DW - 2 * MARGIN, 2, 0,
			  CENTRE, BLACK, ab_pb.title);
		char l[400];
		int c = ab_ch_now();
		if (c >= 0) {   /* (the chapter playing: its name cut so "N of M" always shows) */
			char nm[300], tail[32];
			snprintf(tail, sizeof(tail), "  ·  %d of %d", c + 1, ab_pb.nch);
			snprintf(nm, sizeof(nm), "%s", ab_pb.ch[c].name);
			fit_text(nm, sizeof(nm), SEMI, 10.5, DW - 2 * MARGIN - text_w(SEMI, 10.5, tail));
			snprintf(l, sizeof(l), "%s%s", nm, tail);
		}
		else snprintf(l, sizeof(l), "%s%s%s", ab_pb.author, ab_pb.author[0] && ab_pb.f[0].name[0] ? " · " : "", ab_pb.f[0].name);
		text_box(c >= 0 ? SEMI : SANS, 10.5, MARGIN, P_INFO_Y + 92, DW - 2 * MARGIN, 40, CENTRE, c >= 0 ? BLACK : DARK, l);
		p_ch_shown = c;
	} else {
		text_box(BOLD, 14, MARGIN, P_INFO_Y, DW - 2 * MARGIN, 52, CENTRE, BLACK, ab_pb.title);
		if (ab_pb.author[0]) text_box(SANS, 10.5, MARGIN, P_INFO_Y + 48, DW - 2 * MARGIN, 40, CENTRE, DARK, ab_pb.author);
		char ch[400];
		int c = ab_ch_now();
		if (c >= 0) {   /* (single-file chapters: the name cut so "N of M" always shows) */
			char nm[300], tail[32];
			snprintf(tail, sizeof(tail), "  ·  %d of %d", c + 1, ab_pb.nch);
			snprintf(nm, sizeof(nm), "%s", ab_pb.ch[c].name);
			fit_text(nm, sizeof(nm), SEMI, 10.5, DW - 2 * MARGIN - text_w(SEMI, 10.5, tail));
			snprintf(ch, sizeof(ch), "%s%s", nm, tail);
		} else if (ab_pb.nf > 1) snprintf(ch, sizeof(ch), "%s  ·  %d of %d", ab_pb.f[ab_pb.file].name, ab_pb.file + 1, ab_pb.nf);
		else snprintf(ch, sizeof(ch), "%s", ab_pb.f[ab_pb.file].name);
		text_box(SEMI, 10.5, MARGIN, P_INFO_Y + 90, DW - 2 * MARGIN, 44, CENTRE, BLACK, ch);
		p_ch_shown = c;
	}
	draw_progress();
	/* ⏮ 30 ⏯ 30 ⏭ (⏭ grey at the last chapter; the skips' seconds as set) */
	const PlayerHots TH = {HOT_PREVCH, HOT_BACK30, HOT_PLAY, HOT_FWD30, HOT_NEXTCH, ab_as.back, ab_as.fwd};
	player_transport(P_CTRL_Y, ab_playing, (ab_pb.nch > 0 ? ab_ch_now() + 1 >= ab_pb.nch : ab_pb.file + 1 >= ab_pb.nf) ? LIGHT : BLACK, &TH);
	bottom_row(P_ROW_Y);
	if (c_none && now_ms() < ab_cpop_until) {   /* the popover: what the struck-through Contents means (a tap anywhere, or CPOP_MS) */
		double bx = mx + 52, by = my - 46, bw = DW - MARGIN - bx, bh = 128;
		double tip[] = {bx + 1, my - 14, bx - 16, my, bx + 1, my + 14};
		round_rect(bx - 3, by - 3, bw + 6, bh + 6, 18, WHITE);
		polygon(tip, 3, BLACK);
		round_rect(bx, by, bw, bh, 16, BLACK);
		text_box(SEMI, 10.5, bx + 22, by + 12, bw - 44, 40, LEFT, WHITE, "No chapters or bookmarks");
		text_wrap(SANS, 9.5, bx + 22, by + 54, bw - 44, 2, 0, LEFT, WHITE,
			  "This episode has no chapters. The bookmark + below adds one where you are.");
		hot(HOT_CPOP, bx, by, bw, bh, 16);
	}
}
static void vol_step(int d) {
	if (!player_vol_step(&ab_as.vol, d)) return;   /* (the headset's own was stepped: player_ui.h) */
	ab_save_conf();
	ab_pl_send("gain %.4f", ab_vol_gain());
	logm("audiobooks: volume %d", ab_as.vol);
}
void ab_marks_path(char *p, size_t n) {   /* CYBERSLATE_HOME/audiobooks/ID.marks (or the host's folder) */
	snprintf(p, n, "%s/%s", cs_home, ab_host ? ab_host->dir : "audiobooks");
	mkdir(p, 0755);
	snprintf(p, n, "%s/%s/%s.marks", cs_home, ab_host ? ab_host->dir : "audiobooks", ab_pb.id);
}
/* Marks file format: FILE \t MS \t WHEN \t NOTE \t LABEL \t CLIP (note from the bookmark card, "Show — Episode" label
 * for cross-episode bookmark lists, and clip filename in DIR/clips/ or ""). Files written before the last three columns
 * existed contain only the first three fields. */
static int lm_file;    /* the bookmark just made: the card's trash takes it back (mark_undo), its note goes on it (mark_note) */
static double lm_ms;
static char lm_clip[96];
void ab_clip_drop(const char *dir, const char *name) {   /* a bookmark's clip, and one still being made */
	char c[1400];
	if (!name || !name[0] || strchr(name, '/')) return;
	snprintf(c, sizeof(c), "%s/%s/clips/%s", cs_home, dir, name), unlink(c);
	snprintf(c, sizeof(c), "%s/%s/clips/%s.part", cs_home, dir, name), unlink(c);
}
static void mark_undo(void) {
	char p[1200], pre[48];
	ab_marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%.0f\t", lm_file, lm_ms);
	logm("audiobooks: bookmark taken back (file %d at %.0f s): %s", lm_file, lm_ms / 1000, player_marks_drop(p, pre) ? "done" : "not found");
	ab_clip_drop(ab_host ? ab_host->dir : "audiobooks", lm_clip);
	snprintf(ab_note, sizeof(ab_note), "Bookmark deleted"), ab_note_until = now_ms() + 3000;
	ab_redraw(0);
}
static void mark_note(const char *text) {   /* (the card's note: on the bookmark just made) */
	char p[1200], pre[48];
	ab_marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%.0f\t", lm_file, lm_ms);
	if (!player_marks_field(p, pre, 3, text)) logm("audiobooks: a note with no bookmark to go on");
}
static void clip_made(int st, const char *out, void *ctx) {
	(void)ctx;
	logm("audiobooks: a bookmark's clip: %s%.100s", st == 0 ? "" : "not made: ", out ? out : "");
}
/* save the 60 s window around the bookmark (30 s before and after) as a standalone WAV via `cyberslate-play clip` in a
 * child, so the bookmark stays playable after the episode file is deleted */
static void clip_make(char *name, size_t n) {
	char dir[1200], out[1400], qs[2600], qo[2900], cmd[6200];
	name[0] = 0;
	if (!ab_host || !ab_host->clips || !audiobooks_play_cmd || ab_pb.file < 0 || ab_pb.file >= ab_pb.nf || !ab_pb.f[ab_pb.file].path) return;
	snprintf(dir, sizeof(dir), "%s/%s/clips", cs_home, ab_host->dir);
	mkdir(dir, 0755);
	snprintf(name, n, "%s-%.0f.wav", ab_pb.id, ab_pb.at);
	snprintf(out, sizeof(out), "%s/%s", dir, name);
	double at = ab_pb.f[ab_pb.file].start + ab_pb.at;
	sh_quote(qs, sizeof(qs), ab_pb.f[ab_pb.file].path), sh_quote(qo, sizeof(qo), out);
	snprintf(cmd, sizeof(cmd), "%s clip %s %.0f %.0f %s 2>&1", audiobooks_play_cmd, qs, at > 30000 ? at - 30000 : 0, at + 30000, qo);
	spawn(cmd, clip_made, NULL);
}
static void bookmark_add(int ask) {   /* ASK: the player's + (a card: a note?), not the sleep screen's */
	if (!ab_pb_open) return;
	lm_file = ab_pb.file, lm_ms = ab_pb.at;
	char p[1200], l[64], label[420] = "";
	if (ab_host) {   /* ("Show — Episode": what the host's list of every bookmark calls it, the episode long gone or not) */
		snprintf(label, sizeof(label), "%.200s \xe2\x80\x94 %.200s", ab_pb.author ? ab_pb.author : "", ab_pb.title ? ab_pb.title : "");
		for (char *c = label; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
	}
	clip_make(lm_clip, sizeof(lm_clip));
	ab_marks_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%d\t%.0f\t%ld\t\t%s\t%s\n", ab_pb.file, ab_pb.at, (long)time(NULL), label, lm_clip), fclose(f);
	fmt_clock(ab_pb.at, l, sizeof(l));
	snprintf(ab_note, sizeof(ab_note), "Bookmarked at %s", l);
	ab_note_until = now_ms() + 3000;
	logm("audiobooks: bookmark: file %d at %.0f s%s", ab_pb.file, ab_pb.at / 1000, lm_clip[0] ? ", its clip being made" : "");
	if (ab_sess.dozing) player_doze_note(ab_note);
	else if (ask) player_mark_card(l, ab_state, ab_toggle_play, mark_undo, mark_note);
}
void ab_bookmark_add(int ask) { bookmark_add(ask); }
/* (apps.h) the power button's screenshot's Bookmark (screenshot.c): what the player has open, where it is now. DRY: only
 * whether there is one. 1: made (there is one) */
int audiobooks_bookmark_now(int dry) {
	if (!ab_pb_open) return 0;
	if (!dry) bookmark_add(0);
	return 1;
}
/* the chapter's bar slid: the band follows (DU), let go plays from there. A touch that starts on the open circle and
 * stays put (< 16 DU) goes back to it; moved, it slides as anywhere on the bar */
static int ret_down;
static double down_x;
static int p_scrub(const Ev *e) {
	if (e->type == EV_DOWN && (e->hot == HOT_SCRUB || e->hot == HOT_RET) && ab_pb_open)
		scrubbing = 1, ret_down = e->hot == HOT_RET, down_x = e->x;
	if (!scrubbing) return 0;
	if (ret_down && fabs(e->x - down_x) >= 16) ret_down = 0;
	if (ret_down) {
		if (e->type != EV_UP) return 1;
		scrubbing = ret_down = 0;
		logm("audiobooks: the way back: to %.0f s of chapter %d", ab_ret_ms / 1000, ab_ret_file + 1);
		int f0 = ab_ret_file;
		double m0 = ab_ret_ms;
		ab_back_clear();
		ab_go(f0, m0);
		redraw(RD_FAST);
		return 1;
	}
	double f = (e->x - P_TRACK_X0) / (P_TRACK_X1 - P_TRACK_X0);
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	double len = ab_pb.f[ab_pb.file].ms;
	double ms = f * len;
	/* Never scrub all the way to EOF: an accidental tap near the right edge must not end and auto-delete a podcast. */
	double cap = len > 20000 ? len - 15000 : len > 2000 ? len - 1000 : len;
	if (ms > cap) ms = cap;
	if (e->type == EV_DOWN || e->type == EV_MOVE) {
		if (e->type == EV_MOVE && fabs(P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * f - scrub_kx) < 4) return 1;
		scrub_ms = ms;
		draw_progress();
		update_free(drect(P_TRACK_X0 - 20, P_CUR_PROG_Y - 30, (P_TRACK_X1 - P_TRACK_X0) + 40, 104), WF_DU);
		return 1;
	}
	if (e->type == EV_UP) {
		scrubbing = 0;
		logm("audiobooks: slid to %.0f s of chapter %d", ms / 1000, ab_pb.file + 1);
		if (ab_ret_file < 0) ab_ret_file = ab_pb.file, ab_ret_ms = ab_pb.at;   /* (the first jump: where it was; later ones keep it) */
		ab_go(ab_pb.file, ms);
		ab_ret_landed = abook_elapsed(&ab_pb);
		redraw(RD_FAST);
		return 1;
	}
	return 1;
}
static int p_owned;   /* this touch began on the bar: its tap or swipe isn't the screen's */
static void p_event(const Ev *e) {
	if (e->type == EV_DOWN) p_owned = 0;
	if (e->type == EV_DOWN && (e->hot == HOT_SCRUB || e->hot == HOT_RET)) p_owned = 1;
	if (p_scrub(e)) return;
	if (p_owned && (e->type == EV_TAP || e->type == EV_SWIPE || e->type == EV_HOLD)) return;
	if (e->type != EV_TAP) return;   /* (no swipe-back on the player; use the header's ‹ to return to the list) */
	if (ab_cpop_until > 0 && e->hot != HOT_MARKS_NONE) {   /* (the popover up: a tap closes it; on it, nothing more) */
		ab_cpop_until = 0;
		redraw(RD_FAST);
		if (e->hot == HOT_CPOP) return;
	}
	switch (e->hot) {
	case HOT_BACK: pop(); return;
	case HOT_PAUSE:
		if (ab_playing == 1) ab_toggle_tap();
		break;
	case HOT_PLAY:
		if (DW > 900) {
			if (ab_playing != 1) ab_toggle_tap();
		} else ab_toggle_tap();
		break;
	case HOT_BACK30: case HOT_FWD30: ab_skip_tap(e->hot == HOT_FWD30 ? ab_as.fwd * 1000.0 : -ab_as.back * 1000.0); break;
	case HOT_PREVCH: case HOT_NEXTCH: ab_chapter(e->hot == HOT_NEXTCH ? 1 : -1); break;
	case HOT_VOLDOWN: case HOT_VOLUP:
		vol_step(e->hot == HOT_VOLUP ? 1 : -1);
		if (!redraw_pending()) {
			draw_volume(P_CUR_ROW_Y);
			update(drect(P_TRACK_X0 - 8, P_CUR_ROW_Y - 36, vol_w() + 16, 72), WF_GL16, 0);
		}
		return;
	case HOT_SLOWER: case HOT_FASTER: {
		int r = ab_as.rate + (e->hot == HOT_FASTER ? 1 : -1);
		if (r < 0 || r >= PLAYER_NRATES) return;
		ab_as.rate = r;
		ab_save_conf();
		ab_pl_send("rate %.2f", PLAYER_RATES[ab_as.rate]);
		logm("audiobooks: speed %.1f", PLAYER_RATES[ab_as.rate]);
		break;
	}
	case HOT_SLEEP: push(&ab_sleep_screen); return;
	case HOT_AUTO: player_auto_tap(); return;   /* Auto Sleep, on or off */
	case HOT_LIGHT:   /* Dim while listening, on or off */
		ab_as.dark = !ab_as.dark, ab_save_conf();
		logm("audiobooks: dim while listening %s", ab_as.dark ? "on" : "off");
		ab_light_sync();
		redraw(RD_FAST);
		return;
	case HOT_MARKS: push(&audiobook_contents_screen); return;
	case HOT_MARKS_NONE:   /* (struck through: says why; again: closes it) */
		ab_cpop_until = ab_cpop_until > now_ms() ? 0 : now_ms() + CPOP_MS;
		redraw(RD_FAST);
		return;
	case HOT_CPOP: return;
	case HOT_MARK: bookmark_add(1); break;
	case HOT_NOTES: if (ab_host && ab_host->notes) ab_host->notes(); return;
	case HOT_FX: push(&ab_fx_screen); return;
	case HOT_AI: ab_ai_tap(); return;
	case HOT_RETPILL:
		if (ab_ret_file >= 0) {
			logm("audiobooks: the way back (Back to): to %.0f s of chapter %d", ab_ret_ms / 1000, ab_ret_file + 1);
			int f0 = ab_ret_file;
			double m0 = ab_ret_ms;
			ab_back_clear();
			ab_go(f0, m0);
		}
		break;
	default: return;
	}
	redraw(RD_FAST);
}
static void p_enter(void) {
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_OPEN")) ab_dz_preview_open = 1;
	if (!ab_pb_open && ab_nbk > 0 && getenv("CYBERSLATE_PREVIEW")) {   /* (previews: the first book, not playing) */
		ab_copy_book(&ab_pb, &ab_bk[0]);
		ab_pb_open = 1;
	}
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_PLAYING") && ab_pb_open) ab_playing = 1;   /* (previews: as it plays: the LOCK key) */
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_AB_RET") && ab_pb_open)   /* (previews: the way back's circle at S seconds) */
		ab_ret_file = ab_pb.file, ab_ret_ms = atof(getenv("CYBERSLATE_AB_RET")) * 1000, ab_ret_landed = abook_elapsed(&ab_pb),
		ab_ret_kept = !!getenv("CYBERSLATE_AB_KEPT");   /* (… a bookmark's, kept: its pill too) */
	ab_light_sync();
}
static void p_leave(void) { ab_light_sync(); }
static void p_resume(void) { ab_prog_shown = -1; }
Screen audiobook_screen = {.name = "audiobook", .enter = p_enter, .draw = p_draw, .event = p_event, .tick = ab_tick,
			   .leave = p_leave, .resume = p_resume, .moves = 1};

/* ---- the sleep screen (podcast sleep) --------------------------------------------------------------------------------
 * Three compact buttons along the top (skip back · ⏯ · skip forward, 60 DU tall with narrow, well-separated skip
 * buttons to prevent accidental taps), full-width artwork below, and the title (for books: title + chapter) at the
 * foot. Only the buttons answer (.moves 0; taps and swipes elsewhere are ignored). Partial refreshes update only the
 * button strip and footer lines on taps, headphone buttons, or track/state changes. */
#define DZ_TOP PLAYER_DZ_TOP   /* (shared sleep-screen layout in player_ui.h) */
enum { HOT_DZ_BACK = 1, HOT_DZ_PLAY, HOT_DZ_FWD, HOT_DZ_PAUSE };
static Gray dz_art;
static char dz_art_for[17];
static long dz_art_mt;
void ab_cover_refresh(void) {
	gray_free(&p_cover), p_cover_for[0] = 0, p_cover_mt = 0;
	gray_free(&pill_cover), pill_for[0] = 0, pill_mt = 0;
	gray_free(&dz_art), dz_art_for[0] = 0, dz_art_mt = 0;
	if (top() == &audiobook_screen || top() == &ab_doze_screen || top() == &audio_screen) redraw(RD_FAST);
}
#define DZ_LAND_HEAD 92.0
static long dz_shown = -1;
static double dz_side(void) { return DW > 900 ? (DH - DZ_LAND_HEAD - 10.0) : player_doze_side(); }
static double dz_lines_y(void) { return player_doze_lines_y(); }
static long dz_key(void) { return ab_pb_open ? (long)(ab_pb.nch > 0 ? ab_ch_now() : ab_pb.file) * 256 + ab_playing * 2 + ab_dz_ended + player_doze_noting() * 8 : -1; }
static void dz_lines_landscape(void) {
	dz_shown = dz_key();
	fill_rect(0, 0, DW, DZ_LAND_HEAD, WHITE);
	if (!ab_pb_open) return;
	int c = ab_ch_now();
	const char *base_over = ab_host ? ab_pb.author : ab_pb.title;
	const char *main_t = ab_host ? ab_pb.title : (ab_pb.nf > 1 ? ab_pb.f[ab_pb.file].name : c >= 0 ? ab_pb.ch[c].name : ab_pb.title);
	char over[360] = "";
	if (player_doze_noting()) snprintf(over, sizeof(over), "%s", ab_note);
	else if (base_over && base_over[0] && strcmp(base_over, main_t) != 0)
		snprintf(over, sizeof(over), "%s%s", base_over, ab_playing == 1 ? "" : "  \xc2\xb7  Paused");
	else if (ab_playing != 1) snprintf(over, sizeof(over), "Paused");
	double tw = DW - 2 * MARGIN;
	if (over[0]) {
		fit_text(over, sizeof(over), SANS, 9.6, tw);
		text_box(SANS, 9.6, MARGIN, 8, tw, 30, CENTRE, DARK, over);
		char mt[360];
		snprintf(mt, sizeof(mt), "%s", main_t);
		fit_text(mt, sizeof(mt), BOLD, 12.6, tw);
		text_box(BOLD, 12.6, MARGIN, 38, tw, 44, CENTRE, BLACK, mt);
	} else {
		text_wrap(BOLD, 12.6, MARGIN, 14, tw, 2, line_h(BOLD, 12.6) * 0.94, CENTRE, BLACK, main_t);
	}
}
static void dz_lines(void) {
	if (DW > 900) { dz_lines_landscape(); return; }
	dz_shown = dz_key();
	if (!ab_pb_open) { fill_rect(0, dz_lines_y(), DW, DH - dz_lines_y(), WHITE); return; }
	int c = ab_ch_now();
	const char *sub = ab_host ? ab_pb.title : ab_pb.nf > 1 ? ab_pb.f[ab_pb.file].name : c >= 0 ? ab_pb.ch[c].name : ab_pb.author;
	player_doze_lines(ab_host ? NULL : ab_pb.title, sub);
}
static void dz_buttons(void) {
	if (DW > 900) return;   /* landscape Kobo uses bottom physical Left/Right bezel buttons; full height goes to artwork */
	player_doze_buttons(ab_playing == 1, HOT_DZ_BACK, ab_as.back, ab_as.fwd);
}
void ab_dz_strip(void) {
	dz_lines();
	dz_buttons();
	if (DW > 900) {
		update(drect(0, 0, DW, DZ_LAND_HEAD + 2), WF_GL16, 0);
		return;
	}
	update(drect(0, 0, DW, DZ_TOP), WF_GL16, 0);
	double s = dz_lines_y();
	update(drect(0, s, DW, DH - s), WF_GL16, 0);
}
static void dz_draw(void) {
	clear_screen(WHITE);
	if (!ab_pb_open) return;
	double s = dz_side();
	char p[1200] = "";
	if (ab_host && ab_host->doze_art) ab_host->doze_art(&ab_pb, p, sizeof(p));
	if (!p[0] || !exists(p)) snprintf(p, sizeof(p), "%s", ab_pb.cover);
	long dmt = cover_sig(p);
	int maxw = DW > 900 ? px(DW - 2 * MARGIN) : px(s);
	if (strcmp(dz_art_for, ab_pb.id) || dz_art_mt != dmt) {
		gray_free(&dz_art);
		snprintf(dz_art_for, sizeof(dz_art_for), "%s", ab_pb.id);
		dz_art_mt = dmt;
		if (dmt && p[0]) dz_art = image_load(p, maxw, px(s));
	}
	if (DW > 900) {
		dz_lines();
		double ay = DZ_LAND_HEAD, ah = DH - DZ_LAND_HEAD - 10.0;
		if (dz_art.px) {
			double cw = dz_art.w / U, ch = dz_art.h / U;
			double ix = (DW - cw) / 2.0, iy = ay + (ah - ch) / 2.0;
			image_draw(&dz_art, (int)lround(X(ix)), (int)lround(Y(iy)));
			round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 4, 1.5, BLACK);
		} else if (!ab_host) {
			double tw = 800.0, th = tw * 0.62;
			cassette(&ab_pb, (DW - tw) / 2.0, ay + (ah - th) / 2.0, tw, th);
		} else {
			title_card((DW - ah) / 2.0, ay, ah, ah, ab_pb.title, 22, 6);
		}
		return;
	}
	if (dz_art.px) image_draw(&dz_art, (int)lround(X((DW - dz_art.w / U) / 2)), (int)lround(Y(DZ_TOP + (s - dz_art.h / U) / 2)));
	else if (!ab_host) cassette(&ab_pb, MARGIN, DZ_TOP + (s - (DW - 2 * MARGIN) * 0.62) / 2, DW - 2 * MARGIN, (DW - 2 * MARGIN) * 0.62);
	else title_card(MARGIN, DZ_TOP + MARGIN, DW - 2 * MARGIN, s - 2 * MARGIN, ab_pb.title, 22, 6);
	dz_lines();
	dz_buttons();
}
static void dz_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_DZ_PAUSE:
		if (ab_playing == 1) ab_toggle_tap();
		break;
	case HOT_DZ_PLAY:
		if (DW > 900) {
			if (ab_playing != 1) ab_toggle_tap();
		} else ab_toggle_tap();
		break;
	case HOT_DZ_BACK: case HOT_DZ_FWD: ab_skip_tap(e->hot == HOT_DZ_FWD ? ab_as.fwd * 1000.0 : -ab_as.back * 1000.0); break;
	default: return;
	}
	if (!redraw_pending()) ab_dz_strip();
}
static void dz_tick(void) {
	ab_tick_all();
	if (top() != &ab_doze_screen || ab_sess.kindle_sleeping) return;
	if (!redraw_pending() && dz_key() != dz_shown) {
		dz_lines();
		if (DW > 900) update(drect(0, 0, DW, DZ_LAND_HEAD + 2), WF_GL16, 0);
		else {
			double s = dz_lines_y();
			update(drect(0, s, DW, DH - s), WF_GL16, 0);
		}
	}
}
static void dz_enter(void) {
	player_session_doze_enter(&ab_sess, "the sleep screen");
	dz_shown = -1, ab_dz_ended = 0, ab_dz_chapter = ab_pb.file;
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_PLAYING") && ab_pb_open) ab_playing = 1;   /* (previews: as it plays) */
	logm("audiobooks: the sleep screen: %s%s", ab_pb_open ? ab_pb.title : "nothing in the player",
	     ab_pb_open && !ab_host && ab_pb.nf > 1 ? ", to the end of the chapter" : "");
}
static void dz_leave(void) {
	player_session_doze_leave(&ab_sess, ab_as.dark && ab_playing == 1, "the sleep screen over");
	gray_free(&dz_art), dz_art_for[0] = 0;
	ab_powerkey_sync();   /* (paused: the button is powerd's again) */
	logm("audiobooks: the sleep screen: over");
}
Screen ab_doze_screen = {.name = "podcast_sleep", .enter = dz_enter, .leave = dz_leave, .draw = dz_draw, .event = dz_event,
			 .tick = dz_tick, .tick_ms = 500, .no_home = 1};   /* (helper lines, sleep timer, and footer state changes) */

