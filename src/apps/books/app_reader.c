/*
 * app_reader.c — Read Along e-book reader core: page rendering, navigation scrubber,
 * reading menu, Aa sheet, footer controls, and table of contents.
 */
#include "reader_int.h"
#include "os.h"
#include "settings.h"

/* ---- shared state ------------------------------------------------------------ */
char rd_rdir[1200];          /* the cache dir of the open book */
char rd_rsha[65];
char rd_rtitle[256] = "";
int rd_nchapters;
int rd_rchapter, rd_rpage;      /* 0-based */
int rd_rblock;               /* the paragraph (block index) the page starts with: the real position */
int rd_lp_view = -1;         /* the page (1-based) shown when Listen stopped (or the book opened): still on it = resume */
int rd_lp_ch = -1, rd_lp_blk = -1, rd_lp_wi = -1;   /* Listen's place: the sentence last begun (chapter, block, its first
						   * word's place in the block; a relayout keeps it). Saved with the state */
/* where the last jump came from: the menu's "Back to N%". KEEP: set by reader_open_at (a Journal bookmark or reading
 * assignment) and persisted in the book's state so the way back outlasts the visit; a later jump replaces it */
RdBack rd_back;
RdOpenMark rd_open_mark;   /* reader_open_at's place, for reader_enter */
Chapter *rd_rchap;
Layout *rd_rlay;
char rd_rmsg[160];
long *rd_csize, rd_ctotal;      /* the chapters' sizes, for the book's % */

/* a Contents entry: its chapter, the paragraph (block) in it, and that block's place in the chapter (0–1, by size) */
TocE *rd_toc;
int rd_ntoc;
int rd_lay_gen;   /* a new layout (open_chapter): the scrubber's ticks are placed again */

/* the reading settings (all books): kapps/books/reader.conf */
const double RD_PT_STEPS[NPT] = {8.0, 9.0, 10.0, 10.5, 11.0, 12.0, 13.0, 14.0, 16.0, 18.0};
const double RD_SPACINGS[3] = {1.05, 1.18, 1.4};
const double RD_MARGINS[3] = {18.0, 34.0, 60.0};
RdConf rd_rs = {
	10.5, 1, 1, 1, 1, 0, 2, 1, 0, 0, 0, 0, 1, 100};
float rd_vol_gain(void) { return player_vol_gain(rd_rs.vol); }   /* (the player's volume: vol_set; full when the headset's own is what the pill sets) */


int rd_foot_tall;      /* the page laid out above it (set_foot) */
/* the footer's room: reserved while listening, and always when a voice is available (the Read Along button sits
 * there while reading silently), so starting and stopping don't reflow the text */
int rd_foot_room(void) { return rd_foot_tall || reader_tts_cmd; }
enum {
	HOT_ASK = 60, HOT_CONTENTS, HOT_AA, HOT_PREVCH, HOT_NEXTCH, HOT_SHEET, HOT_SIZE, HOT_BOLD, HOT_RLIGHT = 69,
	HOT_FONT0 = 70, HOT_SPACING0 = 75, HOT_MARGIN0 = 80, HOT_JUSTIFY0 = 85, HOT_BOOK0 = 100, HOT_TOC0 = 200,
	HOT_LISTEN = 90, HOT_SLOWER, HOT_FASTER, HOT_PLAYPAUSE, HOT_STOP, HOT_EXPR, HOT_TOPLAYER, HOT_VOICE,
	HOT_FVOLDOWN = 900, HOT_FVOLUP, HOT_FSLOWER, HOT_FFASTER, HOT_FPLAY,   /* (the footer's, while listening) */
	HOT_FREADALONG,   /* (the footer's Read Along, reading silently) */
	HOT_ORIENT0 = 950, HOT_FPAUSE = 955,
};
int rd_menu;   /* 0 reading, 1 the menu (top bar + the band under it), 2 the Aa sheet */
int rd_toc_resume;   /* Contents opened while playing (it pauses): play on when it closes */
int rd_scrubbing;    /* a finger on the menu's slider (draw_band) */


/* ---- reading ------------------------------------------------------------------ */
int rd_listening;                /* Listen: 0 off, 1 speaking, 2 paused */
/* the listening state the pause|play button was last drawn for: the page's and player's ticks redraw when it differs */
int rd_play_drawn = -1;
int rd_play_stale(void) { return rd_play_drawn != rd_listening && !redraw_pending(); }
/* headphone state (from cyberslate-tts's `out` lines): -1 not known (no word from the voice yet, or nothing watches
 * them), 0 none connected, 1 connected. With none, Play opens the No-headphones card (audio_screen) instead */
int rd_out_state = -1;
int rd_out_want;      /* play as soon as they connect (Play, Connect or Bluetooth › while there were none) */
int rd_out_lost;      /* the card says they went while playing (else: there were none at Play) */
int rd_out_card_due;  /* the card waits for a panel over the page or the player to close */
double rd_out_asked;  /* when the card's Connect was tapped (0: not) */
void (*reader_bt_open)(void);
const char *(*reader_bt_last)(void);
void (*reader_bt_connect)(void);
int reader_listen_next;                    /* set by Books' Listen: the Reader opens with the player over it, playing */
char reader_cover[600], reader_author[256];   /* Books' cover thumbnail and author for the player ("" = none) */
int rd_st_known = -1;   /* the Studio's endpoint and key: -1 not looked at yet (reader_enter), 0 none, 1 there */
int rd_pick_who;        /* the Studio's voice being picked: 0 the narrator's, 1 the characters' */
int rd_pk_auto;
int rd_player_dirty;                   /* its progress moved (the tick repaints that part) */
int rd_pl_from_books_next;             /* (reader_enter → player_enter: opened by Books' Listen) */
static void scrub_preview(double f, int held);   /* (previews: the menu's slider) */
void rd_free_reading(void) {
	layout_free(rd_rlay), rd_rlay = NULL;
	chapter_free(rd_rchap), rd_rchap = NULL;
}
void rd_set_page(int p) {   /* and the position (its first paragraph) */
	if (!rd_rlay) return;
	if (p >= layout_pages(rd_rlay)) p = layout_pages(rd_rlay) - 1;
	if (p < 0) p = 0;
	rd_rpage = p;
	int b = layout_page_first_block(rd_rlay, rd_rpage + 1);
	if (b >= 0) rd_rblock = b;
}
/* lay out chapter CH; open it at its end, or at block BLOCK (-1: the start) */
void rd_open_chapter(int ch, int at_end, int block) {
	if (ch < 0 || ch >= rd_nchapters) return;
	rd_free_reading();
	char p[1400];
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", rd_rdir, ch + 1);
	rd_rchap = chapter_load(p);
	if (!rd_rchap) { snprintf(rd_rmsg, sizeof(rd_rmsg), "Cannot load chapter %d", ch + 1); return; }
	LayoutOpts o;
	rd_layout_opts(&o);
	rd_rlay = layout_chapter(rd_rchap, &o);
	chapter_free(rd_rchap), rd_rchap = NULL;   /* the layout keeps its own copy of the text */
	rd_rchapter = ch;
	rd_lay_gen++;
	rd_set_page(at_end ? layout_pages(rd_rlay) - 1 : block > 0 ? layout_page_of_block(rd_rlay, block) - 1 : 0);
	rd_rmsg[0] = 0;
	if (rd_listening) rd_listen_from_page();   /* (the words are new: the voice starts again at the page) */
}
void rd_relayout(void) {   /* the settings changed: same paragraph, new page */
	int b = rd_rblock;
	rd_open_chapter(rd_rchapter, 0, b);
	rd_rblock = b;
	rd_save_state();
}
void rd_set_foot(int tall) {   /* the footer's controls on or off: the page laid out again if its room changed */
	int was = rd_foot_room();
	rd_foot_tall = tall;
	if (rd_foot_room() != was && rd_rlay) rd_relayout();
}
void rd_turn(int d) {
	if (!rd_rlay) return;
	int p = rd_rpage + d;
	if (p < 0) {
		if (rd_rchapter > 0) { rd_open_chapter(rd_rchapter - 1, 1, -1); rd_save_state(); redraw(RD_FULL); }
		return;
	}
	if (p >= layout_pages(rd_rlay)) {
		if (rd_rchapter + 1 < rd_nchapters) { rd_open_chapter(rd_rchapter + 1, 0, -1); rd_save_state(); redraw(RD_FULL); }
		return;
	}
	rd_set_page(p);
	if (rd_listening) rd_listen_from_page();
	redraw_now(RD_FAST);   /* refresh the page before writing the state file so page turns don't wait on disk I/O */
	rd_save_state();
}

static void mark_arrive(void);
static void reader_enter(void) {
	if (!rd_rdir[0]) {   /* previews/tests: CYBERSLATE_READER_DIR opens a cache dir directly */
		const char *d = getenv("CYBERSLATE_READER_DIR");
		if (d) {
			snprintf(rd_rdir, sizeof(rd_rdir), "%s", d);
			snprintf(rd_rsha, sizeof(rd_rsha), "%s", getenv("CYBERSLATE_READER_SHA") ? getenv("CYBERSLATE_READER_SHA") : "preview");
		}
	}
	rd_menu = 0;
	if (getenv("CYBERSLATE_READER_TTS")) reader_tts_cmd = getenv("CYBERSLATE_READER_TTS");   /* (tests: a stand-in voice program) */
	rd_load_meta();
	rd_load_toc();
	rd_load_settings();
	rd_st_known = -1;   /* (the Studio's endpoint and key: read again for each book opened) */
	rd_ofl_load();
	if (rd_nchapters < 1) { snprintf(rd_rmsg, sizeof(rd_rmsg), "This book has no readable chapters."); return; }
	rd_rchapter = 0, rd_rpage = 0, rd_rblock = -1;
	rd_load_state();
	int page = rd_rpage, block = rd_rblock;
	rd_open_chapter(rd_rchapter, 0, block);
	/* an older state: its page. Else the page itself while it still begins with that paragraph (the layout it was saved
	 * in): the paragraph's own start can be a page before, where a page that begins mid-paragraph reopened */
	if (block < 0 || (rd_rlay && page < layout_pages(rd_rlay) && layout_page_first_block(rd_rlay, page + 1) == block)) rd_set_page(page);
	if (getenv("CYBERSLATE_READER_CHAPTER")) rd_open_chapter(atoi(getenv("CYBERSLATE_READER_CHAPTER")) - 1, 0, -1);   /* previews */
	if (getenv("CYBERSLATE_READER_PAGE")) rd_set_page(atoi(getenv("CYBERSLATE_READER_PAGE")) - 1);
	if (getenv("CYBERSLATE_READER_MENU")) rd_menu = atoi(getenv("CYBERSLATE_READER_MENU"));
	if (getenv("CYBERSLATE_READER_JUMP") && rd_rlay) scrub_preview(atof(getenv("CYBERSLATE_READER_JUMP")), 0);   /* (previews: a slide to
						there and lifted, so Back shows; or still held: CYBERSLATE_READER_SCRUB) */
	if (getenv("CYBERSLATE_READER_SCRUB") && rd_rlay) scrub_preview(atof(getenv("CYBERSLATE_READER_SCRUB")), 1);
	if (rd_open_mark.on) mark_arrive();
	if (getenv("CYBERSLATE_READER_LISTEN") && rd_rlay) rd_set_foot(1), rd_listening = atoi(getenv("CYBERSLATE_READER_LISTEN"));   /* (previews: the
						footer while listening, 1 playing or 2 paused, no voice) */
	if (getenv("CYBERSLATE_READER_PLAYER") && rd_listening) reader_listen_next = 1, reader_tts_cmd = reader_tts_cmd ? reader_tts_cmd : "true";
	rd_save_state();   /* (in the current format, with the page's paragraphs) */
	rd_lp_view = rd_rpage + 1;   /* (opened where it was left: Listen resumes at its place) */
	if (reader_listen_next == 2 && reader_tts_cmd && rd_rlay) rd_listen_start();   /* (Books' Listen and Read Along: the page) */
	else if (reader_listen_next && reader_tts_cmd && rd_rlay) {   /* (Books' Listen: the player) */
		reader_listen_next = 0, rd_pl_from_books_next = 1;
		push(&rd_player_screen);
	}
	reader_listen_next = 0;
	if (getenv("CYBERSLATE_READER_LIGHT") && top() == &reader_screen) push(&rd_light_screen);   /* (previews) */
	if (getenv("CYBERSLATE_READER_VOICE") && top() == &reader_screen) {   /* (previews: the Voice panel; 2, 3: picking the narrator's,
						the characters' voice. CYBERSLATE_READER_STUDIO=1: as if the Studio's key were there) */
		int v = atoi(getenv("CYBERSLATE_READER_VOICE"));
		int had_tts = reader_tts_cmd != NULL;
		reader_tts_cmd = reader_tts_cmd ? reader_tts_cmd : "true";
		if (!had_tts && rd_rlay) rd_relayout();
		push(&rd_voice_screen);
		if (v > 1) rd_pick_who = v == 3, push(&rd_pick_screen);
	}
	const char *au = getenv("CYBERSLATE_READER_AUTO");   /* (tests, with CYBERSLATE_READER_TTS: "listen", "save" or both, as if tapped) */
	if (au && rd_rlay && strstr(au, "listen")) rd_listen_start();
	if (au && rd_rlay && strstr(au, "save")) rd_ofl_start();
	if (au && rd_rlay && strstr(au, "pick")) push(&rd_pick_screen), rd_pk_auto = 1;   /* (the picker opened, and after 2 s one voice
						after another tapped: pk_auto_tick) */
}



static void reader_tick(void) {
	rd_tts_poll();
	rd_ofl_tick();
	rd_out_card_check();
	if (top() == &reader_screen && rd_play_stale()) logm("listen: the button showed %d, now %d", rd_play_drawn, rd_listening), redraw(RD_FAST);
	rd_scrub_rest();
	reader_screen.tick_ms = rd_listen_tick_ms();
}
/* the volume, speed and Voice/Play controls: the bottom row of the player and of the Reader's listening footer, drawn
 * by the same code. Volume and speed are single pills (− middle +); the volume's middle shows ten rising bars filled
 * to the level. On the page's footer (PLAY), a wide pause|resume button takes the right of the row for a larger touch
 * target; elsewhere the Voice button is at the right and the volume takes the rest */
#define VOL_PW 236.0  /* the volume's width beside a pause|resume button */
/* the volume (reader.conf's `volume`, 0–100, steps of 10): software gain in cyberslate-tts, squared (50 = −12 dB).
 * audiomgrd's speakerVolume stays stuck at 80 over Bluetooth headphones (sets of 1–8 or 0–100 are accepted and
 * ignored), leaving the headphones' own volume independent */
void rd_vol_set(int v) {
	rd_rs.vol = v < 0 ? 0 : v > 100 ? 100 : v;
	rd_save_settings();
	rd_tts_send("gain %.4f", rd_vol_gain());
	logm("listen: volume %d", rd_rs.vol);
}
/* the row's hotspots; RX its right edge (0: the margin), PLAY: a pause|resume button in the Voice button's place */
static double row_rx(const RowHots *h) { return h->rx > 0 ? h->rx : DW - MARGIN; }
static double speed_x(const RowHots *h) { return h->play ? PLAYER_VOL_X + VOL_PW + PLAYER_ROW_GAP : row_rx(h) - 72 - PLAYER_ROW_GAP - PLAYER_SPEED_W; }
static double vol_w(const RowHots *h) { return speed_x(h) - PLAYER_ROW_GAP - PLAYER_VOL_X; }
static void draw_volume(double ry, const RowHots *h) { player_volume(ry, vol_w(h), player_vol_now(rd_rs.vol), h->down, h->up); }
static void draw_playpause(double ry, const RowHots *h) {   /* stateless [ ⏸ Pause | ▶ Play ] split pill */
	double x = speed_x(h) + PLAYER_SPEED_W + PLAYER_ROW_GAP, w = row_rx(h) - x, hh = PLAYER_ROW_H, r = hh / 2.0;
	double hw = w / 2.0;
	int pause_on = rd_listening != 1, play_on = rd_listening == 1;
	round_rect(x, ry - r, w, hh, r, WHITE);
	if (pause_on) {
		round_rect(x, ry - r, hw, hh, r, BLACK);
		fill_rect(x + hw - r, ry - r, r, hh, BLACK);
	}
	if (play_on) {
		round_rect(x + hw, ry - r, w - hw, hh, r, BLACK);
		fill_rect(x + hw, ry - r, r, hh, BLACK);
	}
	round_frame(x, ry - r, w, hh, r, 2.5, BLACK);
	int pg = pause_on ? WHITE : BLACK, qg = play_on ? WHITE : BLACK;
	if (w >= 260.0) {
		double ptw = text_w(SEMI, 9.8, "Pause"), px0 = x + (hw - (18 + 8 + ptw)) / 2;
		round_rect(px0, ry - 10, 6, 20, 2, pg), round_rect(px0 + 10.5, ry - 10, 6, 20, 2, pg);
		text_box(SEMI, 9.8, px0 + 25, ry - 25, ptw + 6, 50, LEFT, pg, "Pause");
		double qtw = text_w(SEMI, 9.8, "Play"), qx0 = x + hw + (hw - (18 + 8 + qtw)) / 2 + 2;
		player_tri(qx0, ry, 20, 1, qg);
		text_box(SEMI, 9.8, qx0 + 24, ry - 25, qtw + 6, 50, LEFT, qg, "Play");
	} else {
		double px0 = x + hw / 2 - 8;
		round_rect(px0, ry - 11, 6.5, 22, 2, pg), round_rect(px0 + 11, ry - 11, 6.5, 22, 2, pg);
		player_tri(x + hw + hw / 2 - 7, ry, 22, 1, qg);
	}
	hot_shape(HOT_FPAUSE, x - 4, ry - r - 4, hw + 4, DH - (ry - r - 4), x + 2, ry - r + 2, hw - 3, hh - 4, r - 2);
	hot_shape(h->play, x + hw, ry - r - 4, hw + MARGIN, DH - (ry - r - 4), x + hw + 1, ry - r + 2, hw - 3, hh - 4, r - 2);
}
void rd_bottom_row(double ry, const RowHots *h) {
	draw_volume(ry, h);
	player_speed(speed_x(h), ry, rd_rs.rate, h->slower, h->faster);   /* the speed: one pill, − 1.2× + */
	if (h->play) draw_playpause(ry, h);
	else rd_voice_icon_button(h->voice, row_rx(h) - 72, ry - 36, 72);
}
/* a tap on the volume's − or + (HOT): a step, and repaint only the volume; 0 if HOT isn't one of them */
int rd_volume_tap(const Ev *e, double ry, const RowHots *h) {
	double mx0 = PLAYER_VOL_X + PLAYER_VOL_SEG, mx1 = PLAYER_VOL_X + vol_w(h) - PLAYER_VOL_SEG;
	if (e->x > mx0 && e->x < mx1 && fabs(e->y - ry) < PLAYER_ROW_H / 2 + 8) return 1;   /* (the bars: no hotspot, so no
						highlight, and the tap goes nowhere: not a page turn, not the menu closing) */
	if (e->hot != h->down && e->hot != h->up) return 0;
	int v = rd_rs.vol;
	if (player_vol_step(&v, e->hot == h->up ? 1 : -1)) rd_vol_set(v);   /* (else the headset's own was stepped: player_ui.h) */
	if (!redraw_pending()) {
		draw_volume(ry, h);
		update(player_volume_area(ry, vol_w(h)), WF_GL16, 0);
	}
	return 1;
}
/* the waveform of the Voice button (and the Voice panel's way in) */
void rd_icon_wave(double cx, double cy, double s, int g) {
	static const double hgt[] = {0.18, 0.42, 0.62, 0.34, 0.5, 0.22};
	double bw = s * 0.07, gap = s * 0.115;
	for (int k = 0; k < 6; k++) {
		double h = s * hgt[k], bx = cx + (k - 2.5) * gap - bw / 2;
		round_rect(bx, cy - h / 2, bw, h, bw / 2, g);
	}
}
/* the Reader's menu bar over the listening footer: the footer's volume, speed and pause|play stay in place, and this
 * row adds [🎧 Audiobook] (the player) and [≋ Voice] (the Voice panel) above it (no 30 s skips here; turn pages instead) */
#define LPANEL_H 112.0
static void draw_player(void) {
	double py = DH - FOOT_REPAINT - LPANEL_H, cy = py + LPANEL_H / 2;
	fill_rect(0, py, DW, LPANEL_H, WHITE);
	hline(0, DW, py, 2, BLACK);
	double ah = 72, aw = (DW - 2 * MARGIN - PLAYER_ROW_GAP) / 2;
	round_rect(MARGIN, cy - ah / 2, aw, ah, ah / 2, BLACK);   /* the way to the audiobook player */
	double tw = text_w(SEMI, 10.5, "Audiobook"), ix = MARGIN + (aw - 44 - 14 - tw) / 2;
	player_icon_headphones(ix + 22, cy, 40, WHITE);
	text_box(SEMI, 10.5, ix + 58, cy - 30, tw + 4, 60, LEFT, WHITE, "Audiobook");
	hot_shape(HOT_TOPLAYER, MARGIN - 8, cy - ah / 2 - 10, aw + 16, ah + 20, MARGIN, cy - ah / 2, aw, ah, ah / 2);
	double vx = MARGIN + aw + PLAYER_ROW_GAP;   /* the Voice panel */
	round_frame(vx, cy - ah / 2, aw, ah, ah / 2, 2.5, BLACK);
	tw = text_w(SEMI, 10.5, "Voice"), ix = vx + (aw - 44 - 14 - tw) / 2;
	rd_icon_wave(ix + 22, cy, 48, BLACK);
	text_box(SEMI, 10.5, ix + 58, cy - 30, tw + 4, 60, LEFT, BLACK, "Voice");
	hot_shape(HOT_VOICE, vx - 8, cy - ah / 2 - 10, aw + 16, ah + 20, vx, cy - ah / 2, aw, ah, ah / 2);
}

/* ---- navigation: sections, the menu's scrubber slider, and Back -------------------------------------------------- */
static int menu_jumped;   /* jumped since the menu opened: Back keeps the place it was opened at */
void rd_jump_mark(void) {
	if (menu_jumped && rd_back.on) return;
	menu_jumped = 1;
	rd_back.keep = 0;   /* an interactive jump's Back lasts for this visit only */
	rd_back.on = 1, rd_back.ch = rd_rchapter, rd_back.page = rd_rpage, rd_back.blk = rd_rblock, rd_back.pct = (int)(rd_book_frac() * 100 + 0.5);
}
/* reader_open_at's place, as the book opens: there, the place it was at kept as Back to N% (back.keep: in its state, so
 * it outlasts the visit), the menu up to show it; Listen's place there too */
void rd_open_at(int ch, int blk);
static void mark_arrive(void) {
	rd_open_mark.on = 0;
	if (!rd_rlay || rd_open_mark.ch < 0 || rd_open_mark.ch >= rd_nchapters) return;
	int was_ch = rd_rchapter, was_pg = rd_rpage;
	menu_jumped = 0;
	rd_jump_mark();
	rd_open_at(rd_open_mark.ch, rd_open_mark.blk);
	if (!rd_rlay) return;
	if (rd_rchapter != was_ch || rd_rpage != was_pg) rd_back.keep = 1, rd_menu = 1;   /* (menu_jumped stays: this visit's Back is it) */
	else rd_back.on = 0;   /* (the bookmark was on the page it was at: nothing to go back to) */
	rd_lp_ch = rd_open_mark.ch, rd_lp_blk = rd_open_mark.blk, rd_lp_wi = rd_open_mark.wi;
	logm("reader: a bookmark: chapter %d block %d (was chapter %d page %d)", rd_rchapter + 1, rd_open_mark.blk, was_ch + 1, was_pg + 1);
}
static int back_shown(void) { return rd_back.on && (rd_back.ch != rd_rchapter || rd_back.page != rd_rpage); }
int rd_has_sections(void) {
	for (int i = 0; i < rd_ntoc; i++)
		if (rd_toc[i].chapter >= 0) return 1;
	return 0;
}
/* chapter CH laid out (unless it's the one open) at the page where its paragraph BLK begins. The voice is the
 * caller's: it knows where to read from */
void rd_open_at(int ch, int blk) {
	if (ch == rd_rchapter && rd_rlay) { rd_set_page(rd_block_page(blk)); return; }
	int was = rd_listening;
	rd_listening = 0;   /* (open_chapter would start the voice at the page it opens on) */
	rd_open_chapter(ch, 0, blk);
	rd_listening = was;
}
int rd_block_word(int blk) {   /* the first word said in paragraph BLK or after it (-1: none) */
	LayoutWord w;
	for (int i = 0; rd_lw(i, &w); i++)
		if (w.blk >= blk && rd_said(&w)) return i;
	return -1;
}
/* a section (Contents, ‹ ›, the player's ⏮ ⏭): its heading's page; the voice from the heading, or, not listening,
 * Listen's place put there (Read Along starts at the heading) */
void rd_go_section(int i) {
	if (i < 0 || i >= rd_ntoc || rd_toc[i].chapter < 0) return;
	rd_open_at(rd_toc[i].chapter, rd_toc[i].off);
	if (!rd_rlay) return;
	int w = rd_block_word(rd_toc[i].off);
	if (w < 0) w = rd_page_first_word(rd_rpage + 1);
	if (rd_listening) rd_listen_restart(w);
	else if (w >= 0) rd_lp_set(w), rd_lp_view = rd_rpage + 1;
	rd_save_state();
}
static void go_frac(double f) {   /* the slider let go at F of the book: that page, the voice reading on from its top */
	double g;
	int ch = rd_chapter_at(f, &g);
	if (ch != rd_rchapter || !rd_rlay) rd_open_at(ch, -1);
	if (!rd_rlay) return;
	rd_set_page(rd_page_at(g));
	rd_save_state();
	if (rd_listening) rd_listen_from_page();
}
static void go_back(void) {   /* Back: there, and Back then returns here */
	if (!rd_back.on) return;
	int ch = rd_back.ch, page = rd_back.page, blk = rd_back.blk;
	rd_back.ch = rd_rchapter, rd_back.page = rd_rpage, rd_back.blk = rd_rblock, rd_back.pct = (int)(rd_book_frac() * 100 + 0.5);
	menu_jumped = 0;   /* (a jump from where Back lands marks that place) */
	rd_open_at(ch, blk);
	if (rd_rlay && page < layout_pages(rd_rlay) && layout_page_first_block(rd_rlay, page + 1) == blk) rd_set_page(page);
	rd_save_state();
	if (rd_listening) rd_listen_from_page();
}

/* The band under the menu's top bar: ‹ the section › (sections, or chapters in a book without Contents), the slider (the
 * whole book; a tick at each section; the knob on this page), "Page 3 of 12 in this section · 41%". Slid, the band
 * alone follows the finger (DU, paced by update_free: the Basic's HWTCON; GL16 once the finger rests), naming the section
 * and page under it; let go, the book is there. Then "Back to N%" under the band, until the book closes. */
#define BAND_Y BAR_H
#define BAND_H 150.0
#define TRACK_Y (BAND_Y + 90)
#define TRACK_X0 (MARGIN + 18)
#define TRACK_X1 (DW - MARGIN - 18)
#define SCRUB_REST_MS 350
enum { HOT_BAND = 920, HOT_SCRUB, HOT_JUMPBACK };
static double scrub_f;       /* where: a fraction of the book */
static double scrub_moved;   /* when it last moved */
static double scrub_kx;      /* the knob as last drawn (design units) */
static int scrub_clean;      /* the band had its GL16 since the finger last moved */
static int touch_owned;      /* this touch began on a slider: its tap, swipe or hold isn't the page's */
static double *tick_f;       /* the sections' places on the slider (0–1; -1 none), placed for layout tick_gen */
static int tick_gen = -1;
static double track_x(double f) { return TRACK_X0 + (TRACK_X1 - TRACK_X0) * (f < 0 ? 0 : f > 1 ? 1 : f); }
static double track_f(double x) {
	double f = (x - TRACK_X0) / (TRACK_X1 - TRACK_X0);
	return f < 0 ? 0 : f > 1 ? 1 : f;
}
static void ticks_place(void) {
	if (tick_gen == rd_lay_gen && tick_f) return;
	tick_gen = rd_lay_gen;
	free(tick_f);
	tick_f = malloc(sizeof(double) * (size_t)(rd_ntoc ? rd_ntoc : 1));
	for (int i = 0; tick_f && i < rd_ntoc; i++) {
		int ch = rd_toc[i].chapter;
		tick_f[i] = ch < 0 ? -1 : ch == rd_rchapter && rd_rlay ? rd_frac_at(ch, (double)rd_block_page(rd_toc[i].off) / rd_npages()) : rd_frac_at(ch, rd_toc[i].cf);
	}
}
/* PAGE of the chapter open: its section (-1: before the first) and "Page 3 of 12 in this section" (a chapter without
 * sections inside it: "… in this chapter") */
static int page_info(int page, char *o, size_t n) {
	int last = rd_page_last_block(page), s = rd_sec_at(rd_rchapter, last), from = 0, to = rd_npages(), nb = -1;
	if (s >= 0 && rd_toc[s].chapter == rd_rchapter) from = rd_block_page(rd_toc[s].off);
	for (int i = 0; i < rd_ntoc; i++)   /* (the next heading in this chapter) */
		if (rd_toc[i].chapter == rd_rchapter && rd_toc[i].off > last && (nb < 0 || rd_toc[i].off < nb)) nb = rd_toc[i].off;
	if (nb >= 0) to = rd_block_page(nb);
	if (to <= from) to = from + 1;
	snprintf(o, n, "Page %d of %d in this %s", page - from + 1, to - from, from == 0 && to == rd_npages() ? "chapter" : "section");
	return s;
}
static int sec_at_frac(int ch, double g) {   /* the section G (0–1) into chapter CH, which isn't laid out (cf) */
	int best = -1;
	for (int i = 0; i < rd_ntoc; i++) {
		if (rd_toc[i].chapter < 0 || rd_toc[i].chapter > ch || (rd_toc[i].chapter == ch && rd_toc[i].cf > g)) continue;
		if (best < 0 || rd_toc_cmp(i, rd_toc[best].chapter, rd_toc[best].off) >= 0) best = i;
	}
	return best;
}
static void back_arrow(double cx, double cy, double s, int g) {   /* ↶: an arrowhead left, the line round to the right */
	double r = s * 0.32, top = cy - r, x0 = cx - s * 0.1;
	hline(x0, cx + s * 0.12, top, 3, g);
	arc(cx + s * 0.12, cy, r, 3, 270, 450, g);
	hline(cx - s * 0.3, cx + s * 0.12, cy + r, 3, g);
	double head[] = {cx - s * 0.48, top, x0 + 2, top - s * 0.2, x0 + 2, top + s * 0.2};
	polygon(head, 3, g);
}
static void draw_band(void) {
	double y = BAND_Y;
	fill_rect(0, y, DW, BAND_H, WHITE);
	hot_plain(HOT_BAND, 0, y, DW, BAND_H);   /* (a tap between its controls stays in it) */
	hline(0, DW, y + BAND_H - 2, 2, BLACK);
	char info[160], tb[96], pc[64];
	int s = -1, ch = rd_rchapter;
	double knob;
	if (rd_scrubbing) {   /* (where the finger is: the page there, and its section) */
		double g;
		knob = scrub_f, ch = rd_chapter_at(scrub_f, &g);
		if (ch == rd_rchapter && rd_rlay) {
			int p = rd_page_at(g);
			s = page_info(p, info, sizeof(info));
			snprintf(pc, sizeof(pc), "%d%%", (int)(rd_frac_at(ch, (p + 1.0) / rd_npages()) * 100 + 0.5));
		} else {
			s = sec_at_frac(ch, g);
			info[0] = 0;
			snprintf(pc, sizeof(pc), "%d%% of the book", (int)(scrub_f * 100 + 0.5));
		}
	} else {
		knob = rd_frac_at(rd_rchapter, (rd_rpage + 0.5) / rd_npages());
		s = page_info(rd_rpage, info, sizeof(info));
		snprintf(pc, sizeof(pc), "%d%%", (int)(rd_book_frac() * 100 + 0.5));
	}
	const char *title = s >= 0 ? rd_toc[s].title : "";
	if (!title[0]) {
		if (rd_nchapters > 1) snprintf(tb, sizeof(tb), "Section %d of %d", ch + 1, rd_nchapters);
		else snprintf(tb, sizeof(tb), "%s", rd_rtitle);
		title = tb;
	}
	/* ‹ the section › */
	int secs = rd_has_sections(), prev = secs ? rd_sec_prev() >= 0 : rd_rchapter > 0, next = secs ? rd_sec_next() >= 0 : rd_rchapter + 1 < rd_nchapters;
	if (prev) { text_box(SEMI, 16, MARGIN, y + 6, 60, 56, CENTRE, BLACK, "‹"); hot(HOT_PREVCH, MARGIN - 14, y + 2, 84, 64, 0); }
	if (next) { text_box(SEMI, 16, DW - MARGIN - 60, y + 6, 60, 56, CENTRE, BLACK, "›"); hot(HOT_NEXTCH, DW - MARGIN - 70, y + 2, 84, 64, 0); }
	text_box(SEMI, 10.5, MARGIN + 70, y + 6, DW - 2 * MARGIN - 140, 56, CENTRE, BLACK, title);
	/* the slider: the track, the part read black, a tick at each section (only the top level's where they'd crowd) */
	double kx = track_x(knob);
	scrub_kx = kx;
	line(TRACK_X0, TRACK_Y, TRACK_X1, TRACK_Y, 4, LIGHT);
	line(TRACK_X0, TRACK_Y, kx, TRACK_Y, 6, BLACK);
	ticks_place();
	int nt = 0, top = 0;
	for (int i = 0; tick_f && i < rd_ntoc; i++)
		if (tick_f[i] >= 0) nt++, top += !rd_toc[i].level;
	int maxt = (int)((TRACK_X1 - TRACK_X0) / 7);
	for (int i = 0; tick_f && i < rd_ntoc && (nt <= maxt || top <= maxt); i++) {
		if (tick_f[i] < 0 || (nt > maxt && rd_toc[i].level)) continue;
		double tx = track_x(tick_f[i]), th = rd_toc[i].level ? 8 : 12;
		line(tx, TRACK_Y - th, tx, TRACK_Y + th, 2, tx <= kx ? BLACK : GRAY);
	}
	disc(kx, TRACK_Y, 17, BLACK);
	disc(kx, TRACK_Y, 11, WHITE);
	hot_plain(HOT_SCRUB, 0, TRACK_Y - 30, DW, 60);
	/* where: the page in its section, the book's % */
	char where[240];
	if (info[0]) snprintf(where, sizeof(where), "%s  ·  %s", info, pc);
	else snprintf(where, sizeof(where), "%s", pc);
	text_box(SANS, 8.5, MARGIN, y + 110, DW - 2 * MARGIN, 32, CENTRE, rd_scrubbing ? BLACK : DARK, where);
	if (rd_scrubbing || !back_shown()) return;
	/* Back to where the last jump came from, under the band at the right */
	char b[40];
	snprintf(b, sizeof(b), "Back to %d%%", rd_back.pct);
	double bh = 56, tw = text_w(SEMI, 9.5, b), bw = tw + 76, bx = DW - MARGIN - bw, by = y + BAND_H + 14;
	round_rect(bx - 10, by - 10, bw + 20, bh + 20, bh / 2 + 10, WHITE);   /* (clear of the page's words) */
	round_frame(bx, by, bw, bh, bh / 2, 2.5, BLACK);
	back_arrow(bx + 32, by + bh / 2, 30, BLACK);
	text_box(SEMI, 9.5, bx + 56, by, tw + 4, bh, LEFT, BLACK, b);
	hot(HOT_JUMPBACK, bx - 8, by - 8, bw + 16, bh + 16, bh / 2);
}
static void scrub_frame(int wf) {   /* the band only */
	draw_band();
	update_free(drect(0, BAND_Y, DW, BAND_H), wf);
}
static int scrub_event(const Ev *e) {   /* the menu's slider; 1 = the event was its */
	if (e->type == EV_DOWN && e->hot == HOT_SCRUB) {
		touch_owned = 1, rd_scrubbing = 1, scrub_f = track_f(e->x), scrub_moved = now_ms(), scrub_clean = 0;
		reader_screen.tick_ms = 100;   /* (to see the finger come to rest) */
		scrub_frame(WF_DU);
		return 1;
	}
	if (!rd_scrubbing) return 0;
	if (e->type == EV_MOVE) {
		scrub_f = track_f(e->x);
		if (fabs(track_x(scrub_f) - scrub_kx) < 4) return 1;   /* (too little to show) */
		scrub_moved = now_ms(), scrub_clean = 0;
		scrub_frame(WF_DU);
		return 1;
	}
	if (e->type == EV_UP) {
		rd_scrubbing = 0;
		scrub_f = track_f(e->x);
		int was_ch = rd_rchapter, was_pg = rd_rpage;
		rd_jump_mark();
		go_frac(scrub_f);
		logm("reader: slid to %.1f%%: chapter %d page %d (was chapter %d page %d)", scrub_f * 100, rd_rchapter + 1, rd_rpage + 1,
		     was_ch + 1, was_pg + 1);
		redraw(rd_rchapter != was_ch ? RD_FULL : RD_FAST);
		return 1;
	}
	return e->type == EV_HOLD;
}
void rd_scrub_rest(void) {   /* (the tick) the finger has stopped: the band once more, in grey */
	if (!rd_scrubbing || scrub_clean || now_ms() - scrub_moved < SCRUB_REST_MS || redraw_pending() || top() != &reader_screen) return;
	scrub_clean = 1;
	scrub_frame(WF_GL16);
}
static void section_step(int d) {   /* the band's ‹ ›: the section before or after (a book without Contents: chapters) */
	int i = d < 0 ? rd_sec_prev() : rd_sec_next();
	if (i < 0 && (rd_has_sections() || rd_rchapter + d < 0 || rd_rchapter + d >= rd_nchapters)) return;
	rd_jump_mark();
	if (i >= 0) rd_go_section(i);
	else rd_open_chapter(rd_rchapter + d, 0, -1), rd_save_state();
}
static void scrub_preview(double f, int held) {
	rd_menu = 1;
	if (held) { rd_scrubbing = 1, scrub_f = f; return; }
	rd_jump_mark();
	go_frac(f);
}

/* ---- the menu and the Aa sheet ------------------------------------------------ */
/* a row of choices, the chosen one black; FONTS (or NULL) draws each label in its own face */
static void icon_button(int id, double x, double y, double s) {
	round_frame(x, y, s, s, 16, 2.5, BLACK);
	hot(id, x, y, s, s, 16);
}
static void draw_menu(void) {
	/* the top bar: back, title, then Aa | Contents | Light | Listen (or Chat when no voice is available) */
	fill_rect(0, 0, DW, BAR_H, WHITE);
	hline(0, DW, BAR_H - 2, 2, BLACK);
	hot(HOT_BACK, 8, 10, 104, BAR_H - 20, 18);
	line(50, 28, 32, 44, 5, BLACK);
	line(32, 44, 50, 60, 5, BLACK);
	double s = 64, gap = 14, x = DW - MARGIN - 4 * s - 3 * gap, y = (BAR_H - s) / 2;
	text_box(SEMI, 13, 76, 0, x - 76 - 16, BAR_H, LEFT, BLACK, rd_rtitle);
	icon_button(HOT_AA, x, y, s);
	text_box(SERIF, 13, x, y, s, s, CENTRE, BLACK, "Aa");
	x += s + gap;
	icon_button(HOT_CONTENTS, x, y, s);
	icon_tool("ls", x + s / 2, y + s / 2, s * 0.46, BLACK);
	x += s + gap;
	icon_button(HOT_RLIGHT, x, y, s);
	icon_sun(x + s / 2, y + s / 2, s * 0.6, BLACK);
	x += s + gap;
	if (reader_tts_cmd) {
		if (rd_listening) round_rect(x, y, s, s, 16, BLACK);   /* (on: filled) */
		icon_button(HOT_LISTEN, x, y, s);
		icon_speaking_head(x + s / 2, y + s / 2, s * 0.66, rd_listening ? WHITE : BLACK);
	} else {
		icon_button(HOT_ASK, x, y, s);
		icon_bot_head(x + s / 2, y + s / 2, s * 0.62, BLACK);   /* (BookChat) */
	}
	/* under the top bar: ‹ section › and the scrubber band; while listening, the player row at the bottom */
	draw_band();
	if (rd_listening) draw_player();
}
/* a slider of N stops at SEL (the knob), with what it means at both ends; its row is hot ID */
#define KNOB 20.0
static void slider(int id, double x, double y, double w, double h, int n, int sel, const char *lo, const char *hi, int lo_f,
		   int hi_f, double lo_pt, double hi_pt) {
	double rd_lw = 46, tx0 = x + rd_lw + KNOB, tx1 = x + w - rd_lw - KNOB, cy = y + h / 2;
	text_box(lo_f, lo_pt, x, y, rd_lw, h, CENTRE, BLACK, lo);
	text_box(hi_f, hi_pt, x + w - rd_lw, y, rd_lw, h, CENTRE, BLACK, hi);
	double kx = tx0 + (tx1 - tx0) * sel / (n > 1 ? n - 1 : 1);
	line(tx0, cy, tx1, cy, 4, LIGHT);
	line(tx0, cy, kx, cy, 6, BLACK);
	for (int i = 0; i < n; i++) disc(tx0 + (tx1 - tx0) * i / (n - 1), cy, 4, i <= sel ? BLACK : GRAY);
	disc(kx, cy, KNOB, BLACK);
	disc(kx, cy, KNOB - 5, WHITE);
	hot(id, x + rd_lw, y, w - 2 * rd_lw, h, 0);
}
static int slider_stop(double ex, double x, double w, int n) {   /* the stop nearest a finger at EX */
	double rd_lw = 46, tx0 = x + rd_lw + KNOB, tx1 = x + w - rd_lw - KNOB;
	int i = (int)lround((ex - tx0) / (tx1 - tx0) * (n - 1));
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}
static int pt_index(void) {
	int i = 0;
	for (int k = 0; k < NPT; k++) if (RD_PT_STEPS[k] <= rd_rs.pt + 0.01) i = k;
	return i;
}
#define SHEET_LX (MARGIN + 6)
#define SHEET_CX (MARGIN + 170)
#define SHEET_CW (DW - MARGIN - SHEET_CX)
static double sheet_row_y(int r) { return DH - SHEET_H + 6 + r * SHEET_ROW; }
static void draw_size_row(void) {
	double y = sheet_row_y(0), h = DH < 900 ? 54.0 : 60.0;
	char v[24];
	fill_rect(0, y - 8, DW, SHEET_ROW, WHITE);
	snprintf(v, sizeof(v), "Size %g", rd_rs.pt);
	text_box(SANS, 10, SHEET_LX, y, 160, h, LEFT, DARK, v);
	int f = rd_rs.serif ? SERIF : SANS;
	slider(HOT_SIZE, SHEET_CX, y, SHEET_CW, h, NPT, pt_index(), "A", "A", f, f, 8, 15);
}
static void draw_bold_row(void) {
	double y = sheet_row_y(1), h = DH < 900 ? 54.0 : 60.0;
	char v[24];
	fill_rect(0, y - 8, DW, SHEET_ROW, WHITE);
	if (rd_rs.bold) snprintf(v, sizeof(v), "Bold %d", rd_rs.bold);
	else snprintf(v, sizeof(v), "Bold off");
	text_box(SANS, 10, SHEET_LX, y, 160, h, LEFT, DARK, v);
	int f = rd_rs.serif ? SERIF : SANS;
	slider(HOT_BOLD, SHEET_CX, y, SHEET_CW, h, NBOLD, rd_rs.bold, "a", "a", f, rd_rs.serif ? SERIF_B : BOLD, 12, 12);
}
static void draw_sheet(void) {
	double y0 = DH - SHEET_H;
	fill_rect(0, y0 - 24, DW, SHEET_H + 24, WHITE);
	round_rect(0, y0 - 24, DW, 48, 24, WHITE);
	hline(0, DW, y0 - 24, 2, BLACK);
	hot(HOT_SHEET, 0, y0 - 24, DW, SHEET_H + 24, 0);   /* (taps between the controls stay in the sheet) */
	draw_size_row();
	draw_bold_row();
	double lx = SHEET_LX, cx = SHEET_CX, cw = SHEET_CW, h = DH < 900 ? 54.0 : 60.0, y = sheet_row_y(2);
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Font");
	static const char *fl[] = {"Sans", "Serif"};
	static const int ff[] = {SANS, SERIF};
	segmented_pill(HOT_FONT0, cx, y, cw, h, fl, ff, 2, rd_rs.serif);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Spacing");
	static const char *sl[] = {"Tight", "Normal", "Loose"};
	segmented_pill(HOT_SPACING0, cx, y, cw, h, sl, NULL, 3, rd_rs.spacing);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Margins");
	static const char *ml[] = {"Narrow", "Normal", "Wide"};
	segmented_pill(HOT_MARGIN0, cx, y, cw, h, ml, NULL, 3, rd_rs.margin);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Align");
	static const char *jl[] = {"Left", "Justified"};
	segmented_pill(HOT_JUSTIFY0, cx, y, cw, h, jl, NULL, 2, rd_rs.justify);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "View");
	static const char *ol[] = {"Landscape", "Right hand", "Left hand"};
	int cur_or = os_display_orient();
	int osel = cur_or == OS_ORIENT_PORTRAIT_RH ? 1 : cur_or == OS_ORIENT_PORTRAIT_LH ? 2 : 0;
	segmented_pill(HOT_ORIENT0, cx, y, cw, h, ol, NULL, 3, osel);
}

/* the chrome around the page: title centred at the top, % at top right, hairline progress along the top edge, and
 * at the bottom either the listening controls (volume, speed, wide pause|resume) or the Read Along pill */
static const RowHots F_ROW = {HOT_FVOLDOWN, HOT_FVOLUP, HOT_FSLOWER, HOT_FFASTER, 0, 0, HOT_FPLAY};
#define F_ROW_Y (DH - FOOT_TALL / 2)   /* (the pills DH-78…DH-14) */
static void draw_footer(void) {
	char pc[16];
	snprintf(pc, sizeof(pc), "%d%%", (int)(rd_book_frac() * 100 + 0.5));
	double m = RD_MARGINS[rd_rs.margin];
	text_box(SANS, 7.5, DW / 2 - 200, 6, 400, 30, CENTRE, GRAY, rd_rtitle);   /* top, centred: book title */
	text_box(SANS, 7.5, DW - m - 90, 6, 90, 30, RIGHT, GRAY, pc);   /* top right: percent read */
	/* ambient reading progress: a hairline along the top edge, filled to the current position */
	double f = rd_book_frac();
	hline(0, DW, 2, 1.5, LIGHT);
	if (f > 0) fill_rect(0, 0, DW * f, 5, BLACK);
	if (rd_listening) {   /* (with the menu up too: it only adds the rest) */
		rd_bottom_row(F_ROW_Y, &F_ROW);
		return;
	}
	double bx = DW - MARGIN;   /* (the Read Along button's right edge; centred unless there is an error beside it) */
	if (rd_tts_err[0]) text_box(SANS, 7.5, m, reader_tts_cmd ? F_ROW_Y - 15 : FOOT_Y, DW - 2 * m - (reader_tts_cmd ? 300 : 0), 30,
				 LEFT, DARK, rd_tts_err);
	if (!reader_tts_cmd || rd_listening) return;
	/* Read Along pill while reading silently */
	double bw = 268, hh = PLAYER_ROW_H, x = rd_tts_err[0] ? bx - bw : (DW - bw) / 2;
	round_frame(x, F_ROW_Y - hh / 2, bw, hh, hh / 2, 2.5, BLACK);
	icon_speaking_head(x + 46, F_ROW_Y, 44, BLACK);
	text_box(SEMI, 10.5, x + 78, F_ROW_Y - 25, bw - 94, 50, LEFT, BLACK, "Read Along");
	hot(HOT_FREADALONG, x - 12, F_ROW_Y - hh / 2 - 4, bw + 24, DH - (F_ROW_Y - hh / 2 - 4), hh / 2);
}
void rd_footer_refresh(void) {   /* only the footer, GL16 */
	rd_play_drawn = rd_listening;
	if (redraw_pending()) return;
	fill_rect(0, DH - FOOT_REPAINT, DW, FOOT_REPAINT, WHITE);   /* (below the page's text: it ends at DH-84) */
	draw_footer();
	update(drect(0, DH - FOOT_REPAINT, DW, FOOT_REPAINT), WF_GL16, 0);
}
static int footer_tap(const Ev *e) {   /* reading, listening: the footer's controls; 1 = handled */
	if (e->hot == HOT_FREADALONG && !rd_listening) { rd_listen_start(); redraw(RD_FAST); return 1; }
	if (!rd_listening) return 0;
	if (rd_volume_tap(e, F_ROW_Y, &F_ROW)) return 1;
	switch (e->hot) {
	case HOT_FSLOWER: case HOT_FFASTER: rd_listen_rate(e->hot == HOT_FFASTER ? 1 : -1); break;
	case HOT_FPAUSE: if (rd_listening == 1) rd_listen_pause(1); break;
	case HOT_FPLAY: if (rd_listening != 1) rd_listen_pause(0); break;
	default: return 0;
	}
	rd_footer_refresh();
	return 1;
}
static void reader_draw(void) {
	clear_screen(WHITE);
	rd_play_drawn = rd_listening;
	if (!rd_rlay) {
		header(rd_rtitle[0] ? rd_rtitle : "Reader", NULL, 0);
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, rd_rmsg[0] ? rd_rmsg : "Loading…");
		return;
	}
	text_bold = rd_rs.bold;
	layout_draw(rd_rlay, rd_rpage + 1);
	text_bold = 0;
	if (rd_listening) rd_draw_underline();
	draw_footer();   /* top title/%, progress hairline, and bottom controls or Read Along pill */
	if (rd_menu == 1) draw_menu();
	if (rd_menu == 2) draw_sheet();
}
/* the Aa sheet's sliders: the knob follows the finger (only its row redrawn, DU); the page is laid out
 * again when the finger lifts. 1 = the event was the slider's. */
static int sliding;   /* 0, HOT_SIZE or HOT_BOLD */
static int drag_slider(const Ev *e) {
	if (e->type == EV_DOWN && (e->hot == HOT_SIZE || e->hot == HOT_BOLD)) sliding = e->hot, touch_owned = 1;
	if (!sliding) return 0;
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP) {
		int bold = sliding == HOT_BOLD, i = slider_stop(e->x, SHEET_CX, SHEET_CW, bold ? NBOLD : NPT);
		int was = bold ? rd_rs.bold : pt_index();
		if (i != was) {
			if (bold) rd_rs.bold = i, draw_bold_row();
			else rd_rs.pt = RD_PT_STEPS[i], draw_size_row();
			double y = sheet_row_y(bold ? 1 : 0);
			update(drect(0, y - 8, DW, SHEET_ROW), WF_DU, 0);
		}
		if (e->type == EV_UP) {
			sliding = 0;
			rd_save_settings();
			if (!bold) rd_relayout();
			redraw(RD_FAST);
		}
		return 1;
	}
	return e->type == EV_TAP || e->type == EV_HOLD || e->type == EV_SWIPE;   /* (the end of the same touch) */
}
static int rd_saved_orient;
static void set_menu(int m) {
	if (m != rd_menu && (m == 1 || m == 0)) menu_jumped = 0;   /* (a visit begins or ends: the next jump marks Back afresh) */
	if (m != 1) rd_scrubbing = 0;
	rd_menu = m;
	redraw(RD_FAST);
}
static void reader_event(const Ev *e) {
	/* a touch that began on a slider stays owned until lift, so a long slide isn't also delivered as a swipe that
	 * closes the menu or Aa sheet */
	if (e->type == EV_DOWN) touch_owned = 0;
	if (!rd_rlay) {   /* while showing "Loading…" or an error under a header, allow leaving via ‹ */
		if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
		return;
	}
	if (rd_menu == 1 && scrub_event(e)) return;
	if (touch_owned && (e->type == EV_TAP || e->type == EV_SWIPE || e->type == EV_HOLD)) return;
	if (e->type == EV_KEY) {
		if (rd_menu) { set_menu(0); return; }
		rd_turn(!strcmp(e->key, "pageup") ? -1 : 1);
		return;
	}
	if (e->type == EV_SWIPE) {
		if (rd_menu) { set_menu(0); return; }
		rd_turn(e->dir == 'l' || e->dir == 'u' ? 1 : -1);
		return;
	}
	if (rd_menu == 2 && drag_slider(e)) return;
	if (e->type != EV_TAP) return;
	if (rd_menu == 1) {
		if (footer_tap(e)) return;   /* (the footer's controls, the same with the menu up; Read Along too) */
		switch (e->hot) {
		case HOT_BACK: pop(); return;
		case HOT_LISTEN:
			if (rd_listening) rd_listen_stop(), rd_set_foot(0);
			else rd_listen_start();
			set_menu(0);
			return;
		case HOT_TOPLAYER: rd_menu = 0; push(&rd_player_screen); return;
		case HOT_VOICE: rd_menu = 1; push(&rd_voice_screen); return;
		case HOT_ASK:
			rd_menu = 0;
			rd_listen_pause(1);   /* (the Agent's turn: the voice waits; play goes on from the menu) */
			rd_save_state();
			if (reader_from_chat) pop();   /* (opened from that chat's Read ›: back to it, not a new one on top) */
			else {
				rd_saved_orient = os_display_orient();
				if (rd_saved_orient != OS_ORIENT_LANDSCAPE) os_display_set_orient(OS_ORIENT_LANDSCAPE);
				chat_about_pick(rd_rdir, rd_rtitle);
			}
			return;
		case HOT_RLIGHT: rd_menu = 0; push(&rd_light_screen); return;   /* (the Light panel, as the player's) */
		case HOT_CONTENTS: rd_menu = 0; rd_toc_resume = rd_listening == 1; rd_listen_pause(1); push(&reader_toc_screen); return;
		case HOT_AA: set_menu(2); return;
		case HOT_PREVCH: case HOT_NEXTCH: section_step(e->hot == HOT_NEXTCH ? 1 : -1); set_menu(1); return;
		case HOT_JUMPBACK: go_back(); set_menu(1); return;
		case HOT_BAND: case HOT_SCRUB: return;
		default: set_menu(0); return;   /* a tap on the page closes the menu */
		}
	}
	if (rd_menu == 2) {
		int h = e->hot, changed = 1;
		if (h == HOT_SIZE || h == HOT_BOLD) return;   /* (the sliders: drag_slider) */
		if (h >= HOT_FONT0 && h < HOT_FONT0 + 2) rd_rs.serif = h - HOT_FONT0;
		else if (h >= HOT_SPACING0 && h < HOT_SPACING0 + 3) rd_rs.spacing = h - HOT_SPACING0;
		else if (h >= HOT_MARGIN0 && h < HOT_MARGIN0 + 3) rd_rs.margin = h - HOT_MARGIN0;
		else if (h >= HOT_JUSTIFY0 && h < HOT_JUSTIFY0 + 2) rd_rs.justify = h - HOT_JUSTIFY0;
		else if (h >= HOT_ORIENT0 && h < HOT_ORIENT0 + 3) {
			int idx = h - HOT_ORIENT0;
			int want = idx == 1 ? OS_ORIENT_PORTRAIT_RH : idx == 2 ? OS_ORIENT_PORTRAIT_LH : OS_ORIENT_LANDSCAPE;
			if (os_display_orient() != want) {
				os_display_set_orient(want);
				rd_relayout();
				redraw(RD_FLASH);
			}
			return;
		}
		else if (h == HOT_SHEET) return;
		else { set_menu(0); return; }   /* a tap above the sheet closes it */
		if (changed) rd_save_settings(), rd_relayout(), redraw(RD_FAST);
		return;
	}
	if (footer_tap(e)) return;
	/* reading: the left third back, the right third forward, the middle opens the menu */
	if (e->x < DW * 0.3) rd_turn(-1);
	else if (e->x > DW * 0.7) rd_turn(1);
	else set_menu(1);
}
static void reader_resume(void) {
	rd_scrubbing = 0, menu_jumped = 0;
	if (rd_saved_orient && rd_saved_orient != os_display_orient()) {
		os_display_set_orient(rd_saved_orient);
		rd_saved_orient = 0;
		if (rd_rlay) rd_relayout();
	}
}   /* preserve menu across overlays like Voice */
int reader_from_chat;   /* opened from BookChat's book bar (Read ›): Ask goes back to that chat */
static void reader_leave(void) {
	rd_saved_orient = 0;
	if (os_display_orient() != OS_ORIENT_LANDSCAPE) os_display_set_orient(OS_ORIENT_LANDSCAPE);
	rd_listen_stop();
	rd_tts_kill();
	rd_ofl_close();
	rd_foot_tall = 0;
	reader_cover[0] = reader_author[0] = 0;
	rd_tts_err[0] = 0;
	reader_from_chat = 0;
	rd_save_state();
	rd_free_reading();
	rd_back.on = 0, rd_scrubbing = 0;
	free(tick_f), tick_f = NULL, tick_gen = -1;
	free(rd_toc), rd_toc = NULL, rd_ntoc = 0;
	free(rd_csize), rd_csize = NULL, rd_ctotal = 0;
	rd_rdir[0] = 0, rd_rsha[0] = 0;
}

/* ---- the table of contents ---------------------------------------------------- */
static int toc_page;
static int toc_pages(void) { return rd_ntoc ? (rd_ntoc + TOC_PER - 1) / TOC_PER : 1; }
static void toc_enter(void) {   /* open at the section shown */
	int cur = rd_sec_here();
	toc_page = (cur > 0 ? cur : 0) / TOC_PER;
}
void rd_toc_draw(void) {
	clear_screen(WHITE);
	header("Contents", NULL, 0);
	if (!rd_ntoc) { text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "This book has no table of contents."); return; }
	int first = toc_page * TOC_PER, cur = rd_sec_here();
	for (int i = 0; i < TOC_PER && first + i < rd_ntoc; i++) {
		TocE *t = &rd_toc[first + i];
		double y = LIST_Y + i * TOC_ROW;
		int here = first + i == cur;
		if (here) round_rect(MARGIN, y + 12, 6, TOC_ROW - 24, 3, BLACK);   /* where you are */
		double ind = (t->level > 3 ? 3 : t->level) * 24;
		text_box(here ? SEMI : SANS, 9.5, MARGIN + 20 + ind, y, DW - 2 * MARGIN - 20 - ind, TOC_ROW, LEFT, t->level ? DARK : BLACK,
			 t->title);
		if (i + 1 < TOC_PER && first + i + 1 < rd_ntoc) hline(MARGIN + 20, DW - MARGIN, y + TOC_ROW, 1, LIGHT);
		hot(HOT_TOC0 + i, MARGIN, y, DW - 2 * MARGIN, TOC_ROW, 0);
	}
	pager(PAGER_Y, toc_page, toc_pages());
}
void rd_toc_event(const Ev *e) {
	if (pager_event(e, &toc_page, toc_pages(), PG_WRAP | PG_POP1)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { if (rd_toc_resume) rd_listen_pause(0); rd_toc_resume = 0; pop(); return; }
	if (e->hot >= HOT_TOC0 && e->hot < HOT_TOC0 + TOC_PER) {
		int i = toc_page * TOC_PER + (e->hot - HOT_TOC0);
		if (i < rd_ntoc && rd_toc[i].chapter >= 0) {
			rd_jump_mark();
			rd_go_section(i);
			if (rd_toc_resume) rd_listen_pause(0);   /* (it was playing when Contents opened: on from the section) */
			rd_toc_resume = 0;
			pop();
			redraw(RD_FULL);
		}
	}
}


/* ---- screens ------------------------------------------------------------------ */
Screen reader_screen = {.name = "reader", .enter = reader_enter, .draw = reader_draw, .event = reader_event,
			.tick = reader_tick, .resume = reader_resume, .leave = reader_leave, .moves = 1};
Screen reader_toc_screen = {.name = "reader_toc", .enter = toc_enter, .draw = rd_toc_draw, .event = rd_toc_event};

/* ---- Genie (`✦`) Settings for Read Along ------------------------------------------------------------------------ */
enum {
	HOT_RDS_FONT0    = SETTING_HOT0,
	HOT_RDS_SPACE0   = SETTING_HOT0 + 5,
	HOT_RDS_MARGIN0  = SETTING_HOT0 + 10,
	HOT_RDS_ALIGN0   = SETTING_HOT0 + 15,
	HOT_RDS_EXPR     = SETTING_HOT0 + 20,
	HOT_RDS_DIM      = SETTING_HOT0 + 21,
	HOT_RDS_AUTO     = SETTING_HOT0 + 22,
};
double reader_settings(double y) {
	static const char *const FL[] = {"Sans", "Serif"};
	static const char *const SL[] = {"Tight", "Normal", "Loose"};
	static const char *const ML[] = {"Narrow", "Normal", "Wide"};
	static const char *const JL[] = {"Left", "Justified"};
	if (!rd_rdir[0]) rd_load_settings();
	y = setting_section(y, "PAGE LAYOUT");
	y = setting_choice(y, "Font", FL, 2, rd_rs.serif, HOT_RDS_FONT0);
	y = setting_choice(y, "Line spacing", SL, 3, rd_rs.spacing, HOT_RDS_SPACE0);
	y = setting_choice(y, "Margins", ML, 3, rd_rs.margin, HOT_RDS_MARGIN0);
	y = setting_choice(y, "Alignment", JL, 2, rd_rs.justify, HOT_RDS_ALIGN0);
	y = setting_section(y, "LISTEN & DISPLAY");
	y = setting_switch(y, HOT_RDS_EXPR, "Expressive voices", "Natural pauses, tone, and character voices", rd_rs.expr);
	y = setting_switch(y, HOT_RDS_DIM, "Playback dimming", "Fades frontlight down while listening", rd_rs.dark);
	y = setting_switch(y, HOT_RDS_AUTO, "Auto sleep screen", "Locks touch onto the sleep screen after idle timeout", awake_listen_doze());
	return y;
}
int reader_settings_tap(const Ev *e) {
	int relayout = 0;
	if (e->hot >= HOT_RDS_FONT0 && e->hot < HOT_RDS_FONT0 + 2) rd_rs.serif = e->hot - HOT_RDS_FONT0, relayout = 1;
	else if (e->hot >= HOT_RDS_SPACE0 && e->hot < HOT_RDS_SPACE0 + 3) rd_rs.spacing = e->hot - HOT_RDS_SPACE0, relayout = 1;
	else if (e->hot >= HOT_RDS_MARGIN0 && e->hot < HOT_RDS_MARGIN0 + 3) rd_rs.margin = e->hot - HOT_RDS_MARGIN0, relayout = 1;
	else if (e->hot >= HOT_RDS_ALIGN0 && e->hot < HOT_RDS_ALIGN0 + 2) rd_rs.justify = e->hot - HOT_RDS_ALIGN0, relayout = 1;
	else if (e->hot == HOT_RDS_EXPR) rd_rs.expr = !rd_rs.expr;
	else if (e->hot == HOT_RDS_DIM) rd_rs.dark = !rd_rs.dark, rd_pl_light_sync();
	else if (e->hot == HOT_RDS_AUTO) { awake_set_listen_doze(!awake_listen_doze()); redraw(RD_FAST); return 1; }
	else return 0;
	rd_save_settings();
	if (relayout && rd_rlay) rd_relayout();
	redraw(RD_FAST);
	return 1;
}

