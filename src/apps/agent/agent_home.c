/*
 * agent_home.c — Agent home screen, Recent chats/History list, and Apps settings rows.
 */
#include "agent_internal.h"

/* ---- History: the filed-away conversations ------------------------------------------------------------------ */
typedef struct { char name[40], title[160], book[120]; time_t when; int n, voice; } Past;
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
	snprintf(p, sizeof(p), "%s/chats/%s", kapps_home, past[i].name);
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
	snprintf(d, sizeof(d), "%s/chats", kapps_home);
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
		/* (its first question is near the top: the first 16 kB read, the whole file only if it isn't there. Every chat
		 * was read whole, up to 1 MB each, at each opening of the Bot's home until 2026-11-15) */
		for (long max = 16384; !p->title[0] && max <= 1 << 20; max = max == 16384 ? 1 << 20 : (1 << 20) + 1) {
		char *all = ag_slurp(f, max);
		int whole = all && (long)strlen(all) < max;
		for (char *line = all ? strtok(all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
			if (strncmp(line, "{\"role\":\"tool\"", 14) == 0) continue;
			if (p->title[0]) break;
			int nt = json_parse(line, strlen(line), t, 64), r = nt > 0 ? json_get(line, t, 0, "role") : -1;
			int k = nt > 0 ? json_get(line, t, 0, "content") : -1;
			if (r >= 0 && k >= 0 && json_eq(line, t, r, "user") && t[k].type == J_STR) {
				int sh = json_get(line, t, 0, "shown");   /* (agentkit's: what was typed, when more was sent) */
				if (json_get(line, t, 0, "voice") >= 0) p->voice = 1;   /* (a call in the Python Voice mode, kept as a chat) */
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
		free(all);
		if (whole) break;
		}
		if (!p->title[0]) snprintf(p->title, sizeof(p->title), "(no question)");
		char sc[720], b[AG_MAX_ITEMS * 1000 + 100];   /* its book (and how many more: "Title +2") */
		ag_sidecar_path(f, sc, sizeof(sc));
		if (read_file(sc, b, sizeof(b)) > 0 && strchr(b, '\t')) {
			int more = -1;
			for (const char *c = b; *c; c++) more += *c == '\n' && c[1];
			snprintf(p->book, sizeof(p->book), "%.*s", (int)strcspn(strchr(b, '\t') + 1, "\n"), strchr(b, '\t') + 1);
			if (more > 0 && p->book[0]) snprintf(p->book + strlen(p->book), sizeof(p->book) - strlen(p->book), " +%d", more);
		}
		ag_voice_path(f, sc, sizeof(sc));
		p->voice = exists(sc);
		npast++;
	}
	if (dir) closedir(dir);
	if (npast) qsort(past, npast, sizeof(Past), cmp_past);
	int np = npast ? (npast + H_PER - 1) / H_PER : 1;
	if (hpage >= np) hpage = np - 1;
}
static void past_when(time_t t, char *o, size_t on) {   /* "Today 7:28 PM" (the count went: the user, 2026-10-31) */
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
	snprintf(from, sizeof(from), "%s/chats/%s", kapps_home, name);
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
/* (rossini.h) a call over: the chat it was talked in, chats/NAME, in front again with its box (the screen under the call
 * when it was talked in from there; else opened over what is in front) */
void agent_back_from_call(const char *name) {
	char p[700];
	ag_paths();
	snprintf(p, sizeof(p), "%s/chats/%s", kapps_home, name);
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
			snprintf(p, sizeof(p), "%s/chats/%s", kapps_home, past[hconfirm].name);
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


/* ---- home (bookchat_home: the Kindle Basic 2024, 2026-11-08, the user: "When it opens I want a welcome screen where I
 * can start a new chat … or a Book Chat … below it a history with the last 3ish chats … tapping Recent Chats > opens
 * the full list") ---------------------------------------------------------------------------------------------------
 * New chat (no book, no book bar) · Book chat (the picker; the choice starts the chat), then the latest chats and
 * Recent chats › (History, filtered). The chat's ‹ comes back here, and the chat is filed away as it does (archive_chat:
 * every chat is in History then; not while its answer is coming: the turn writes to it, so it shows at the top as
 * "Answering…" and is filed once it's done). ✕ here closes the app. */
#define HM_Y (HEADER_H + 36)
#define HM_H 176.0
#define HM_ROWS 6   /* (3 until 2026-12-03, the user: "the 'Recent chats>' is too high on the screen.. it should expand to
		      * show the last 5 threads and move down so it doesn't have blank space on the bottom of the screen"; 6 since
		      * the Book chat card went: "add yet one more row to recent chats as there is still free space") */
#define HM_LIST_Y (DH - 14 - HM_ROWS * H_ROW_H - 62)   /* "Recent chats ›": its five rows end at the screen's foot */
enum { HOT_HM_NEW = 1, HOT_HM_ALL, HOT_HM_LIVE, HOT_HM_ROW0 = 100 };
static char hm_note[160];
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
static void hm_card(int id, double x, double w, const char *label, const char *sub, int primary, int book) {   /* BOOK 2: voice */
	double y = HM_Y;
	if (primary) round_rect(x, y, w, HM_H, 22, BLACK);
	else round_rect(x, y, w, HM_H, 22, WHITE), round_frame(x, y, w, HM_H, 22, 3, BLACK);
	int g = primary ? WHITE : BLACK;
	if (book == 2) {   /* a voice: five bars, the middle one tallest */
		static const double H[5] = {22, 46, 68, 46, 22};
		for (int i = 0; i < 5; i++) round_rect(x + w / 2 - 44 + i * 19, y + 54 - H[i] / 2, 12, H[i], 6, g);
	} else if (book) icon_kindle(x + w / 2, y + 56, 104, g);   /* (its drawing is half the size of the bot's at one S) */
	else icon_agent(x + w / 2, y + 54, 74, g);
	int three = w < 260;   /* (three across: the words a little smaller, to their card's edges) */
	text_box(SEMI, three ? 11 : 13, x + 4, y + 96, w - 8, 44, CENTRE, g, label);
	text_box(SANS, three ? 8.5 : 9, x + 4, y + 136, w - 8, 30, CENTRE, primary ? LIGHT : DARK, sub);
	hot(id, x, y, w, HM_H, 22);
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
	hm_card(HOT_HM_NEW, MARGIN, DW - 2 * MARGIN, "New chat", "Ask, or add what you read", 1, 0);
	double y = HM_LIST_Y > HM_Y + HM_H + 22 ? HM_LIST_Y : HM_Y + HM_H + 22;
	if (hm_note[0]) text_wrap(SANS, 9, MARGIN, y + 2, DW - 2 * MARGIN, 2, 0, LEFT, BLACK, hm_note);   /* (in the heading's place while
		it is shown: no room above it with six rows) */
	else text_box(SEMI, 12, MARGIN, y, DW - 2 * MARGIN, 56, LEFT, BLACK, "Recent chats \xe2\x80\xba");
	hline(MARGIN, DW - MARGIN, y + 58, 2, BLACK);
	hot(HOT_HM_ALL, MARGIN - 14, y, DW - 2 * MARGIN + 28, 58, 14);
	y += 62;
	int shown = 0;
	for (int i = 0; i < npast && shown < HM_ROWS; i++, shown++, y += H_ROW_H) {
		char when[240];
		past_when(past[i].when, when, sizeof(when));
		if (past_live(i)) snprintf(when, sizeof(when), "Answering\xe2\x80\xa6");   /* (its answer coming: the dots too) */
		if (past[i].book[0]) snprintf(when + strlen(when), sizeof(when) - strlen(when), " \xc2\xb7 %s", past[i].book);
		else if (past[i].voice) snprintf(when + strlen(when), sizeof(when) - strlen(when), " \xc2\xb7 Talked");
		hm_row(HOT_HM_ROW0 + i, y, past[i].title, when, past[i].voice ? 2 : past[i].book[0] != 0);
		if (past_live(i)) live_dots(DW - MARGIN - 30, y + 30);
	}
	if (!shown) text_wrap(SANS, 10.5, MARGIN + 30, y + 30, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			     "Your chats show here. Each one is kept once you go back from it.");
}
static void home_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	hm_note[0] = 0;
	if (e->hot == HOT_HM_ALL) { push(&agent_history_screen); return; }
	if (e->hot == HOT_HM_NEW) {
		char bm[640];   /* (a new chat reads a book whole, as it starts: the user, 2026-12-05, "always default to whole book") */
		snprintf(bm, sizeof(bm), "%s/config/bookmode", kapps_home), unlink(bm);
		ag_archive_chat();
		unlink(ag_book_file);
		ag_load_book_choice();
		ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
		logm("bookchat: a new chat");
		push(&agent_screen);
		return;
	}
	int i = e->hot - HOT_HM_ROW0;
	if (i >= 0 && i < npast && reopen_file(i)) push(&agent_screen);
}
static void home_enter(void) {
	hm_note[0] = 0, ag_home_open_chat = 0;
	home_sync();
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


/* ---- Apps › hold Bot: its settings (RApp.settings; in the launcher's own file until 2026-11-15) ---------------------- */
enum { HOT_SET_MODEL = SETTING_HOT0, HOT_SET_MORE, HOT_SET_SEARCH0, HOT_SET_PAGE0 = HOT_SET_SEARCH0 + 4, HOT_SET_TOOL0 = HOT_SET_PAGE0 + 4 };
/* the web for one answer (the user, 2026-12-02: "any limitations or caps on web fetch and search" as "a setting for the
 * Agent app"): config/web_searches, config/web_pages, read by agenttools.c (3 and 6 when not set) */
static const int WEB_S[4] = {1, 2, 3, 5}, WEB_P[4] = {2, 4, 6, 10};
static int web_ix(const char *key, const int *v, int def) {
	char b[16];
	llm_default_setting(key, b, sizeof(b));
	int n = atoi(b) > 0 ? atoi(b) : def, best = 0;
	for (int i = 0; i < 4; i++)
		if (abs(v[i] - n) < abs(v[best] - n)) best = i;
	return best;
}
/* the sets of tools a new chat starts with (the user, 2026-12-05: "a default tools section to agent settings. They should
 * all default on at first"): config/tools_web, tools_cal, tools_views ("off" or on; none written: on). A new chat's
 * Tools chips change that chat's alone (#180) */
static const char *const TOOL_K[OPT_NSETS] = {"tools_web", "tools_cal", "tools_views"};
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
	static const char *const TN[OPT_NSETS] = {"Web search", "Calendar & Todo", "Generative UI"},
			      *const TS[OPT_NSETS] = {"Searches and reads pages", "Reads and adds events and to-dos (asks first)",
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
	if (e->hot >= HOT_SET_TOOL0 && e->hot < HOT_SET_TOOL0 + OPT_NSETS) {   /* (all three written: "tools" on, the old switch) */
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
