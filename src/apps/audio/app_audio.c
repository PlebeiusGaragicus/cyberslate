/*
 * app_audio.c — Unified landscape master–detail Audio app (`1024 × 758`).
 *
 * Combines Podcasts (Episodes, Shows, show drill-down, RSS sync & background downloads),
 * local Audio Files (Audiobooks, lectures, downloaded YouTube .m4a files), and saved
 * Bookmarks / 60 s WAV clips in the left library pane, paired with a persistent Now-Playing
 * pane on the right and a stateless spatial transport dock along the bottom edge aligned
 * directly above the physical Left (`<< | Pause`) and Right (`Play | >>`) bezel buttons.
 */
#include "ab_int.h"
#include "cyberslate.h"
#include "settings.h"

/* ---- Layout constants (1024 × 758 landscape) --------------------------------------------------------------------- */
#define AU_SPLIT_X   480.0
#define AU_LPAD      20.0
#define AU_LW        (AU_SPLIT_X - 2 * AU_LPAD)
#define AU_RX        504.0
#define AU_RW        (DW - 24.0 - AU_RX)
#define AU_DOCK_Y    (DH - PLAYER_DOCK_H)

#define AU_TAB_Y     (HEADER_H + 10.0)
#define AU_TAB_H     48.0
#define AU_SUB_Y     (AU_TAB_Y + AU_TAB_H + 8.0)
#define AU_SUB_H     38.0
#define AU_LIST_Y    (AU_SUB_Y + AU_SUB_H + 6.0)
#define AU_PAGER_Y   (AU_DOCK_Y - 52.0)
#define AU_ROW_H     103.0
#define AU_PER       4
#define AU_SHOW_COLS 3
#define AU_SHOW_ROWS 2
#define AU_SHOW_PER  (AU_SHOW_COLS * AU_SHOW_ROWS)

#define AU_PROG_Y    390.0
#define AU_VOL_Y     566.0
#define AU_SLEEP_W   62.0

enum {
	HOT_AU_ADD = 10,
	HOT_AU_TAB0 = 20,          /* 20 Podcasts, 21 Files, 22 Clips */
	HOT_AU_SUB0 = 30,          /* 30 Episodes, 31 Shows */
	HOT_AU_SHBACK = 35,
	HOT_AU_SHMORE = 36,
	HOT_AU_REFRESH = 37,
	HOT_AU_LPREV = 40,
	HOT_AU_LNEXT = 41,

	/* Right Now-Playing controls */
	HOT_AU_LOCK = 50,
	HOT_AU_MARKS,
	HOT_AU_MARKS_NONE,
	HOT_AU_MARK,
	HOT_AU_NOTES,
	HOT_AU_FX,
	HOT_AU_AI,
	HOT_AU_SCRUB,
	HOT_AU_RET,
	HOT_AU_RETPILL,
	HOT_AU_PREVCH,
	HOT_AU_NEXTCH,
	HOT_AU_VOLDOWN,
	HOT_AU_VOLUP,
	HOT_AU_SLOWER,
	HOT_AU_FASTER,
	HOT_AU_SLEEP,

	/* Bottom spatial transport dock */
	HOT_AU_SKIPB = 80,
	HOT_AU_PAUSE = 81,
	HOT_AU_PLAY  = 82,
	HOT_AU_SKIPF = 83,

	/* Row ranges */
	HOT_AU_ROW0 = 1000,
	HOT_AU_DL0  = 2000,
	HOT_AU_ACT0 = 3000,
};

enum { MODE_PODS = 0, MODE_FILES = 1, MODE_CLIPS = 2 };
static int au_mode;          /* 0 Podcasts, 1 Files, 2 Clips */
static int au_pod_sub;       /* 0 Episodes, 1 Shows */
static char au_show_id[17];  /* non-empty when drilled into a show */
static int au_page[4];       /* per-view page: 0 Episodes, 1 Shows/Show-eps, 2 Files, 3 Clips */
static int au_show_ep_page;

static Gray au_cover, au_file_th[AU_PER];
static char au_cover_for[17], au_file_for[AU_PER][17];
static long au_cover_mt;
static int au_scrubbing, au_ret_down, au_touch_owned;
static double au_scrub_ms, au_scrub_kx, au_down_x;
static int au_ch_shown = -1, au_sleep_shown = -99;
static char au_st_shown[200];

void audio_open_show(const char *sid) {
	au_mode = MODE_PODS;
	snprintf(au_show_id, sizeof(au_show_id), "%s", sid ? sid : "");
	au_show_ep_page = 0;
	if (top() == &audio_screen) redraw(RD_FAST);
}

static long cover_sig_of(const char *path) {
	struct stat st;
	if (!path || !path[0] || stat(path, &st) != 0) return 0;
	return ((long)st.st_mtime ^ (long)(st.st_size * 131L)) | 1L;
}
static void free_file_thumbs(void) {
	for (int i = 0; i < AU_PER; i++) gray_free(&au_file_th[i]), au_file_for[i][0] = 0;
}
static PodShow *find_show(const char *sid) {
	Pods *P = podcasts_state();
	if (!sid || !sid[0]) return NULL;
	for (int i = 0; i < P->n; i++)
		if (!strcmp(P->s[i].id, sid)) return &P->s[i];
	return NULL;
}
static void fmt_len_short(double ms, char *o, size_t n) {
	long m = (long)(ms / 60000 + 0.5);
	if (ms <= 0) o[0] = 0;
	else if (m >= 60) snprintf(o, n, m % 60 ? "%ldh %ldm" : "%ldh", m / 60, m % 60);
	else snprintf(o, n, "%ld min", m < 1 ? 1 : m);
}
static void fmt_day_short(long t, char *o, size_t n) {
	if (t <= 0) { o[0] = 0; return; }
	time_t now = time(NULL), tt = (time_t)t;
	struct tm a, b;
	localtime_r(&now, &a), localtime_r(&tt, &b);
	long days = (long)((now - a.tm_hour * 3600 - a.tm_min * 60 - a.tm_sec - tt + 86399) / 86400);
	char mon[8];
	strftime(mon, sizeof(mon), "%b", &b);
	if (days <= 0) snprintf(o, n, "Today");
	else if (days == 1) snprintf(o, n, "Yesterday");
	else if (b.tm_year == a.tm_year) snprintf(o, n, "%s %d", mon, b.tm_mday);
	else snprintf(o, n, "%s %d, %d", mon, b.tm_mday, b.tm_year + 1900);
}

/* ---- Small glyphs for Left Library & Right Now-Playing panes ----------------------------------------------------- */
static void glyph_dl_arrow(double cx, double cy, double r, double t, int g) {
	line(cx, cy - r * 0.48, cx, cy + r * 0.36, t, g);
	line(cx - r * 0.36, cy, cx, cy + r * 0.38, t, g);
	line(cx + r * 0.36, cy, cx, cy + r * 0.38, t, g);
}
static void glyph_dots(double cx, double cy, int g) {
	for (int k = -1; k <= 1; k++) disc(cx + k * 6.5, cy, 2.3, g);
}
static void glyph_back_arrow(double cx, double cy, double s, int g) {
	double r = s * 0.32, top_y = cy - r, x0 = cx - s * 0.1;
	hline(x0, cx + s * 0.12, top_y, 2.8, g);
	arc(cx + s * 0.12, cy, r, 2.8, 270, 450, g);
	hline(cx - s * 0.3, cx + s * 0.12, cy + r, 2.8, g);
	double head[] = {cx - s * 0.48, top_y, x0 + 2, top_y - s * 0.2, x0 + 2, top_y + s * 0.2};
	polygon(head, 3, g);
}
static double draw_ep_mark(const PodShow *s, const PodEp *e, double x, double cy) {
	const AbBook *now = ab_now();
	int active = now && !strcmp(now->id, e->id);
	if (active && ab_playing == 1) { icon_speaking_head(x + 11, cy, 22, BLACK); return 24; }
	if (e->played) { line(x + 2, cy, x + 8, cy + 6, 3.0, GRAY), line(x + 8, cy + 6, x + 19, cy - 6, 3.0, GRAY); return 21; }
	double h = podcasts_ep_heard(e);
	if (h >= 0) {
		double bw = 52, f = h > 1 ? 1 : h;
		round_rect(x, cy - 3.5, bw, 7, 3.5, LIGHT);
		round_rect(x, cy - 3.5, bw * f < 7 ? 7 : bw * f, 7, 3.5, BLACK);
		return bw;
	}
	if (podcasts_ep_new(s, e)) {
		double w = text_w(SEMI, 7.0, "NEW") + 14;
		round_rect(x, cy - 12, w, 24, 12, BLACK);
		text_box(SEMI, 7.0, x, cy - 12, w, 24, CENTRE, WHITE, "NEW");
		return w;
	}
	return 0;
}
static void draw_dl_circle(const PodShow *s, const PodEp *e, double cx, double cy, double r) {
	if (pod_have(s, e)) {
		disc(cx, cy, r, BLACK);
		player_tri(cx - r * 0.28, cy, r * 0.92, 1, WHITE);
		return;
	}
	if (podcasts_ep_is_dl(s, e)) {
		long long got = pod_part(s, e);
		double f = e->size > 0 && got > 0 ? (double)got / (double)e->size : 0;
		ring(cx, cy, r - 1.5, 2.5, LIGHT);
		if (f > 0) arc(cx, cy, r - 2.5, 5, 270, 270 + 360 * (f > 1 ? 1 : f), BLACK);
		glyph_dl_arrow(cx, cy, r, 3.2, BLACK);
		return;
	}
	if (e->added && podcasts_ep_failed(e->id)) {
		ring(cx, cy, r - 1.5, 2.5, BLACK);
		text_box(BOLD, 11, cx - r, cy - r, 2 * r, 2 * r, CENTRE, BLACK, "!");
		return;
	}
	int dim = podcasts_ep_wants_dl(s, e) || e->played;
	ring(cx, cy, r - 1.5, 2.5, dim ? GRAY : BLACK);
	glyph_dl_arrow(cx, cy, r, 3.2, dim ? GRAY : BLACK);
}

/* ---- Left Library Pane ------------------------------------------------------------------------------------------- */
static int cur_page_slot(void) {
	if (au_mode == MODE_PODS) return au_show_id[0] ? -1 : au_pod_sub;
	return au_mode == MODE_FILES ? 2 : 3;
}
static int *cur_page_ptr(void) {
	int s = cur_page_slot();
	return s < 0 ? &au_show_ep_page : &au_page[s];
}
static int cur_total_pages(void) {
	if (au_mode == MODE_PODS) {
		if (au_show_id[0]) {
			PodShow *s = find_show(au_show_id);
			int n = s ? s->nep : 0;
			return n > 0 ? (n + AU_PER - 1) / AU_PER : 1;
		}
		if (au_pod_sub == 0) {
			int n = podcasts_ep_count();
			return n > 0 ? (n + AU_PER - 1) / AU_PER : 1;
		}
		int n = podcasts_shows_build(NULL);
		return n > 0 ? (n + AU_SHOW_PER - 1) / AU_SHOW_PER : 1;
	}
	if (au_mode == MODE_FILES) {
		int n = ab_nbk > 0 ? ab_nbk : 0;
		return n > 0 ? (n + AU_PER - 1) / AU_PER : 1;
	}
	int n = podcasts_bm_reload();
	return n > 0 ? (n + AU_PER - 1) / AU_PER : 1;
}
static void draw_left_pager(int page, int pages) {
	if (pages <= 1) return;
	double y = AU_PAGER_Y, h = 42.0, bw = 118.0;
	if (page > 0) small_button(HOT_AU_LPREV, AU_LPAD, y + 4, bw, h, "\xe2\x80\xb9 Prev", 0);
	char pg[32];
	snprintf(pg, sizeof(pg), "%d / %d", page + 1, pages);
	text_box(SANS, 8.8, AU_LPAD + bw, y + 4, AU_LW - 2 * bw, h, CENTRE, DARK, pg);
	if (page + 1 < pages) small_button(HOT_AU_LNEXT, AU_SPLIT_X - AU_LPAD - bw, y + 4, bw, h, "Next \xe2\x80\xba", 0);
}
static void draw_sub_toggle(double x, double y, double w, double h, int sel) {
	static const char *const L[2] = {"Episodes", "Shows"};
	double w0 = round(w * 0.54), r = h / 2.0;
	double sx[2] = {x, x + w0}, sw[2] = {w0, w - w0};
	round_rect(x, y, w, h, r, WHITE);
	round_rect(sx[sel] + 3, y + 3, sw[sel] - 6, h - 6, r - 3, BLACK);
	round_frame(x, y, w, h, r, 2.0, BLACK);
	for (int i = 0; i < 2; i++) {
		text_box(SEMI, 8.3, sx[i] + 2, y, sw[i] - 4, h, CENTRE, i == sel ? WHITE : BLACK, L[i]);
		hot_shape(HOT_AU_SUB0 + i, sx[i] - 4, y - 6, sw[i] + 8, h + 12,
			  sx[i] + 3, y + 3, sw[i] - 6, h - 6, r - 3);
	}
}
static void draw_pod_status(void) {
	char st[200];
	int is_note = 0;
	podcasts_status_line(st, sizeof(st), &is_note);
	snprintf(au_st_shown, sizeof(au_st_shown), "%s", st);
	double sx = AU_LPAD + 236.0, sw = AU_SPLIT_X - AU_LPAD - sx;
	fill_rect(sx, AU_SUB_Y, sw + 4, AU_SUB_H, WHITE);
	fit_text(st, sizeof(st), SANS, 7.6, sw);
	text_box(SANS, 7.6, sx, AU_SUB_Y, sw, AU_SUB_H, RIGHT, is_note ? BLACK : DARK, st);
	if (strstr(au_st_shown, "Refresh") || strstr(au_st_shown, "Turn on"))
		hot_plain(HOT_AU_REFRESH, sx, AU_SUB_Y - 4, sw + 8, AU_SUB_H + 8);
}
static void draw_ep_row(int idx, PodShow *s, PodEp *e, double y, int with_art, int is_last) {
	double art_s = 68.0, r = 21.0;
	double tx = with_art ? AU_LPAD + art_s + 14.0 : AU_LPAD;
	double c_dl = AU_SPLIT_X - AU_LPAD - 3 * r - 10.0, c_more = AU_SPLIT_X - AU_LPAD - r;
	double tw = (c_dl - r - 10.0) - tx;
	const AbBook *now = ab_now();
	int active = now && !strcmp(now->id, e->id);
	if (active) round_rect(6, y + 6, 5, AU_ROW_H - 14, 2.5, BLACK);
	if (with_art) podcasts_art_draw(s, AU_LPAD, y + (AU_ROW_H - art_s) / 2, art_s);

	int grey = e->played;
	text_wrap(active ? BOLD : SEMI, 8.9, tx, y + 6, tw, 2, line_h(SEMI, 8.9) * 0.94, LEFT, grey ? GRAY : BLACK, e->title);
	char d[40], len[40], meta[120];
	fmt_day_short(e->pub, d, sizeof(d));
	double hd = podcasts_ep_heard(e);
	if (hd >= 0) {
		double l = active && now->ms > 0 ? now->ms : e->ms;
		fmt_len_short(l - (active ? now->at : e->at), len, sizeof(len));
		if (len[0]) strncat(len, " left", sizeof(len) - strlen(len) - 1);
	} else fmt_len_short(e->ms, len, sizeof(len));
	snprintf(meta, sizeof(meta), "%s%s%s", d, d[0] && len[0] ? " \xc2\xb7 " : "", len);

	double sy = y + AU_ROW_H - 29.0;
	double mw = draw_ep_mark(s, e, tx, sy + 12.0), mx = tx + (mw > 0 ? mw + 8.0 : 0);
	fit_text(meta, sizeof(meta), SANS, 8.0, (c_dl - r - 8.0) - mx);
	text_box(SANS, 8.0, mx, sy - 2, (c_dl - r - 8.0) - mx, 26, LEFT, grey ? GRAY : DARK, meta);

	double cy = y + AU_ROW_H / 2.0;
	draw_dl_circle(s, e, c_dl, cy, r);
	ring(c_more, cy, r - 1.5, 2.2, BLACK);
	glyph_dots(c_more, cy, BLACK);
	if (!is_last) hline(tx, AU_SPLIT_X - AU_LPAD, y + AU_ROW_H - 1, 1, LIGHT);

	if (with_art) {
		hot_plain(HOT_AU_ROW0 + idx, 0, y, tx - 6, AU_ROW_H - 2);
		hot(HOT_AU_ROW0 + idx, tx - 6, y, (c_dl - r - 4) - (tx - 6), AU_ROW_H - 2, 10);
	} else {
		hot(HOT_AU_ROW0 + idx, AU_LPAD - 6, y, (c_dl - r - 4) - (AU_LPAD - 6), AU_ROW_H - 2, 10);
	}
	hot_shape(HOT_AU_DL0 + idx, c_dl - r - 6, y, 2 * r + 12, AU_ROW_H - 2, c_dl - r, cy - r, 2 * r, 2 * r, r);
	hot_shape(HOT_AU_ACT0 + idx, c_more - r - 6, y, 2 * r + 14, AU_ROW_H - 2, c_more - r, cy - r, 2 * r, 2 * r, r);
}
static void draw_podcasts_pane(void) {
	Pods *P = podcasts_state();
	if (au_show_id[0]) {
		PodShow *s = find_show(au_show_id);
		if (!s) { au_show_id[0] = 0; }
		else {
			small_button(HOT_AU_SHBACK, AU_LPAD, AU_SUB_Y, 96, AU_SUB_H, "\xe2\x80\xb9 Shows", 0);
			char stitle[160];
			snprintf(stitle, sizeof(stitle), "%s", s->title[0] ? s->title : s->feed);
			fit_text(stitle, sizeof(stitle), SEMI, 9.5, AU_LW - 96 - 56);
			text_box(SEMI, 9.5, AU_LPAD + 106, AU_SUB_Y, AU_LW - 160, AU_SUB_H, LEFT, BLACK, stitle);
			small_button(HOT_AU_SHMORE, AU_SPLIT_X - AU_LPAD - 48, AU_SUB_Y, 48, AU_SUB_H, "\xe2\x80\xa6", 0);

			int pages = cur_total_pages();
			if (au_show_ep_page >= pages) au_show_ep_page = pages - 1;
			if (!s->nep) {
				text_box(SANS, 10, AU_LPAD, AU_LIST_Y + 110, AU_LW, 50, CENTRE, DARK, "Checking feed\xe2\x80\xa6");
				return;
			}
			for (int k = 0, i = au_show_ep_page * AU_PER; k < AU_PER && i < s->nep; k++, i++)
				draw_ep_row(i, s, &s->ep[i], AU_LIST_Y + k * AU_ROW_H, 0, k + 1 == AU_PER || i + 1 == s->nep);
			draw_left_pager(au_show_ep_page, pages);
			return;
		}
	}
	draw_sub_toggle(AU_LPAD, AU_SUB_Y, 228.0, AU_SUB_H, au_pod_sub);
	draw_pod_status();

	if (au_pod_sub == 0) {
		int n = podcasts_ep_count(), pages = cur_total_pages();
		if (au_page[0] >= pages) au_page[0] = pages - 1;
		if (!n) {
			text_box(SEMI, 11.5, AU_LPAD, AU_LIST_Y + 90, AU_LW, 44, CENTRE, BLACK, !P->n ? "No podcasts yet" : "Nothing new");
			text_wrap(SANS, 9.2, AU_LPAD + 16, AU_LIST_Y + 140, AU_LW - 32, 3, 0, CENTRE, DARK,
				  !P->n ? "Tap + in the top bar to search Apple's directory or add a feed."
					: "New episodes appear here automatically. Switch to Shows for back catalogs.");
			return;
		}
		for (int k = 0, i = au_page[0] * AU_PER; k < AU_PER && i < n; k++, i++) {
			PodEp *ep = NULL;
			PodShow *s = podcasts_ep_at(i, &ep);
			if (s && ep) draw_ep_row(i, s, ep, AU_LIST_Y + k * AU_ROW_H, 1, k + 1 == AU_PER || i + 1 == n);
		}
		draw_left_pager(au_page[0], pages);
		return;
	}
	int *ord = NULL, n = podcasts_shows_build(&ord), pages = cur_total_pages();
	if (au_page[1] >= pages) au_page[1] = pages - 1;
	if (!n) {
		text_box(SEMI, 11.5, AU_LPAD, AU_LIST_Y + 90, AU_LW, 44, CENTRE, BLACK, "No shows subscribed");
		text_wrap(SANS, 9.2, AU_LPAD + 16, AU_LIST_Y + 140, AU_LW - 32, 3, 0, CENTRE, DARK,
			  "Tap + in the top bar to find podcasts or import an OPML file.");
		return;
	}
	double cw = AU_LW / AU_SHOW_COLS, rh = 204.0, art_s = 128.0;
	for (int k = 0, i = au_page[1] * AU_SHOW_PER; k < AU_SHOW_PER && i < n; k++, i++) {
		PodShow *s = &P->s[ord[i]];
		double cx = AU_LPAD + (k % AU_SHOW_COLS) * cw, ry = AU_LIST_Y + 4 + (k / AU_SHOW_COLS) * rh;
		double ax = cx + (cw - art_s) / 2;
		podcasts_art_draw(s, ax, ry + 6, art_s);
		int inn = 0;
		for (int j = 0; j < s->nep; j++) inn += s->ep[j].added && !s->ep[j].played;
		if (inn > 0) {
			char b[12];
			snprintf(b, sizeof(b), "%d", inn);
			double bw = text_w(SEMI, 8.2, b) + 18, bh = 30, bx = ax + art_s - bw + 6, by = ry;
			round_rect(bx - 2, by - 2, bw + 4, bh + 4, (bh + 4) / 2, WHITE);
			round_rect(bx, by, bw, bh, bh / 2, BLACK);
			text_box(SEMI, 8.2, bx, by, bw, bh, CENTRE, WHITE, b);
		}
		char ttl[160];
		snprintf(ttl, sizeof(ttl), "%s", s->title[0] ? s->title : "Checking\xe2\x80\xa6");
		fit_text(ttl, sizeof(ttl), SEMI, 8.6, cw - 10);
		text_box(SEMI, 8.6, cx + 5, ry + art_s + 12, cw - 10, 34, CENTRE, BLACK, ttl);
		hot_plain(HOT_AU_ROW0 + i, cx, ry, cw, rh - 6);
	}
	draw_left_pager(au_page[1], pages);
}

static void draw_files_pane(void) {
	char cnt[80];
	if (ab_nbk < 0 || (ab_nbk == 0 && ab_indexing)) snprintf(cnt, sizeof(cnt), "Indexing audio files\xe2\x80\xa6");
	else snprintf(cnt, sizeof(cnt), "%d audio %s%s", ab_nbk, ab_nbk == 1 ? "file" : "files", ab_indexing ? " \xc2\xb7 updating" : "");
	text_box(SANS, 8.8, AU_LPAD, AU_SUB_Y, AU_LW, AU_SUB_H, LEFT, DARK, cnt);

	if (ab_nbk < 0 || (ab_nbk == 0 && ab_indexing)) {
		text_box(SANS, 10.5, AU_LPAD, AU_LIST_Y + 120, AU_LW, 50, CENTRE, DARK, "Scanning audiobooks & audio files\xe2\x80\xa6");
		return;
	}
	if (ab_nbk == 0) {
		text_box(SEMI, 11.5, AU_LPAD, AU_LIST_Y + 90, AU_LW, 44, CENTRE, BLACK, "No audio files yet");
		text_wrap(SANS, 9.2, AU_LPAD + 16, AU_LIST_Y + 140, AU_LW - 32, 4, 0, CENTRE, DARK,
			  "Tap + in the top bar to send audiobooks, lectures, or M4A/MP3 files over Wi-Fi or LocalSend.");
		return;
	}
	int pages = cur_total_pages();
	if (au_page[2] >= pages) au_page[2] = pages - 1;
	int i0 = au_page[2] * AU_PER;
	for (int k = 0; k < AU_PER && i0 + k < ab_nbk; k++) {
		int i = i0 + k;
		AbBook *b = &ab_bk[i];
		if (ab_is_playing_book(b)) b->file = ab_pb.file, b->at = ab_pb.at, b->finished = ab_pb.finished, b->when = ab_pb.when;
		double y = AU_LIST_Y + k * AU_ROW_H, r = 21.0, c_more = AU_SPLIT_X - AU_LPAD - r;
		int active = ab_is_playing_book(b);
		if (active) round_rect(6, y + 6, 5, AU_ROW_H - 14, 2.5, BLACK);

		double art_w = 88.0, tx = AU_LPAD + art_w + 14.0, tw = (c_more - r - 10.0) - tx;
		if (b->cover && b->cover[0] && exists(b->cover)) {
			if (strcmp(au_file_for[k], b->id)) {
				gray_free(&au_file_th[k]);
				snprintf(au_file_for[k], sizeof(au_file_for[k]), "%s", b->id);
				au_file_th[k] = image_load_mono(b->cover, px(68), px(68));
			}
			if (au_file_th[k].px) {
				double cw = au_file_th[k].w / U, ch = au_file_th[k].h / U;
				double ix = AU_LPAD + (art_w - cw) / 2, iy = y + (AU_ROW_H - ch) / 2;
				image_draw(&au_file_th[k], (int)lround(X(ix)), (int)lround(Y(iy)));
				round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
			} else ab_cassette(b, AU_LPAD, y + (AU_ROW_H - art_w * 0.62) / 2, art_w, art_w * 0.62);
		} else {
			ab_cassette(b, AU_LPAD, y + (AU_ROW_H - art_w * 0.62) / 2, art_w, art_w * 0.62);
		}

		text_wrap(active ? BOLD : SEMI, 8.9, tx, y + 6, tw, 2, line_h(SEMI, 8.9) * 0.94, LEFT, b->finished ? GRAY : BLACK, b->title);
		char line2[160], prog[80];
		ab_book_line(b, prog, sizeof(prog));
		if (b->author && b->author[0]) snprintf(line2, sizeof(line2), "%s \xc2\xb7 %s", b->author, prog);
		else snprintf(line2, sizeof(line2), "%s", prog);
		double sy = y + AU_ROW_H - 29.0, mx = tx;
		if (active && ab_playing == 1) { icon_speaking_head(tx + 11, sy + 12, 22, BLACK); mx += 26; }
		fit_text(line2, sizeof(line2), SANS, 8.0, (c_more - r - 8.0) - mx);
		text_box(SANS, 8.0, mx, sy - 2, (c_more - r - 8.0) - mx, 26, LEFT, DARK, line2);

		double cy = y + AU_ROW_H / 2.0;
		ring(c_more, cy, r - 1.5, 2.2, BLACK);
		glyph_dots(c_more, cy, BLACK);
		if (k + 1 < AU_PER && i + 1 < ab_nbk) hline(tx, AU_SPLIT_X - AU_LPAD, y + AU_ROW_H - 1, 1, LIGHT);

		hot_plain(HOT_AU_ROW0 + i, 0, y, tx - 6, AU_ROW_H - 2);
		hot(HOT_AU_ROW0 + i, tx - 6, y, (c_more - r - 4) - (tx - 6), AU_ROW_H - 2, 10);
		hot_shape(HOT_AU_ACT0 + i, c_more - r - 6, y, 2 * r + 14, AU_ROW_H - 2, c_more - r, cy - r, 2 * r, 2 * r, r);
	}
	draw_left_pager(au_page[2], pages);
}

static void draw_clips_pane(void) {
	int n = podcasts_bm_reload();
	char cnt[80];
	snprintf(cnt, sizeof(cnt), "%d saved %s", n, n == 1 ? "bookmark & clip" : "bookmarks & clips");
	text_box(SANS, 8.8, AU_LPAD, AU_SUB_Y, AU_LW, AU_SUB_H, LEFT, DARK, cnt);
	if (!n) {
		text_box(SEMI, 11.5, AU_LPAD, AU_LIST_Y + 90, AU_LW, 44, CENTRE, BLACK, "No bookmarks yet");
		text_wrap(SANS, 9.2, AU_LPAD + 16, AU_LIST_Y + 140, AU_LW - 32, 4, 0, CENTRE, DARK,
			  "Tap + Mark on the Now Playing pane to bookmark your spot and keep a standalone 60-second audio clip.");
		return;
	}
	int pages = cur_total_pages();
	if (au_page[3] >= pages) au_page[3] = pages - 1;
	int i0 = au_page[3] * AU_PER;
	for (int k = 0; k < AU_PER && i0 + k < n; k++) {
		int i = i0 + k, way = 0;
		const char *label = "", *nt = "";
		double ms = 0;
		long when = 0;
		if (!podcasts_bm_info(i, &label, &nt, &ms, &when, &way)) continue;
		double y = AU_LIST_Y + k * AU_ROW_H, r = 21.0, c_del = AU_SPLIT_X - AU_LPAD - r;
		double tw = (c_del - r - 12.0) - AU_LPAD;
		char l1[300], l2[360], clk[24], dt[32];
		fmt_clock(ms, clk, sizeof(clk));
		time_t w = (time_t)when;
		strftime(dt, sizeof(dt), "%b %d", localtime(&w));
		snprintf(l1, sizeof(l1), "%s", label);
		text_wrap(SEMI, 8.9, AU_LPAD, y + 6, tw, 2, line_h(SEMI, 8.9) * 0.94, LEFT, BLACK, l1);
		snprintf(l2, sizeof(l2), "%s \xc2\xb7 %s%s%s%s", clk, dt,
			 way == 1 ? " \xc2\xb7 60s clip" : way == 0 ? " \xc2\xb7 re-download" : way < 0 ? " \xc2\xb7 gone" : "",
			 nt && nt[0] ? " \xc2\xb7 " : "", nt ? nt : "");
		fit_text(l2, sizeof(l2), SANS, 8.0, tw);
		text_box(SANS, 8.0, AU_LPAD, y + AU_ROW_H - 29, tw, 26, LEFT, DARK, l2);

		double cy = y + AU_ROW_H / 2.0;
		ring(c_del, cy, r - 1.5, 2.0, DARK);
		icon_trash(c_del, cy + 1, 22, DARK);
		if (k + 1 < AU_PER && i + 1 < n) hline(AU_LPAD, AU_SPLIT_X - AU_LPAD, y + AU_ROW_H - 1, 1, LIGHT);
		hot(HOT_AU_ROW0 + i, AU_LPAD - 6, y, tw + 10, AU_ROW_H - 2, 10);
		hot_shape(HOT_AU_ACT0 + i, c_del - r - 6, y, 2 * r + 14, AU_ROW_H - 2, c_del - r, cy - r, 2 * r, 2 * r, r);
	}
	draw_left_pager(au_page[3], pages);
}

/* ---- Right Now-Playing Pane -------------------------------------------------------------------------------------- */
static long au_prog_key(void) {
	return ab_pb_open ? (long)(ab_pb.at / 10000) * 1000 + ab_pb.file * 7 + (now_ms() < ab_note_until) + ab_playing * 3 + (ab_ret_file >= 0) * 500 : -1;
}
static int au_sleep_mins(void) {
	return ab_timer.at > 0 ? player_timer_mins_left(&ab_timer) : ab_sleep_eoc >= 0 ? -2 : 0;
}
static void draw_au_sleep_btn(double ry) {
	au_sleep_shown = au_sleep_mins();
	double tx = AU_RX + AU_RW - AU_SLEEP_W, ty = ry - AU_SLEEP_W / 2;
	int on = ab_timer.at > 0 || ab_sleep_eoc >= 0;
	round_rect(tx, ty, AU_SLEEP_W, AU_SLEEP_W, 15, on ? BLACK : WHITE);
	round_frame(tx, ty, AU_SLEEP_W, AU_SLEEP_W, 15, 2.5, BLACK);
	if (on) {
		char m[16];
		if (ab_sleep_eoc >= 0) snprintf(m, sizeof(m), "end");
		else snprintf(m, sizeof(m), "%d", player_timer_mins_left(&ab_timer));
		ab_icon_moon(tx + 21, ty + 22, 22, WHITE);
		text_box(SEMI, 8.5, tx, ty + 28, AU_SLEEP_W, 32, CENTRE, WHITE, m);
	} else {
		ab_icon_moon(tx + AU_SLEEP_W / 2, ty + AU_SLEEP_W / 2, 34, BLACK);
	}
	hot_shape(HOT_AU_SLEEP, tx - 6, ty - 6, AU_SLEEP_W + 12, AU_SLEEP_W + 12, tx, ty, AU_SLEEP_W, AU_SLEEP_W, 15);
}
static void draw_au_progress(void) {
	double x0 = AU_RX + 6, x1 = AU_RX + AU_RW - 6, tw = x1 - x0, y = AU_PROG_Y;
	fill_rect(AU_RX - 8, y - 28, AU_RW + 16, 98, WHITE);
	ab_prog_shown = au_prog_key();
	if (!ab_pb_open) return;
	double len = ab_pb.f[ab_pb.file].ms, at = au_scrubbing ? au_scrub_ms : ab_pb.at, f = len > 0 ? at / len : 0;
	if (f > 1) f = 1;
	if (f < 0) f = 0;
	double kx = x0 + tw * f;
	au_scrub_kx = kx;
	line(x0, y, x1, y, 6, LIGHT);
	line(x0, y, kx, y, 8, BLACK);
	for (int c = 1; c < ab_pb.nch && len > 0; c++) {
		double cx = x0 + tw * (ab_pb.ch[c].ms / len > 1 ? 1 : ab_pb.ch[c].ms / len);
		line(cx, y - 10, cx, y + 10, 2.5, ab_pb.ch[c].ms <= at ? BLACK : GRAY);
	}
	if (ab_ret_file == ab_pb.file && len > 0) {
		double rx = x0 + tw * (ab_ret_ms / len > 1 ? 1 : ab_ret_ms / len);
		disc(rx, y, 14, WHITE);
		ring(rx, y, 11.5, 3.5, BLACK);
	}
	disc(kx, y, au_scrubbing ? 16 : 12, BLACK);
	if (au_scrubbing) disc(kx, y, 9.5, WHITE);

	char a[24], b[32], c[96];
	fmt_clock(at, a, sizeof(a));
	fmt_clock(len > at ? len - at : 0, b + 1, sizeof(b) - 1), b[0] = '-';
	text_box(SANS, 8.8, x0, y + 18, 130, 36, LEFT, au_scrubbing ? BLACK : DARK, a);
	text_box(SANS, 8.8, x1 - 130, y + 18, 130, 36, RIGHT, au_scrubbing ? BLACK : DARK, b);

	int pill = ab_ret_kept && ab_ret_file >= 0 && !au_scrubbing && now_ms() >= ab_note_until;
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
		double ctw = text_w(SEMI, 8.5, c), bw = ctw + 54, bx = mid - bw / 2, by = y + 20, bh = 36;
		round_frame(bx, by, bw, bh, bh / 2, 2.2, BLACK);
		glyph_back_arrow(bx + 20, by + bh / 2, 19, BLACK);
		text_box(SEMI, 8.5, bx + 36, by, ctw + 4, bh, LEFT, BLACK, c);
	} else {
		fit_text(c, sizeof(c), SANS, 8.8, tw - 230);
		text_box(SANS, 8.8, x0 + 115, y + 18, tw - 230, 36, CENTRE, now_ms() < ab_note_until ? BLACK : GRAY, c);
	}
	hot_plain(HOT_AU_SCRUB, x0 - 14, y - 28, tw + 28, 60);
	if (ab_ret_file == ab_pb.file && len > 0 && !au_scrubbing) {
		double rx = x0 + tw * (ab_ret_ms / len > 1 ? 1 : ab_ret_ms / len);
		hot_plain(HOT_AU_RET, rx - 28, y - 28, 56, 60);
	}
	if (pill) {
		double bw = text_w(SEMI, 8.5, c) + 54;
		hot_plain(HOT_AU_RETPILL, mid - bw / 2 - 8, y + 14, bw + 16, 48);
	}
}
void audio_prog_repaint(void) {
	if (!ab_pb_open || au_scrubbing || redraw_pending()) return;
	if (ab_pb.nch > 0 && ab_ch_now() != au_ch_shown) { redraw(RD_FAST); return; }
	if (au_sleep_mins() != au_sleep_shown) {
		draw_au_sleep_btn(AU_VOL_Y);
		update(drect(AU_RX + AU_RW - AU_SLEEP_W - 4, AU_VOL_Y - AU_SLEEP_W / 2 - 4, AU_SLEEP_W + 8, AU_SLEEP_W + 8), WF_GL16, 0);
	}
	if (au_mode == MODE_PODS && !au_show_id[0]) {
		char st[200];
		podcasts_status_line(st, sizeof(st), NULL);
		if (strcmp(st, au_st_shown)) {
			draw_pod_status();
			update(drect(AU_LPAD + 208, AU_SUB_Y, AU_SPLIT_X - (AU_LPAD + 208), AU_SUB_H), WF_GL16, 0);
		}
	}
	if (au_prog_key() == ab_prog_shown) return;
	draw_au_progress();
	update(drect(AU_RX - 8, AU_PROG_Y - 28, AU_RW + 16, 98), WF_GL16, 0);
}

static void draw_tool_pill(int hot_id, double x, double y, double w, double h, const char *label, int dot, int struck) {
	round_frame(x, y, w, h, 14, 2.0, struck ? GRAY : BLACK);
	text_box(SEMI, 8.1, x + 4, y, w - 8, h, CENTRE, struck ? GRAY : BLACK, label);
	if (dot == 1) disc(x + w - 11, y + 11, 4.2, BLACK);
	else if (dot == 2) ring(x + w - 11, y + 11, 4.8, 2.0, BLACK);
	if (struck) line(x + 14, y + h - 10, x + w - 14, y + 10, 2.0, GRAY);
	hot(hot_id, x, y, w, h, 14);
}
static void draw_now_playing_pane(void) {
	if (!ab_pb_open) {
		player_icon_headphones(AU_RX + AU_RW / 2, 290, 80, GRAY);
		text_box(SEMI, 12.5, AU_RX, 350, AU_RW, 44, CENTRE, BLACK, "Nothing loaded yet");
		text_wrap(SANS, 9.5, AU_RX + 36, 400, AU_RW - 72, 3, 0, CENTRE, DARK,
			  "Choose a podcast episode, audio file, or saved clip on the left to play.");
		return;
	}

	/* Top metadata block: monochrome cover or hand-labeled cassette + title/show/chapter */
	double cy0 = HEADER_H + 16.0, cov_s = 148.0, tx, tw;
	long cmt = cover_sig_of(ab_pb.cover);
	if (strcmp(au_cover_for, ab_pb.id) || au_cover_mt != cmt) {
		gray_free(&au_cover);
		snprintf(au_cover_for, sizeof(au_cover_for), "%s", ab_pb.id);
		au_cover_mt = cmt;
		if (cmt && ab_pb.cover[0]) au_cover = image_load_mono(ab_pb.cover, px(cov_s), px(cov_s));
	}
	if (au_cover.px) {
		double cw = au_cover.w / U, ch = au_cover.h / U;
		double ix = AU_RX + (cov_s - cw) / 2, iy = cy0 + (cov_s - ch) / 2;
		image_draw(&au_cover, (int)lround(X(ix)), (int)lround(Y(iy)));
		round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 4, 1.5, BLACK);
		tx = AU_RX + cov_s + 18.0;
	} else if (!ab_host) {
		double cw = 180.0, ch = cw * 0.62;
		ab_cassette(&ab_pb, AU_RX, cy0 + (cov_s - ch) / 2, cw, ch);
		tx = AU_RX + cw + 16.0;
	} else {
		round_rect(AU_RX, cy0, cov_s, cov_s, 10, BLACK);
		player_icon_headphones(AU_RX + cov_s / 2, cy0 + cov_s * 0.48, cov_s * 0.54, WHITE);
		tx = AU_RX + cov_s + 18.0;
	}
	tw = (AU_RX + AU_RW) - tx;

	const char *badge = ab_host ? (ab_pb.id[0] == 'c' ? "SAVED CLIP" : "PODCAST") : "AUDIO FILE";
	double lw = 86.0;
	text_box(SEMI, 7.8, tx, cy0, tw - lw - 8, 30, LEFT, DARK, badge);
	small_button(HOT_AU_LOCK, AU_RX + AU_RW - lw, cy0 - 2, lw, 36, "Lock", 0);

	double ty = text_wrap(BOLD, 11.2, tx, cy0 + 36, tw, 3, 0, LEFT, BLACK, ab_pb.title);
	int c = ab_ch_now();
	au_ch_shown = c;
	char sub[360];
	if (c >= 0) {
		char nm[260], tail[32];
		snprintf(tail, sizeof(tail), " \xc2\xb7 %d/%d", c + 1, ab_pb.nch);
		snprintf(nm, sizeof(nm), "%s", ab_pb.ch[c].name);
		fit_text(nm, sizeof(nm), SEMI, 9.0, tw - text_w(SEMI, 9.0, tail));
		snprintf(sub, sizeof(sub), "%s%s", nm, tail);
	} else if (ab_pb.nf > 1) {
		snprintf(sub, sizeof(sub), "%s%s%d/%d", ab_pb.author[0] ? ab_pb.author : ab_pb.f[ab_pb.file].name,
			 " \xc2\xb7 ", ab_pb.file + 1, ab_pb.nf);
	} else {
		snprintf(sub, sizeof(sub), "%s%s%s", ab_pb.author,
			 (ab_pb.author[0] && ab_pb.f[0].name[0]) ? " \xc2\xb7 " : "", ab_pb.f[0].name);
	}
	fit_text(sub, sizeof(sub), SANS, 9.0, tw);
	double sy = ty + 4 < cy0 + cov_s - 28 ? ty + 4 : cy0 + cov_s - 28;
	text_box(c >= 0 ? SEMI : SANS, 9.0, tx, sy, tw, 30, LEFT, DARK, sub);

	/* Quick tool pills strip */
	double py = HEADER_H + 184.0, ph = 48.0, pgap = 8.0;
	int has_notes = ab_host && ab_host->notes != NULL;
	int has_ai = audiobooks_ai != NULL;
	int npills = 3 + has_notes + has_ai;
	double pw = (AU_RW - (npills - 1) * pgap) / npills, px0 = AU_RX;

	int nm = ab_marks_load();
	int c_none = ab_host && ab_pb.nch <= 0 && nm <= 0;
	draw_tool_pill(c_none ? HOT_AU_MARKS_NONE : HOT_AU_MARKS, px0, py, pw, ph,
		       ab_pb.nch > 0 || !ab_host ? "Chaps" : "Marks", 0, c_none);
	px0 += pw + pgap;
	draw_tool_pill(HOT_AU_MARK, px0, py, pw, ph, "+ Mark", 0, 0);
	px0 += pw + pgap;
	if (has_notes) {
		draw_tool_pill(HOT_AU_NOTES, px0, py, pw, ph, "Notes", 0, 0);
		px0 += pw + pgap;
	}
	draw_tool_pill(HOT_AU_FX, px0, py, pw, ph, "FX", (ab_as.smart || ab_as.boost) ? 1 : 0, 0);
	px0 += pw + pgap;
	if (has_ai) {
		char d[800];
		int pct = 0, st = ab_ai_dir(d, sizeof(d), 0) ? transcript_state(d, &pct, NULL, 0) : TR_NONE;
		draw_tool_pill(HOT_AU_AI, px0, py, pw, ph, "Ask AI", st == TR_DONE ? 1 : st == TR_RUNNING ? 2 : 0, 0);
	}

	/* Scrub bar & optional chapter stepping */
	draw_au_progress();
	if (ab_pb.nch > 1 || ab_pb.nf > 1) {
		double chy = AU_PROG_Y + 66.0, chw = 148.0;
		int has_next = ab_pb.nch > 0 ? (c + 1 < ab_pb.nch) : (ab_pb.file + 1 < ab_pb.nf);
		small_button(HOT_AU_PREVCH, AU_RX, chy, chw, 40, "\xe2\x80\xb9 Prev ch", 0);
		if (has_next) small_button(HOT_AU_NEXTCH, AU_RX + AU_RW - chw, chy, chw, 40, "Next ch \xe2\x80\xba", 0);
	}

	/* Volume · Speed · Sleep timer */
	double sx = AU_RX + AU_RW - AU_SLEEP_W - 12.0 - PLAYER_SPEED_W;
	double vw = sx - 12.0 - AU_RX;
	player_volume_at(AU_RX, AU_VOL_Y, vw, player_vol_now(ab_as.vol), HOT_AU_VOLDOWN, HOT_AU_VOLUP);
	player_speed(sx, AU_VOL_Y, ab_as.rate, HOT_AU_SLOWER, HOT_AU_FASTER);
	draw_au_sleep_btn(AU_VOL_Y);
}

static void au_draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{"+", HOT_AU_ADD}};
	header_n("Audio", hb, 1);

	/* Left library pane */
	static const char *MODES[] = {"Podcasts", "Files", "Clips"};
	segmented_pill(HOT_AU_TAB0, AU_LPAD, AU_TAB_Y, AU_LW, AU_TAB_H, MODES, NULL, 3, au_mode);
	if (au_mode == MODE_PODS) draw_podcasts_pane();
	else if (au_mode == MODE_FILES) draw_files_pane();
	else draw_clips_pane();

	/* Divider & Right Now-Playing pane */
	fill_rect(AU_SPLIT_X, HEADER_H - 2, 1.5, AU_DOCK_Y - HEADER_H + 2, LIGHT);
	draw_now_playing_pane();

	/* Stateless bottom spatial dock aligned with physical Left & Right bezel buttons */
	SpatialDockHots dh = {HOT_AU_SKIPB, HOT_AU_PAUSE, HOT_AU_PLAY, HOT_AU_SKIPF, ab_as.back, ab_as.fwd};
	player_spatial_dock(AU_DOCK_Y, ab_pb_open ? ab_playing : -1, &dh);
}

/* ---- Scrubbing & Events ------------------------------------------------------------------------------------------ */
static int au_scrub_event(const Ev *e) {
	double x0 = AU_RX + 6, x1 = AU_RX + AU_RW - 6;
	if (e->type == EV_DOWN && (e->hot == HOT_AU_SCRUB || e->hot == HOT_AU_RET) && ab_pb_open)
		au_scrubbing = 1, au_ret_down = (e->hot == HOT_AU_RET), au_down_x = e->x;
	if (!au_scrubbing) return 0;
	if (au_ret_down && fabs(e->x - au_down_x) >= 16) au_ret_down = 0;
	if (au_ret_down) {
		if (e->type != EV_UP) return 1;
		au_scrubbing = au_ret_down = 0;
		int f0 = ab_ret_file;
		double m0 = ab_ret_ms;
		ab_back_clear();
		ab_go(f0, m0);
		redraw(RD_FAST);
		return 1;
	}
	double f = (e->x - x0) / (x1 - x0);
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	double len = ab_pb.f[ab_pb.file].ms, ms = f * len;
	double cap = len > 20000 ? len - 15000 : len > 2000 ? len - 1000 : len;
	if (ms > cap) ms = cap;
	if (e->type == EV_DOWN || e->type == EV_MOVE) {
		if (e->type == EV_MOVE && fabs(x0 + (x1 - x0) * f - au_scrub_kx) < 4) return 1;
		au_scrub_ms = ms;
		draw_au_progress();
		update_free(drect(AU_RX - 8, AU_PROG_Y - 28, AU_RW + 16, 98), WF_DU);
		return 1;
	}
	if (e->type == EV_UP) {
		au_scrubbing = 0;
		if (ab_ret_file < 0) ab_ret_file = ab_pb.file, ab_ret_ms = ab_pb.at;
		ab_go(ab_pb.file, ms);
		ab_ret_landed = abook_elapsed(&ab_pb);
		redraw(RD_FAST);
		return 1;
	}
	return 1;
}

static void au_play_file(AbBook *b) {
	if (ab_host != NULL) {
		ab_save_place(1);
		ab_use(NULL);
	}
	if (!ab_is_playing_book(b) || !ab_playing) ab_play_book(b);
	redraw(RD_FAST);
}

static void au_event(const Ev *e) {
	if (e->type == EV_DOWN) au_touch_owned = (e->hot == HOT_AU_SCRUB || e->hot == HOT_AU_RET);
	if (au_scrub_event(e)) return;
	if (au_touch_owned && (e->type == EV_TAP || e->type == EV_SWIPE || e->type == EV_HOLD)) return;

	if (e->type == EV_SWIPE && e->x < AU_SPLIT_X) {
		int *pg = cur_page_ptr(), pages = cur_total_pages();
		if (pages > 1 && (e->dir == 'l' || e->dir == 'u')) { *pg = (*pg + 1) % pages; redraw(RD_FAST); return; }
		if (pages > 1 && (e->dir == 'r' || e->dir == 'd')) { *pg = (*pg - 1 + pages) % pages; redraw(RD_FAST); return; }
		return;
	}
	if (e->type == EV_HOLD && e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_DL0) {
		int idx = e->hot - HOT_AU_ROW0;
		if (au_mode == MODE_PODS) {
			if (au_show_id[0]) {
				PodShow *s = find_show(au_show_id);
				if (s && idx < s->nep) podcasts_actions_open(s, &s->ep[idx]);
			} else if (au_pod_sub == 0) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(idx, &ep);
				if (s && ep) podcasts_actions_open(s, ep);
			} else {
				int *ord = NULL, n = podcasts_shows_build(&ord);
				if (idx < n) podcasts_actions_open(&podcasts_state()->s[ord[idx]], NULL);
			}
			return;
		}
		if (au_mode == MODE_FILES && idx < ab_nbk) {
			snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[idx].id);
			push(&ab_actions_screen);
			return;
		}
	}
	if (e->type != EV_TAP) return;

	switch (e->hot) {
	case HOT_BACK:
		if (au_mode == MODE_PODS && au_show_id[0]) { au_show_id[0] = 0; redraw(RD_FAST); return; }
		pop();
		return;
	case HOT_AU_ADD:
		if (au_mode == MODE_FILES) {
			if (ab_host != NULL) { ab_save_place(1); ab_use(NULL); }
			push((audiobooks_youtube || audiobooks_ownnet || audiobooks_localsend) ? &ab_src_screen : &ab_add_screen);
		} else {
			push(&podcast_search_screen);
		}
		return;
	case HOT_AU_TAB0: case HOT_AU_TAB0 + 1: case HOT_AU_TAB0 + 2:
		au_mode = e->hot - HOT_AU_TAB0;
		if (au_mode == MODE_CLIPS) podcasts_bm_reload();
		redraw(RD_FAST);
		return;
	case HOT_AU_SUB0: case HOT_AU_SUB0 + 1:
		au_pod_sub = e->hot - HOT_AU_SUB0;
		au_show_id[0] = 0;
		redraw(RD_FAST);
		return;
	case HOT_AU_SHBACK:
		au_show_id[0] = 0;
		redraw(RD_FAST);
		return;
	case HOT_AU_SHMORE: {
		PodShow *s = find_show(au_show_id);
		if (s) podcasts_actions_open(s, NULL);
		return;
	}
	case HOT_AU_REFRESH:
		podcasts_refresh_tap();
		redraw(RD_FAST);
		return;
	case HOT_AU_LPREV: case HOT_AU_LNEXT: {
		int *pg = cur_page_ptr(), pages = cur_total_pages();
		int next = *pg + (e->hot == HOT_AU_LNEXT ? 1 : -1);
		if (next >= 0 && next < pages) { *pg = next; free_file_thumbs(); redraw(RD_FAST); }
		return;
	}

	/* Stateless spatial bottom dock */
	case HOT_AU_PAUSE:
		if (ab_pb_open && ab_playing == 1) {
			ab_toggle_tap();
			redraw(RD_FAST);
		}
		return;
	case HOT_AU_PLAY:
		if (ab_pb_open && ab_playing != 1) {
			ab_toggle_tap();
			redraw(RD_FAST);
		}
		return;
	case HOT_AU_SKIPB:
	case HOT_AU_SKIPF:
		if (ab_pb_open) {
			ab_skip_tap(e->hot == HOT_AU_SKIPF ? ab_as.fwd * 1000.0 : -ab_as.back * 1000.0);
			redraw(RD_FAST);
		}
		return;

	/* Right Now-Playing controls */
	case HOT_AU_LOCK:
		if (ab_pb_open) { push(&ab_doze_screen); redraw(RD_FLASH); }
		return;
	case HOT_AU_MARKS:
		if (ab_pb_open) push(&audiobook_contents_screen);
		return;
	case HOT_AU_MARKS_NONE:
		toast("No chapters or bookmarks yet \xe2\x80\x94 tap + Mark to add one");
		return;
	case HOT_AU_MARK:
		if (ab_pb_open) ab_bookmark_add(1);
		return;
	case HOT_AU_NOTES:
		if (ab_host && ab_host->notes) ab_host->notes();
		return;
	case HOT_AU_FX:
		push(&ab_fx_screen);
		return;
	case HOT_AU_AI:
		ab_ai_tap();
		return;
	case HOT_AU_PREVCH: case HOT_AU_NEXTCH:
		ab_chapter(e->hot == HOT_AU_NEXTCH ? 1 : -1);
		redraw(RD_FAST);
		return;
	case HOT_AU_RETPILL:
		if (ab_ret_file >= 0) {
			int f0 = ab_ret_file;
			double m0 = ab_ret_ms;
			ab_back_clear();
			ab_go(f0, m0);
			redraw(RD_FAST);
		}
		return;
	case HOT_AU_VOLDOWN: case HOT_AU_VOLUP:
		if (player_vol_step(&ab_as.vol, e->hot == HOT_AU_VOLUP ? 1 : -1)) {
			ab_save_conf();
			ab_pl_send("gain %.4f", ab_vol_gain());
		}
		if (!redraw_pending()) {
			double sx = AU_RX + AU_RW - AU_SLEEP_W - 12.0 - PLAYER_SPEED_W, vw = sx - 12.0 - AU_RX;
			player_volume_at(AU_RX, AU_VOL_Y, vw, player_vol_now(ab_as.vol), HOT_AU_VOLDOWN, HOT_AU_VOLUP);
			update(drect(AU_RX - 8, AU_VOL_Y - 36, vw + 16, 72), WF_GL16, 0);
		}
		return;
	case HOT_AU_SLOWER: case HOT_AU_FASTER: {
		int r = ab_as.rate + (e->hot == HOT_AU_FASTER ? 1 : -1);
		if (r < 0 || r >= PLAYER_NRATES) return;
		ab_as.rate = r;
		ab_save_conf();
		ab_pl_send("rate %.2f", PLAYER_RATES[ab_as.rate]);
		redraw(RD_FAST);
		return;
	}
	case HOT_AU_SLEEP:
		push(&ab_sleep_screen);
		return;
	default:
		break;
	}

	/* Left library row taps */
	if (au_mode == MODE_PODS) {
		if (au_show_id[0]) {
			PodShow *s = find_show(au_show_id);
			if (!s) return;
			if (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + s->nep) { podcasts_ep_dl_tap(s, &s->ep[e->hot - HOT_AU_DL0], 1); return; }
			if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + s->nep) { podcasts_actions_open(s, &s->ep[e->hot - HOT_AU_ACT0]); return; }
			if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + s->nep) { podcasts_ep_row_tap(s, &s->ep[e->hot - HOT_AU_ROW0], 1); return; }
			return;
		}
		if (au_pod_sub == 0) {
			int n = podcasts_ep_count();
			if (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + n) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(e->hot - HOT_AU_DL0, &ep);
				if (s && ep) podcasts_ep_dl_tap(s, ep, 1);
				return;
			}
			if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + n) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(e->hot - HOT_AU_ACT0, &ep);
				if (s && ep) podcasts_actions_open(s, ep);
				return;
			}
			if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + n) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(e->hot - HOT_AU_ROW0, &ep);
				if (s && ep) podcasts_ep_row_tap(s, ep, 1);
				return;
			}
			return;
		}
		int *ord = NULL, n = podcasts_shows_build(&ord);
		if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + n) {
			audio_open_show(podcasts_state()->s[ord[e->hot - HOT_AU_ROW0]].id);
			return;
		}
		return;
	}
	if (au_mode == MODE_FILES) {
		if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + ab_nbk) {
			snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[e->hot - HOT_AU_ACT0].id);
			push(&ab_actions_screen);
			return;
		}
		if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + ab_nbk) {
			au_play_file(&ab_bk[e->hot - HOT_AU_ROW0]);
			return;
		}
		return;
	}
	if (au_mode == MODE_CLIPS) {
		int n = podcasts_bm_reload();
		if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + n) {
			podcasts_bm_ask_delete(e->hot - HOT_AU_ACT0, e->y);
			return;
		}
		if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + n) {
			podcasts_bm_tap(e->hot - HOT_AU_ROW0, 1);
			return;
		}
	}
}

static void au_cue_initial(void) {
	if (ab_pb_open) return;
	PlayerLast l;
	if (player_last(&l)) {
		if (!strcmp(l.app, "podcasts") && podcasts_resume(l.id, 0) == NULL) return;
		if (!strcmp(l.app, "audiobooks") && audiobooks_resume(l.id, 0) == NULL) return;
	}
	/* Cue newest in-progress item across Podcasts and Files */
	Pods *P = podcasts_state();
	PodShow *ps = NULL;
	PodEp *pe = NULL;
	for (int i = 0; i < P->n; i++)
		for (int k = 0; k < P->s[i].nep; k++) {
			PodEp *e = &P->s[i].ep[k];
			if (e->when > 0 && !e->played && (!pe || e->when > pe->when) && pod_have(&P->s[i], e))
				ps = &P->s[i], pe = e;
		}
	AbBook *fb = NULL;
	for (int i = 0; i < ab_nbk; i++)
		if (ab_bk[i].when > 0 && !ab_bk[i].finished && (!fb || ab_bk[i].when > fb->when))
			fb = &ab_bk[i];
	if (pe && (!fb || pe->when >= fb->when)) {
		podcasts_ep_cue(ps, pe);
	} else if (fb) {
		ab_use(NULL);
		ab_cue(fb);
	} else if (getenv("CYBERSLATE_PREVIEW")) {
		int n = podcasts_ep_count();
		for (int i = 0; i < n; i++) {
			PodEp *ep = NULL;
			PodShow *s = podcasts_ep_at(i, &ep);
			if (s && ep && pod_have(s, ep)) { podcasts_ep_cue(s, ep); return; }
		}
		if (ab_nbk > 0) { ab_use(NULL); ab_cue(&ab_bk[0]); }
	}
}

static void au_enter(void) {
	memset(au_page, 0, sizeof(au_page));
	au_show_id[0] = 0, au_show_ep_page = 0;
	au_mode = MODE_PODS, au_pod_sub = 0;
	if (getenv("CYBERSLATE_AUDIO_TAB")) au_mode = atoi(getenv("CYBERSLATE_AUDIO_TAB"));
	if (getenv("CYBERSLATE_POD_TAB")) {
		int t = atoi(getenv("CYBERSLATE_POD_TAB"));
		if (t == 1) au_mode = MODE_PODS, au_pod_sub = 1;
		else if (t == 2) au_mode = MODE_CLIPS;
	}
	/* Load both Podcasts and Audio Files libraries */
	podcasts_lib_enter(0);
	ab_reload();
	if (ab_nbk < 0 || abook_stale()) ab_index_start();
	if (getenv("CYBERSLATE_PREVIEW")) ui_run_jobs(8000);
	if (!ab_pb_open) ab_use(podcasts_host());
	au_cue_initial();
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_OPEN")) ab_dz_preview_open = 1;
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_PLAYING") && ab_pb_open) ab_playing = 1;
	ab_light_sync();
}
static void au_resume(void) {
	ab_prog_shown = -1;
	free_file_thumbs();
	if (au_mode == MODE_CLIPS) podcasts_bm_reload();
	if (ab_lib_added_flag(-1)) { ab_lib_added_flag(0); ab_index_start(); }
}
static void au_tick(void) {
	ab_tick();
	if (ab_host != podcasts_host()) podcasts_lib_tick();
}
static void au_leave(void) {
	ab_close();
	gray_free(&au_cover), au_cover_for[0] = 0, au_cover_mt = 0;
	free_file_thumbs();
	podcasts_lib_leave();
	if (ab_bk) abook_free(ab_bk, ab_nbk > 0 ? ab_nbk : 0), ab_bk = NULL;
	ab_nbk = -1;
	ab_use(NULL);
}

/* ---- Genie (`✦`) Settings for unified Audio app ------------------------------------------------------------------ */
enum {
	HOT_AUS_BACK0 = SETTING_HOT0,
	HOT_AUS_FWD0  = SETTING_HOT0 + 10,
	HOT_AUS_SMART = SETTING_HOT0 + 20,
	HOT_AUS_BOOST = SETTING_HOT0 + 21,
	HOT_AUS_DIM   = SETTING_HOT0 + 22,
	HOT_AUS_AUTO  = SETTING_HOT0 + 23,
};
double audio_settings(double y) {
	static const char *const L[PLAYER_SKIPS_N] = {"10 s", "15 s", "30 s", "45 s", "60 s"};
	int b = ab_as.back, f = ab_as.fwd, bi = 2, fi = 2;
	if (!ab_pb_open) player_skips("podcasts", &b, &f);
	for (int k = 0; k < PLAYER_SKIPS_N; k++) {
		if (PLAYER_SKIPS[k] == b) bi = k;
		if (PLAYER_SKIPS[k] == f) fi = k;
	}
	y = setting_section(y, "SKIP INTERVALS (<< AND >>)");
	y = setting_choice(y, "Skip back (<<)", L, PLAYER_SKIPS_N, bi, HOT_AUS_BACK0);
	y = setting_choice(y, "Skip forward (>>)", L, PLAYER_SKIPS_N, fi, HOT_AUS_FWD0);
	y = setting_section(y, "AUDIO EFFECTS & DISPLAY");
	y = setting_switch(y, HOT_AUS_SMART, "Smart Speed", "Shortens long pauses without changing pitch", ab_as.smart);
	y = setting_switch(y, HOT_AUS_BOOST, "Voice Boost", "Evens out loudness so quiet voices are clear", ab_as.boost);
	y = setting_switch(y, HOT_AUS_DIM, "Playback dimming", "Fades frontlight down while listening", ab_as.dark);
	y = setting_switch(y, HOT_AUS_AUTO, "Auto sleep screen", "Locks touch onto the sleep screen after idle timeout", awake_listen_doze());
	return y;
}
int audio_settings_tap(const Ev *e) {
	if (e->hot >= HOT_AUS_BACK0 && e->hot < HOT_AUS_BACK0 + PLAYER_SKIPS_N) {
		int s = PLAYER_SKIPS[e->hot - HOT_AUS_BACK0];
		player_set_skip("podcasts", 0, s);
		player_set_skip("audiobooks", 0, s);
		ab_as.back = s;
	} else if (e->hot >= HOT_AUS_FWD0 && e->hot < HOT_AUS_FWD0 + PLAYER_SKIPS_N) {
		int s = PLAYER_SKIPS[e->hot - HOT_AUS_FWD0];
		player_set_skip("podcasts", 1, s);
		player_set_skip("audiobooks", 1, s);
		ab_as.fwd = s;
	} else if (e->hot == HOT_AUS_SMART || e->hot == HOT_AUS_BOOST) {
		int *v = e->hot == HOT_AUS_SMART ? &ab_as.smart : &ab_as.boost;
		*v = !*v;
		ab_save_conf();
		ab_pl_send("%s %d", e->hot == HOT_AUS_SMART ? "smart" : "boost", *v);
	} else if (e->hot == HOT_AUS_DIM) {
		ab_as.dark = !ab_as.dark;
		ab_save_conf();
		ab_light_sync();
	} else if (e->hot == HOT_AUS_AUTO) {
		awake_set_listen_doze(!awake_listen_doze());
	} else {
		return 0;
	}
	redraw(RD_FAST);
	return 1;
}

Screen audio_screen = {
	.name = "audio",
	.enter = au_enter,
	.draw = au_draw,
	.event = au_event,
	.tick = au_tick,
	.resume = au_resume,
	.leave = au_leave,
	.moves = 1,
};
