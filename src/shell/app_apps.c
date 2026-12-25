/*
 * app_apps.c — Apps launcher, Settings/Beta folders, app registry (C_APPS + discovered Python apps),
 * paged grid, and tile drawing.
 *
 * First page(s): first-party built-in apps (the Beta folder, then Settings, last).
 * Next page(s): Vibe app followed by vibe-coded apps (outline tiles, never on the first page).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "icons.h"
#include "json.h"
#include "apps_int.h"
#include "abook.h"
#include "agent.h"
#include "app_audio.h"
#include "app_example.h"   /* (an app's own header says what its row names: docs/writing-an-app.md) */
#include "app_books.h"
#include "app_hotspot.h"
#include "app_messages.h"
#include "app_papers.h"
#include "app_storytime.h"
#include "papers_files.h"
#include "pod.h"

/* Built-in C apps: Apps grid (util 0), Settings folder (util 1), the Beta folder (util 2; its id is "experiments"), and
 * tileless routes (util -1). Python apps are discovered from disk and inserted via their app.json "after" chain in
 * apps_build below, giving the first-party order on page 1: Assistant · Calendar · Journal · Messages · Scratch /
 * Books · Papers · Audio · Images · Debate / Academy · Logic · Beta · Settings (Beta holds Cashu, Talk, Pray, Math,
 * Storytime; the Kobo tile is tucked inside Settings). First-party apps fill the first page(s); Vibe code and
 * vibe-coded apps always start on a new page (apps_slots). */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   /* (most rows have no tick or online: NULL) */
static const RApp C_APPS[] = {
	{"chat", "Assistant", "Ask anything", icon_agent, 0, &agent_home_screen, 1, .settings = agent_settings, .settings_tap = agent_settings_tap},
	{"messages", "Messages", "White Noise or Bitchat", icon_messages, 0, &messages_pick_screen, 0, .settings = messages_settings, .settings_tap = messages_settings_tap, .sync_open = 1},
	{"reader", "Books", "E-books and read-aloud", icon_books, 0, &books_screen, 0, .settings = reader_settings, .settings_tap = reader_settings_tap},
	{"papers", "Papers", "the latest arXiv papers", icon_papers, 0, &papers_screen, 1, .settings = papers_settings, .settings_tap = papers_settings_tap},
	{"audio", "Audio", "Podcasts and audio files", icon_audiobooks, 0, &audio_screen, 0, podcasts_bg_tick, .settings = audio_settings, .settings_tap = audio_settings_tap, .sync_open = 1},
	{"books", "Books", NULL, NULL, -1, &books_screen, 0, .settings = reader_settings, .settings_tap = reader_settings_tap},
	{"podcasts", "Podcasts", "Listen to the world", icon_podcasts, 0, &podcasts_screen, 0, .settings = podcasts_settings, .settings_tap = podcasts_settings_tap, .sync_open = 1},
	{"audiobooks", "Audiobooks", "Remember cassette tapes?", icon_audiobooks, 0, &audiobooks_screen, 0, .settings = audiobooks_settings, .settings_tap = audiobooks_settings_tap},
	{"experiments", "Beta", "Apps still being tried", icon_experiments, 0, NULL, 0},   /* (folder: util 2) */
	{"storytime", "Storytime", "Endless new adventures", icon_storytime, 2, &storytime_screen, 1, .settings = storytime_settings, .settings_tap = storytime_settings_tap},
	{"utilities", "Settings", "Wi-Fi, SSH and more!", icon_utilities, 0, NULL, 0},
	/* C apps treated as vibe-coded tiles (placed after Settings on page 2) */
	{"pinknoise", "Pink Noise", "Rain, fire, waves… mixed", icon_pinknoise, 0, &pinknoise_screen, 0, pinknoise_tick, .vibe = 1},
	{"hotspot", "Hotspot Hunt", "Which way is the router?", icon_hotspot, 0, &hotspot_screen, 0, .vibe = 1},
	/* Settings folder (util = 1): page 1 starts with About | Start up | Kobo | Wi-Fi; Power and Cover are consolidated into Bluetooth and Display */
	{"about", "About", "This build and this Kobo", icon_about, 1, &about_screen, 0},
	{"startup", "Start up", "Kobo or CyberSlate", icon_startup, 1, &startup_screen, 0},
	{"kindle", "Kobo", "Open Kobo's stock UI", icon_kindle_kid, 1, NULL, 0},
	{"wifi", "Wi-Fi", "Networks, on and off", icon_wifi_tile, 1, &wifinets_screen, 0},
	{"ssh", "SSH", "Log in remotely", icon_ssh, 1, &ssh_screen, 0},
	{"bluetooth", "Bluetooth", "Headphones, keyboards, radios", icon_bluetooth, 1, &bluetooth_screen, 0, .settings = voice_settings, .settings_tap = voice_settings_tap},
	{"display", "Display", "Sleep timeout and cover", icon_display, 1, &display_screen, 0},
	{"screensaver", "Screensaver", "Kobo's sleep mode", icon_screensaver, 1, &screensaver_screen, 0},
	{"sync", "Sync", "Updates while asleep", icon_sync, 1, &sync_screen, 0},
	{"button", "Button", "Power and page buttons", icon_button, 1, &button_screen, 0},
	{"battery", "Battery", "Track use over time", icon_battery_tile, 1, &battery_screen, 0},
	{"keyboard", "Keyboard", "Key style, swipe typing", icon_keyboard_tile, 1, &keyboard_screen, 0},
	{"unlock", "Unlock", "Pattern, PIN or none", icon_unlock, 1, &unlock_screen, 0},
	{"nightshift", "Night Shift", "The light and warmth at night", icon_nightshift, 1, &nightshift_screen, 0},
	{"webconfig", "Web Config", "direct-connect to config", icon_webconfig, 1, &webconfig_screen, 0},
	{"providers", "Providers", "Your AI server", icon_providers, 1, &providers_screen, 0},
	{"localsend", "LocalSend", "Files from your phone, no cable", icon_localsend, 1, &localsend_app_screen, 0},
	{"vibecode", "Tickets", "Tell the agent what to change", icon_tickets, 1, &tickets_screen, 0},
	{"piggyback", "Piggyback", "Your phone's internet, no hotspot", icon_piggyback, 1, &piggyback_screen, 0},
	{"wordmark", "Wordmark", "CYBERSLATE's lettering", icon_wordmark, 1, &wordmark_screen, 0},
	{"hidden", "Hidden apps", "Apps you don't use, off", icon_hidden, 1, &hidden_screen, 0},
	/* Tileless routes (opened by CLI, deep link, or another app) */
	{"apps", "Apps", "", NULL, -1, &apps_screen, 0},
	{"whitenoise", "White Noise", "", NULL, -1, &whitenoise_screen, 1, .sync_open = 1},
	{"bitchat", "Bitchat", "", NULL, -1, &bitchat_screen, 0},
	{"day", "", "", NULL, -1, NULL, 1},
	{"tomorrow", "", "", NULL, -1, NULL, 1},
	{"example", "Tally", "The example app", icon_example, -1, &example_screen, 0, .settings = example_settings, .settings_tap = example_settings_tap},
};
#pragma GCC diagnostic pop
#define NC_APPS (int)(sizeof(C_APPS) / sizeof(C_APPS[0]))

/* What the C apps give the system as it starts (os.h: players, Reader, chat picker). In this order a press of the
 * headset's is offered to the players when none has the audio */
void apps_setup(void) { agent_setup(), audio_setup(), reader_setup(), pinknoise_setup(); }
/* The C apps' subcommands: work done in a child with no window (os.h: os_sub) */
int (*apps_sub(const char *name))(int argc, char **argv) {
	static const struct { const char *name; int (*run)(int argc, char **argv); } SUBS[] = {
		{"abook-index", abook_index_main}, {"abook-serve", abook_serve_main}, {"pod-art", pod_art_main}, {"pod-feed", pod_feed_main},
		{"ocr-req", papers_ocr_req_main},
	};
	for (size_t i = 0; i < sizeof(SUBS) / sizeof(SUBS[0]); i++)
		if (!strcmp(SUBS[i].name, name)) return SUBS[i].run;
	return NULL;
}
/* A C app's inner screen for `cyberslate shot APP+NAME` (NULL: not a C app's inner screen) */
Screen *apps_inner_screen(const char *n) {
	static const struct { const char *name; Screen *s; } LIST[] = {
		{"book_sheet", &book_sheet_screen}, {"book_info", &book_info_screen},
		{"papers_choose", &papers_choose_screen}, {"papers_topics", &papers_topics_screen},
		{"papers_file", &papers_file_screen}, {"papers_file_pages", &papers_file_pages_screen},
		{"reader", &reader_screen}, {"reader_toc", &reader_toc_screen},
		{"audiobook", &audiobook_screen}, {"audiobook_contents", &audiobook_contents_screen},
		{"audiobook_sleep", &ab_sleep_screen}, {"audiobook_headphones", &ab_out_screen},
		{"audiobook_actions", &ab_actions_screen}, {"audiobook_add", &ab_add_screen},
		{"audiobook_source", &ab_src_screen}, {"audiobook_effects", &ab_fx_screen},
		{"podcast_show", &podcast_show_screen}, {"podcast_search", &podcast_search_screen},
		{"podcast_notes", &podcast_notes_screen}, {"podcast_actions", &podcast_actions_screen},
		{"bitchat_dm", &bitchat_dm_screen}, {"bitchat_name", &bitchat_name_screen},
		{"pn_mixes", &pn_mixes_screen}, {"pn_timer", &pn_timer_screen}, {"pn_headphones", &pn_out_screen},
	};
	for (size_t i = 0; i < sizeof(LIST) / sizeof(LIST[0]); i++)
		if (!strcmp(LIST[i].name, n)) return LIST[i].s;
	return NULL;
}
/* C-app tab aliases (PUSH_ONLY NULL) and open-time protocol routing (PUSH_ONLY set: returns NULL when handled here,
 * or sets *PUSH_ONLY to push a picker screen without opening a protocol). */
const char *apps_open_route(const char *app, Screen **push_only) {
	if (!push_only) {
		if (!strcmp(app, "music") || !strcmp(app, "audio:music")) { audio_open_tab(3); return "audio"; }
		if (!strcmp(app, "audio:podcasts")) { audio_open_tab(0); return "audio"; }
		if (!strcmp(app, "audio:books")) { audio_open_tab(1); return "audio"; }
		if (!strcmp(app, "audio:youtube")) { audio_open_tab(2); return "audio"; }
		if (!strcmp(app, "audio:radio")) { audio_open_tab(4); return "audio"; }
		if (!strcmp(app, "ocr") || !strcmp(app, "papers:files")) { papers_open_tab(1); return "papers"; }
		if (!strcmp(app, "papers:arxiv")) { papers_open_tab(0); return "papers"; }
		return app;
	}
	*push_only = NULL;
	if (!strcmp(app, "messages")) {
		if (!*messages_proto()) { *push_only = &messages_pick_screen; return NULL; }
		return messages_proto();
	}
	if (!strcmp(app, "bitchat") && !messages_bitchat_on()) {
		logm("apps: bitchat is off: its settings instead");
		apps_info("messages");
		return NULL;
	}
	return app;
}
/* C-app deep links for CLI / `cyberslate shot` (Storytime): returns 1 if APP matched */
int apps_deep_parse(const char *app, const char **base_out, int *st_out) {
	int st = !strcmp(app, "storytime:new") ? 1 : !strcmp(app, "storytime:pick") ? 2 :
		 !strncmp(app, "storytime:story:", 16) ? 3 : !strncmp(app, "storytime:read:", 15) ? 4 : 0;
	if (!st) return 0;
	if (st == 3) storytime_show(app + 16, 0);
	if (st == 4) storytime_show(app + 15, 1), st = 3;
	*base_out = "storytime", *st_out = st;
	return 1;
}
void apps_deep_push(int st) {
	if (st == 3) push(&storytime_story_screen);
	else if (st) push(&storytime_new_screen);
	if (st == 2) push(&storytime_pick_screen);
}
int apps_wn_active(void) { return !strcmp(messages_proto(), "whitenoise"); }
const char *apps_settings_owner(const char *front) {
	if (!strcmp(front, "agent")) return "chat";
	if ((!strcmp(front, "podcasts") || !strcmp(front, "audiobooks")) && rapp("audio")) return "audio";
	return front;
}

/* ---- the table Apps works from: the C rows, and a row for each Python app found (pyapp.c: its folder, its app.json) --
 * A Python app's tile goes after the app its manifest names ("after": a C app or another Python one, of its own kind:
 * a vibe-coded app is never among the core ones, nor a core one among those), else at the end of its kind: a core app
 * before Cashu's stub and Settings, a vibe-coded one the last of all. "last": 1 (the Vibe code app): just after
 * Settings, the first of the vibe-coded apps' page. A C row of the same id stands instead (the To-do: Calendar's tab).
 * Built at the first ask and again when Apps comes to the front (apps_refresh): a folder copied to the slate is an app
 * at the next look at Apps, with no build */
static RApp *APPS_;
static int napps, apps_cap, apps_built = -1;   /* (pyapp_scans() as the table was built) */
/* the system's glyphs an app.json may name ("icon": "book"); its own shapes: icon_ops_draw */
static const struct { const char *name; void (*fn)(double cx, double cy, double s, int g); } GLYPHS[] = {
	{"cards", icon_quizme}, {"journal", icon_journal_paper}, {"picture", icon_photos}, {"socrates", icon_socrates}, {"academy", icon_academy}, {"aristotle", icon_aristotle}, {"bitcoin", icon_bitcoin_b},
	{"eye", icon_cyber_eye}, {"checklist", icon_todo}, {"book", icon_books}, {"robot", icon_robot}, {"agent", icon_agent},
	{"calendar", icon_calendar_page}, {"newspapers", icon_news_pile}, {"papers", icon_papers}, {"podcast", icon_podcasts},
	{"cassette", icon_audiobooks}, {"storybook", icon_storytime}, {"dreamcatcher", icon_dreamcatcher}, {"compass", icon_hotspot},
	{"cashu", icon_cashu_tile},
};
static int apps_find(const char *id) {
	for (int i = 0; i < napps; i++)
		if (!strcmp(APPS_[i].id, id)) return i;
	return -1;
}
static int apps_reserve(int need) {
	if (need <= apps_cap) return 1;
	int nc = apps_cap ? apps_cap * 2 : 128;
	while (nc < need) nc *= 2;
	RApp *na = realloc(APPS_, (size_t)nc * sizeof(*APPS_));
	if (!na) return 0;
	APPS_ = na, apps_cap = nc;
	return 1;
}
static void apps_insert(int at, const PyRow *r) {
	if (!apps_reserve(napps + 1)) return;
	memmove(&APPS_[at + 1], &APPS_[at], (size_t)(napps - at) * sizeof(RApp));
	RApp a = {.id = r->id, .name = r->name, .what = r->what, .util = r->tile ? (r->util == 2 ? 2 : r->util ? 1 : 0) : -1, .screen = r->screen, .net = r->net,
		  .py_settings = r->settings, .py = 1, .icon_ops = r->icon_ops, .vibe = r->vibe, .icon_svg = r->icon_svg,
		  .making = r->making, .unmade = r->unmade, .flash_back = r->flash_back, .sync_open = r->sync_open};
	for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); i++)
		if (!strcmp(GLYPHS[i].name, r->icon)) a.icon = GLYPHS[i].fn, a.icon_ops = NULL, a.icon_svg = NULL;
	APPS_[at] = a, napps++;
}
static void apps_build(void) {
	int cap = pyapp_count();
	PyRow *py = cap > 0 ? malloc((size_t)cap * sizeof(*py)) : NULL;
	int *placed = cap > 0 ? calloc((size_t)cap, sizeof(*placed)) : NULL;
	int n = (py && placed) ? pyapp_rows(py, cap) : 0, moved = 1;
	apps_built = pyapp_scans();
	napps = 0;
	if (apps_reserve(NC_APPS + n)) {
		for (int i = 0; i < NC_APPS; i++) {
			APPS_[napps++] = C_APPS[i];
		}
	}
	for (int i = 0; i < n; i++) placed[i] = apps_find(py[i].id) >= 0;   /* (a C row of that id: it stands) */
	while (moved) {   /* insert apps that specify an "after" target of the same kind (core vs vibe-coded), repeating
			   * to resolve chains; a vibe-coded app targeting a core app falls through below so vibe-coded
			   * apps never appear on first-party pages */
		moved = 0;
		for (int i = 0; i < n; i++) {
			int at = placed[i] || !py[i].tile || !py[i].after[0] || py[i].last ? -1 : apps_find(py[i].after);
			if (at >= 0 && !APPS_[at].vibe == !py[i].vibe) apps_insert(at + 1, &py[i]), placed[i] = moved = 1;
		}
	}
	for (int i = 0; i < n; i++) {   /* the rest, in the order found: the last of the apps; no tile: the table's end */
		if (placed[i] || py[i].last) continue;
		int at = !py[i].tile ? napps : py[i].util == 2 ? apps_find("utilities") : apps_find("experiments");
		if (py[i].tile && py[i].vibe) {   /* (a vibe-coded app: the last of those, after Settings) */
			at = apps_find("utilities") + 1;
			while (at < napps && (APPS_[at].util == 0 || APPS_[at].util == 2)) at++;   /* (past any apps before Settings' own) */
		} else if (at < 0) at = apps_find("utilities");
		apps_insert(at < 0 ? napps : at, &py[i]), placed[i] = 1;
	}
	for (int i = 0; i < n; i++) {   /* "last": 1 (Vibe code, core only): placed right after Settings, before all
					 * vibe-coded apps, so it leads the vibe-coded page */
		if (placed[i]) continue;
		int at = apps_find("utilities");
		if (at >= 0) {
			for (at++; at < napps && (APPS_[at].util == 0 || APPS_[at].util == 2) && (py[i].vibe || !APPS_[at].vibe); at++) {}
		}
		apps_insert(at < 0 || !py[i].tile ? napps : at, &py[i]);
	}
	free(py);
	free(placed);
}
static int apps_n(void) {
	if (apps_built != pyapp_scans()) apps_build();
	return napps;
}
#define NAPPS apps_n()
static void apps_refresh(void) {   /* (Apps comes to the front) a new app's folder, or a manifest changed: the table again */
	pyapp_rescan();
	apps_n();
}
/* an app's own glyph (its app.json's "icon": [[shape…], …]): shapes in a box 100 across centred on (0, 0), y down, each
 * one's last number its ink (1 the glyph's colour, 0 the tile's, between: a grey):
 *   ["disc", x, y, r, c]  ["ring", x, y, r, t, c]  ["rect", x, y, w, h, r, c]  ["frame", x, y, w, h, r, t, c]
 *   ["line", x0, y0, x1, y1, t, c]  ["arc", x, y, r, t, a0, a1, c]  ["polygon", [x, y, …], c]
 *   ["text", "Aa", pt, x, y, c] (bold, centred on x, y) */
static void icon_ops_draw(const char *ops, double cx, double cy, double s, int g) {
	static jtok t[2048];
	int nt = json_parse(ops, strlen(ops), t, 2048), bg = g == WHITE ? BLACK : WHITE;
	double k = s / 100;
	if (nt < 1 || t[0].type != J_ARR) return;
	for (int i = 0; i < t[0].size; i++) {
		int o = json_at(t, 0, i);
		if (o < 0 || t[o].type != J_ARR || t[o].size < 2) continue;
		char op[12] = "", str[24] = "";
		double v[8] = {0}, pts[128];
		int nv = 0, np = 0;
		json_str(ops, t, json_at(t, o, 0), op, sizeof(op));
		for (int j = 1; j < t[o].size; j++) {
			int e = json_at(t, o, j);
			if (e < 0) break;
			if (t[e].type == J_STR) json_str(ops, t, e, str, sizeof(str));
			else if (t[e].type == J_ARR)
				for (int q = 0; q < t[e].size && np < 128; q++) {
					int pe = json_at(t, e, q);
					if (pe >= 0) pts[np] = (np % 2 ? cy : cx) + strtod(ops + t[pe].start, NULL) * k, np++;
				}
			else if (nv < 8) v[nv++] = strtod(ops + t[e].start, NULL);
		}
		if (!nv) continue;
		double c = v[nv - 1] < 0 ? 0 : v[nv - 1] > 1 ? 1 : v[nv - 1];
		int col = (int)lround(bg + (g - bg) * c);
#define PX(i) (cx + v[i] * k)
#define PY(i) (cy + v[i] * k)
		if (!strcmp(op, "disc") && nv == 4) disc(PX(0), PY(1), v[2] * k, col);
		else if (!strcmp(op, "ring") && nv == 5) ring(PX(0), PY(1), v[2] * k, v[3] * k, col);
		else if (!strcmp(op, "rect") && nv == 6) round_rect(PX(0), PY(1), v[2] * k, v[3] * k, v[4] * k, col);
		else if (!strcmp(op, "frame") && nv == 7) round_frame(PX(0), PY(1), v[2] * k, v[3] * k, v[4] * k, v[5] * k, col);
		else if (!strcmp(op, "line") && nv == 6) line(PX(0), PY(1), PX(2), PY(3), v[4] * k, col);
		else if (!strcmp(op, "arc") && nv == 7) arc(PX(0), PY(1), v[2] * k, v[3] * k, v[4], v[5], col);
		else if (!strcmp(op, "polygon") && nv == 1 && np >= 6) polygon(pts, np / 2, col);
		else if (!strcmp(op, "text") && nv == 4 && str[0])
			text_box(BOLD, v[0] * k, PX(1) - s / 2, PY(2) - v[0] * k, s, 2 * v[0] * k, CENTRE, col, str);
#undef PX
#undef PY
	}
}
void rapp_icon(const RApp *a, double cx, double cy, double s, int g) {   /* (cyberslate.h) */
	if (a->icon) a->icon(cx, cy, s, g);
	else if (a->icon_svg && svg_icon(a->icon_svg, cx, cy, s, g)) {}   /* (its icon.svg; one that can't be drawn: its initial) */
	else if (a->icon_ops) icon_ops_draw(a->icon_ops, cx, cy, s, g);
	else if (a->py) {   /* (none named, none drawn: its initial) */
		char l[8] = "";
		int n = 1;
		while (((unsigned char)a->name[n] & 0xC0) == 0x80 && n < 4) n++;   /* (a whole UTF-8 letter) */
		snprintf(l, sizeof(l), "%.*s", n, a->name);
		text_box(BOLD, s * 0.5, cx - s / 2, cy - s / 2, s, s, CENTRE, g, l);
	}
}
const RApp *rapp(const char *id) {
	size_t n = strcspn(id, ":");   /* ("todo:3": todo's) */
	for (int i = 0; i < NAPPS; i++)
		if (strlen(APPS_[i].id) == n && !strncmp(APPS_[i].id, id, n)) return &APPS_[i];
	return NULL;
}
static int all_apps_shown(void) {
	const char *e = getenv("CYBERSLATE_ALL_APPS");
	return e && *e == '1';
}
static int first_draft_app(const RApp *a) {
	if (all_apps_shown()) return 1;
	/* Unified Audio replaces standalone Podcasts and Audiobooks on Home unless CYBERSLATE_ALL_APPS=1 */
	return strcmp(a->id, "podcasts") != 0 && strcmp(a->id, "audiobooks") != 0;
}
void rapps_tick(void) {
	pyapp_tick();   /* (the Python apps: one tick for them all, whatever is hidden) */
	for (int i = 0; i < NAPPS; i++)
		if (APPS_[i].tick && ((first_draft_app(&APPS_[i]) && !app_hidden(APPS_[i].id)) || (APPS_[i].screen && stack_has(APPS_[i].screen)))) APPS_[i].tick();
}
void rapps_online(void) {
	for (int i = 0; i < NAPPS; i++)
		if (APPS_[i].online && ((first_draft_app(&APPS_[i]) && !app_hidden(APPS_[i].id)) || (APPS_[i].screen && stack_has(APPS_[i].screen)))) APPS_[i].online();
}
int rapps_n(void) { return NAPPS; }
const RApp *rapp_at(int i) { return &APPS_[i]; }
int rapp_list(char *out, size_t n) {
	size_t k = 0;
	if (n) out[0] = 0;
	for (int i = 0; i < NAPPS && k + 40 < n; i++)
		if (APPS_[i].screen) k += (size_t)snprintf(out + k, n - k, "%s%s", k ? "|" : "", APPS_[i].id);
	return (int)k;
}

/* ---- the grid (Apps, and the Settings/Beta folders) -------------------------------------------------------------- */
#define GRID_Y (HEADER_H + 4)            /* (Apps, under its top bar; under a header in Settings/Beta) */
#define TILE 86.0
int apps_depth;   /* where Apps is on the stack (its apps' ✕ come back to it: cyberslate.c), 0 when it isn't */
static int wn_unread = -1;
static int home_cols(void) { return DW > 900 ? 5 : 4; }
static int home_rows(void) { return DH < 900 ? 3 : 5; }

static void tile(int i, double cx, double cy, double s) {
	icon_tile(cx, cy, s);
	rapp_icon(&APPS_[i], cx, cy, s * 0.78, WHITE);
}
/* Draw an app tile of size S at (CX, CY) — used on Apps' grid, folders, and each app's settings page so styling stays
 * consistent: Settings items are white in a dotted ring, vibe-coded apps are outlined white with a black glyph (or
 * framed picture), apps being built are grey with a progress ring, and the rest are black (preserved in dark mode via
 * tiles.c tile_dark_*). */
static void making_ring(double cx, double cy, double r, double p);
static void app_tile(int i, double cx, double cy, double s) {
	const RApp *a = &APPS_[i];
	int util = a->util == 1, waits = a->py && a->making >= 0 && a->unmade;
	double k = s / TILE;
	tile_dark_begin();
	if (waits) {   /* pending app being written, no code yet: grey tile and glyph with a filling progress ring */
		round_rect(cx - s / 2, cy - s / 2, s, s, s * 0.24, WHITE);
		if (a->icon || a->icon_svg || a->icon_ops) rapp_icon(a, cx, cy, s * 0.78, LIGHT);   /* (its glyph, once it has one) */
		round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 4 * k, GRAY);
		making_ring(cx, cy, 24 * k, a->making);
	} else if (util) dotted_frame(cx, cy, s, 0), rapp_icon(a, cx, cy, s * 0.78, BLACK);   /* (Settings item: black
		glyph on white inside a dotted ring) */
	else if (a->vibe) {   /* a vibe-coded app: an outline, the glyph in black (a picture: framed). The Vibe code app,
				* the first of their page, is core: a black tile as the first page's */
		if (a->icon == icon_socrates || a->icon == icon_academy || a->icon == icon_aristotle) rapp_icon(a, cx, cy, s * 0.78, WHITE);
		else round_rect(cx - s / 2, cy - s / 2, s, s, s * 0.24, WHITE), rapp_icon(a, cx, cy, s * 0.78, BLACK);
		round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 4 * k, BLACK);
	} else tile(i, cx, cy, s);
	tile_dark_end(cx, cy, s, util && !waits);
}
static void unread_badge(double cx, double cy) {   /* Messages: White Noise's unread count, on the tile's corner */
	char u[8];
	snprintf(u, sizeof(u), wn_unread > 99 ? "99+" : "%d", wn_unread);
	double w = fmax(40, text_w(SEMI, 9, u) + 22), bx = cx + TILE / 2 - w / 2 + 6, by = cy - TILE / 2 - 14;
	round_rect(bx - 4, by - 4, w + 8, 40, 20, WHITE);
	round_rect(bx, by, w, 32, 16, BLACK);
	text_box(SEMI, 9, bx, by, w, 32, CENTRE, WHITE, u);
}
/* Paged Apps grid: PAGE_ROWS rows of four per page, turned by left/right swipe on release (no slide animation on
 * e-ink), with page indicator dots at the foot (no < > buttons).
 * Split into two sections: built-in first-party apps (ending with Beta, then Settings) fill the first page(s),
 * and Vibe code followed by all vibe-coded apps always starts on a new page regardless of leftover slots. If no
 * vibe-coded tiles are visible, no extra page is added. */
static int apps_page = -1;   /* (-1: not looked at yet: the first, or CYBERSLATE_APPS_PAGE's, counted from 1: a picture of another) */
static int page_size(void) {   /* (CYBERSLATE_APPS_ROWS: the tests' small pages) */
	const char *e = getenv("CYBERSLATE_APPS_ROWS");
	int r = e ? atoi(e) : 0, mr = home_rows();
	return (r >= 1 && r <= mr ? r : mr) * home_cols();
}
static int apps_slots(int *slot) {   /* the pages; SLOT[row] (if asked): its page * page_size() + its place there, -1 no tile in Apps */
	int ps = page_size(), n = 0, second = 0;
	for (int i = 0; i < NAPPS; i++) {
		if (slot) slot[i] = -1;
		if (APPS_[i].util != 0) continue;
		if (!first_draft_app(&APPS_[i])) continue;
		int vibe = APPS_[i].vibe || !strcmp(APPS_[i].id, "vibecoder");   /* (hidden or not: the second part's first) */
		if (app_hidden(APPS_[i].id)) continue;   /* (Settings › Hidden apps) */
		if (vibe && !second) second = 1, n = (n + ps - 1) / ps * ps;   /* (the second part: from the top of a page) */
		if (slot) slot[i] = n;
		n++;
	}
	return n ? (n + ps - 1) / ps : 1;
}
static int apps_pages(void) { return apps_slots(NULL); }
static void apps_page_fit(void) {   /* the page shown is one there is */
	if (apps_page < 0) {
		const char *e = getenv("CYBERSLATE_APPS_PAGE");
		apps_page = e ? atoi(e) - 1 : 0;
	}
	int n = apps_pages();
	apps_page = apps_page >= n ? n - 1 : apps_page < 0 ? 0 : apps_page;
}
static void page_dots(void) {   /* the pages, on the front buttons' dock: they turn them */
	int n = apps_pages();
	apps_page_fit();
	dock_pages(apps_page, n, NULL);
}
static void making_ring(double cx, double cy, double r, double p) {   /* how far an app's writing is: a ring, black from the top */
	ring(cx, cy, r, 5, LIGHT);
	if (p > 0.01) arc(cx, cy, r, 5, -90, -90 + 360 * (p > 0.999 ? 0.999 : p), BLACK);
}
static int util_page, folder = 1;   /* (folder: 1 Settings, 2 Beta) */
/* Settings/Beta folder paging */
static int util_count(void) {
	int n = 0;
	for (int i = 0; i < NAPPS; i++) n += APPS_[i].util == folder && !app_hidden(APPS_[i].id);
	return n;
}
static int util_pages(void) { int n = util_count(), ps = page_size(); return n ? (n + ps - 1) / ps : 1; }
static void grid(int util, double y0) {   /* Home 5×3 centered landscape grid (or paged multi-col grid) */
	int total = NAPPS, first = 0, k = 0;
	int cols = home_cols(), wide = DW > 900;
	double x_pad = wide ? 92.0 : MARGIN;
	double cell_w = (DW - 2 * x_pad) / cols;
	double cell_h = DH < 900 ? 178.0 : 176.0;
	double tile_s = TILE;
	if (!util && wide) y0 = HEADER_H + 28.0;
	int *slot = !util && total > 0 ? malloc((size_t)total * sizeof(*slot)) : NULL;
	if (!util) {
		if (!slot) return;
		apps_slots(slot), apps_page_fit(), first = apps_page * page_size();
	}
	for (int i = 0; i < total; i++) {
		int at;
		if (util) {
			if (APPS_[i].util != util || app_hidden(APPS_[i].id)) continue;   /* (Settings › Hidden apps) */
			at = k++ - util_page * page_size();
			if (at < 0 || at >= page_size()) continue;
		} else if ((at = slot[i] - first) < 0 || slot[i] < 0 || at >= page_size()) continue;
		double x = x_pad + (at % cols) * cell_w, row_y = y0 + (at / cols) * cell_h, cx = x + cell_w / 2;
		double cy = row_y + 14.0 + tile_s / 2;
		int making = APPS_[i].py && APPS_[i].making >= 0, waits = making && APPS_[i].unmade;
		app_tile(i, cx, cy, tile_s);
		double pt = 10.5;
		while (pt > 8.5 && text_w(SEMI, pt, APPS_[i].name) > cell_w - 8) pt -= 0.5;
		text_box(SEMI, pt, x + 2, cy + tile_s / 2 + 8, cell_w - 4, 34, CENTRE, waits ? GRAY : BLACK, APPS_[i].name);
		if (!strcmp(APPS_[i].id, "messages") && wn_unread > 0) unread_badge(cx, cy);
		if (making && !waits) {   /* (an app being changed: it opens as it is; the ring on its corner) */
			disc(cx + tile_s / 2 - 4, cy - tile_s / 2 + 4, 19, WHITE);
			making_ring(cx + tile_s / 2 - 4, cy - tile_s / 2 + 4, 13, APPS_[i].making);
		}
		/* (a tap anywhere in the cell; the press inverts the tile, not the cell: the rule) */
		hot_shape(HOT_APP0 + i, x + 6, row_y + 6, cell_w - 12, cell_h - 12,
			  cx - tile_s / 2, cy - tile_s / 2, tile_s, tile_s, tile_s * 0.24);
	}
	free(slot);
}
static void confirm_stock_ui(void *ctx) { (void)ctx; startup_open_kobo(); }
static int app_event(const Ev *e) {   /* a tap on an app tile: 1 if it was one (per-app settings live in header Genie) */
	if (e->hot < HOT_APP0 || e->hot >= HOT_APP0 + NAPPS) return 0;
	const RApp *a = &APPS_[e->hot - HOT_APP0];
	if (a->py && a->making >= 0 && a->unmade && e->type == EV_TAP) {   /* (being written: how it goes) */
		char link[96];
		snprintf(link, sizeof(link), "vibecoder:build:%s", a->id);
		cyberslate_open(link);
		return 1;
	}
	if (e->type != EV_TAP) return 0;
	if (!strcmp(a->id, "kindle")) {
		ui_confirm(e->y,
			   "Switch to Kobo?",
			   "Closes CyberSlate and starts Kobo's stock UI. This takes a moment.",
			   "Open Kobo",
			   confirm_stock_ui, NULL);
	}
	else if (!strcmp(a->id, "utilities")) push(&settings_screen);
	else if (!strcmp(a->id, "experiments")) push(&experiments_screen);
	else cyberslate_open(a->id);
	return 1;
}

/* Apps top bar: 24-hour clock without colon ("1405") on the left in text.c's CLOCK (fonts/clock.ttf / Vollazee, falling
 * back to Plex Mono Bold) matched to wordmark cap height; status slot (IND_W) on the right; CYBERSLATE wordmark centred
 * between equal side margins sized to max(clock width, IND_W) + gap so it stays centred and clear of both. */
#define CK_CAP 40.0
#define IND_W STATUS_W
static double ck_pt(void) { double c = cap_h(CLOCK, 20); return c > 0.5 ? 20 * CK_CAP / c : 20; }
static double ck_w(void) { return text_w(CLOCK, ck_pt(), "0000"); }
double apps_wm_side(void) { double c = ck_w(); return MARGIN + (c > IND_W ? c : IND_W) + 16; }
static Rect ck_rect(void) { return drect(MARGIN - 4, 8, ck_w() + 8, HEADER_H - 16); }
static int ck_shown = -1;   /* the minute drawn (hour * 60 + minute) */
static void clock_draw(void) {
	time_t now = time(NULL);
	struct tm tm;
	char t[8];
	localtime_r(&now, &tm);
	strftime(t, sizeof(t), "%H%M", &tm);
	ck_shown = tm.tm_hour * 60 + tm.tm_min;
	double pt = ck_pt(), cap = cap_h(CLOCK, pt);
	text(CLOCK, pt, MARGIN, (HEADER_H - cap) / 2 - (ascent(CLOCK, pt) - cap), BLACK, t);
}
static int apps_key_turned;
static void apps_draw(void) {   /* a header without ‹ or ✕ (header() always draws one): the title and the indicator */
	apps_key_turned = 0;
	clear_screen(WHITE);
	clock_draw();
	apps_wm_draw(apps_wm_side(), DW - 2 * apps_wm_side());
	status_slot(DW - MARGIN - IND_W, 14, IND_W, HEADER_H - 28);
	hot_shape(HOT_HEADER_EXTRA, DW - apps_wm_side() + 8, 0, apps_wm_side() - 8, HEADER_H - 2,
		  DW - MARGIN - IND_W, 14, IND_W + 16, HEADER_H - 28, (HEADER_H - 28) / 2);
	hline(0, DW, HEADER_H - 2, 2, BLACK);
	grid(0, GRID_Y);
	page_dots();
}
static void apps_enter(void) {
	apps_refresh();
	apps_wordmark_load();   /* (the face shown last: it stays until a double tap) */
	apps_depth = depth();
	wn_unread = wn_unread_count();
	srow_enter();
}
static void apps_leave(void) { apps_depth = 0; }
static void apps_resume(void) {   /* an app (or a page) opened from here closed */
	apps_refresh();
	cyberslate_app_closed();
	wn_unread = wn_unread_count();
	srow_resume();
}
#define WM_DOUBLE_MS 600
static void apps_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_WORDMARK) {   /* (a double tap: the second within WM_DOUBLE_MS) */
		static double last;
		if (last && now_ms() - last <= WM_DOUBLE_MS) last = 0, apps_wordmark_next(1);
		else last = now_ms();
		return;
	}
	if (e->type == EV_SWIPE && (e->dir == 'l' || e->dir == 'r')) {   /* the next page of apps, the one before */
		apps_page_fit();
		int p = apps_page + (e->dir == 'l' ? 1 : -1);
		if (p < 0 || p >= apps_pages()) return;
		apps_page = p;
		logm("apps: page %d of %d", p + 1, apps_pages());
		redraw(RD_FULL);   /* (every pixel driven, with no flash: that is for entering and leaving an app) */
		return;
	}
	if (e->type == EV_KEY) {   /* hardware page-turn buttons cycle Apps pages (wrapping like Books / Audio) */
		apps_page_fit();
		int n = apps_pages();
		if (n < 2 || (n == 2 && apps_key_turned)) return;
		apps_page = (apps_page + (!strcmp(e->key, "pageup") ? -1 : 1) + n) % n;
		apps_key_turned = 1;
		logm("apps: page %d of %d", apps_page + 1, n);
		redraw(RD_FULL);
		return;
	}
	app_event(e);   /* (no swipe exit to the stock UI; the Kobo tile opens it) */
}
static void apps_tick(void) {
	int u = wn_unread_count();
	if (u != wn_unread) wn_unread = u, redraw(RD_FAST);
	/* the clock's minute: its rect alone (GL16), only while Apps is on top and the slate awake (drawn under the sleep
	 * screen it would show through it: the direct way paints the fb itself; the wake's repaint brings it up to date) */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (tm.tm_hour * 60 + tm.tm_min == ck_shown || top() != &apps_screen || !cyberslate_awake() || redraw_pending()) return;
	Rect r = ck_rect();
	fill_rect(MARGIN - 4, 8, ck_w() + 8, HEADER_H - 16, WHITE);
	clock_draw();
	update(r, WF_GL16, 0);
}
Screen apps_screen = {.name = "apps", .enter = apps_enter, .draw = apps_draw, .event = apps_event, .tick = apps_tick,
		      .resume = apps_resume, .leave = apps_leave, .moves = 1};   /* (moves: holds) */

/* ---- Split-View Settings Hub (folder == 1 on landscape) & the Beta folder ------------------------------------- */
enum { HOT_SCAT0 = 50, NSCAT = 5 };
static int set_cat;
static const struct { const char *name; const char *ids[8]; } SET_CATS[NSCAT] = {
	{"Connectivity",    {"wifi", "bluetooth", "ssh", "localsend", "piggyback", NULL}},
	{"Display & Sleep", {"display", "screensaver", "nightshift", "wordmark", NULL}},
	{"Buttons & Input", {"button", "keyboard", "unlock", NULL}},
	{"AI & Sync",       {"providers", "studio", "sync", "webconfig", "vibecode", NULL}},
	{"System & Kobo",   {"about", "demo", "battery", "startup", "kindle", "hidden", NULL}},
};
static int util_key_turned;
static void settings_hub_draw(void) {
	clear_screen(WHITE);
	header("Settings", NULL, 0);
	double sb_w = 294.0;
	fill_rect(sb_w, HEADER_H - 2, 1.5, DH - HEADER_H + 2, LIGHT);
	double sy = HEADER_H + 24.0, sh = 74.0, sgap = 12.0;
	for (int c = 0; c < NSCAT; c++) {
		double y = sy + c * (sh + sgap);
		int on = c == set_cat;
		if (on) round_rect(18, y, sb_w - 36, sh, 18, BLACK);
		else round_frame(18, y, sb_w - 36, sh, 18, 2, LIGHT);
		text_box(SEMI, 9.8, 34, y, sb_w - 58, sh, LEFT, on ? WHITE : BLACK, SET_CATS[c].name);
		hot(HOT_SCAT0 + c, 18, y, sb_w - 36, sh, 18);
	}
	double rx0 = sb_w + 24.0, rw = DW - MARGIN - rx0;
	double gx = 18.0, gy = 16.0, cw = (rw - gx) / 2.0, ch = 186.0, ry0 = HEADER_H + 24.0;
	int k = 0;
	for (int j = 0; SET_CATS[set_cat].ids[j] && k < 6; j++) {
		const char *id = SET_CATS[set_cat].ids[j];
		int idx = apps_find(id);
		if (idx < 0 || app_hidden(id)) continue;
		const RApp *a = &APPS_[idx];
		double x = rx0 + (k % 2) * (cw + gx), y = ry0 + (k / 2) * (ch + gy);
		round_frame(x, y, cw, ch, 20, 2, GRAY);
		double ts = 68.0, icx = x + 18 + ts / 2, icy = y + ch / 2;
		app_tile(idx, icx, icy, ts);
		double tx = x + 18 + ts + 14, tw = cw - (18 + ts + 14) - 28;
		text_box(SEMI, 11.5, tx, y + 28, tw, 38, LEFT, BLACK, a->name);
		if (a->what && a->what[0]) text_wrap(SANS, 8.8, tx, y + 72, tw, 3, 0, LEFT, DARK, a->what);
		text_box(SEMI, 13, x + cw - 26, y, 18, ch, RIGHT, GRAY, "\xe2\x80\xba");
		hot(HOT_APP0 + idx, x, y, cw, ch, 20);
		k++;
	}
}
static void util_draw(void) {
	util_key_turned = 0;
	if (folder == 1 && DW > 900) {
		apps_n();
		settings_hub_draw();
		return;
	}
	clear_screen(WHITE);
	header(folder == 2 ? "Beta" : "Settings", NULL, 0);
	int n = util_pages();
	if (util_page >= n) util_page = n - 1;
	grid(folder, GRID_Y);
	dock_pages(util_page, n, NULL);
}
static void util_event(const Ev *e) {
	if (app_event(e)) return;
	if (folder == 1 && DW > 900) {
		if (e->type == EV_TAP && e->hot >= HOT_SCAT0 && e->hot < HOT_SCAT0 + NSCAT) {
			if (set_cat != e->hot - HOT_SCAT0) set_cat = e->hot - HOT_SCAT0, redraw(RD_FAST);
			return;
		}
		if (e->type == EV_KEY) {
			int d = !strcmp(e->key, "pageup") ? -1 : 1;
			set_cat = (set_cat + d + NSCAT) % NSCAT;
			redraw(RD_FAST);
			return;
		}
		if (e->type == EV_SWIPE && (e->dir == 'u' || e->dir == 'd')) {
			int next = set_cat + (e->dir == 'u' ? 1 : -1);
			if (next >= 0 && next < NSCAT) set_cat = next, redraw(RD_FAST);
			return;
		}
		if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
		return;
	}
	if (e->type == EV_SWIPE && (e->dir == 'l' || (e->dir == 'r' && util_page > 0))) {
		int p = util_page + (e->dir == 'l' ? 1 : -1);
		if (p < 0 || p >= util_pages()) return;
		util_page = p;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_KEY) {
		int n = util_pages();
		if (n < 2 || (n == 2 && util_key_turned)) return;
		util_page = (util_page + (!strcmp(e->key, "pageup") ? -1 : 1) + n) % n;
		util_key_turned = 1;
		logm("%s: page %d of %d", folder == 2 ? "experiments" : "utilities", util_page + 1, n);
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
static void util_enter(void) {
	util_page = 0, folder = 1;
	const char *c = getenv("CYBERSLATE_SETTINGS_CAT");
	if (c && *c >= '0' && *c <= '4') set_cat = *c - '0';
}
static void exp_enter(void) { util_page = 0, folder = 2; }
static void util_resume(void) { cyberslate_app_closed(); }
Screen settings_screen = {.name = "utilities", .enter = util_enter, .draw = util_draw, .event = util_event, .resume = util_resume, .moves = 1};
/* The Beta folder: apps still being tried (app.json "util": 2), sharing util_draw/util_event */
Screen experiments_screen = {.name = "experiments", .enter = exp_enter, .draw = util_draw, .event = util_event, .resume = util_resume, .moves = 1};


int apps_count(void) { return NAPPS; }
const RApp *apps_row(int i) { return &APPS_[i]; }
int apps_find_idx(const char *id) { return apps_find(id); }
void apps_draw_tile(int i, double cx, double cy, double s) { app_tile(i, cx, cy, s); }
