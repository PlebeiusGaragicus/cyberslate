/*
 * agent_home.c — Agent home screen, Recent chats/History list, and Apps settings rows.
 */
#include "agent_internal.h"

/* ---- History: the filed-away conversations ------------------------------------------------------------------ */
typedef struct { char name[40], title[160], book[120], pending_base[96]; time_t when; int n, voice, pending_audio, unsent, err_flag; } Past;
static Past *past;
static int npast, hpage, hconfirm = -1;
#define H_ROW_H 104.0
#define H_LIST_Y (HEADER_H + 8)
#define H_PAGER_Y (DH - 74)
#define H_PER ((int)((H_PAGER_Y - H_LIST_Y) / H_ROW_H))
enum { HOT_HCANCEL = 1, HOT_HDELETE, HOT_HF0 = 60, HOT_HROW0 = 100 };
static int cmp_past(const void *a, const void *b) { return strcmp(((const Past *)b)->name, ((const Past *)a)->name); }
static int past_live(int i) {   /* PAST[I]'s answer is coming (a turn runs on it) */
	char p[700];
	snprintf(p, sizeof(p), "%s/chats/%s", cs_home, past[i].name);
	return ag_job_on(p) != NULL;
}
static void live_dots(double cx, double cy) {   /* an answer coming: three dots, as a chat's typing */
	fill_rect(cx - 44, cy - 20, 74, 40, WHITE);
	for (int k = -1; k <= 1; k++) disc(cx + k * 16, cy, 5.5, BLACK);
}
static void scan_past(void) {   /* <date-time>.jsonl: its first question, how many messages */
	free(past);
	past = NULL, npast = 0;
	char d[600];
	int cap = 0;
	static jtok t[64];
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	DIR *dir = opendir(d);
	struct dirent *de;
	while (dir && (de = readdir(dir))) {
		struct tm tm;
		memset(&tm, 0, sizeof(tm));
		size_t l = strlen(de->d_name);
		if (l != 23 || strcmp(de->d_name + 17, ".jsonl") ||
		    sscanf(de->d_name, "%4d-%2d-%2d-%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
			continue;
		if (npast == cap) cap = cap ? cap * 2 : 32, past = realloc(past, cap * sizeof(Past));
		Past *p = &past[npast];
		memset(p, 0, sizeof(*p));
		snprintf(p->name, sizeof(p->name), "%s", de->d_name);
		tm.tm_year -= 1900, tm.tm_mon -= 1, tm.tm_isdst = -1;
		p->when = mktime(&tm);
		char f[700];
		snprintf(f, sizeof(f), "%s/%s", d, de->d_name);
		/* The first question is usually near the top: read 16 kB first, falling back to 1 MB only if not found. */
		for (long max = 16384; !p->title[0] && max <= 1 << 20; max = max == 16384 ? 1 << 20 : (1 << 20) + 1) {
		char *all = ag_slurp(f, max);
		int whole = all && (long)strlen(all) < max;
		for (char *line = all ? strtok(all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
			if (strncmp(line, "{\"role\":\"tool\"", 14) == 0) continue;
			int nt = json_parse(line, strlen(line), t, 64), r = nt > 0 ? json_get(line, t, 0, "role") : -1;
			int k = nt > 0 ? json_get(line, t, 0, "content") : -1;
			if (r >= 0 && json_eq(line, t, r, "user")) {
				int pd = json_get(line, t, 0, "pending"), au = json_get(line, t, 0, "audio"), un = json_get(line, t, 0, "unsent");
				if (pd >= 0 && json_int(line, t, pd) && au >= 0 && t[au].type == J_STR) {
					p->pending_audio++;
					if (!p->pending_base[0]) json_str(line, t, au, p->pending_base, sizeof(p->pending_base));
					p->voice = 1;
				}
				if (un >= 0 && json_int(line, t, un)) p->unsent = 1;
				if (!p->title[0] && k >= 0 && t[k].type == J_STR && t[k].end > t[k].start) {
					int sh = json_get(line, t, 0, "shown");   /* (agentkit's: what was typed, when more was sent) */
					if (json_get(line, t, 0, "voice") >= 0) p->voice = 1;   /* (voice flag in jsonl, kept alongside .voice sidecars) */
					json_str(line, t, sh >= 0 && t[sh].type == J_STR ? sh : k, p->title, sizeof(p->title));
					for (char *c = p->title; *c; c++)
						if (*c == '\n' || *c == '\t') *c = ' ';
					char *lt = strstr(p->title, "(Local time:");   /* (… and the time it adds for the model) */
					if (lt) {
						while (lt > p->title && lt[-1] == ' ') lt--;
						*lt = 0;
					}
				}
			}
		}
		free(all);
		if (whole) break;
		}
		if (!p->title[0]) snprintf(p->title, sizeof(p->title), p->pending_audio ? "Saved voice clip" : "(no question)");
		char sc[720], b[AG_MAX_ITEMS * 1000 + 100];   /* its book (and how many more: "Title +2") */
		ag_sidecar_path(f, sc, sizeof(sc));
		if (read_file(sc, b, sizeof(b)) > 0 && strchr(b, '\t')) {
			int more = -1;
			for (const char *c = b; *c; c++) more += *c == '\n' && c[1];
			snprintf(p->book, sizeof(p->book), "%.*s", (int)strcspn(strchr(b, '\t') + 1, "\n"), strchr(b, '\t') + 1);
			if (more > 0 && p->book[0]) snprintf(p->book + strlen(p->book), sizeof(p->book) - strlen(p->book), " +%d", more);
		}
		ag_voice_path(f, sc, sizeof(sc));
		if (exists(sc)) p->voice = 1;
		npast++;
	}
	if (dir) closedir(dir);
	if (npast) qsort(past, npast, sizeof(Past), cmp_past);
	int np = npast ? (npast + H_PER - 1) / H_PER : 1;
	if (hpage >= np) hpage = np - 1;
}
static void past_when(time_t t, char *o, size_t on) {   /* format timestamp as "Today 7:28 PM", "Yesterday …", or "Oct 4 …" */
	struct tm a, b;
	time_t now = time(NULL);
	localtime_r(&t, &a);
	localtime_r(&now, &b);
	char d[32], h[16];
	strftime(h, sizeof(h), "%I:%M %p", &a);
	struct tm am = a, bm = b;   /* days between the two local midnights */
	am.tm_hour = am.tm_min = am.tm_sec = bm.tm_hour = bm.tm_min = bm.tm_sec = 0, am.tm_isdst = bm.tm_isdst = -1;
	int days = (int)lround(difftime(mktime(&bm), mktime(&am)) / 86400.0);
	if (days == 0) snprintf(d, sizeof(d), "Today");
	else if (days == 1) snprintf(d, sizeof(d), "Yesterday");
	else strftime(d, sizeof(d), a.tm_year == b.tm_year ? "%b %e" : "%b %e, %Y", &a);
	for (char *s = strstr(d, "  "); s; s = strstr(d, "  ")) memmove(s, s + 1, strlen(s));   /* ("Oct  4") */
	snprintf(o, on, "%s %s", d, h[0] == '0' ? h + 1 : h);
}
/* All · Chats · Reading filters above Recent chats; hidx maps visible rows to past[] */
#define H_FILTER_H 92.0
static int hfilter, *hidx, nh;
static double h_list_y(void) { return H_LIST_Y + H_FILTER_H; }
static int h_per(void) { return (int)((H_PAGER_Y - h_list_y()) / H_ROW_H); }
static int h_pages(void) { return nh ? (nh + h_per() - 1) / h_per() : 1; }
static void h_build(void) {
	free(hidx);
	hidx = malloc((size_t)(npast ? npast : 1) * sizeof(int)), nh = 0;
	for (int i = 0; hidx && i < npast; i++)
		if (hfilter == 0 || (hfilter == 1) == !past[i].book[0]) hidx[nh++] = i;
	if (hpage >= h_pages()) hpage = h_pages() - 1;
}
static void history_draw(void) {
	clear_screen(WHITE);
	header("Recent chats", NULL, 0);
	const char *f[3] = {"All", "Chats", "Reading"};
	ag_segmented(MARGIN, H_LIST_Y + 8, DW - 2 * MARGIN, 64, f, 3, hfilter, HOT_HF0);
	if (!nh) {
		text_box(SEMI, 15, MARGIN, 300, DW - 2 * MARGIN, 60, CENTRE, BLACK, npast ? "None of these yet" : "No earlier chats");
		text_wrap(SANS, 11, MARGIN + 40, 380, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
			  "Every chat is kept here once you go back from it.");
		return;
	}
	int first = hpage * h_per();
	for (int k = 0; k < h_per() && first + k < nh; k++) {
		const Past *p = &past[hidx[first + k]];
		double y = h_list_y() + k * H_ROW_H;
		char w[240];
		past_when(p->when, w, sizeof(w));
		if (p->book[0]) snprintf(w + strlen(w), sizeof(w) - strlen(w), " · %s", p->book);
		else if (p->voice) snprintf(w + strlen(w), sizeof(w) - strlen(w), " · Voice mode");
		double tx = MARGIN + (p->voice ? 44 : 0);   /* (a call's: the voice's bars before it) */
		if (p->voice) ag_icon_voice_bars(MARGIN + 14, y + H_ROW_H / 2 - 2, 40, DARK);
		if (past_live(hidx[first + k])) snprintf(w, sizeof(w), "Answering\xe2\x80\xa6"), live_dots(DW - MARGIN - 30, y + 30);
		text_box(SEMI, 11.5, tx, y + 10, DW - MARGIN - tx - (past_live(hidx[first + k]) ? 70 : 0), 44, LEFT, BLACK, p->title);
		text_box(SANS, 9.5, tx, y + 54, DW - MARGIN - tx, 36, LEFT, DARK, w);
		hline(MARGIN, DW - MARGIN, y + H_ROW_H - 2, 1.5, LIGHT);
		hot(HOT_HROW0 + k, MARGIN - 14, y + 2, DW - 2 * MARGIN + 28, H_ROW_H - 6, 14);
	}
	pager(H_PAGER_Y, hpage, h_pages());
	if (hconfirm >= 0 && hconfirm < npast) {   /* delete? */
		double py = 330, ph = 300;
		fill_rect(MARGIN, py, DW - 2 * MARGIN, ph, WHITE);
		round_frame(MARGIN, py, DW - 2 * MARGIN, ph, 18, 3, BLACK);
		text_box(SEMI, 14, MARGIN + 30, py + 30, DW - 2 * MARGIN - 60, 50, CENTRE, BLACK, "Delete this chat?");
		text_box(SANS, 11, MARGIN + 30, py + 90, DW - 2 * MARGIN - 60, 44, CENTRE, DARK, past[hconfirm].title);
		double bw = (DW - 2 * MARGIN - 90) / 2;
		button(HOT_HCANCEL, MARGIN + 30, py + 170, bw, 90, "Cancel", 0);
		button(HOT_HDELETE, MARGIN + 60 + bw, py + 170, bw, 90, "Delete", 1);
	}
}
int ag_reopen_name(const char *name) {   /* chats/NAME becomes the current conversation, its book with it; 0 = it didn't */
	char from[700], sc[720], b[AG_MAX_ITEMS * 1000 + 100];
	snprintf(from, sizeof(from), "%s/chats/%s", cs_home, name);
	if (!ag_chat_empty()) ag_archive_chat();
	else ag_cur_forget();
	if (!ag_bring_in(from)) { logm("bookchat: can't reopen %s", from); return 0; }
	for (int i = 0; i < AG_MAX_JOBS; i++)   /* (its answer ended while it was filed: its calendar notes now) */
		if (ag_notes_owed[i][0] && !strcmp(ag_notes_owed[i], name)) ag_notes_owed[i][0] = 0, ag_notes_due = 1;
	ag_versions_move(from, ag_conv), ag_set_move(from, ag_conv), ag_src_move(from, ag_conv);
	ag_sidecar_path(from, sc, sizeof(sc));
	if (read_file(sc, b, sizeof(b)) > 0 && strchr(b, '\t')) {
		if (b[0] != '\t') write_file(ag_book_file, b);
		else unlink(ag_book_file);
		ag_load_book_choice();
	} else unlink(ag_book_file), ag_load_book_choice();
	unlink(sc);
	ag_voice_path(from, sc, sizeof(sc));
	ag_conv_voice = exists(sc);   /* (talked in: still marked so when it is filed again) */
	unlink(sc);
	ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
	return 1;
}
static int reopen_file(int i) { return ag_reopen_name(past[i].name); }   /* (PAST[I]) */
/* (agent.h) a call over: the chat it was talked in, chats/NAME, in front again with its box (the screen under the call
 * when it was talked in from there; else opened over what is in front) */
void agent_back_from_call(const char *name) {
	char p[700];
	ag_paths();
	snprintf(p, sizeof(p), "%s/chats/%s", cs_home, name);
	if (!name[0] || !exists(p)) return;
	if (!ag_reopen_name(name)) return;
	logm("bookchat: back from the call (%s)", name);
	if (top() == &agent_screen) ag_load_book_choice(), ag_load_transcript(), redraw(RD_FAST);
	else push(&agent_screen);
}
static void reopen(int i) {
	if (!reopen_file(i)) return;
	ag_home_open_chat = 1;
	pop();
}
static void history_event(const Ev *e) {
	int np = h_pages();
	if (hconfirm >= 0) {
		if (e->type != EV_TAP) return;
		if (e->hot == HOT_HDELETE) {
			char p[700];
			snprintf(p, sizeof(p), "%s/chats/%s", cs_home, past[hconfirm].name);
			AgJob *j = ag_job_on(p);
			if (j) j->stopped = 1, kill_tree(j->pid, SIGTERM);   /* (its answer was coming: it stops) */
			if (unlink(p) == 0) logm("bookchat: deleted %s", past[hconfirm].name);
			ag_versions_delete(p);
			char sc[720];
			ag_set_of(p, sc, sizeof(sc)), unlink(sc);
			ag_src_of(p, sc, sizeof(sc)), unlink(sc);
			ag_sidecar_path(p, sc, sizeof(sc));
			unlink(sc);
			ag_voice_path(p, sc, sizeof(sc));
			unlink(sc);
			scan_past();
			h_build();
		}
		hconfirm = -1;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_HOLD) {
		int k = e->hot - HOT_HROW0;
		if (k >= 0 && k < h_per() && hpage * h_per() + k < nh) { hconfirm = hidx[hpage * h_per() + k]; redraw(RD_FAST); }
		return;
	}
	if (pager_event(e, &hpage, np, PG_WRAP | PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_HF0 && e->hot < HOT_HF0 + 3) { hfilter = e->hot - HOT_HF0, hpage = 0; h_build(); redraw(RD_FAST); return; }
	int k = e->hot - HOT_HROW0;
	if (k >= 0 && k < h_per() && hpage * h_per() + k < nh) reopen(hidx[hpage * h_per() + k]);
}
static void history_enter(void) {
	hpage = 0, hconfirm = -1;
	scan_past();
	h_build();
}
Screen agent_history_screen = {
	.name = "bookchat_history", .enter = history_enter, .draw = history_draw, .event = history_event, .moves = 1,
};


/* ---- Agent home screen ---------------------------------------------------------------------------------------------
 * Two-tier home: Row 1 has the private local Personal Assistant card alongside a read-only Files › button; Row 2 has
 * Blank Slate (1-tap fresh clean-slate voice/text chat with zero personal context) beside Options › (books, models,
 * modes & typed chat); below are the latest HM_ROWS recent chats and a "Recent chats ›" header (History). Leaving a
 * chat with ‹ returns here and files it via ag_archive_chat(); a chat whose turn is still running stays filed and
 * shows "Answering…" with live dots until the turn finishes. ‹ here closes the app. */
#define HM_Y1 (HEADER_H + 22)
#define HM_H1 142.0
#define HM_Y2 (HM_Y1 + HM_H1 + 16)
#define HM_H2 132.0
#define HM_ROWS 5
#define HM_LIST_Y (DH - 14 - HM_ROWS * H_ROW_H - 62)   /* "Recent chats ›": its HM_ROWS rows end at the screen's foot */
enum { HOT_HM_NEW = 1, HOT_HM_ALL, HOT_HM_VOICE, HOT_HM_ASSIST, HOT_HM_FILES, HOT_HM_F0 = 20, HOT_HM_ROW0 = 100 };
static char hm_note[160];
static int hm_filter;   /* 0 All | 1 Pending | 2 Working */
static int hm_vis[HM_ROWS], hm_nvis;
static int past_pending(int i) { return past[i].pending_audio > 0 || past[i].unsent || past[i].err_flag; }
static void past_status_sub(int i, char *out, size_t on) {
	const Past *p = &past[i];
	if (past_live(i)) {
		snprintf(out, on, "Answering\xe2\x80\xa6");
	} else if (p->pending_audio > 0) {
		snprintf(out, on, agent_audio_syncing(p->pending_base) ? "Syncing audio\xe2\x80\xa6"
			: wifi_online() ? "Audio saved \xc2\xb7 syncing on connect"
			: "Audio saved \xc2\xb7 waiting for Wi-Fi");
	} else if (p->unsent) {
		snprintf(out, on, wifi_online() ? "Pending \xc2\xb7 Ready to send" : "Pending \xc2\xb7 Waiting for Wi-Fi");
	} else if (p->err_flag) {
		snprintf(out, on, "Error \xc2\xb7 Tap to retry");
	} else {
		past_when(p->when, out, on);
	}
	if (p->book[0]) snprintf(out + strlen(out), on - strlen(out), " \xc2\xb7 %s", p->book);
	else if (p->voice && !p->pending_audio && !p->unsent) snprintf(out + strlen(out), on - strlen(out), " \xc2\xb7 Talked");
}
static void draw_inline_filters(double x, double y, double w, double h, int cur, int hot0, int n_pend, int n_work) {
	char l0[24] = "All", l1[32], l2[32];
	if (n_pend > 0) snprintf(l1, sizeof(l1), "Pending %d", n_pend);
	else snprintf(l1, sizeof(l1), "Pending");
	if (n_work > 0) snprintf(l2, sizeof(l2), "Working %d", n_work);
	else snprintf(l2, sizeof(l2), "Working");
	const char *lbl[3] = {l0, l1, l2};
	double fr[3] = {0.22, 0.39, 0.39};
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 1.5, BLACK);
	double sx = x;
	for (int i = 0; i < 3; i++) {
		double sw = w * fr[i];
		if (i == cur) {
			round_rect(sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2, BLACK);
		} else if (i > 0 && i - 1 != cur) {
			line(sx, y + 8, sx, y + h - 8, 1.0, LIGHT);
		}
		text_box(SEMI, 8.0, sx + 4, y, sw - 8, h, CENTRE, i == cur ? WHITE : BLACK, lbl[i]);
		hot_shape(hot0 + i, sx, y - 8, sw, h + 16, sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2);
		sx += sw;
	}
}
static void assistant_status(char *o, size_t n) {   /* optional 1-line status written by pyapps/assistant (e.g. held session) */
	char p[700];
	o[0] = 0;
	snprintf(p, sizeof(p), "%s/assistant/status.txt", cs_home);
	if (read_file(p, o, n) > 0) o[strcspn(o, "\r\n")] = 0;
}
static void icon_folder(double cx, double cy, double s, int g) {   /* simple crisp folder glyph for Files */
	double w = s * 0.92, h = s * 0.68, x = cx - w / 2, y = cy - h / 2 + s * 0.05;
	round_frame(x, y, w, h, 8, 2.5, g);
	round_rect(x, y - s * 0.14, w * 0.44, s * 0.18, 5, g);
	line(x + 10, y + h * 0.42, x + w - 10, y + h * 0.42, 2, g);
}
static void icon_sliders(double cx, double cy, double s, int g) {   /* three clean horizontal sliders for Options */
	static const double pos[3] = {0.28, 0.72, 0.42};
	double w = s * 0.92, x = cx - w / 2, r = s * 0.11;
	for (int i = 0; i < 3; i++) {
		double y = cy + (i - 1) * s * 0.28, kx = x + w * pos[i];
		line(x, y, x + w, y, 2.5, g);
		disc(kx, y, r, WHITE);
		ring(kx, y, r, 2.5, g);
	}
}
static void home_sync(void) {   /* a chat left: filed away; the list again */
	ag_paths();
	ag_load_book_choice();   /* (its book goes into the sidecar) */
	if (ag_fsize(ag_conv) > 0) {   /* (its answer still coming: it comes into the filed chat) */
		ag_archive_chat();
		unlink(ag_book_file);
		ag_load_book_choice();
	}
	scan_past();
}
void ag_icon_voice_bars(double cx, double cy, double s, int g) {   /* (the Voice mode card's five bars, small) */
	static const double H[5] = {0.3, 0.62, 0.92, 0.62, 0.3};
	for (int i = 0; i < 5; i++) round_rect(cx - s * 0.5 + i * s * 0.22, cy - H[i] * s / 2, s * 0.13, H[i] * s, s * 0.065, g);
}
static void hm_row(int id, double y, const char *title, const char *sub, int book) {   /* BOOK 2: a call's */
	double tx = MARGIN + (book ? 44 : 0);
	if (book == 2) ag_icon_voice_bars(MARGIN + 14, y + H_ROW_H / 2 - 2, 40, DARK);
	else if (book) icon_kindle(MARGIN + 16, y + H_ROW_H / 2 - 2, 52, DARK);
	text_box(SEMI, 11.5, tx, y + 10, DW - MARGIN - tx, 44, LEFT, BLACK, title);
	text_box(SANS, 9.5, tx, y + 54, DW - MARGIN - tx, 36, LEFT, DARK, sub);
	hline(MARGIN, DW - MARGIN, y + H_ROW_H - 2, 1.5, LIGHT);
	hot(id, MARGIN - 14, y + 2, DW - 2 * MARGIN + 28, H_ROW_H - 6, 14);
}
static void home_draw(void) {
	clear_screen(WHITE);
	header(ag_chat_title(), NULL, 0);
	double full_w = DW - 2 * MARGIN, gap = 16;
	/* Row 1: Persistent private Personal Assistant card + read-only Files › button */
	double fw = 162, aw = full_w - fw - gap;
	char ast[160];
	assistant_status(ast, sizeof(ast));
	round_rect(MARGIN, HM_Y1, aw, HM_H1, 22, BLACK);
	icon_agent(MARGIN + 60, HM_Y1 + HM_H1 / 2, 68, WHITE);
	text_box(SEMI, 14.5, MARGIN + 112, HM_Y1 + 26, aw - 126, 46, LEFT, WHITE, "Personal Assistant");
	text_box(SANS, 9.0, MARGIN + 112, HM_Y1 + 76, aw - 126, 42, LEFT, LIGHT,
		 ast[0] ? ast : "Knows you \xc2\xb7 Local \xc2\xb7 Voice-first");
	hot(HOT_HM_ASSIST, MARGIN, HM_Y1, aw, HM_H1, 22);
	double fx = MARGIN + aw + gap;
	round_rect(fx, HM_Y1, fw, HM_H1, 22, WHITE);
	round_frame(fx, HM_Y1, fw, HM_H1, 22, 3, BLACK);
	icon_folder(fx + fw / 2, HM_Y1 + 50, 50, BLACK);
	text_box(SEMI, 10.5, fx + 8, HM_Y1 + 90, fw - 16, 36, CENTRE, BLACK, "Files \xe2\x80\xba");
	hot(HOT_HM_FILES, fx, HM_Y1, fw, HM_H1, 22);
	/* Row 2: Blank Slate (fresh clean-slate voice/text chat, no personal memory) + Options › (books, models & modes) */
	round_rect(MARGIN, HM_Y2, aw, HM_H2, 22, WHITE);
	round_frame(MARGIN, HM_Y2, aw, HM_H2, 22, 3, BLACK);
	ag_icon_voice_bars(MARGIN + 60, HM_Y2 + HM_H2 / 2, 50, BLACK);
	text_box(SEMI, 14.5, MARGIN + 112, HM_Y2 + 22, aw - 126, 46, LEFT, BLACK, "Blank Slate");
	text_box(SANS, 9.0, MARGIN + 112, HM_Y2 + 72, aw - 126, 40, LEFT, DARK,
		 "Fresh \xc2\xb7 No personal memory");
	hot(HOT_HM_VOICE, MARGIN, HM_Y2, aw, HM_H2, 22);
	round_rect(fx, HM_Y2, fw, HM_H2, 22, WHITE);
	round_frame(fx, HM_Y2, fw, HM_H2, 22, 3, BLACK);
	icon_sliders(fx + fw / 2, HM_Y2 + 46, 48, BLACK);
	text_box(SEMI, 10.5, fx + 8, HM_Y2 + 84, fw - 16, 36, CENTRE, BLACK, "Options \xe2\x80\xba");
	hot(HOT_HM_NEW, fx, HM_Y2, fw, HM_H2, 22);
	double y = HM_LIST_Y > HM_Y2 + HM_H2 + 20 ? HM_LIST_Y : HM_Y2 + HM_H2 + 20;
	int n_pend = 0, n_work = 0;
	for (int i = 0; i < npast; i++) {
		if (past_live(i)) n_work++;
		if (past_pending(i)) n_pend++;
	}
	if (hm_note[0]) {
		text_wrap(SANS, 9, MARGIN, y + 2, DW - 2 * MARGIN, 2, 0, LEFT, BLACK, hm_note);
	} else {
		double fw_seg = 414.0, fx_seg = DW - MARGIN - fw_seg;
		text_box(SEMI, 12, MARGIN, y, fx_seg - MARGIN - 12, 56, LEFT, BLACK, "Recent chats \xe2\x80\xba");
		hot(HOT_HM_ALL, MARGIN - 14, y, fx_seg - MARGIN + 6, 58, 14);
		draw_inline_filters(fx_seg, y + 6, fw_seg, 42, hm_filter, HOT_HM_F0, n_pend, n_work);
	}
	hline(MARGIN, DW - MARGIN, y + 58, 2, BLACK);
	y += 62;
	hm_nvis = 0;
	for (int i = 0; i < npast && hm_nvis < HM_ROWS; i++) {
		int live = past_live(i);
		if (hm_filter == 1 && !past_pending(i)) continue;
		if (hm_filter == 2 && !live) continue;
		char when[240];
		past_status_sub(i, when, sizeof(when));
		hm_row(HOT_HM_ROW0 + hm_nvis, y, past[i].title, when, past[i].voice ? 2 : past[i].book[0] != 0);
		if (live) live_dots(DW - MARGIN - 30, y + 30);
		hm_vis[hm_nvis++] = i;
		y += H_ROW_H;
	}
	if (!hm_nvis) {
		const char *empty = hm_filter == 1 ? "Nothing pending right now."
				  : hm_filter == 2 ? "Nothing running right now."
				  : "Your chats show here. Each one is kept once you go back from it.";
		text_wrap(SANS, 10.5, MARGIN + 30, y + 30, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, empty);
	}
}
static void home_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	hm_note[0] = 0;
	if (e->hot == HOT_HM_ALL) { push(&agent_history_screen); return; }
	if (e->hot >= HOT_HM_F0 && e->hot < HOT_HM_F0 + 3) {
		int nf = e->hot - HOT_HM_F0;
		if (nf != hm_filter) hm_filter = nf, redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_HM_ASSIST || e->hot == HOT_HM_FILES) {
		Screen *s = pyapp_screen("assistant");
		if (s) {
			logm("bookchat: open assistant (%s)", e->hot == HOT_HM_FILES ? "files" : "session");
			pyapp_push_at(s, e->hot == HOT_HM_FILES ? "!files" : "!session");
		} else {
			snprintf(hm_note, sizeof(hm_note), "Assistant isn't installed yet.");
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot == HOT_HM_VOICE) {
		llm_next_reset();
		ag_archive_chat();
		unlink(ag_book_file);
		ag_load_book_choice();
		if (headset_calls()) {
			logm("bookchat: blank slate voice");
			agent_call_open();
		} else {
			ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
			logm("bookchat: blank slate text");
			push(&agent_screen);
		}
		return;
	}
	if (e->hot == HOT_HM_NEW) {
		char bm[640];   /* (a new chat defaults to whole-book mode) */
		snprintf(bm, sizeof(bm), "%s/config/bookmode", cs_home), unlink(bm);
		ag_archive_chat();
		unlink(ag_book_file);
		ag_load_book_choice();
		ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
		logm("bookchat: a new chat");
		push(&agent_screen);
		return;
	}
	int k = e->hot - HOT_HM_ROW0;
	if (k >= 0 && k < hm_nvis && hm_vis[k] >= 0 && hm_vis[k] < npast && reopen_file(hm_vis[k])) push(&agent_screen);
}
static void home_enter(void) {
	hm_note[0] = 0, ag_home_open_chat = 0;
	home_sync();
	if (wifi_online()) agent_sync_pending();
	if (ag_turns_running()) agent_home_screen.tick_ms = 5000;
	agent_models_refresh();
}
static void home_resume(void) {   /* back from a chat, the list or the picker */
	if (ag_home_open_chat) { ag_home_open_chat = 0; push(&agent_screen); return; }
	home_sync();
	if (ag_turns_running()) agent_home_screen.tick_ms = 5000;
}
static void home_tick(void) {   /* (answers coming: the Kindle kept awake for them) */
	if (ag_turns_running()) keep_awake();
	else agent_home_screen.tick_ms = 0;
}
/* a filed chat's answer ended: the lists say so */
void ag_home_jobs_changed(void) {
	if (top() == &agent_home_screen) scan_past(), redraw(RD_FAST);
	else if (top() == &agent_history_screen) scan_past(), h_build(), redraw(RD_FAST);
}
Screen agent_home_screen = {
	.name = "bookchat_home", .enter = home_enter, .draw = home_draw, .event = home_event, .resume = home_resume,
	.tick = home_tick,
};


/* ---- Apps › hold Agent: its settings (RApp.settings) --------------------------------------------------------------- */
enum { HOT_SET_MODEL = SETTING_HOT0, HOT_SET_MORE, HOT_SET_SEARCH0, HOT_SET_PAGE0 = HOT_SET_SEARCH0 + 4, HOT_SET_TOOL0 = HOT_SET_PAGE0 + 4 };
/* per-answer web limits: config/web_searches and config/web_pages, read by agenttools.c (defaults: 3 and 6) */
static const int WEB_S[4] = {1, 2, 3, 5}, WEB_P[4] = {2, 4, 6, 10};
static int web_ix(const char *key, const int *v, int def) {
	char b[16];
	llm_default_setting(key, b, sizeof(b));
	int n = atoi(b) > 0 ? atoi(b) : def, best = 0;
	for (int i = 0; i < 4; i++)
		if (abs(v[i] - n) < abs(v[best] - n)) best = i;
	return best;
}
/* default tool sets for a new one-off chat: config/tools_web, tools_views ("off" or on; unset means on).
 * Personal Calendar & To-do live exclusively in the private local Assistant, never in one-off chats. */
static const char *const TOOL_K[OPT_NSETS] = {"tools_web", "tools_views"};
static int default_tool_on(int i) {
	char v[16], o[16];
	llm_default_setting(TOOL_K[i], v, sizeof(v));
	llm_default_setting("tools", o, sizeof(o));
	return v[0] ? strcmp(v, "off") != 0 : strcmp(o, "off") != 0;
}
double agent_settings(double y) {
	static const char *const LS[] = {"1", "2", "3", "5"}, *const LP[] = {"2", "4", "6", "10"};
	char m[200] = "", def[200], cur[200];
	LlmModel lm;
	if (llm_models(def, sizeof(def), cur, sizeof(cur)) == 0 && def[0]) llm_model_meta(def, &lm), snprintf(m, sizeof(m), "%s", lm.name[0] ? lm.name : def);
	y = setting_section(y, "A NEW CHAT");
	y = setting_row(y, HOT_SET_MODEL, "Default model", m[0] ? m : "Not set up");
	y = setting_row(y, HOT_SET_MORE, "Chat settings", "Thinking, terse replies");
	static const char *const TN[OPT_NSETS] = {"Web search", "Generative UI"},
			      *const TS[OPT_NSETS] = {"Searches and reads pages",
						      "Draws charts, tables and cards in its answers"};
	y = setting_section(y, "TOOLS IN A NEW CHAT");
	for (int i = 0; i < OPT_NSETS; i++) y = setting_switch(y, HOT_SET_TOOL0 + i, TN[i], TS[i], default_tool_on(i));
	y = setting_section(y, "THE WEB, FOR ONE ANSWER");
	y = setting_choice(y, "Searches", LS, 4, web_ix("web_searches", WEB_S, 3), HOT_SET_SEARCH0);
	y = setting_choice(y, "Pages read", LP, 4, web_ix("web_pages", WEB_P, 6), HOT_SET_PAGE0);
	return y;
}
int agent_settings_tap(const Ev *e) {
	if (e->hot == HOT_SET_MODEL) { agent_default_model_open(); return 1; }
	if (e->hot == HOT_SET_MORE) { agent_settings_from_apps(); return 1; }
	if (e->hot >= HOT_SET_TOOL0 && e->hot < HOT_SET_TOOL0 + OPT_NSETS) {   /* (write all three keys; keep legacy "tools" on as fallback) */
		int on[OPT_NSETS];
		for (int i = 0; i < OPT_NSETS; i++) on[i] = default_tool_on(i);
		on[e->hot - HOT_SET_TOOL0] ^= 1;
		for (int i = 0; i < OPT_NSETS; i++) llm_set_setting(TOOL_K[i], on[i] ? "on" : "off");
		llm_set_setting("tools", "on");
		logm("bookchat: by default, tools %s %s", TOOL_K[e->hot - HOT_SET_TOOL0] + 6, on[e->hot - HOT_SET_TOOL0] ? "on" : "off");
		redraw(RD_FAST);
		return 1;
	}
	if (e->hot >= HOT_SET_SEARCH0 && e->hot < HOT_SET_SEARCH0 + 8) {
		int pg = e->hot >= HOT_SET_PAGE0, i = e->hot - (pg ? HOT_SET_PAGE0 : HOT_SET_SEARCH0);
		char v[8];
		snprintf(v, sizeof(v), "%d", (pg ? WEB_P : WEB_S)[i]);
		llm_set_setting(pg ? "web_pages" : "web_searches", v);
		logm("bookchat: the web for one answer: %s %s", v, pg ? "pages" : "searches");
		redraw(RD_FAST);
		return 1;
	}
	return 0;
}
