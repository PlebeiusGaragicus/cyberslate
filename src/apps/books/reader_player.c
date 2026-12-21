/*
 * reader_player.c — Books audiobook-style Listen player, playback sleep screen,
 * Contents/Bookmarks screen, Light & Voice panels, and No-headphones card.
 */
#include "reader_int.h"

/* ---- the player: listening without the page ----------------------------------------------------------------------
 * Books' Listen opens the Reader with this over it (playing); the Reader's listening menu has Audiobook. Shows the
 * cover (or title card), title, author, section, progress and time played/left (estimated at WPS words/s at 1×,
 * rounded to 30 s), transport (⏮, 30 s back, play/pause, 30 s forward landing on sentence starts, ⏭), Contents |
 * Bookmarks, add bookmark, Read page (returns to the page while audio continues), volume, speed, and Voice panel.
 * ‹ goes back where it came from (from Books: back to the shelf, stopping playback). */
#define WPS 2.6   /* Joanna's words a second at 1× (8.1 s for 22 words, tts-bench) */
static Gray pl_cover;
static int pl_from_books;   /* opened by Books' Listen: ‹ goes back to the Library */
static char pl_note[80];
static double pl_note_until;
enum { HOT_PL_READ = 1, HOT_PL_PREVCH, HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_PAUSE, HOT_PL_FWD30, HOT_PL_NEXTCH, HOT_PL_SLOWER, HOT_PL_FASTER,
       HOT_PL_MARK, HOT_PL_MARKS, HOT_PL_EXPR, HOT_PL_LIGHT, HOT_PL_AUTO, HOT_PL_VOLDOWN, HOT_PL_VOLUP, HOT_PL_VOLBAR };
static const RowHots PL_ROW = {HOT_PL_VOLDOWN, HOT_PL_VOLUP, HOT_PL_SLOWER, HOT_PL_FASTER, HOT_PL_EXPR, 0, 0};
#define PL_COVER_Y (HEADER_H + 30)
#define PL_COVER_H (DW > 900 ? 310.0 : 390.0)
#define PL_COVER_W (DW > 900 ? 220.0 : 277.0)
#define PL_INFO_Y (PL_COVER_Y + PL_COVER_H + 24)
#define PL_PROG_X0 (DW > 900 ? 416.0 : MARGIN)
#define PL_PROG_W (DW - MARGIN - PL_PROG_X0)
#define PL_CUR_PROG_Y (DW > 900 ? 344.0 : (PL_INFO_Y + 150))
#define PL_PROG_Y (PL_INFO_Y + 150)
#define PL_CTRL_Y (PL_PROG_Y + 154)   /* the big row's centre (its play disc clear of the progress band's repaint) */
#define PL_ROW2_Y (DW > 900 ? 512.0 : (PL_CTRL_Y + 116))   /* bottom controls row */
static int pl_word(void) {   /* where it is: the sentence being heard, else Listen's place, else the page's top */
	if (rd_cur_a >= 0) return rd_cur_a;
	int w = rd_lp_word();
	return w >= 0 ? w : rd_page_first_word(rd_rpage + 1);
}
static int sec_heard(void) {   /* the section of the sentence being heard (else the page's) */
	LayoutWord w;
	return rd_lw(pl_word(), &w) ? rd_sec_at(rd_rchapter, w.blk) : rd_sec_here();
}
/* the chapter's time played and left, rounded to 30 s so e-ink doesn't refresh on every sentence: the band is redrawn
 * only when one of them changes (pl_key) */
static void pl_times(double *el, double *rem) {
	int nw = layout_nwords(rd_rlay), w = pl_word();
	if (w < 0) w = 0;
	double wps = WPS * PLAYER_RATES[rd_rs.rate];
	*el = 30 * floor(w / wps / 30 + 0.5), *rem = 30 * floor((nw - w) / wps / 30 + 0.5);
}
static long pl_shown = -1;   /* the times last drawn (pl_key) */
static long pl_key(void) {
	double el, rem;
	pl_times(&el, &rem);
	return (long)(el / 30) * 100000L + (long)(rem / 30) * 10 + rd_rchapter % 10;
}
static void pl_draw_progress(void) {
	double x0 = PL_PROG_X0, w = PL_PROG_W, py = PL_CUR_PROG_Y;
	fill_rect(x0 - 8, py - 6, w + 16, 80, WHITE);
	double el, rem;
	pl_times(&el, &rem);
	pl_shown = pl_key();
	progress_bar(x0, py, w, 14, el + rem > 0 ? el / (el + rem) : 0);
	char a[24], b[32], c[64];
	fmt_clock(el * 1000, a, sizeof(a));
	fmt_clock(rem * 1000, b + 1, sizeof(b) - 1), b[0] = '-';
	text_box(SANS, 9, x0, py + 24, 160, 40, LEFT, DARK, a);
	text_box(SANS, 9, x0 + w - 160, py + 24, 160, 40, RIGHT, DARK, b);
	/* centre: percent of the book, or a temporary note ("Bookmarked") or voice error */
	const char *st = now_ms() < pl_note_until ? pl_note : rd_tts_err;
	snprintf(c, sizeof(c), "%d%% of the book", (int)(rd_book_frac() * 100 + 0.5));
	text_box(SANS, 9, x0 + 130, py + 24, w - 260, 40, CENTRE, st[0] ? DARK : GRAY, st[0] ? st : c);
}
/* frontlight control: powerd's flIntensity 0–flMaxIntensity (24 on the Basic). With "Dim while listening"
 * (reader.conf's `light_off`; slow fade to 1 via statusrow.c light_mode), the light dims while the player is open and
 * playing, and restores on pause, stop, while the Light panel is open, or on player_leave (decided by pl_light_sync) */
#define LIGHT_X (DW - MARGIN - 34)
#define LIGHT_Y (HEADER_H / 2)
Screen rd_player_screen;
PlayerSession rd_rz_sess = PLAYER_SESSION_INIT("listen", "the player", &rd_player_screen, &reader_doze_screen, 0, &reader_powerkey);
static void pl_dark_restore(void) { player_light_hold(0, &rd_rz_sess.light_saved, "listen"); }
/* left of the cover: Contents | Bookmarks and Add Bookmark */
#define PL_SIDE_X (MARGIN + 34)
#define PL_SIDE_Y (PL_COVER_Y + 28)
#define PL_SIDE_GAP 100.0
/* right of the cover: open-book "Read Page" button returning to the page while audio keeps playing */
#define PL_BOOK_W 168.0
#define PL_BOOK_H 112.0
#define PL_BOOK_X ((DW + PL_COVER_W) / 4 + (DW - MARGIN) / 2)   /* (its centre: between the cover and the margin) */
#define PL_BOOK_Y (PLAYER_SIDE_TOP + PL_BOOK_H / 2)   /* (the right column's top) */
static void book_edge(double *pt, int k, double x, double y) { pt[2 * k] = x, pt[2 * k + 1] = y; }
static void pl_draw_read_page(void) {
	enum { N = 8 };   /* points along each page's top and bottom */
	double w = PL_BOOK_W, h = PL_BOOK_H, cx = PL_BOOK_X, x0 = cx - w / 2, y0 = PL_BOOK_Y - h / 2 + 4;
	double pg[2 * 4 * (N + 1)], bd[2 * 4 * (N + 1)];
	int k = 0;
	/* the pages: the tops rise from the outer edges and dip into the gutter, the bottoms dip there too */
	for (int side = 0; side < 2; side++)
		for (int i = 0; i <= N; i++) {
			double u = side ? 1.0 - (double)i / N : (double)i / N, d = (u - 0.3) / 0.7;
			book_edge(pg, k++, side ? cx + (1 - u) * w / 2 : x0 + u * w / 2, y0 + 14 * d * d - 2);
		}
	for (int side = 0; side < 2; side++)
		for (int i = 0; i <= N; i++) {
			double u = side ? 1.0 - (double)i / N : (double)i / N;
			book_edge(pg, k++, side ? x0 + u * w / 2 : cx + (1 - u) * w / 2, y0 + h - 14 + 8 * u * u);
		}
	for (int i = 0; i < k; i++) {   /* the boards: the same, a little wider and lower */
		double dx = pg[2 * i] - cx;
		bd[2 * i] = cx + dx * (w / 2 + 7) / (w / 2), bd[2 * i + 1] = pg[2 * i + 1] + 8;
	}
	polygon(bd, k, BLACK);
	polygon(pg, k, WHITE);
	for (int i = 0; i < k; i++) {
		int j = (i + 1) % k;
		line(pg[2 * i], pg[2 * i + 1], pg[2 * j], pg[2 * j + 1], 2.5, BLACK);
	}
	double gt = y0 + 12, gb = y0 + h - 6;   /* the gutter, only at the edges: the words go across it */
	line(cx, gt, cx, gt + 12, 2, BLACK);
	line(cx, gb - 12, cx, gb, 2, BLACK);
	text_box(SEMI, 10.5, x0 + 8, y0 + 18, w - 16, 38, CENTRE, BLACK, "Read");
	text_box(SEMI, 10.5, x0 + 8, y0 + 52, w - 16, 38, CENTRE, BLACK, "Page");
	hot(HOT_PL_READ, x0 - 14, y0 - 14, w + 28, h + 30, 16);
}
static int pl_open;   /* the player is open (perhaps under its panels) */
int reader_dozing(void) { return rd_rz_sess.dozing; }   /* (apps.h) */
static void rz_pk_sync(void) {   /* the power button: ours while the player is open and the voice reads, or the sleep screen is up */
	/* (given back at once, not after the session's 2 s: the player has no tick while it is paused to give it back
	 * later, and the key would stay ours until the voice read again) */
	player_session_pk_sync(&rd_rz_sess, (pl_open && rd_listening == 1) || rd_rz_sess.dozing, 1);
}
void rd_pl_light_sync(void) {
	rz_pk_sync();
	player_session_light_sync(&rd_rz_sess, rd_rs.dark && pl_open && rd_listening == 1 && top() != &rd_light_screen);
}
/* Idle sleep is handled globally by awake.c (offline saving calls keep_awake). Called before system sleep: */
void reader_sleep_prep(void) {   /* (apps.h) close the sleep screen so wake returns to the player, and release the power key */
	player_session_sleep_prep(&rd_rz_sess, pl_open, 1);
}
void rd_listen_bg_tick(void) { rd_tts_poll(); rd_ofl_tick(); }
static void player_draw_landscape(void) {
	double dim_x = player_dim_button(rd_rs.dark, HOT_PL_LIGHT);
	double auto_x = player_auto_button(HOT_PL_AUTO, dim_x);
	player_header_title(rd_rtitle[0] ? rd_rtitle : "Listening", auto_x);

	/* Left column: color book cover + Contents / Bookmark+ / Read page pill */
	double lx = MARGIN + 48.0, ly = HEADER_H + 22.0;
	if (pl_cover.px) {
		double cw = pl_cover.w / U, ch = pl_cover.h / U;
		double x = lx + (PL_COVER_W - cw) / 2, y = ly + (PL_COVER_H - ch) / 2;
		image_draw(&pl_cover, (int)lround(X(x)), (int)lround(Y(y)));
		round_frame(x - 1, y - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else {
		round_rect(lx, ly, PL_COVER_W, PL_COVER_H, 10, WHITE);
		round_frame(lx, ly, PL_COVER_W, PL_COVER_H, 10, 3, BLACK);
		text_wrap(SEMI, 13, lx + 18, ly + 36, PL_COVER_W - 36, 6, 0, CENTRE, BLACK, rd_rtitle);
	}
	double iy = ly + PL_COVER_H + 46.0;
	player_contents_icon(MARGIN + 40, iy, HOT_PL_MARKS);
	player_bookmark_icon(MARGIN + 124, iy, HOT_PL_MARK);
	small_button(HOT_PL_READ, MARGIN + 178, iy - 24, 174, 48, "Read page", 0);

	/* Right column: title, author, section + section step, progress, volume/speed/voice */
	double rx = PL_PROG_X0, rw = PL_PROG_W;
	text_wrap(BOLD, 14, rx, HEADER_H + 26, rw, 2, 0, LEFT, BLACK, rd_rtitle);
	if (reader_author[0]) text_box(SANS, 10.2, rx, HEADER_H + 116, rw, 36, LEFT, DARK, reader_author);
	int s = sec_heard();
	const char *ct = s >= 0 ? rd_toc[s].title : "";
	char cb[96];
	if (!ct[0]) snprintf(cb, sizeof(cb), "Section %d of %d", rd_rchapter + 1, rd_nchapters), ct = cb;
	text_box(SEMI, 10.2, rx, HEADER_H + 156, rw, 38, LEFT, BLACK, ct);
	small_button(HOT_PL_PREVCH, rx, HEADER_H + 202, 148, 42, "\xe2\x80\xb9 Section", 0);
	small_button(HOT_PL_NEXTCH, rx + 162, HEADER_H + 202, 148, 42, "Section \xe2\x80\xba", 0);

	pl_draw_progress();

	double ry = PL_ROW2_Y, sx = DW - MARGIN - 72.0 - PLAYER_ROW_GAP - PLAYER_SPEED_W;
	double vw = sx - PLAYER_ROW_GAP - rx;
	player_volume_at(rx, ry, vw, player_vol_now(rd_rs.vol), HOT_PL_VOLDOWN, HOT_PL_VOLUP);
	player_speed(sx, ry, rd_rs.rate, HOT_PL_SLOWER, HOT_PL_FASTER);
	rd_voice_icon_button(HOT_PL_EXPR, DW - MARGIN - 72.0, ry - 36.0, 72.0);

	SpatialDockHots dh = {HOT_PL_BACK30, HOT_PL_PAUSE, HOT_PL_PLAY, HOT_PL_FWD30, 30, 30};
	player_spatial_dock(DH - PLAYER_DOCK_H, rd_listening ? rd_listening : 2, &dh);
}
static void player_draw(void) {
	clear_screen(WHITE);
	rd_play_drawn = rd_listening;
	header("", NULL, 0);   /* title is drawn below beside the header controls; header() draws back and status indicators */
	if (DW > 900) { player_draw_landscape(); return; }
	double dim_x = player_dim_button(rd_rs.dark, HOT_PL_LIGHT);   /* (Playback Dimming, in the header) */
	double auto_x = player_auto_button(HOT_PL_AUTO, dim_x);    /* (Auto Sleep beside it: player_ui.h) */
	player_header_title(rd_rtitle[0] ? rd_rtitle : "Listening", auto_x);
	/* the cover */
	if (pl_cover.px) {
		double cw = pl_cover.w / U, ch = pl_cover.h / U, x = (DW - cw) / 2, y = PL_COVER_Y + (PL_COVER_H - ch) / 2;
		image_draw(&pl_cover, (int)lround(X(x)), (int)lround(Y(y)));
		round_frame(x - 1, y - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else {
		double x = (DW - PL_COVER_W) / 2;
		round_rect(x, PL_COVER_Y, PL_COVER_W, PL_COVER_H, 10, WHITE);
		round_frame(x, PL_COVER_Y, PL_COVER_W, PL_COVER_H, 10, 3, BLACK);
		text_wrap(SEMI, 14, x + 20, PL_COVER_Y + 40, PL_COVER_W - 40, 7, 0, CENTRE, BLACK, rd_rtitle);
	}
	pl_draw_read_page();
	/* the title, the author, the chapter */
	text_box(BOLD, 14, MARGIN, PL_INFO_Y, DW - 2 * MARGIN, 52, CENTRE, BLACK, rd_rtitle);
	if (reader_author[0]) text_box(SANS, 10.5, MARGIN, PL_INFO_Y + 50, DW - 2 * MARGIN, 40, CENTRE, DARK, reader_author);
	int s = sec_heard();
	const char *ct = s >= 0 ? rd_toc[s].title : "";
	char cb[96];
	if (!ct[0]) snprintf(cb, sizeof(cb), "Section %d of %d", rd_rchapter + 1, rd_nchapters), ct = cb;
	text_box(SEMI, 10.5, MARGIN, PL_INFO_Y + 92, DW - 2 * MARGIN, 44, CENTRE, BLACK, ct);
	pl_draw_progress();
	/* ⏮ 30 ⏯ 30 ⏭ */
	static const PlayerHots TH = {HOT_PL_PREVCH, HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_FWD30, HOT_PL_NEXTCH, 30, 30};
	player_transport(PL_CTRL_Y, rd_listening, BLACK, &TH);
	if (rd_listening == 1 && reader_powerkey) player_power_tab("LOCK");   /* power button opens the sleep screen while playing */
	/* Bookmark and Contents | Bookmarks: left of the cover (the light is on its right) */
	player_contents_icon(PL_SIDE_X, PL_SIDE_Y, HOT_PL_MARKS);
	player_bookmark_icon(PL_SIDE_X, PL_SIDE_Y + PL_SIDE_GAP, HOT_PL_MARK);   /* a ribbon with a + in it: add a bookmark */
	/* the bottom row: the volume, the speed, the Voice panel */
	rd_bottom_row(PL_ROW2_Y, &PL_ROW);
}
/* 30 s back or on, at the speed: that many words, to a sentence's start */
static int sentence_start_from(int w, int dir) {
	LayoutWord x, p;
	int nw = layout_nwords(rd_rlay);
	if (w < 0) w = 0;
	if (w >= nw) w = nw - 1;
	if (dir < 0) {
		while (w > 0 && rd_lw(w - 1, &p) && rd_lw(w, &x) && p.blk == x.blk && !rd_ends_sentence(p.s, x.s)) w--;
	} else {
		while (w < nw - 1 && rd_lw(w - 1, &p) && rd_lw(w, &x) && p.blk == x.blk && !rd_ends_sentence(p.s, x.s)) w++;
	}
	return w;
}
static void pl_go(int w) {   /* listen from word W (starting the voice if it was stopped) */
	if (w < 0) return;
	if (rd_listening) { rd_listen_restart(w); return; }
	rd_lp_set(w), rd_lp_view = rd_rpage + 1;
	LayoutWord x;
	if (rd_lw(w, &x)) rd_set_page(x.page - 1);
	rd_lp_view = rd_rpage + 1;
	rd_listen_start();
}
static void pl_note_set(const char *s) {
	snprintf(pl_note, sizeof(pl_note), "%s", s);
	pl_note_until = now_ms() + 3000;
}
/* bookmarks: CYBERSLATE_HOME/books/SHA.marks, a line each: CH \t BLK \t WI \t WHEN \t SNIPPET \t NOTE */
static void marks_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.marks", cs_home, rd_rsha); }
static const char *rz_section(char *b, size_t n);
static int lm_ch, lm_blk, lm_wi;   /* the bookmark just made: the card's trash takes it back */
static void mark_undo(void) {
	char p[1400], pre[48];
	marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%d\t%d\t", lm_ch, lm_blk, lm_wi);
	logm("listen: bookmark taken back: %s", player_marks_drop(p, pre) ? "done" : "not found");
	pl_note_set("Bookmark deleted");
}
static void mark_note(const char *text) {   /* (the card's note: on the bookmark just made) */
	char p[1400], pre[48];
	marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%d\t%d\t", lm_ch, lm_blk, lm_wi);
	if (!player_marks_field(p, pre, 5, text)) logm("listen: a note with no bookmark to go on");
}
static void bookmark_add(int ask) {   /* ASK: the player's + (a card: a note?), not the sleep screen's */
	int w = pl_word();
	if (w < 0 || !rd_rsha[0]) return;
	int keep_ch = rd_lp_ch, keep_b = rd_lp_blk, keep_w = rd_lp_wi;
	rd_lp_set(w);
	char snip[90] = "", p[1400];
	LayoutWord x;
	for (int i = w; rd_lw(i, &x) && strlen(snip) < 60; i++) {
		if (!rd_said(&x)) continue;
		if (snip[0] && x.gap) strncat(snip, " ", sizeof(snip) - strlen(snip) - 1);
		strncat(snip, x.s, sizeof(snip) - strlen(snip) - 1);
	}
	for (char *c = snip; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
	rd_books_dir();
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%d\t%d\t%d\t%ld\t%s\n", rd_lp_ch, rd_lp_blk, rd_lp_wi, (long)time(NULL), snip), fclose(f);
	logm("listen: bookmark at chapter %d block %d", rd_lp_ch + 1, rd_lp_blk);
	int m_ch = rd_lp_ch, m_blk = rd_lp_blk, m_wi = rd_lp_wi;
	lm_ch = m_ch, lm_blk = m_blk, lm_wi = m_wi;
	rd_lp_ch = keep_ch, rd_lp_blk = keep_b, rd_lp_wi = keep_w;
	if (rd_cur_a >= 0) rd_lp_set(rd_cur_a);
	pl_note_set("Bookmarked");
	if (rd_rz_sess.dozing) player_doze_note("Bookmarked");
	else if (ask) {   /* (the card: "Bookmarked at" the section) */
		char sec[300];
		rz_section(sec, sizeof(sec));
		player_mark_card(sec, reader_listen_state, reader_listen_toggle, mark_undo, mark_note);
	}
}
int reader_bookmark_now(int dry) {   /* (apps.h) Listen's place now (the power button's screenshot): 1 there is one */
	if (!rd_rdir[0] || rd_tts_h.rfd < 0 || !rd_rsha[0] || pl_word() < 0) return 0;
	if (!dry) bookmark_add(0);
	return 1;
}
/* ⏯ and the skips tapped on screen (player and sleep screen): play a short feedback click via cyberslate-tts (not on
 * headphone button presses) */
static int sentence_start_from(int w, int dir);
static void pl_go(int w);
static void pl_toggle_tap(void) {
	int was = rd_listening == 1;
	if (!rd_listening) rd_listen_start();
	else rd_listen_pause(rd_listening == 1);
	if (rd_listening) rd_tts_send("click %s", was ? "pause" : "play");
}
static void pl_skip_tap(int d, int secs) {   /* D: 1 on, -1 back; SECS of the voice at this speed (by words) */
	int nw = layout_nwords(rd_rlay), n = (int)(secs * WPS * PLAYER_RATES[rd_rs.rate]), w = pl_word() + d * n;
	if (w < 0) w = 0;
	if (w >= nw) {
		if (rd_rchapter + 1 < rd_nchapters) { rd_open_chapter(rd_rchapter + 1, 0, -1); if (!rd_listening) rd_listen_start(); rd_save_state(); }
	} else pl_go(sentence_start_from(w, d < 0 ? -1 : 1));
	if (rd_listening) rd_tts_send("click %s", d > 0 ? "fwd" : "back");
}
static void player_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (DW > 900 && (e->hot == HOT_PL_VOLDOWN || e->hot == HOT_PL_VOLUP)) {
		int v = rd_rs.vol;
		if (player_vol_step(&v, e->hot == HOT_PL_VOLUP ? 1 : -1)) rd_vol_set(v);
		if (!redraw_pending()) {
			double sx = DW - MARGIN - 72.0 - PLAYER_ROW_GAP - PLAYER_SPEED_W, vw = sx - PLAYER_ROW_GAP - PL_PROG_X0;
			player_volume_at(PL_PROG_X0, PL_ROW2_Y, vw, player_vol_now(rd_rs.vol), HOT_PL_VOLDOWN, HOT_PL_VOLUP);
			update(drect(PL_PROG_X0 - 8, PL_ROW2_Y - 36, vw + 16, 72), WF_GL16, 0);
		}
		return;
	}
	if (DW <= 900 && rd_volume_tap(e, PL_ROW2_Y, &PL_ROW)) return;
	int nw = layout_nwords(rd_rlay);
	switch (e->hot) {
	case HOT_BACK:
		if (pl_from_books) { pl_from_books = 0; pop(); pop(); }   /* (to the Library: leaving the Reader stops it) */
		else pop();
		return;
	case HOT_PL_READ: pl_from_books = 0; pop(); return;   /* (the page being read; the voice goes on) */
	case HOT_PL_PAUSE:
		if (rd_listening == 1) { rd_listen_pause(1); rd_tts_send("click pause"); }
		break;
	case HOT_PL_PLAY:
		if (DW > 900) {
			if (!rd_listening) rd_listen_start();
			else if (rd_listening != 1) { rd_listen_pause(0); rd_tts_send("click play"); }
		} else pl_toggle_tap();
		break;
	case HOT_PL_BACK30: case HOT_PL_FWD30: pl_skip_tap(e->hot == HOT_PL_FWD30 ? 1 : -1, 30); break;
	case HOT_PL_PREVCH: case HOT_PL_NEXTCH: {   /* step by TOC sections when present, else by chapters */
		int fwd = e->hot == HOT_PL_NEXTCH, secs = rd_has_sections(), s = !secs ? -1 : fwd ? rd_sec_next() : rd_sec_prev();
		if (s >= 0) rd_go_section(s);
		else {   /* (no sections: this chapter's start, or the one before if near it; the next) */
			int ch = fwd ? rd_rchapter + 1 : !secs && pl_word() <= nw / 20 && rd_rchapter > 0 ? rd_rchapter - 1 : rd_rchapter;
			if ((fwd && secs) || ch >= rd_nchapters) break;
			rd_open_at(ch, 0);
			rd_save_state();
			if (rd_listening) rd_listen_from_page();
		}
		if (!rd_listening) rd_listen_start();
		break;
	}
	case HOT_PL_SLOWER: rd_listen_rate(-1); break;
	case HOT_PL_FASTER: rd_listen_rate(1); break;
	case HOT_PL_EXPR: push(&rd_voice_screen); return;
	case HOT_PL_MARK: bookmark_add(1); break;
	case HOT_PL_MARKS: push(&rd_marks_screen); return;
	case HOT_PL_AUTO: player_auto_tap(); return;   /* Auto Sleep, on or off */
	case HOT_PL_LIGHT:   /* Dim while listening, on or off */
		rd_rs.dark = !rd_rs.dark, rd_save_settings();
		logm("listen: dim while listening %s", rd_rs.dark ? "on" : "off");
		rd_pl_light_sync();
		redraw(RD_FAST);
		return;
	default: return;
	}
	redraw(RD_FAST);
}
static void player_tick(void) {
	rd_player_screen.tick_ms = rd_listen_tick_ms();
	rd_tts_poll();
	rd_out_card_check();
	if (top() != &rd_player_screen) return;
	if (rd_play_stale()) { logm("listen: the button showed %d, now %d", rd_play_drawn, rd_listening); redraw(RD_FAST); return; }
	if (rd_player_dirty && !redraw_pending()) {   /* (a new sentence: the progress, a small GL16, if its 30 s moved) */
		rd_player_dirty = 0;
		if (pl_key() != pl_shown) {
			pl_draw_progress();
			update(drect(PL_PROG_X0 - 8, PL_CUR_PROG_Y - 6, PL_PROG_W + 16, 80), WF_GL16, 0);
		}
	}
	static int was_note;
	int note = now_ms() < pl_note_until;
	if (note != was_note && !redraw_pending()) {
		was_note = note;
		pl_draw_progress();
		update(drect(PL_PROG_X0 - 8, PL_CUR_PROG_Y - 6, PL_PROG_W + 16, 80), WF_GL16, 0);
	}
}
static void player_enter(void) {
	pl_from_books = rd_pl_from_books_next, rd_pl_from_books_next = 0;
	pl_open = 1;
	rd_pl_light_sync();
	if (reader_cover[0]) pl_cover = image_load(reader_cover, px(PL_COVER_W), px(PL_COVER_H));
	rd_player_screen.tick_ms = 200;
	if (!rd_listening) rd_listen_start();
}
static void player_leave(void) { gray_free(&pl_cover); pl_open = 0; pl_dark_restore(); player_session_pk_sync(&rd_rz_sess, 0, 1); }
static void player_resume(void) { rd_player_dirty = 0; }   /* (back from Bookmarks or Light) */
Screen rd_player_screen = {.name = "player", .enter = player_enter, .draw = player_draw, .event = player_event,
			       .tick = player_tick, .leave = player_leave, .resume = player_resume};

/* ---- Listen's sleep screen ---------------------------------------------------------------------------------------
 * Shared layout with Podcasts and Audiobooks (player_ui.c): while playing, we intercept the power button
 * (reader_powerkey) to open this screen (three small transport buttons, full-width cover, section title, WAKE).
 * Pressing power here returns to the player; when paused, the power button belongs to powerd and sleeps the Kindle.
 * The frontlight turns off here and restores (or dims if "Dim while listening" is enabled) on leaving. */
enum { HOT_RZ_BACK = 1, HOT_RZ_PLAY, HOT_RZ_FWD, HOT_RZ_PAUSE };
static Gray rz_art;
static int rz_shown = -1;
Screen reader_doze_screen;
static const char *rz_section(char *b, size_t n) {
	int s = sec_heard();
	if (s >= 0 && rd_toc[s].title[0]) snprintf(b, n, "%s", rd_toc[s].title);
	else snprintf(b, n, "Section %d of %d", rd_rchapter + 1, rd_nchapters);
	return b;
}
static void rz_draw(void) {
	clear_screen(WHITE);
	char sec[300];
	rz_section(sec, sizeof(sec));
	if (DW > 900) {
		double head_h = 92.0, ah = DH - head_h - 10.0, tw = DW - 2 * MARGIN;
		char t1[320], t2[320];
		snprintf(t1, sizeof(t1), "%s%s", rd_rtitle, rd_listening == 1 ? "" : "  \xc2\xb7  Paused");
		snprintf(t2, sizeof(t2), "%s", player_doze_noting() ? "Bookmarked" : sec);
		fit_text(t1, sizeof(t1), SANS, 9.6, tw);
		fit_text(t2, sizeof(t2), BOLD, 12.6, tw);
		text_box(SANS, 9.6, MARGIN, 8, tw, 30, CENTRE, DARK, t1);
		text_box(BOLD, 12.6, MARGIN, 38, tw, 44, CENTRE, BLACK, t2);

		if (!rz_art.px && reader_cover[0]) rz_art = image_load(reader_cover, px(tw), px(ah));
		if (rz_art.px) {
			double cw = rz_art.w / U, ch = rz_art.h / U;
			double ix = (DW - cw) / 2.0, iy = head_h + (ah - ch) / 2.0;
			image_draw(&rz_art, (int)lround(X(ix)), (int)lround(Y(iy)));
			round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
		} else {
			double bw = 440.0, bh = 580.0, bx = (DW - bw) / 2.0, by = head_h + (ah - bh) / 2.0;
			round_frame(bx, by, bw, bh, 12, 3, BLACK);
			text_wrap(SEMI, 18, bx + 28, by + 120, bw - 56, 5, 0, CENTRE, BLACK, rd_rtitle);
		}
		rz_shown = rd_listening * 32 + player_doze_noting();
		return;
	}
	double side = player_doze_side();
	if (!rz_art.px && reader_cover[0]) rz_art = image_load(reader_cover, px(DW), px(side));
	if (rz_art.px) image_draw(&rz_art, (int)lround(X((DW - rz_art.w / U) / 2)), (int)lround(Y(PLAYER_DZ_TOP + (side - rz_art.h / U) / 2)));
	else text_wrap(SEMI, 18, MARGIN + 30, PLAYER_DZ_TOP + side / 3, DW - 2 * MARGIN - 60, 5, 0, CENTRE, BLACK, rd_rtitle);
	player_doze_lines(rd_rtitle, sec);
	player_doze_buttons(rd_listening == 1, HOT_RZ_BACK, PLAYER_DZ_SKIP_MS / 1000, PLAYER_DZ_SKIP_MS / 1000);
	rz_shown = rd_listening * 32 + player_doze_noting();
}
static void rz_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_RZ_PAUSE) {
		if (rd_listening == 1) { rd_listen_pause(1); rd_tts_send("click pause"); }
	} else if (e->hot == HOT_RZ_PLAY) {
		if (DW > 900) {
			if (!rd_listening) rd_listen_start();
			else if (rd_listening != 1) { rd_listen_pause(0); rd_tts_send("click play"); }
		} else pl_toggle_tap();
	} else if (e->hot == HOT_RZ_BACK || e->hot == HOT_RZ_FWD) {
		pl_skip_tap(e->hot == HOT_RZ_FWD ? 1 : -1, PLAYER_DZ_SKIP_MS / 1000);
	} else return;
	redraw(RD_FAST);
}
static void rz_tick(void) {   /* (the headphones' buttons: ⏯ as it is now; the voice stopped: back to the player) */
	rd_listen_bg_tick();
	if (!rd_listening) { pop(); return; }
	if (rz_shown != rd_listening * 32 + player_doze_noting() && !redraw_pending()) redraw(RD_FAST);
}
static void rz_enter(void) {
	player_session_doze_enter(&rd_rz_sess, "listen's sleep screen");
	rz_pk_sync();
	logm("listen: the sleep screen");
}
static void rz_leave(void) {
	player_session_doze_leave(&rd_rz_sess, rd_rs.dark && pl_open && rd_listening == 1, "listen's sleep screen over");
	gray_free(&rz_art);
	rz_pk_sync();
	logm("listen: the sleep screen: over");
}
Screen reader_doze_screen = {.name = "listen_sleep", .enter = rz_enter, .leave = rz_leave, .draw = rz_draw, .event = rz_event,
			     .tick = rz_tick, .tick_ms = 500, .no_home = 1};
/* main.c's `powerkey` line while it's ours (reader_powerkey): the sleep screen from the player while the voice reads;
 * back from it, always; paused (a press just after the pause): the Kindle sleeps */
void (*reader_powerkey)(int on);
void reader_power_key(void) {
	player_session_power_key(&rd_rz_sess, rd_listening == 1, pl_open, "power button, not reading");
}

/* ---- Contents | Bookmarks ----------------------------------------------------------------------------------------
 * Two tabs: Contents lists the book's sections (current marked; tap plays from its heading); Bookmarks lists saved
 * bookmarks newest first (tap plays from there, × arms delete). */
#define MK_ROW 96.0
#define MK_MAX 200
static struct { int ch, blk, wi; long when; char snip[96], note[300]; } mk[MK_MAX];
static int nmk, mk_page;
static void marks_load(void) {
	char p[1400], line[900], *fl[6];
	nmk = 0;
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	while (f && nmk < MK_MAX && fgets(line, sizeof(line), f)) {
		int n = player_mark_fields(line, fl, 6);
		if (n < 4) continue;
		mk[nmk].ch = atoi(fl[0]), mk[nmk].blk = atoi(fl[1]), mk[nmk].wi = atoi(fl[2]), mk[nmk].when = atol(fl[3]);
		snprintf(mk[nmk].snip, sizeof(mk[0].snip), "%s", n > 4 ? fl[4] : "");
		snprintf(mk[nmk].note, sizeof(mk[0].note), "%s", n > 5 ? fl[5] : "");
		nmk++;
	}
	if (f) fclose(f);
}
static void marks_save(void) {
	char p[1400];
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "w");
	for (int i = 0; f && i < nmk; i++)
		fprintf(f, "%d\t%d\t%d\t%ld\t%s\t%s\n", mk[i].ch, mk[i].blk, mk[i].wi, mk[i].when, mk[i].snip, mk[i].note);
	if (f) fclose(f);
}
#define MK_TOP (LIST_Y + 84)   /* (below the tabs) */
#define MK_PER ((int)((PAGER_Y - MK_TOP) / MK_ROW))
#define CT_ROW 62.0
#define CT_PER ((int)((PAGER_Y - MK_TOP) / CT_ROW))
static int mk_tab;   /* 0 Contents, 1 Bookmarks */
enum { HOT_MK_TAB0 = 900, HOT_CT0 = 1000 };
static void contents_draw(void) {
	if (!rd_ntoc) { text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "This book has no table of contents."); return; }
	int pages = (rd_ntoc + CT_PER - 1) / CT_PER, cur = sec_heard();
	if (mk_page >= pages) mk_page = pages - 1;
	for (int k = 0; k < CT_PER; k++) {
		int i = mk_page * CT_PER + k;
		if (i >= rd_ntoc) break;
		TocE *t = &rd_toc[i];
		double y = MK_TOP + k * CT_ROW, ind = (t->level > 3 ? 3 : t->level) * 24;
		int here = i == cur;
		if (here) round_rect(MARGIN, y + 14, 6, CT_ROW - 28, 3, BLACK);   /* (the section playing) */
		text_box(here ? SEMI : SANS, 10, MARGIN + 20 + ind, y, DW - 2 * MARGIN - 20 - ind, CT_ROW, LEFT, t->level ? DARK : BLACK, t->title);
		hline(MARGIN + 20, DW - MARGIN, y + CT_ROW - 1, 1, LIGHT);
		if (t->chapter >= 0) hot(HOT_CT0 + i, MARGIN, y, DW - 2 * MARGIN, CT_ROW, 0);
	}
	pager(PAGER_Y, mk_page, pages);
}
static int mk_pages(void) {
	int n = mk_tab ? nmk : rd_ntoc, per = mk_tab ? MK_PER : CT_PER;
	return n ? (n + per - 1) / per : 1;
}
static void marks_draw(void) {
	clear_screen(WHITE);
	header(mk_tab ? "Bookmarks" : "Contents", NULL, 0);
	static const char *TL[] = {"Contents", "Bookmarks"};
	segmented_pill(HOT_MK_TAB0, MARGIN, LIST_Y + 4, DW - 2 * MARGIN, 60, TL, NULL, 2, mk_tab);
	if (!mk_tab) { contents_draw(); return; }
	if (!nmk) { text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "No bookmarks yet"); return; }
	int pages = (nmk + MK_PER - 1) / MK_PER;
	if (mk_page >= pages) mk_page = pages - 1;
	for (int k = 0; k < MK_PER; k++) {
		int i = nmk - 1 - (mk_page * MK_PER + k);   /* (newest first) */
		if (i < 0) break;
		double y = MK_TOP + k * MK_ROW;
		const char *ct = mk[i].ch >= 0 ? rd_sec_title_at(mk[i].ch, mk[i].blk) : "";
		char t[160], d[40];
		if (ct[0]) snprintf(t, sizeof(t), "%s", ct);
		else snprintf(t, sizeof(t), "Section %d", mk[i].ch + 1);
		time_t w = (time_t)mk[i].when;
		strftime(d, sizeof(d), "%b %d", localtime(&w));
		text_box(SEMI, 10, MARGIN, y + 6, DW - 2 * MARGIN - 160, 40, LEFT, BLACK, t);
		text_box(SANS, 9, DW - MARGIN - 160 - 70, y + 6, 150, 40, RIGHT, GRAY, d);
		char l2[420];   /* (its note, if it has one, then the words it's at) */
		if (mk[i].note[0]) snprintf(l2, sizeof(l2), "%s  \xc2\xb7  \xe2\x80\x9c%s\xe2\x80\xa6\xe2\x80\x9d", mk[i].note, mk[i].snip);
		else snprintf(l2, sizeof(l2), "%s", mk[i].snip);
		fit_text(l2, sizeof(l2), SANS, 9.5, DW - 2 * MARGIN - 90);
		text_box(mk[i].note[0] ? SEMI : SANS, 9.5, MARGIN, y + 46, DW - 2 * MARGIN - 90, 40, LEFT, DARK, l2);
		text_box(SEMI, 13, DW - MARGIN - 60, y, 60, MK_ROW - 8, CENTRE, BLACK, "×");
		hot(300 + i, MARGIN - 10, y, DW - 2 * MARGIN - 70, MK_ROW - 6, 12);
		hot(600 + i, DW - MARGIN - 70, y, 80, MK_ROW - 6, 12);
		hline(MARGIN, DW - MARGIN, y + MK_ROW - 3, 1, LIGHT);
	}
	pager(PAGER_Y, mk_page, pages);
}
static void mk_del_yes(void *ctx) {
	int i = (int)(intptr_t)ctx;
	if (i < 0 || i >= nmk) return;
	logm("listen: a bookmark deleted (chapter %d block %d)", mk[i].ch + 1, mk[i].blk);
	memmove(&mk[i], &mk[i + 1], sizeof(mk[0]) * (size_t)(nmk - i - 1));
	nmk--;
	marks_save();
	redraw(RD_FAST);
}
static void marks_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int pages = mk_pages();
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_MK_TAB0 || e->hot == HOT_MK_TAB0 + 1) { mk_tab = e->hot - HOT_MK_TAB0, mk_page = 0; redraw(RD_FAST); return; }
	if (e->hot >= HOT_CT0 && e->hot < HOT_CT0 + rd_ntoc) {   /* a section: play from its heading */
		int i = e->hot - HOT_CT0;
		if (rd_toc[i].chapter < 0) return;
		pop();
		rd_jump_mark();
		rd_go_section(i);
		if (!rd_listening) rd_listen_start();
		else if (rd_listening == 2) rd_listen_pause(0);   /* (a section tapped: play from it) */
		redraw(RD_FAST);
		return;
	}
	if (pager_event(e, &mk_page, pages, PG_WRAP | PG_TAPS)) return;
	if (e->hot >= 600 && e->hot < 600 + nmk) {   /* remove: blurred confirmation card */
		int i = e->hot - 600;
		ui_confirm(e->y, "Delete this bookmark?", "Its note is removed with it.", "Delete", mk_del_yes, (void *)(intptr_t)i);
		return;
	}
	if (e->hot >= 300 && e->hot < 300 + nmk) {   /* play from it */
		int i = e->hot - 300;
		pop();
		if (mk[i].ch != rd_rchapter && mk[i].ch >= 0 && mk[i].ch < rd_nchapters) {
			if (rd_listening) rd_listen_stop();
			rd_open_chapter(mk[i].ch, 0, mk[i].blk);
			rd_save_state();
		}
		rd_lp_ch = mk[i].ch, rd_lp_blk = mk[i].blk, rd_lp_wi = mk[i].wi;
		pl_go(rd_lp_word());
		if (rd_listening == 2) rd_listen_pause(0);   /* (a bookmark tapped: play from it) */
		redraw(RD_FAST);
	}
}
static void marks_enter(void) {
	marks_load();
	mk_page = 0;
	if (!mk_tab && sec_heard() > 0) mk_page = sec_heard() / CT_PER;   /* (Contents: open at the section playing) */
}
Screen rd_marks_screen = {.name = "contents", .enter = marks_enter, .draw = marks_draw, .event = marks_event,
			      .tick = rd_listen_bg_tick, .tick_ms = 200};

/* a headphone button (cyberslate-tts's `button N`, AVRCP through acsbtfd's broadcast): Play (0) toggles
 * play/pause, or starts at Listen's place; Pause (1) pauses, Stop (2) pauses (never loses the place); Next (3) and
 * Previous (4) skip 30 s, as the player's buttons do. On the page or in the player alike */
void rd_listen_button(int code) {
	if (!cyberslate_awake()) { logm("listen: headphone button %d: the Kindle sleeps: nothing", code); return; }   /* (as Audiobooks') */
	logm("listen: headphone button %d", code);
	if (code == 0) {
		if (!rd_listening) rd_listen_start();
		else rd_listen_pause(rd_listening == 1);
	} else if (code == 1 || code == 2) rd_listen_pause(1);
	else if (code == 5) {
		if (!rd_listening) rd_listen_start();
		else if (rd_listening != 1) rd_listen_pause(0);
	} else if ((code == 3 || code == 4) && rd_rlay) {
		int nw = layout_nwords(rd_rlay), d = code == 3 ? 1 : -1, w = pl_word() + d * (int)(30 * WPS * PLAYER_RATES[rd_rs.rate]);
		if (w < 0) w = 0;
		if (w >= nw) w = nw - 1;
		pl_go(sentence_start_from(w, d));
	} else return;
	if (top() == &rd_player_screen || top() == &reader_screen) redraw(RD_FAST);
}
int reader_media_button(int b) {
	if (!reader_hears_buttons()) return 0;
	if (b == 6) b = 3;
	else if (b == 7) b = 4;
	rd_listen_button(b);
	return 1;
}

/* ---- Light: a panel by the player's light icon: − level +, and "Dim while listening" ------------------------------ */
static LightCard light_card(void) {   /* (Dim while listening: the player's only) */
	return (LightCard){.y = LIGHT_Y + 46, .off_while = pl_open ? &rd_rs.dark : NULL, .changed = rd_save_settings, .saved = &rd_rz_sess.light_saved};
}
static Rect light_area(void) { LightCard c = light_card(); return light_card_area(&c); }
static void light_draw(void) { LightCard c = light_card(); light_card_draw(&c); }
static void light_event(const Ev *e) {
	LightCard c = light_card();
	if (!light_card_event(&c, e)) pop();   /* (outside: closed) */
}
static void light_enter(void) { rd_pl_light_sync(); light_card_open(); }   /* (on while it's open: what's adjusted is seen) */
static void light_leave(void) { rd_pl_light_sync(); }   /* (pop: the player is on top again) */
Screen rd_light_screen = {.name = "light", .enter = light_enter, .leave = light_leave, .draw = light_draw,
			      .event = light_event, .overlay = 1, .area = light_area, .tick = rd_listen_bg_tick, .tick_ms = 200};

/* ---- the Voice panel ---------------------------------------------------------------------------------------------
 * Opened from the sound-wave button on the player's bottom row or the Reader's listening menu. Controls Expressive
 * (toggles dialogue/pitch processing; when off, greys out Characters and Deep while keeping Narrator), Narrator and
 * Characters voices (Studio voice pickers or Kindle Joanna/Salli + Deep), and offline saving when Studio is enabled.
 * Any change re-reads from the current sentence, restarting the voice helper when loaded voices change. */
void rd_voice_icon_button(int id, double x, double y, double s) {
	round_frame(x, y, s, s, 16, 2.5, BLACK);
	rd_icon_wave(x + s / 2, y + s / 2, s, BLACK);
	hot(id, x - 6, y - 6, s + 12, s + 12, 18);
}
#define VP_W fmin(680.0, DW - 52.0)
#define VP_X ((DW - VP_W) / 2)
#define VP_ROW (DH < 900 ? 86.0 : 100.0)
/* when Studio voices are available, the panel keeps a fixed taller height regardless of the Studio/Kindle selection
 * (overlays keep a constant area): Voices Studio | Kindle on top, and under Characters the Offline row and status */
#define VP_H (88 + (rd_studio_here() ? 4 * VP_ROW + 156 : 3 * VP_ROW) + 8)
#define VP_Y ((DH - VP_H) / 2)
enum { HOT_VP_EXPR = 1, HOT_VP_NAR0, HOT_VP_NAR1, HOT_VP_NDEEP, HOT_VP_CHR0, HOT_VP_CHR1, HOT_VP_CDEEP, HOT_VP_SHEET,
       HOT_VP_SRC0, HOT_VP_SRC1, HOT_VP_NPICK, HOT_VP_CPICK, HOT_VP_SAVE, HOT_VP_DEL };
static Rect voice_area(void) { return drect(VP_X - 8, VP_Y - 8, VP_W + 16, VP_H + 16); }
static void vp_check(int id, double x, double y, double h, int on, int live, const char *label, double rd_lw) {
	double bs = 44, by = y + (h - bs) / 2;
	int g = live ? BLACK : LIGHT;
	round_rect(x, by, bs, bs, 8, on ? g : WHITE);
	round_frame(x, by, bs, bs, 8, 3, g);
	if (on) line(x + 10, by + 23, x + 19, by + 32, 5, WHITE), line(x + 19, by + 32, x + 35, by + 13, 5, WHITE);
	text_box(SEMI, 10, x + bs + 14, y, rd_lw, h, LEFT, live ? BLACK : GRAY, label);
	if (live) hot(id, x - 10, y, bs + 14 + rd_lw + 10, h, 12);
}
static void vp_voices(int hot0, double x, double y, double w, double h, int sel, int live) {   /* Joanna | Salli */
	static const char *L[] = {"Joanna", "Salli"};
	int n = rd_salli_here() ? 2 : 1;
	if (live) { segmented_pill(hot0, x, y, w, h, L, NULL, n, sel); return; }
	round_frame(x, y, w, h, h / 2, 2.5, LIGHT);
	double sw = w / n;
	for (int i = 0; i < n; i++) {
		if (i == sel) round_rect(x + i * sw + 4, y + 4, sw - 8, h - 8, (h - 8) / 2, LIGHT);
		text_box(SANS, 10, x + i * sw, y, sw, h, CENTRE, i == sel ? WHITE : GRAY, L[i]);
	}
}
static void vp_pick(int id, double x, double y, double w, double h, const char *voice, int live) {   /* George › */
	int g = live ? BLACK : LIGHT;
	round_frame(x, y, w, h, h / 2, 2.5, g);
	text_box(SEMI, 10.5, x + 30, y, w - 90, h, LEFT, live ? BLACK : GRAY, rd_st_name(voice));
	line(x + w - 40, y + h / 2 - 11, x + w - 29, y + h / 2, 4, g), line(x + w - 29, y + h / 2, x + w - 40, y + h / 2 + 11, 4, g);
	if (live) hot(id, x, y, w, h, h / 2);
}
static void fmt_mb(long kb, char *o, size_t n) {
	if (kb >= 1000 * 1024) snprintf(o, n, "%.1f GB", kb / 1048576.0);
	else snprintf(o, n, "%ld MB", kb < 1024 ? (kb > 0) : (kb + 512) / 1024);
}
static int vp_pct(void) { return (int)(rd_ofl_frac() * 100); }
static long vp_shown = -1;   /* what the Offline row last showed (vp_key): the tick redraws on a change */
static long vp_key(void) { return rd_ofl.on + 2 * (rd_ofl.note[0] != 0) + 4 * (rd_st_up == 0) + 8 * rd_ofl_all() + 16 * (long)vp_pct() + 4096 * (rd_ofl.kb / 1024 + 1); }
static void voice_draw(void) {
	int here = rd_studio_here(), st = rd_studio_on(), on = rd_rs.expr;
	round_rect(VP_X + 4, VP_Y + 6, VP_W, VP_H, 24, 0x44);
	round_rect(VP_X, VP_Y, VP_W, VP_H, 24, WHITE);
	round_frame(VP_X, VP_Y, VP_W, VP_H, 24, 3, BLACK);
	hot_plain(HOT_VP_SHEET, VP_X, VP_Y, VP_W, VP_H);
	text_box(BOLD, 14, VP_X + 26, VP_Y + 16, VP_W - 52, 56, LEFT, BLACK, "Voice");
	double lx = VP_X + 24, rx = VP_X + VP_W - 24, cx = VP_X + 196, h = 62, y = VP_Y + 92;
	double dw = 150, sw = rx - dw - 16 - cx;   /* (the voices' switch, then Deep) */
	if (here) {   /* whose voices: the Studio's over Wi-Fi, or the Kindle's own */
		static const char *SRC[] = {"Studio", "Kindle"};
		text_box(SEMI, 10, lx, y, 170, h, LEFT, DARK, "Voices");
		segmented_pill(HOT_VP_SRC0, cx, y, rx - cx, h, SRC, NULL, 2, !st);
		y += VP_ROW;
		hline(lx, rx, y - 18, 1.5, LIGHT);
	}
	vp_check(HOT_VP_EXPR, lx, y, h, on, 1, "Expressive", 200);
	text_box(SANS, 9, lx + 280, y, rx - lx - 280, h, RIGHT, GRAY, on ? "Pauses, tone, characters" : st ? "One voice, plain pauses" : "As the engine reads");
	y += VP_ROW;
	hline(lx, rx, y - 18, 1.5, LIGHT);
	text_box(SEMI, 10, lx, y, 170, h, LEFT, DARK, "Narrator");
	if (st) vp_pick(HOT_VP_NPICK, cx, y, rx - cx, h, rd_stv.nar, 1);
	else {
		vp_voices(HOT_VP_NAR0, cx, y, sw, h, rd_narrator(), 1);
		vp_check(HOT_VP_NDEEP, rx - dw + 6, y, h, rd_rs.ndeep, on, "Deep", dw - 64);
	}
	y += VP_ROW;
	text_box(SEMI, 10, lx, y, 170, h, LEFT, on ? DARK : LIGHT, "Characters");
	if (st) vp_pick(HOT_VP_CPICK, cx, y, rx - cx, h, rd_stv.chr, on);
	else {
		vp_voices(HOT_VP_CHR0, cx, y, sw, h, rd_chr_base(), on);
		vp_check(HOT_VP_CDEEP, rx - dw + 6, y, h, rd_rs.cdeep, on, "Deep", dw - 64);
	}
	if (!here) return;
	y += VP_ROW;
	hline(lx, rx, y - 18, 1.5, LIGHT);
	vp_shown = vp_key();
	char t[200], mb[24] = "";
	if (rd_ofl.kb > 0) fmt_mb(rd_ofl.kb, mb, sizeof(mb));
	if (!st) {
		text_wrap(SANS, 9.5, lx, y + 6, rx - lx, 3, 0, LEFT, GRAY,
			  "The Kindle's own voices: no Wi-Fi needed. They also read whatever the Studio can't be reached for.");
		return;
	}
	/* Offline: Save this book | Pause, Delete (confirmed via popup); under it how far it is */
	text_box(SEMI, 10, lx, y, 170, h, LEFT, DARK, "Offline");
	int all = rd_ofl_all(), del = !rd_ofl.on && (all || rd_ofl.kb > 0 || rd_ofl_frac() > 0);
	double bw = rx - cx, dwid = del && !all ? 178 : 0;
	if (!all) button(HOT_VP_SAVE, cx, y, bw - (dwid ? dwid + 12 : 0), h, rd_ofl.on ? "Pause saving" : rd_ofl_frac() > 0 ? "Save the rest" : "Save this book", !rd_ofl.on);
	if (del) button(HOT_VP_DEL, all ? cx : rx - dwid, y, all ? bw : dwid, h, all ? "Delete saved audio" : "Delete", 0);
	if (rd_ofl.on) snprintf(t, sizeof(t), "Saving for offline: %d%%%s%s. Keep the book open; listening is fine.", vp_pct(), rd_ofl.note[0] ? ", " : "", rd_ofl.note);
	else if (all) snprintf(t, sizeof(t), "Saved%s%s: this book plays without Wi-Fi, at any speed.", mb[0] ? ", " : "", mb);
	else if (rd_ofl.note[0] && strcmp(rd_ofl.note, "Saved")) snprintf(t, sizeof(t), "Saving stopped: %s.", rd_ofl.note);
	else if (rd_ofl_frac() > 0) snprintf(t, sizeof(t), "%d%% saved%s%s. The rest is read over Wi-Fi.", vp_pct(), mb[0] ? ", " : "", mb);
	else if (rd_st_up == 0) snprintf(t, sizeof(t), "The Studio isn't answering: the Kindle's voice reads for now.");
	else if (!rd_st_kokoro(rd_stv.nar) || (on && !rd_st_kokoro(rd_stv.chr)))
		snprintf(t, sizeof(t), "A cloned voice takes the Studio longer to make: save the book to listen without waits.");
	else snprintf(t, sizeof(t), "Read over Wi-Fi%s%s%s. A saved book plays without it.", mb[0] ? " (" : "", mb, mb[0] ? " kept)" : "");
	text_wrap(SANS, 9.5, lx, y + h + 22, rx - lx, 2, 0, LEFT, GRAY, t);
}
static void vp_du(int status, const char *out, void *ctx) {   /* the saved audio's size */
	(void)status, (void)ctx;
	rd_ofl.kb = out ? atol(out) : 0;
	if (top() == &rd_voice_screen && !redraw_pending() && vp_key() != vp_shown) redraw(RD_FAST);
}
static void voice_enter(void) {
	if (!rd_studio_here() || !rd_rsha[0]) return;
	char c[1500];
	snprintf(c, sizeof(c), "du -sk '%s/voice/%s' 2>/dev/null | cut -f1", cs_home, rd_rsha);
	spawn(c, vp_du, NULL);
}
static void voice_tick(void) {
	rd_listen_bg_tick();
	if (top() == &rd_voice_screen && rd_studio_here() && vp_key() != vp_shown && !redraw_pending()) redraw(RD_FAST);
}
static void ofl_del_yes(void *ctx) { (void)ctx; rd_ofl_delete(); redraw(RD_FAST); }
static void voice_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot, was2 = rd_dialog_voice2(), wasn = rd_narrator(), wasc = rd_chr_base(), wasst = rd_studio_on();
	if (h == HOT_VP_EXPR) rd_rs.expr = !rd_rs.expr;
	else if (h == HOT_VP_NAR0 || h == HOT_VP_NAR1) rd_rs.voice = h - HOT_VP_NAR0;
	else if (h == HOT_VP_CHR0 || h == HOT_VP_CHR1) rd_rs.chr = h - HOT_VP_CHR0;
	else if (h == HOT_VP_NDEEP) rd_rs.ndeep = !rd_rs.ndeep;
	else if (h == HOT_VP_CDEEP) rd_rs.cdeep = !rd_rs.cdeep;
	else if (h == HOT_VP_SRC0 || h == HOT_VP_SRC1) rd_stv.on = h == HOT_VP_SRC0, rd_save_stv();
	else if (h == HOT_VP_NPICK || h == HOT_VP_CPICK) { rd_pick_who = h == HOT_VP_CPICK; push(&rd_pick_screen); return; }
	else if (h == HOT_VP_SAVE) {
		if (rd_ofl.on) rd_ofl_stop(1);
		else rd_ofl_start();
		redraw(RD_FAST);
		return;
	} else if (h == HOT_VP_DEL) {
		ui_confirm(e->y, "Delete saved audio?", "The book will stream over Wi-Fi again.", "Delete", ofl_del_yes, NULL);
		return;
	} else if (h == HOT_VP_SHEET) return;
	else { pop(); return; }   /* (outside: closed) */
	if (h == HOT_VP_EXPR && rd_studio_on()) rd_ofl_stop(0);   /* (the pieces are cut differently: another line of the .voice file) */
	if (rd_dialog_voice2() != was2 || rd_narrator() != wasn || (rd_dialog_voice2() && rd_chr_base() != wasc) || rd_studio_on() != wasst) rd_voice_changed();
	else {
		rd_save_settings();
		if (h == HOT_VP_EXPR) rd_ofl_load();
		if (rd_listening) rd_listen_restart(rd_cur_a >= 0 ? rd_cur_a : rd_page_first_word(rd_rpage + 1));
	}
	redraw(RD_FAST);
}
Screen rd_voice_screen = {.name = "voice", .enter = voice_enter, .draw = voice_draw, .event = voice_event, .overlay = 1,
			      .area = voice_area, .tick = voice_tick, .tick_ms = 200};


/* ---- No headphones -----------------------------------------------------------------------------------------------
 * The Kindle Basic has no speaker, so this card opens over the page or player when Play is tapped without headphones
 * or when headphones disconnect during playback (which pauses and holds audio in cyberslate-tts). Offers Connect NAME
 * (last headphones via reader_bt_connect, enabling Bluetooth if off), Bluetooth › (returns here automatically on
 * connect), and Not now (or tap outside). After Play, Connect or Bluetooth › it auto-resumes on connect (out_want);
 * after a mid-playback disconnect alone, it stays paused until Play is tapped. */
static const OutCard OC = {.who = "listen", .paused = "Listening is paused. This Kindle plays only through Bluetooth headphones.",
			  .waiting = "This Kindle plays only through Bluetooth headphones. Listening starts when they connect.",
			  .lost = &rd_out_lost, .want = &rd_out_want, .asked = &rd_out_asked};
void rd_out_card(int lost) {
	rd_out_lost = lost;
	out_card_auto(&OC);
	if (top() == &rd_audio_screen) { redraw(RD_FAST); return; }
	if (top() == &reader_screen || top() == &rd_player_screen) {
		if (redraw_pending()) redraw_now(RD_FAST);   /* (what changed below first: a fresh overlay refreshes only itself) */
		push(&rd_audio_screen);
	} else rd_out_card_due = 1;   /* (a panel is open: the card when it closes, out_card_check) */
}
static Rect ac_area(void) { return out_card_area(); }
static int ac_shown;   /* the state last drawn: connecting, given up */
static void ac_draw(void) { ac_shown = out_card_look(&OC); out_card_draw(&OC); }
static void ac_event(const Ev *e) {
	out_card_event(&OC, e);
}
static void ac_tick(void) {
	rd_listen_bg_tick();
	if (top() == &rd_audio_screen && out_card_look(&OC) != ac_shown && !redraw_pending()) redraw(RD_FAST);
}
Screen rd_audio_screen = {.name = "no-headphones", .draw = ac_draw, .event = ac_event, .overlay = 1, .area = ac_area, .blur = 1,
			      .tick = ac_tick, .tick_ms = 500};
