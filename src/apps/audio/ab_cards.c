/*
 * ab_cards.c — Contents/Bookmarks screen, sleep timer, audio effects, No headphones,
 * book actions, source picker, and Wi-Fi/ownnet Add audiobooks screen.
 */
#include "ab_int.h"

/* ---- Contents | Bookmarks ------------------------------------------------------------------------------------------- */
#define C_TOP (HEADER_H + 100)
#define C_ROW 76.0
#define C_PER ((int)((DH - 76 - C_TOP) / C_ROW))
static int c_tab, c_page;
static struct { int file; double ms; long when; char note[300], label[420], clip[96]; } mk[200];
static int nmk;
int ab_marks_load(void) {
	char p[1200], line[1200], *f[6];
	nmk = 0;
	ab_marks_path(p, sizeof(p));
	FILE *fp = fopen(p, "r");
	while (fp && nmk < 200 && fgets(line, sizeof(line), fp)) {
		int n = player_mark_fields(line, f, 6);
		if (n < 3) continue;
		mk[nmk].file = atoi(f[0]), mk[nmk].ms = atof(f[1]), mk[nmk].when = atol(f[2]);
		snprintf(mk[nmk].note, sizeof(mk[0].note), "%s", n > 3 ? f[3] : "");
		snprintf(mk[nmk].label, sizeof(mk[0].label), "%s", n > 4 ? f[4] : "");
		snprintf(mk[nmk].clip, sizeof(mk[0].clip), "%s", n > 5 ? f[5] : "");
		if (ab_pb.nf == 1 && mk[nmk].file > 0 && mk[nmk].file < ab_pb.nch) mk[nmk].ms += ab_pb.ch[mk[nmk].file].ms, mk[nmk].file = 0;
		if (mk[nmk].file >= 0 && mk[nmk].file < ab_pb.nf) nmk++;
	}
	if (fp) fclose(fp);
	return nmk;
}
static void marks_save(void) {
	char p[1200];
	ab_marks_path(p, sizeof(p));
	FILE *f = fopen(p, "w");
	for (int i = 0; f && i < nmk; i++) fprintf(f, "%d\t%.0f\t%ld\t%s\t%s\t%s\n", mk[i].file, mk[i].ms, mk[i].when, mk[i].note, mk[i].label, mk[i].clip);
	if (f) fclose(f);
}
enum { HOT_TAB0 = 900, HOT_CROW0 = 1000, HOT_MROW0 = 2000, HOT_MDEL0 = 3000 };
static int c_chaps(void) { return ab_pb_open && ab_pb.nch > 0; }   /* (a podcast's chapters: its first tab, Chapters) */
static int c_tabs(void) { return !ab_host || c_chaps(); }   /* (a host's episode without chapters: Bookmarks alone, no tabs) */
static int c_pages(void) {
	int n = c_tab ? nmk : !ab_pb_open ? 0 : c_chaps() ? ab_pb.nch : ab_pb.nf;
	return n ? (n + C_PER - 1) / C_PER : 1;
}
static void c_draw(void) {
	clear_screen(WHITE);
	if (!c_tabs()) c_tab = 1;
	const char *t0 = c_chaps() ? "Chapters" : "Contents";
	header(c_tab ? "Bookmarks" : t0, NULL, 0);
	const char *TL[] = {t0, "Bookmarks"};
	if (c_tabs()) segmented_pill(HOT_TAB0, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 60, TL, NULL, 2, c_tab);
	if (!ab_pb_open) return;
	if (c_page >= c_pages()) c_page = c_pages() - 1;
	int i0 = c_page * C_PER;
	if (!c_tab && c_chaps()) {   /* (each chapter, where it starts; the one playing marked) */
		int now = ab_ch_now();
		for (int k = 0; k < C_PER && i0 + k < ab_pb.nch; k++) {
			int i = i0 + k;
			double y = C_TOP + k * C_ROW;
			char t[24];
			fmt_clock(ab_pb.ch[i].ms, t, sizeof(t));
			if (i == now) round_rect(MARGIN, y + 16, 6, C_ROW - 32, 3, BLACK);
			text_box(i == now ? SEMI : SANS, 10, MARGIN + 20, y, DW - 2 * MARGIN - 160, C_ROW, LEFT, BLACK, ab_pb.ch[i].name);
			text_box(SANS, 9, DW - MARGIN - 130, y, 130, C_ROW, RIGHT, GRAY, t);
			hline(MARGIN + 20, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_CROW0 + i, MARGIN, y, DW - 2 * MARGIN, C_ROW, 0);
		}
	} else if (!c_tab) {
		for (int k = 0; k < C_PER && i0 + k < ab_pb.nf; k++) {
			int i = i0 + k;
			double y = C_TOP + k * C_ROW;
			char t[24];
			fmt_clock(ab_pb.f[i].ms, t, sizeof(t));
			if (i == ab_pb.file) round_rect(MARGIN, y + 16, 6, C_ROW - 32, 3, BLACK);   /* (the one playing) */
			text_box(i == ab_pb.file ? SEMI : SANS, 10, MARGIN + 20, y, DW - 2 * MARGIN - 160, C_ROW, LEFT, BLACK, ab_pb.f[i].name);
			text_box(SANS, 9, DW - MARGIN - 130, y, 130, C_ROW, RIGHT, GRAY, t);
			hline(MARGIN + 20, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_CROW0 + i, MARGIN, y, DW - 2 * MARGIN, C_ROW, 0);
		}
	} else if (!nmk) text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "No bookmarks yet");
	else
		for (int k = 0; k < C_PER && i0 + k < nmk; k++) {
			int i = nmk - 1 - (i0 + k);   /* (newest first) */
			double y = C_TOP + k * C_ROW;
			char t[24], d[32], l[300];
			fmt_clock(mk[i].ms, t, sizeof(t));
			time_t w = (time_t)mk[i].when;
			strftime(d, sizeof(d), "%b %d", localtime(&w));
			int ci = ab_pb.nch > 0 && mk[i].file == 0 ? ab_ch_at(mk[i].ms) : -1;
			snprintf(l, sizeof(l), "%s  ·  %s", ci >= 0 ? ab_pb.ch[ci].name : ab_pb.f[mk[i].file].name, t);
			if (mk[i].note[0]) {   /* (its note under it) */
				char nt[300];
				snprintf(nt, sizeof(nt), "%s", mk[i].note);
				fit_text(nt, sizeof(nt), SANS, 8.5, DW - 2 * MARGIN - 220);
				text_box(SEMI, 10, MARGIN, y + 4, DW - 2 * MARGIN - 220, C_ROW / 2, LEFT, BLACK, l);
				text_box(SANS, 8.5, MARGIN, y + C_ROW / 2 - 2, DW - 2 * MARGIN - 220, C_ROW / 2 - 4, LEFT, DARK, nt);
			} else text_box(SEMI, 10, MARGIN, y, DW - 2 * MARGIN - 220, C_ROW, LEFT, BLACK, l);
			text_box(SANS, 9, DW - MARGIN - 210, y, 130, C_ROW, RIGHT, GRAY, d);
			text_box(SEMI, 13, DW - MARGIN - 60, y, 60, C_ROW, CENTRE, BLACK, "×");
			hline(MARGIN, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_MROW0 + i, MARGIN - 10, y, DW - 2 * MARGIN - 70, C_ROW, 12);
			hot(HOT_MDEL0 + i, DW - MARGIN - 70, y, 80, C_ROW, 12);
		}
	pager(DH - 70, c_page, c_pages());
}
static int mk_del_idx = -1;
static void mk_del_yes(void *ctx) {
	(void)ctx;
	int i = mk_del_idx;
	if (i < 0 || i >= nmk) return;
	logm("audiobooks: a bookmark deleted (file %d at %.0f s)", mk[i].file, mk[i].ms / 1000);
	ab_clip_drop(ab_host ? ab_host->dir : "audiobooks", mk[i].clip);
	memmove(&mk[i], &mk[i + 1], sizeof(mk[0]) * (size_t)(nmk - i - 1));
	nmk--;
	marks_save();
	redraw(RD_FAST);
}
static void c_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h == HOT_TAB0 || h == HOT_TAB0 + 1) { c_tab = h - HOT_TAB0, c_page = 0; redraw(RD_FAST); return; }
	if (pager_event(e, &c_page, c_pages(), PG_WRAP | PG_TAPS)) return;
	if (h >= HOT_CROW0 && h < HOT_CROW0 + (c_chaps() ? ab_pb.nch : ab_pb.nf)) {   /* a chapter: from its start, playing */
		pop();
		if (c_chaps()) logm("audiobooks: chapter %d of %d: %s", h - HOT_CROW0 + 1, ab_pb.nch, ab_pb.ch[h - HOT_CROW0].name);
		if (c_chaps()) ab_go(0, ab_pb.ch[h - HOT_CROW0].ms);
		else ab_go(h - HOT_CROW0, 0);
		if (ab_playing == 2) ab_pause(0);
		else if (!ab_playing) ab_play_book(&ab_pb);
		redraw(RD_FAST);
		return;
	}
	if (h >= HOT_MROW0 && h < HOT_MROW0 + nmk) {   /* a bookmark: from there */
		int i = h - HOT_MROW0;
		pop();
		ab_go(mk[i].file, mk[i].ms);
		if (ab_playing == 2) ab_pause(0);
		else if (!ab_playing) ab_play_book(&ab_pb);
		redraw(RD_FAST);
		return;
	}
	if (h >= HOT_MDEL0 && h < HOT_MDEL0 + nmk) {
		mk_del_idx = h - HOT_MDEL0;
		ui_confirm(e->y, "Delete this bookmark?", "Its note and clip go with it.", "Delete", mk_del_yes, NULL);
	}
}
static void c_enter(void) {
	ab_marks_load();
	if (!c_tabs()) c_tab = 1;   /* (Bookmarks alone) */
	else if (c_chaps()) c_tab = 0;
	c_page = c_tab || !ab_pb_open ? 0 : c_chaps() ? (ab_ch_now() < 0 ? 0 : ab_ch_now()) / C_PER : ab_pb.file / C_PER;
}
Screen audiobook_contents_screen = {.name = "audiobook_contents", .enter = c_enter, .draw = c_draw, .event = c_event,
				    .tick = ab_tick};

/* ---- the cards: sleep timer, light, no headphones, a book's actions ------------------------------------------------- */
static const int SL_MIN[] = {0, 15, 30, 45, 60, -1};
static const char *SL_LABEL[] = {"Off", "15 min", "30 min", "45 min", "1 hour", "End of chapter"};
/* the first choice disables the countdown timer: playback runs to the end of the episode/book and stops without
 * auto-advancing; the Kindle then sleeps immediately if on the sleep screen, or after the normal idle timeout (awake.c) */
static const char *sl_label(int i) { return i ? SL_LABEL[i] : ab_host ? "End of episode" : "End of book"; }
static void sl_moon(double cx, double cy) { ab_icon_moon(cx, cy, 46, BLACK); }
static void sl_sub(char *s, size_t n) {
	if (ab_sleep_eoc >= 0) snprintf(s, n, "Stops at the end of this chapter");
	else if (ab_timer.at > 0) snprintf(s, n, "Stops in %d min", player_timer_mins_left(&ab_timer));
	else snprintf(s, n, "Pauses the %s, then the slate sleeps", ab_host ? "episode" : "book");
}
static void sl_pick(int i, int m) {
	player_timer_set(&ab_timer, m);
	ab_sleep_eoc = m < 0 && ab_pb_open ? (ab_pb.nch > 0 ? ab_ch_now() : ab_pb.file) : -1;
	ab_pl_send("gain %.4f", ab_vol_gain());
	logm("audiobooks: sleep timer %s", sl_label(i));
}
static PlayerSleepCard sl_card(void) {
	return (PlayerSleepCard){.bottom_ref = P_ROW_Y - 60, .h = 470.0, .grid_y = 146.0, .wrap_sub = 0,
				 .moon_icon = sl_moon, .choices = SL_MIN, .nchoices = 6, .current = ab_timer.mins,
				 .label = sl_label, .subtitle = sl_sub, .on_pick = sl_pick};
}
static Rect sl_area(void) { PlayerSleepCard c = sl_card(); return player_sleep_card_area(&c); }
static void sl_draw(void) { PlayerSleepCard c = sl_card(); player_sleep_card_draw(&c); }
static void sl_event(const Ev *e) { PlayerSleepCard c = sl_card(); player_sleep_card_event(&c, e); }
Screen ab_sleep_screen = {.name = "audiobook_sleep", .draw = sl_draw, .event = sl_event, .overlay = 1, .area = sl_area,
				 .tick = ab_tick, .blur = 1};

/* Effects: Smart Speed and Voice Boost, each a row with a switch (cyberslate-play's audio_fx.c) */
#define SL_W fmin(700.0, DW - 2 * MARGIN)
#define SL_X ((DW - SL_W) / 2)
#define FX_H 420.0
#define FX_Y ((DH - FX_H) / 2)
enum { HOT_FX_SMART = 1, HOT_FX_BOOST, HOT_FXCARD };
static Rect fx_area(void) { return drect(SL_X - 8, FX_Y - 8, SL_W + 16, FX_H + 16); }
static void fx_switch(double x, double cy, int on) {
	if (on) {
		round_rect(x, cy - 28, 104, 56, 28, BLACK);
		disc(x + 104 - 28, cy, 21, WHITE);
	} else {
		round_frame(x, cy - 28, 104, 56, 28, 2.5, BLACK);
		disc(x + 28, cy, 19, BLACK);
	}
}
static void fx_draw(void) {
	card_frame(SL_X, FX_Y, SL_W, FX_H);
	hot_plain(HOT_FXCARD, SL_X, FX_Y, SL_W, FX_H);
	text_box(SEMI, 14, SL_X + 30, FX_Y + 20, SL_W - 60, 60, LEFT, BLACK, "Effects");
	static const char *T[] = {"Smart Speed", "Voice Boost"};
	static const char *S[] = {"Shortens long pauses, never the words", "Evens out loudness: quiet voices louder"};
	for (int i = 0; i < 2; i++) {
		double y = FX_Y + 96 + i * 112;
		text_box(SEMI, 12, SL_X + 30, y + 8, SL_W - 180, 48, LEFT, BLACK, T[i]);
		text_box(SANS, 9.5, SL_X + 30, y + 54, SL_W - 180, 40, LEFT, DARK, S[i]);
		fx_switch(SL_X + SL_W - 30 - 104, y + 50, i ? ab_as.boost : ab_as.smart);
		hot(HOT_FX_SMART + i, SL_X + 10, y, SL_W - 20, 104, 16);
		hline(SL_X + 30, SL_X + SL_W - 30, y + 106, 1, LIGHT);
	}
	char a[48], b[48], l[160];
	ab_fmt_long(ab_saved_book, a, sizeof(a));
	ab_fmt_long(ab_host && ab_host->saved_all ? ab_host->saved_all() : ab_saved_book, b, sizeof(b));
	snprintf(l, sizeof(l), "Smart Speed saved %s of this, %s in all", a, b);
	text_box(SANS, 9.5, SL_X + 30, FX_Y + FX_H - 84, SL_W - 60, 60, LEFT, DARK, l);
}
static void fx_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_FX_SMART || e->hot == HOT_FX_BOOST) {
		int *v = e->hot == HOT_FX_SMART ? &ab_as.smart : &ab_as.boost;
		*v = !*v;
		ab_save_conf();
		ab_pl_send("%s %d", e->hot == HOT_FX_SMART ? "smart" : "boost", *v);
		logm("audiobooks: %s %s", e->hot == HOT_FX_SMART ? "Smart Speed" : "Voice Boost", *v ? "on" : "off");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_FXCARD) return;
	pop();
}

Screen ab_fx_screen = {.name = "audiobook_effects", .draw = fx_draw, .event = fx_event, .overlay = 1, .area = fx_area,
		       .tick = ab_tick, .blur = 1};

/* No headphones (Read Along's card): the Kindle Basic plays only through Bluetooth headphones */
static const OutCard OC = {.who = "audiobooks", .paused = "Paused. This Kindle plays only through Bluetooth headphones.",
			  .waiting = "This Kindle plays only through Bluetooth headphones. The book plays when they connect.",
			  .lost = &ab_out_lost, .want = &ab_out_want, .asked = &ab_out_asked};
void ab_out_card(int lost) {
	ab_out_lost = lost;
	out_card_auto(&OC);
	if (top() == &ab_out_screen) { redraw(RD_FAST); return; }
	if (top() == &audiobook_screen || top() == &audiobooks_screen || top() == &audio_screen) {
		if (redraw_pending()) redraw_now(RD_FAST);
		push(&ab_out_screen);
	}
}
static Rect ac_area(void) { return out_card_area(); }
static void ac_draw(void) { out_card_draw(&OC); }
static void ac_event(const Ev *e) {
	out_card_event(&OC, e);
}
static void ac_tick(void) {   /* (as Pink Noise's and the Reader's: "Connecting…" ends on the card too) */
	static int look = -1;
	ab_tick();
	int l = out_card_look(&OC);
	if (l != look && look >= 0 && top() == &ab_out_screen && !redraw_pending()) redraw(RD_FAST);
	look = l;
}
Screen ab_out_screen = {.name = "audiobook_headphones", .draw = ac_draw, .event = ac_event, .overlay = 1, .area = ac_area, .blur = 1,
			       .tick = ac_tick};

/* a book's actions (a hold on its row): Start over, Mark as finished (or not), Remove from Kindle (asked again) */
#define BA_W fmin(600.0, DW - 2 * MARGIN)
#define BA_H 470.0
#define BA_X ((DW - BA_W) / 2)
#define BA_Y ((DH - BA_H) / 2)
enum { HOT_BA_START = 1, HOT_BA_FINISH, HOT_BA_REMOVE, HOT_BA_CARD };
static Rect ba_area(void) { return drect(BA_X - 8, BA_Y - 8, BA_W + 16, BA_H + 16); }
static void ba_draw(void) {
	card_frame(BA_X, BA_Y, BA_W, BA_H);
	hot_plain(HOT_BA_CARD, BA_X, BA_Y, BA_W, BA_H);
	AbBook *act_book = ab_act_bk();
	if (!act_book) return;
	text_wrap(SEMI, 13, BA_X + 30, BA_Y + 26, BA_W - 60, 2, 0, LEFT, BLACK, act_book->title);
	double bw = BA_W - 60, bh = 72, y = BA_Y + 130;
	button(HOT_BA_START, BA_X + 30, y, bw, bh, "Start over", 0);
	button(HOT_BA_FINISH, BA_X + 30, y + bh + 16, bw, bh, act_book->finished ? "Mark as not finished" : "Mark as finished", 0);
	button(HOT_BA_REMOVE, BA_X + 30, y + 2 * (bh + 16), bw, bh, "Remove from Kindle", 0);
	text_box(SANS, 9, BA_X + 30, y + 3 * (bh + 16), bw, 40, CENTRE, GRAY, "A tap outside closes this");
}
static void ba_remove(AbBook *b) {   /* the book's files (only under AUDIOBOOKS_DIR), its place, its marks, its cover */
	const char *root = abook_root();
	size_t rl = strlen(root);
	if (strncmp(b->dir, root, rl) || b->dir[rl] != '/' || strstr(b->dir, "/../")) { logm("audiobooks: not removing %s", b->dir); return; }
	if (ab_is_playing_book(b)) ab_stop(), ab_free_pb();
	/* rename out of the library immediately (dot-prefixed so the index skips it) and delete in the background so
	 * removing a large book never stalls the UI loop; the glob also cleans up any leftover .removing-* dirs */
	char q[1300], cmd[3000], p[1200], gone[1200];
	snprintf(gone, sizeof(gone), "%s/.removing-%ld-%d", root, (long)time(NULL), (int)getpid());
	logm("audiobooks: remove %s", b->dir);
	if (rename(b->dir, gone) == 0) sh_quote(q, sizeof(q), root), snprintf(cmd, sizeof(cmd), "rm -rf %s/.removing-*", q);
	else {
		logm("audiobooks: can't move %s aside (%s): removed where it is", b->dir, strerror(errno));
		sh_quote(q, sizeof(q), b->dir), snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
	}
	run_bg(cmd);
	snprintf(p, sizeof(p), "%s/audiobooks/%s.state", cs_home, b->id), unlink(p);
	snprintf(p, sizeof(p), "%s/audiobooks/%s.marks", cs_home, b->id), unlink(p);
	if (strstr(b->cover, "/cache/audiobooks/covers/")) unlink(b->cover);
}
static void ba_remove_yes(void *ctx) {
	(void)ctx;
	AbBook *b = ab_act_bk();
	if (b) {   /* (gone from the list at once: the index catches up in its child) */
		ba_remove(b);
		int i = (int)(b - ab_bk);
		abook_chaps_free(b->ch, b->nch);
		free(b->dir), free(b->title), free(b->author), free(b->cover);
		for (int k = 0; k < b->nf; k++) free(b->f[k].path), free(b->f[k].name);
		free(b->f);
		memmove(&ab_bk[i], &ab_bk[i + 1], sizeof(AbBook) * (size_t)(ab_nbk - i - 1));
		ab_nbk--;
	}
	ab_act_id[0] = 0;
	if (top() == &ab_actions_screen) pop();
	ab_index_start();
	redraw(RD_FULL);
}
static void ba_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	AbBook *b = ab_act_bk();
	switch (e->hot) {
	case HOT_BA_START:
		if (!b) break;
		b->file = 0, b->at = 0, b->finished = 0;
		abook_save_place(b);
		if (ab_is_playing_book(b)) ab_go(0, 0);
		break;
	case HOT_BA_FINISH:
		if (!b) break;
		b->finished = !b->finished;
		if (b->finished) b->file = b->nf - 1, b->at = b->nf ? b->f[b->nf - 1].ms : 0;
		abook_save_place(b);
		if (ab_is_playing_book(b)) {
			if (b->finished && ab_playing) ab_pause(1);
			ab_pb.finished = b->finished, ab_pb.file = b->file, ab_pb.at = b->at;
		}
		break;
	case HOT_BA_REMOVE:
		ui_confirm(e->y, "Remove this book?",
			   "Its files are deleted; your place and bookmarks go with them.", "Remove", ba_remove_yes, NULL);
		return;
	case HOT_BA_CARD: return;
	default: break;
	}
	ab_act_id[0] = 0;
	pop();
	redraw(RD_FAST);
}
static void ba_enter(void) {
	if (!ab_act_id[0] && ab_nbk > 0 && getenv("CYBERSLATE_PREVIEW")) snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[0].id);   /* (previews) */
}
Screen ab_actions_screen = {.name = "audiobook_actions", .enter = ba_enter, .draw = ba_draw, .event = ba_event, .overlay = 1, .blur = 1,
				   .area = ba_area, .tick = ab_tick};

/* ---- + : source picker card over the library -------------------------------------------------------------------------
 * Offers Search YouTube (Python app `youtube`), Over Wi-Fi (upload page on home Wi-Fi), From the LocalSend app, and
 * Over the Kindle's own network (ownnet.c); each option is shown only when rossini set its hook. */
enum { HOT_SRC_YT = 1, HOT_SRC_WIFI, HOT_SRC_OWN, HOT_SRC_CARD, HOT_SRC_LS };
static int add_own;   /* ab_add_screen on the Kindle's own network (set by the card, until it closes) */
#define SRC_W fmin(660.0, DW - 2 * MARGIN)
#define SRC_X ((DW - SRC_W) / 2)
#define SRC_ROW_H (DH < 900 ? 112.0 : 128.0)
typedef struct { int hot; const char *label, *sub; } SrcRow;
static int src_rows(SrcRow *r) {
	int n = 0;
	const char *all = getenv("CYBERSLATE_ALL_APPS");
	if (audiobooks_youtube && all && *all == '1') r[n++] = (SrcRow){HOT_SRC_YT, "Search YouTube", "A video's sound, kept as a book"};
	r[n++] = (SrcRow){HOT_SRC_WIFI, "Over Wi-Fi", "From a computer or phone on this Wi-Fi"};
	if (audiobooks_localsend) r[n++] = (SrcRow){HOT_SRC_LS, "From the LocalSend app", "A phone or computer on this Wi-Fi sends them"};
	if (audiobooks_ownnet) r[n++] = (SrcRow){HOT_SRC_OWN, "Direct Wi-Fi hotspot", "From a phone, where there's no Wi-Fi"};
	return n;
}
static double src_h(void) { SrcRow r[4]; return 104 + src_rows(r) * SRC_ROW_H + 38; }
static Rect src_area(void) { double h = src_h(); return drect(SRC_X - 8, (DH - h) / 2 - 8, SRC_W + 16, h + 16); }
static void src_draw(void) {
	SrcRow r[4];
	int n = src_rows(r);
	double h = src_h(), x = SRC_X, y = (DH - h) / 2, bw = SRC_W - 60;
	card_frame(x, y, SRC_W, h);
	hot_plain(HOT_SRC_CARD, x, y, SRC_W, h);
	text_box(SEMI, 13, x + 30, y + 24, bw, 50, LEFT, BLACK, "Add audio files");
	for (int i = 0; i < n; i++) {
		double by = y + 104 + i * SRC_ROW_H;
		button(r[i].hot, x + 30, by, bw, 66, r[i].label, i == 0);
		text_box(SANS, 9, x + 30, by + 70, bw, 34, CENTRE, DARK, r[i].sub);
	}
	text_box(SANS, 9, x + 30, y + h - 44, bw, 36, CENTRE, GRAY, "A tap outside closes this");
}
static void src_event(const Ev *e) {
	if (e->type != EV_TAP || e->hot == HOT_SRC_CARD) return;
	pop();
	if (e->hot == HOT_SRC_YT && audiobooks_youtube) audiobooks_youtube();
	else if (e->hot == HOT_SRC_LS && audiobooks_localsend) audiobooks_localsend();
	else if (e->hot == HOT_SRC_WIFI) add_own = 0, push(&ab_add_screen);
	else if (e->hot == HOT_SRC_OWN && audiobooks_ownnet) add_own = 1, push(&ab_add_screen);
	else redraw(RD_FAST);
}
Screen ab_src_screen = {.name = "audiobook_source", .draw = src_draw, .event = src_event, .overlay = 1, .blur = 1, .area = src_area,
			.tick = ab_tick};

/* ---- Add audiobooks: uploads over Wi-Fi while this screen is open -----------------------------------------------------
 * Wi-Fi on (the session's: it goes off as the app closes, if it was off), then `abook-serve AUDIOBOOKS_DIR CODE 8080`
 * in a child (abook_serve.c: one page, PUTs into a book's folder, the port open in the firewall only while it runs).
 * The address and a QR code; the files listed as they arrive, the one coming in with a bar (its rect alone, GL16, at
 * most every 1.5 s). The Kindle is kept awake meanwhile. Leaving stops the server; the library looks again. */
#define SV_PORT 8080
#define SV_STATUS_Y 690.0
static Helper sv = HELPER_INIT;   /* `rossini abook-serve` (abook_serve.c): helper.c */
static int sv_ready, sv_files, sv_dirty;
static char sv_code[8], sv_cur[300], sv_last[3][300], sv_err[200], sv_root[1100];
static long long sv_done, sv_size, sv_bytes;
static double sv_opened, sv_drawn;
static void sv_kill(void) {
	helper_stop(&sv);
	sv_ready = 0;
}
static void sv_poll(void);
static void sv_spawn(void) {
	char port[8];
	snprintf(port, sizeof(port), "%d", SV_PORT);
	char *const av[] = {self_exe, "abook-serve", sv_root, sv_code, port, ab_host ? "podcasts" : NULL, NULL};
	if (!helper_start(&sv, av, NULL)) return;
	helper_watch(&sv, sv_poll);
	logm("audiobooks: add: abook-serve started (pid %d)", (int)sv.pid);   /* (not the code: the log is on USB storage) */
}
static void sv_line(char *l) {
	long long a = 0, b = 0;
	int k = 0;
	if (!strncmp(l, "ready ", 6)) sv_ready = 1;
	else if (sscanf(l, "file %lld %n", &a, &k) == 1 && k) snprintf(sv_cur, sizeof(sv_cur), "%s", l + k), sv_size = a, sv_done = 0;
	else if (sscanf(l, "prog %lld %lld %n", &a, &b, &k) == 2 && k) sv_done = a, sv_size = b;
	else if (sscanf(l, "got %lld %n", &a, &k) == 1 && k) {
		memmove(sv_last[1], sv_last[0], sizeof(sv_last[0]) * 2);
		snprintf(sv_last[0], sizeof(sv_last[0]), "%s", l + k);
		sv_files++, sv_bytes += a, sv_cur[0] = 0;
		logm("audiobooks: add: got %s (%.1f MB)", l + k, a / 1e6);
		if (ab_host && ab_host->added) {   /* (the host takes it: its line instead of the file's name) */
			char p[1500];
			snprintf(p, sizeof(p), "%s/%s", sv_root, l + k);
			snprintf(sv_last[0], sizeof(sv_last[0]), "%s", ab_host->added(p));
		}
	} else if (!strncmp(l, "bad ", 4)) snprintf(sv_err, sizeof(sv_err), "%s", l + 4), sv_cur[0] = 0, logm("audiobooks: add: %s", l + 4);
	sv_dirty = 1;
}
static void sv_on_line(char *l) {
	int was = sv_ready;
	sv_line(l);
	if (sv_ready != was) sv_dirty = 2;   /* (the address and the code: the whole screen) */
}
static void sv_poll(void) {
	if (helper_poll(&sv, sv_on_line) < 0) {
		logm("audiobooks: add: the server ended");
		sv_kill();
		if (!sv_err[0]) snprintf(sv_err, sizeof(sv_err), "The server stopped");
		sv_dirty = 2;
	}
}
static Rect add_status_rect(void) {
	if (DW > 900 && !add_own) return drect(DW / 2 + 12, HEADER_H + 170, DW / 2 - MARGIN - 12, DH - 114 - (HEADER_H + 170));
	double y = DH < 900 ? 500.0 : SV_STATUS_Y;
	return drect(0, y, DW, DH - 110 - y);
}
static void add_status(void) {   /* what came in: the file coming, the files and MB so far, the last three */
	int two = DW > 900 && !add_own;
	double x = two ? DW / 2 + 20 : MARGIN, w = two ? DW - MARGIN - x : DW - 2 * MARGIN;
	double y = two ? HEADER_H + 174 : (DH < 900 ? 504.0 : SV_STATUS_Y);
	fill_rect(x - 4, y, w + 8, DH - 114 - y, WHITE);
	sv_drawn = now_ms(), sv_dirty = 0;
	char t[200];
	if (sv_cur[0]) {
		snprintf(t, sizeof(t), "Receiving %s", sv_cur);
		text_box(SEMI, 10, x, y, w, 40, LEFT, BLACK, t);
		progress_bar(x, y + 46, w, 14, sv_size > 0 ? (double)sv_done / sv_size : 0);
	} else if (sv_err[0]) text_box(SEMI, 10, x, y, w, 40, LEFT, BLACK, sv_err);
	if (!sv_files) return;
	if (ab_host) snprintf(t, sizeof(t), "Received %d list%s", sv_files, sv_files == 1 ? "" : "s");
	else snprintf(t, sizeof(t), "Added %d file%s, %.0f MB", sv_files, sv_files == 1 ? "" : "s", sv_bytes / 1e6);
	text_box(SEMI, 10, x, y + 72, w, 38, LEFT, BLACK, t);
	for (int i = 0; i < 3 && sv_last[i][0]; i++) text_box(SANS, 9, x, y + 112 + i * 32, w, 30, LEFT, DARK, sv_last[i]);
}
enum { HOT_ADD_DONE = 1 };
static int add_ip(char *ip, size_t n) {   /* the address the page is served at: Wi-Fi's, or the Kindle's own network's */
	if (!add_own) return wifi_ip(ip, n);
	const AbNet *o = audiobooks_ownnet_state ? audiobooks_ownnet_state() : NULL;
	if (!o || o->state != 2) return 0;
	snprintf(ip, n, "%s", o->ip);
	return 1;
}
static void own_draw(void) {   /* the Kindle's own network: 1. join it (a WIFI: code), 2. open the page (its address) */
	const AbNet *o = audiobooks_ownnet_state ? audiobooks_ownnet_state() : NULL;
	char url[160], wq[200];
	if (!o || o->state != 2 || !sv_ready) {
		const char *m = sv_err[0] ? sv_err : o && o->state < 0 ? o->why : !o || o->state != 2 ? "Starting the slate's own network…" : "Starting…";
		text_wrap(SANS, 12, MARGIN + 20, DH * 0.4, DW - 2 * MARGIN - 40, 4, 0, CENTRE, DARK, m);
		return;
	}
	snprintf(url, sizeof(url), "http://%s:%d/%s", o->ip, SV_PORT, sv_code);
	snprintf(wq, sizeof(wq), "WIFI:T:WPA;S:%s;P:%s;;", o->ssid, o->psk);
	double cw = (DW - 2 * MARGIN - 30) / 2, q = DH < 900 ? 210 : 300, y = HEADER_H + 14;
	for (int k = 0; k < 2; k++) {
		double cx = MARGIN + cw / 2 + k * (cw + 30);
		text_box(SEMI, 11, cx - cw / 2, y, cw, 38, CENTRE, BLACK, k ? "2. Then open" : "1. Join its Wi-Fi");
		if (audiobooks_qr) audiobooks_qr(k ? url : wq, cx, y + 46, q);
		else round_frame(cx - q / 2, y + 46, q, q, 8, 2, LIGHT);
	}
	double ty = y + 46 + q + 12, lx = MARGIN, rx = MARGIN + cw + 30;
	double pt = 10;
	while (pt > 7 && text_w(MONO_BOLD, pt, o->ssid) > cw) pt -= 0.5;
	text_box(MONO_BOLD, pt, lx, ty, cw, 32, CENTRE, BLACK, o->ssid);
	double kw = text_w(SANS, 9.5, "Password "), pw = text_w(MONO_BOLD, 10, o->psk), px0 = lx + (cw - kw - pw) / 2;
	text_box(SANS, 9.5, px0, ty + 34, kw, 32, LEFT, DARK, "Password ");
	text_box(MONO_BOLD, 10, px0 + kw, ty + 34, cw - (px0 + kw - lx), 32, LEFT, BLACK, o->psk);
	pt = 10;
	while (pt > 7 && text_w(MONO_BOLD, pt, url) > cw) pt -= 0.5;
	text_box(MONO_BOLD, pt, rx, ty, cw, 32, CENTRE, BLACK, url);
	text_wrap(SANS, 9.2, MARGIN + 10, ty + 74, DW - 2 * MARGIN - 20, 2, 0, CENTRE, DARK,
		  "A phone stays on its mobile data beside it. Drop a book's folder of MP3s, or an M4B, on the page.");
}
static void add_draw(void) {
	clear_screen(WHITE);
	header(ab_host && ab_host->add_title ? ab_host->add_title : add_own ? "Slate's own network" : "Add audio files", NULL, 0);
	char ip[64] = "", url[160];
	if (add_own) {
		own_draw();
		add_status();
		button(HOT_ADD_DONE, MARGIN, DH - 94, DW - 2 * MARGIN, 68, "Done", 1);
		return;
	}
	int has_ip = wifi_ip(ip, sizeof(ip));
	if (!has_ip || !sv_ready) {
		const char *m = sv_err[0] ? sv_err : !has_ip && now_ms() - sv_opened > 45000 ? "Wi-Fi isn't connected. Connect it in Apps › Settings › Wi-Fi, then come back."
			      : !has_ip ? "Turning on Wi-Fi…" : "Starting…";
		text_wrap(SANS, 12, MARGIN + 20, DH * 0.4, DW - 2 * MARGIN - 40, 4, 0, CENTRE, DARK, m);
		button(HOT_ADD_DONE, MARGIN, DH - 94, DW - 2 * MARGIN, 68, "Done", 1);
		return;
	}
	snprintf(url, sizeof(url), "http://%s:%d/%s", ip, SV_PORT, sv_code);
	if (DW > 900) {
		double lw = DW / 2 - MARGIN - 20, lcx = MARGIN + lw / 2, q = 300.0;
		if (audiobooks_qr) audiobooks_qr(url, lcx, HEADER_H + 34, q);
		else round_frame(lcx - q / 2, HEADER_H + 34, q, q, 8, 2, LIGHT);
		double pt = 12.5;
		while (pt > 8 && text_w(MONO_BOLD, pt, url) > lw) pt -= 0.5;
		text_box(MONO_BOLD, pt, MARGIN, HEADER_H + 34 + q + 18, lw, 44, CENTRE, BLACK, url);
		double rx = DW / 2 + 20, rw = DW - MARGIN - rx;
		text_box(SEMI, 12, rx, HEADER_H + 34, rw, 40, LEFT, BLACK, "Send over Wi-Fi");
		text_wrap(SANS, 9.8, rx, HEADER_H + 80, rw, 3, 0, LEFT, DARK,
			  ab_host && ab_host->add_hint ? ab_host->add_hint
						 : "Scan the QR code or open the address on this Wi-Fi. Drop folders of MP3s or M4B/M4A files on the page.");
		add_status();
		button(HOT_ADD_DONE, rx, DH - 96, rw, 68, "Done", 1);
		return;
	}
	text_box(SANS, 11, MARGIN, HEADER_H + 24, DW - 2 * MARGIN, 40, CENTRE, DARK, "On a computer or phone on this Wi-Fi, open");
	double pt = 14;
	while (pt > 8 && text_w(MONO_BOLD, pt, url) > DW - 2 * MARGIN) pt -= 0.5;
	text_box(MONO_BOLD, pt, MARGIN, HEADER_H + 70, DW - 2 * MARGIN, 50, CENTRE, BLACK, url);
	if (audiobooks_qr) audiobooks_qr(url, DW / 2, HEADER_H + 136, 340);
	else round_frame(DW / 2 - 170, HEADER_H + 136, 340, 340, 8, 2, LIGHT);
	text_wrap(SANS, 10, MARGIN + 20, HEADER_H + 490, DW - 2 * MARGIN - 40, 3, 0, CENTRE, DARK,
		  ab_host && ab_host->add_hint ? ab_host->add_hint
					 : "Drop a book's folder of MP3s, or an M4B, on the page. Keep this screen open until they're in.");
	add_status();
	button(HOT_ADD_DONE, MARGIN, DH - 100, DW - 2 * MARGIN, 72, "Done", 1);
}
static void add_tick(void) {   /* (a book may be playing under it: its lines and the sleep timer; not the idle sleep) */
	ab_pl_poll();
	ab_sleep_tick();
	keep_awake();   /* (uploads take minutes, untouched: a job, awake.c's 30 min cap) */
	char ip[64];
	int has_ip = add_ip(ip, sizeof(ip));
	static int own_was = -9;   /* (the Kindle's network starting, up or failed: the whole screen) */
	int own_now = add_own && audiobooks_ownnet_state ? audiobooks_ownnet_state()->state : -9;
	if (own_now != own_was) own_was = own_now, sv_dirty = 2;
	if (sv.rfd < 0 && has_ip && !sv_err[0]) sv_spawn(), sv_dirty = 2;
	sv_poll();
	if (top() != &ab_add_screen || redraw_pending()) return;
	static int had_ip = -1;
	if (has_ip != had_ip) had_ip = has_ip, sv_dirty = 2;
	if (sv_dirty == 2 || (!add_own && !has_ip && now_ms() - sv_opened > 45000 && now_ms() - sv_drawn > 45000)) { redraw(RD_FAST); sv_dirty = 0; sv_drawn = now_ms(); return; }
	if (sv_dirty && now_ms() - sv_drawn > 1500) {
		add_status();
		update(add_status_rect(), WF_GL16, 0);
	}
}
static void add_event(const Ev *e) {
	if (e->type == EV_TAP && (e->hot == HOT_BACK || e->hot == HOT_ADD_DONE)) pop();
}
static void add_enter(void) {
	unsigned rnd = (unsigned)time(NULL) ^ (unsigned)getpid();   /* (the code: /dev/urandom, not rand() of the clock) */
	int ur = open("/dev/urandom", O_RDONLY);
	if (ur >= 0) { if (read(ur, &rnd, sizeof(rnd)) != (ssize_t)sizeof(rnd)) rnd ^= (unsigned)now_ms(); close(ur); }
	snprintf(sv_code, sizeof(sv_code), "%04u", 1000 + rnd % 9000);
	sv_files = 0, sv_bytes = 0, sv_cur[0] = sv_err[0] = 0, sv_dirty = 0, sv_opened = now_ms();
	memset(sv_last, 0, sizeof(sv_last));
	if (ab_host && ab_host->add_dir) ab_host->add_dir(sv_root, sizeof(sv_root));
	else snprintf(sv_root, sizeof(sv_root), "%s", abook_root());
	mkdir(sv_root, 0755);
	ab_add_screen.tick_ms = 500;
	if (getenv("CYBERSLATE_AB_ADD_OWN")) add_own = 1;   /* (previews: on the Kindle's own network) */
	if (add_own && audiobooks_ownnet) audiobooks_ownnet(1);
	else if (audiobooks_wifi_on) audiobooks_wifi_on();
	if (getenv("CYBERSLATE_AB_ADD_DEMO")) {   /* (previews: a server running, a file coming in) */
		sv_ready = 1, sv_files = 2, sv_bytes = 41200000, sv_size = 20730094, sv_done = 8000000;
		snprintf(sv_code, sizeof(sv_code), "4821");
		snprintf(sv_cur, sizeof(sv_cur), "The Tao of Philosophy/04 Seeing Through the Net.mp3");
		snprintf(sv_last[0], sizeof(sv_last[0]), "The Tao of Philosophy/03 Coincidence of Opposites.mp3");
		snprintf(sv_last[1], sizeof(sv_last[1]), "The Tao of Philosophy/02 Images Of God.mp3");
	}
	logm("audiobooks: add: open%s", add_own ? " (the Kindle's own network)" : "");
}
static void add_leave(void) {
	sv_kill();
	if (add_own && audiobooks_ownnet) audiobooks_ownnet(0);
	add_own = 0;
	logm("audiobooks: add: closed (%d files, %.0f MB)", sv_files, sv_bytes / 1e6);
	if (sv_files && !ab_host) ab_index_start();
}
Screen ab_add_screen = {.name = "audiobook_add", .enter = add_enter, .draw = add_draw, .event = add_event, .tick = add_tick,
			.leave = add_leave, .tick_ms = 500};
