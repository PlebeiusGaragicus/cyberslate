/*
 * app_audio.c — Unified 5-tab Audio Library (`1024 × 758` landscape):
 *
 *   ( Podcasts | Audiobooks | YouTube | Music | Radio )
 *
 * Keeps library browsing spacious, full-width, and uncluttered, while opening the classic
 * symmetrical full-screen Audio Player (`audiobook_screen` in `app_audiobooks.c`) on playback
 * and exposing a compact Now-Playing pill in the header (`ab_draw_now("Audio")`) whenever a
 * track is loaded.
 */
#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include "ab_int.h"
#include "os.h"
#include "settings.h"

/* ---- Full-width 1024 × 758 Library Layout ------------------------------------------------------------------------ */
#define AU_X         MARGIN
#define AU_W         (DW - 2 * MARGIN)
#define AU_TAB_Y     (HEADER_H + 10.0)
#define AU_TAB_H     48.0
#define AU_SUB_Y     (AU_TAB_Y + AU_TAB_H + 10.0)
#define AU_SUB_H     40.0
#define AU_LIST_Y    (AU_SUB_Y + AU_SUB_H + 8.0)
#define AU_ROW_H     102.0  /* (five rows from AU_LIST_Y to the front buttons' marks) */
#define AU_PER       5
#define AU_SHOW_COLS 5
#define AU_SHOW_ROWS 2
#define AU_SHOW_PER  (AU_SHOW_COLS * AU_SHOW_ROWS)

enum {
	TAB_PODS    = 0,
	TAB_BOOKS   = 1,
	TAB_YOUTUBE = 2,
	TAB_MUSIC   = 3,
	TAB_RADIO   = 4,
	NTABS       = 5,
};

enum {
	HOT_AU_ADD = AB_HOT_MINI_PLAY + 1,
	HOT_AU_TAB0 = 20,          /* 20..24: Podcasts, Audiobooks, YouTube, Music, Radio */
	HOT_AU_SUB0 = 30,          /* 30 Episodes, 31 Shows, 32 Clips */
	HOT_AU_SHBACK = 35,
	HOT_AU_SHMORE = 36,
	HOT_AU_REFRESH = 37,
	HOT_AU_ACTION = 38,        /* Tab-specific action button (+ Search YouTube, Shuffle, etc.) */
	HOT_AU_ACTION2 = 39,       /* Secondary tab action (+ Receive songs in Music) */

	HOT_AU_ROW0 = 1000,
	HOT_AU_DL0  = 2000,
	HOT_AU_ACT0 = 3000,
};

static int au_tab;             /* TAB_PODS .. TAB_RADIO */
static int au_want_tab = -1;   /* deep-link target tab (audio_open_tab) */
static int au_pod_sub;         /* 0 Episodes, 1 Shows, 2 Clips */
static char au_show_id[17];    /* non-empty when drilled into a show */
static int au_page[8];         /* 0 Ep, 1 Shows, 2 Clips, 3 Books, 4 YouTube, 5 Music, 6 Radio */
static int au_show_ep_page;
static char au_st_shown[200];

static Gray au_th[AU_PER];
static char au_th_for[AU_PER][17];

/* ---- Music & Radio lightweight catalogs -------------------------------------------------------------------------- */
typedef struct {
	char path[700];
	char title[160];
	char artist[120];
	char label[290];
} MusicTrack;

static MusicTrack *au_songs;
static int au_nsongs, au_songs_cap;
static AbFile *au_music_abfiles;

typedef struct {
	const char *name;
	const char *genre;
	const char *url;   /* NULL = procedural Pink Noise ambient mixer */
} RadioStation;

static const RadioStation STATIONS[] = {
	{"Pink Noise Synth",         "Offline procedural Rain, Fire & Waves mixer",          NULL},
	{"SomaFM · Groove Salad",    "Ambient / downtempo chillout beats & grooves",         "https://ice2.somafm.com/groovesalad-128-mp3"},
	{"SomaFM · Drone Zone",      "Atmospheric ambient space textures, minimal beat",     "https://ice2.somafm.com/dronezone-128-mp3"},
	{"SomaFM · Deep Space One",  "Deep ambient electronic & space exploration music",    "https://ice2.somafm.com/deepspaceone-128-mp3"},
	{"SomaFM · DEF CON Radio",   "Music for hacking — electronic, glitch & synth",       "https://ice2.somafm.com/defcon-128-mp3"},
};
#define NSTATIONS (int)(sizeof(STATIONS) / sizeof(STATIONS[0]))

static AbFile radio_abfile;

void audio_open_tab(int tab) {
	if (tab >= 0 && tab < NTABS) {
		au_want_tab = tab;
		au_tab = tab;
		if (top() == &audio_screen) {
			if (tab == TAB_MUSIC) {
				/* rescan on switch */
			}
			redraw(RD_FAST);
		}
	}
}

void audio_open_show(const char *sid) {
	au_tab = TAB_PODS;
	au_pod_sub = 1;
	snprintf(au_show_id, sizeof(au_show_id), "%s", sid ? sid : "");
	au_show_ep_page = 0;
	if (top() == &audio_screen) redraw(RD_FAST);
}

static void free_thumbs(void) {
	for (int i = 0; i < AU_PER; i++) gray_free(&au_th[i]), au_th_for[i][0] = 0;
}

static PodShow *find_show(const char *sid) {
	Pods *P = podcasts_state();
	if (!sid || !sid[0]) return NULL;
	for (int i = 0; i < P->n; i++)
		if (!strcmp(P->s[i].id, sid)) return &P->s[i];
	return NULL;
}

static int str_has_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nl = strlen(needle);
	for (const char *p = hay; *p; p++)
		if (!strncasecmp(p, needle, nl)) return 1;
	return 0;
}

static int is_youtube_book(const AbBook *b) {
	return b && b->dir && (str_has_ci(b->dir, "/youtube/") || str_has_ci(b->dir, "/youtube"));
}

static int is_music_book(const AbBook *b) {
	return b && b->dir && (str_has_ci(b->dir, "/music/") || str_has_ci(b->dir, "/music"));
}

static int filtered_book_count(int want_yt) {
	if (ab_nbk <= 0) return 0;
	int n = 0;
	for (int i = 0; i < ab_nbk; i++) {
		int yt = is_youtube_book(&ab_bk[i]), mu = is_music_book(&ab_bk[i]);
		if (want_yt ? yt : (!yt && !mu)) n++;
	}
	return n;
}

static int filtered_book_idx(int want_yt, int ord) {
	if (ab_nbk <= 0 || ord < 0) return -1;
	int n = 0;
	for (int i = 0; i < ab_nbk; i++) {
		int yt = is_youtube_book(&ab_bk[i]), mu = is_music_book(&ab_bk[i]);
		if (want_yt ? yt : (!yt && !mu)) {
			if (n == ord) return i;
			n++;
		}
	}
	return -1;
}

/* ---- Music directory scanner (`cs_home/music/library` + `/mnt/onboard/music` + `AUDIOBOOKS_DIR/Music`) ----------- */
static int music_ext_ok(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) return 0;
	return !strcasecmp(dot, ".mp3") || !strcasecmp(dot, ".m4a") || !strcasecmp(dot, ".m4b") ||
	       !strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".wav");
}

static void collapse_spaces(const char *in, char *out, size_t n) {
	size_t k = 0;
	int sp = 1;
	for (const char *p = in; *p && k + 1 < n; p++) {
		char c = *p == '_' ? ' ' : *p;
		if (isspace((unsigned char)c)) {
			if (!sp) out[k++] = ' ', sp = 1;
		} else {
			out[k++] = c, sp = 0;
		}
	}
	if (k > 0 && out[k - 1] == ' ') k--;
	out[k] = 0;
}

static void parse_song_meta(const char *dir_leaf, const char *fname, char *artist, size_t an, char *title, size_t tn) {
	char raw[220], stem[220];
	snprintf(raw, sizeof(raw), "%s", fname);
	char *dot = strrchr(raw, '.');
	if (dot) *dot = 0;
	collapse_spaces(raw, stem, sizeof(stem));
	char *sep = strstr(stem, " - ");
	if (sep) {
		*sep = 0;
		snprintf(artist, an, "%s", stem);
		snprintf(title, tn, "%s", sep + 3);
	} else {
		const char *folder = (dir_leaf && strcmp(dir_leaf, "library") && strcmp(dir_leaf, "music") && strcmp(dir_leaf, "Music")) ? dir_leaf : "";
		collapse_spaces(folder, artist, an);
		snprintf(title, tn, "%s", stem);
	}
}

static void scan_music_dir(const char *dir, const char *leaf, int depth) {
	if (depth > 3) return;
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char p[700];
		snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
		struct stat st;
		if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			scan_music_dir(p, de->d_name, depth + 1);
		} else if (S_ISREG(st.st_mode) && music_ext_ok(de->d_name)) {
			if (au_nsongs >= au_songs_cap) {
				int nc = au_songs_cap ? au_songs_cap * 2 : 64;
				MusicTrack *nt = realloc(au_songs, (size_t)nc * sizeof(*nt));
				if (!nt) break;
				au_songs = nt, au_songs_cap = nc;
			}
			MusicTrack *t = &au_songs[au_nsongs++];
			snprintf(t->path, sizeof(t->path), "%s", p);
			parse_song_meta(leaf, de->d_name, t->artist, sizeof(t->artist), t->title, sizeof(t->title));
			if (t->artist[0]) snprintf(t->label, sizeof(t->label), "%s \xc2\xb7 %s", t->artist, t->title);
			else snprintf(t->label, sizeof(t->label), "%s", t->title);
		}
	}
	closedir(d);
}

static const char *artist_sort_key(const char *a) {
	if (!strncasecmp(a, "the ", 4) && a[4]) return a + 4;
	return a;
}

static int cmp_songs(const void *a, const void *b) {
	const MusicTrack *x = a, *y = b;
	int c = strcasecmp(artist_sort_key(x->artist), artist_sort_key(y->artist));
	return c ? c : strcasecmp(x->title, y->title);
}

static void music_scan(void) {
	au_nsongs = 0;
	char d1[700], d2[700];
	snprintf(d1, sizeof(d1), "%s/music/library", cs_home);
	scan_music_dir(d1, "library", 0);
	scan_music_dir("/mnt/onboard/music", "music", 0);
	snprintf(d2, sizeof(d2), "%s/Music", audiobooks_dir());
	scan_music_dir(d2, "Music", 0);
	if (au_nsongs > 1) qsort(au_songs, (size_t)au_nsongs, sizeof(*au_songs), cmp_songs);
}

static void play_music_from(int start_idx, int shuffle) {
	if (au_nsongs <= 0) return;
	if (start_idx < 0 || start_idx >= au_nsongs) start_idx = 0;
	free(au_music_abfiles);
	au_music_abfiles = calloc((size_t)au_nsongs, sizeof(AbFile));
	if (!au_music_abfiles) return;

	int *order = malloc((size_t)au_nsongs * sizeof(int));
	if (!order) return;
	for (int i = 0; i < au_nsongs; i++) order[i] = i;
	if (shuffle && au_nsongs > 1) {
		unsigned seed = (unsigned)time(NULL) ^ (unsigned)getpid();
		for (int i = au_nsongs - 1; i > 0; i--) {
			seed = seed * 1103515245u + 12345u;
			int j = (int)((seed >> 16) % (unsigned)(i + 1));
			int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
		}
		start_idx = 0;
	}
	for (int i = 0; i < au_nsongs; i++) {
		MusicTrack *t = &au_songs[order[i]];
		au_music_abfiles[i].path = t->path;
		au_music_abfiles[i].name = t->label;
		au_music_abfiles[i].ms = 240000;
		au_music_abfiles[i].start = 0;
	}
	AbBook b;
	memset(&b, 0, sizeof(b));
	snprintf(b.id, sizeof(b.id), "musicqueue000001");
	b.dir = "";
	b.title = shuffle ? "Music \xc2\xb7 Shuffled" : "Music";
	b.author = "";
	b.cover = "";
	b.f = au_music_abfiles;
	b.nf = au_nsongs;
	b.ms = (double)au_nsongs * 240000.0;
	b.file = start_idx;
	b.at = 0;
	free(order);

	if (ab_host != NULL) { ab_save_place(1); ab_use(NULL); }
	ab_play_book(&b);
	push(&audiobook_screen);
}

static void music_ls_done(const LsItem *it, int n, const char *why, void *ctx) {
	(void)why;
	(void)ctx;
	char root[700], dir[700], dst[900];
	snprintf(root, sizeof(root), "%s/music", cs_home);
	mkdir(root, 0755);
	snprintf(dir, sizeof(dir), "%s/music/library", cs_home);
	mkdir(dir, 0755);
	int moved = 0;
	for (int i = 0; i < n; i++) {
		if (it[i].kind != LS_AUDIO) continue;
		if (!os_receive_move(it[i].path, dir, dst, sizeof(dst))) moved++;
	}
	if (moved > 0) {
		music_scan();
		char msg[64];
		snprintf(msg, sizeof(msg), "Added %d %s to Music", moved, moved == 1 ? "song" : "songs");
		toast(msg);
		if (top() == &audio_screen) redraw(RD_FAST);
	}
}

static void music_receive_tap(void) {
	char root[700], dir[700];
	snprintf(root, sizeof(root), "%s/music", cs_home);
	mkdir(root, 0755);
	snprintf(dir, sizeof(dir), "%s/music/library", cs_home);
	mkdir(dir, 0755);
	os_receive(&(LsAsk){.who = "Music", .kinds = "audio"}, music_ls_done, NULL);
}

/* ---- Live Internet Radio streaming (via cyberslate-play HTTP/HTTPS MP3 pipe) ------------------------------------- */
static void radio_tap_station(int idx) {
	if (idx < 0 || idx >= NSTATIONS) return;
	if (!STATIONS[idx].url) {
		if (!os_app_open("pinknoise", "")) toast("Pink Noise is unavailable");
		return;
	}
	if (!os_net_online()) {
		os_net_auto_on();
		toast("Turning on Wi-Fi for radio\xe2\x80\xa6");
		return;
	}
	os_net_need("Radio", 60000, 1);
	radio_abfile.path = (char *)STATIONS[idx].url;
	radio_abfile.name = (char *)STATIONS[idx].genre;
	radio_abfile.ms = 0;
	radio_abfile.start = 0;
	AbBook b;
	memset(&b, 0, sizeof(b));
	snprintf(b.id, sizeof(b.id), "radiostream%05d", idx);
	b.dir = "";
	b.title = (char *)STATIONS[idx].name;
	b.author = "Live Internet Radio";
	b.cover = "";
	b.f = &radio_abfile;
	b.nf = 1;
	b.ms = 0;
	if (ab_host != NULL) { ab_save_place(1); ab_use(NULL); }
	ab_play_book(&b);
	push(&audiobook_screen);
}

/* ---- Helpers & Glyphs -------------------------------------------------------------------------------------------- */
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

static void glyph_dl_arrow(double cx, double cy, double r, double t, int g) {
	line(cx, cy - r * 0.48, cx, cy + r * 0.36, t, g);
	line(cx - r * 0.36, cy, cx, cy + r * 0.38, t, g);
	line(cx + r * 0.36, cy, cx, cy + r * 0.38, t, g);
}

static void glyph_dots(double cx, double cy, int g) {
	for (int k = -1; k <= 1; k++) disc(cx + k * 6.5, cy, 2.3, g);
}

static double draw_ep_mark(const PodShow *s, const PodEp *e, double x, double cy) {
	const AbBook *now = ab_now();
	int active = now && !strcmp(now->id, e->id);
	if (active && ab_playing == 1) { icon_speaking_head(x + 11, cy, 22, BLACK); return 24; }
	if (e->played) { line(x + 2, cy, x + 8, cy + 6, 3.0, GRAY), line(x + 8, cy + 6, x + 19, cy - 6, 3.0, GRAY); return 21; }
	double h = podcasts_ep_heard(e);
	if (h >= 0) {
		double bw = 56, f = h > 1 ? 1 : h;
		round_rect(x, cy - 3.5, bw, 7, 3.5, LIGHT);
		round_rect(x, cy - 3.5, bw * f < 7 ? 7 : bw * f, 7, 3.5, BLACK);
		return bw;
	}
	if (podcasts_ep_new(s, e)) {
		double w = text_w(SEMI, 7.2, "NEW") + 16;
		round_rect(x, cy - 12, w, 24, 12, BLACK);
		text_box(SEMI, 7.2, x, cy - 12, w, 24, CENTRE, WHITE, "NEW");
		return w;
	}
	return 0;
}

static void draw_play_disc(double cx, double cy, double r, int is_playing) {
	disc(cx, cy, r, BLACK);
	if (is_playing) {
		round_rect(cx - r * 0.38, cy - r * 0.45, r * 0.27, r * 0.90, 2.0, WHITE);
		round_rect(cx + r * 0.11, cy - r * 0.45, r * 0.27, r * 0.90, 2.0, WHITE);
	} else {
		player_tri(cx - r * 0.28, cy, r * 0.92, 1, WHITE);
	}
}

static void draw_dl_circle(const PodShow *s, const PodEp *e, double cx, double cy, double r) {
	if (pod_have(s, e)) {
		const AbBook *now = ab_now();
		int active = now && !strcmp(now->id, e->id);
		draw_play_disc(cx, cy, r, active && ab_playing == 1);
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

/* ---- Paging helpers ---------------------------------------------------------------------------------------------- */
static int *cur_page_ptr(void) {
	if (au_tab == TAB_PODS) return au_show_id[0] ? &au_show_ep_page : &au_page[au_pod_sub];
	return &au_page[2 + au_tab];
}

static int cur_total_pages(void) {
	int n = 0, per = AU_PER;
	if (au_tab == TAB_PODS) {
		if (au_show_id[0]) {
			PodShow *s = find_show(au_show_id);
			n = s ? s->nep : 0;
		} else if (au_pod_sub == 0) n = podcasts_ep_count();
		else if (au_pod_sub == 1) { n = podcasts_shows_build(NULL); per = AU_SHOW_PER; }
		else n = podcasts_bm_reload();
	} else if (au_tab == TAB_BOOKS) n = filtered_book_count(0);
	else if (au_tab == TAB_YOUTUBE) n = filtered_book_count(1);
	else if (au_tab == TAB_MUSIC) n = au_nsongs;
	else n = NSTATIONS;
	return n > 0 ? (n + per - 1) / per : 1;
}

/* the list's pages: on the front buttons' dock at the foot (the buttons turn them, and a finger on its places) */
static void draw_full_pager(int page, int pages) { dock_pages(page, pages, NULL); }

/* ---- Tab 1: Podcasts --------------------------------------------------------------------------------------------- */
static void draw_pod_status(void) {
	char st[200];
	int is_note = 0;
	podcasts_status_line(st, sizeof(st), &is_note);
	snprintf(au_st_shown, sizeof(au_st_shown), "%s", st);
	double sx = AU_X + 448.0, sw = DW - MARGIN - sx;
	fill_rect(sx, AU_SUB_Y, sw + 4, AU_SUB_H, WHITE);
	fit_text(st, sizeof(st), SANS, 8.6, sw);
	text_box(SANS, 8.6, sx, AU_SUB_Y, sw, AU_SUB_H, RIGHT, is_note ? BLACK : DARK, st);
	if (strstr(au_st_shown, "Refresh") || strstr(au_st_shown, "Turn on"))
		hot_plain(HOT_AU_REFRESH, sx, AU_SUB_Y - 4, sw + 8, AU_SUB_H + 8);
}

static void draw_ep_row(int idx, PodShow *s, PodEp *e, double y, int with_art, int is_last) {
	double art_s = 70.0, r = 22.0;
	double tx = with_art ? AU_X + art_s + 18.0 : AU_X;
	double c_dl = DW - MARGIN - 3 * r - 14.0, c_more = DW - MARGIN - r;
	double tw = (c_dl - r - 16.0) - tx;
	const AbBook *now = ab_now();
	int active = now && !strcmp(now->id, e->id);
	if (active) round_rect(14, y + 8, 6, AU_ROW_H - 18, 3, BLACK);
	if (with_art) podcasts_art_draw(s, AU_X, y + (AU_ROW_H - art_s) / 2, art_s);

	int grey = e->played;
	text_box(active ? BOLD : SEMI, 10.4, tx, y + 8, tw, 38, LEFT, grey ? GRAY : BLACK, e->title);
	char d[40], len[40], meta[220];
	fmt_day_short(e->pub, d, sizeof(d));
	double hd = podcasts_ep_heard(e);
	if (hd >= 0) {
		double l = active && now->ms > 0 ? now->ms : e->ms;
		fmt_len_short(l - (active ? now->at : e->at), len, sizeof(len));
		if (len[0]) strncat(len, " left", sizeof(len) - strlen(len) - 1);
	} else fmt_len_short(e->ms, len, sizeof(len));
	snprintf(meta, sizeof(meta), "%s%s%s", d, d[0] && len[0] ? " \xc2\xb7 " : "", len);   /* (the show: its picture) */

	double sy = y + AU_ROW_H - 38.0;
	double mw = draw_ep_mark(s, e, tx, sy + 14.0), mx = tx + (mw > 0 ? mw + 10.0 : 0);
	fit_text(meta, sizeof(meta), SANS, 8.8, (c_dl - r - 14.0) - mx);
	text_box(SANS, 8.8, mx, sy, (c_dl - r - 14.0) - mx, 28, LEFT, grey ? GRAY : DARK, meta);

	double cy = y + AU_ROW_H / 2.0;
	draw_dl_circle(s, e, c_dl, cy, r);
	ring(c_more, cy, r - 1.5, 2.2, BLACK);
	glyph_dots(c_more, cy, BLACK);
	if (!is_last) hline(tx, DW - MARGIN, y + AU_ROW_H - 1, 1, LIGHT);

	hot(HOT_AU_ROW0 + idx, AU_X - 6, y + 2, (c_dl - r - 6) - (AU_X - 6), AU_ROW_H - 4, 12);
	hot_shape(HOT_AU_DL0 + idx, c_dl - r - 8, y, 2 * r + 16, AU_ROW_H, c_dl - r, cy - r, 2 * r, 2 * r, r);
	hot_shape(HOT_AU_ACT0 + idx, c_more - r - 8, y, 2 * r + 16, AU_ROW_H, c_more - r, cy - r, 2 * r, 2 * r, r);
}

static void draw_clips_list(void) {
	int n = podcasts_bm_reload(), pages = cur_total_pages();
	if (au_page[2] >= pages) au_page[2] = pages - 1;
	if (!n) {
		text_box(SEMI, 13, AU_X, AU_LIST_Y + 120, AU_W, 48, CENTRE, BLACK, "No saved clips or bookmarks");
		text_wrap(SANS, 9.8, AU_X + 120, AU_LIST_Y + 174, AU_W - 240, 3, 0, CENTRE, DARK,
			  "Tap the bookmark + button on the player screen to mark your spot and save a 60-second audio clip.");
		return;
	}
	int i0 = au_page[2] * AU_PER;
	for (int k = 0; k < AU_PER && i0 + k < n; k++) {
		int i = i0 + k, way = 0;
		const char *label = "", *nt = "";
		double ms = 0;
		long when = 0;
		if (!podcasts_bm_info(i, &label, &nt, &ms, &when, &way)) continue;
		double y = AU_LIST_Y + k * AU_ROW_H, r = 22.0, c_del = DW - MARGIN - r;
		double tw = (c_del - r - 18.0) - AU_X;
		char clk[24], dt[32], l2[400];
		fmt_clock(ms, clk, sizeof(clk));
		time_t w = (time_t)when;
		strftime(dt, sizeof(dt), "%b %d", localtime(&w));
		text_box(SEMI, 10.4, AU_X, y + 8, tw, 38, LEFT, BLACK, label);
		snprintf(l2, sizeof(l2), "%s \xc2\xb7 %s%s%s%s", clk, dt,
			 way == 1 ? " \xc2\xb7 60s clip" : way == 0 ? " \xc2\xb7 re-download" : way < 0 ? " \xc2\xb7 gone" : "",
			 nt && nt[0] ? " \xc2\xb7 " : "", nt ? nt : "");
		fit_text(l2, sizeof(l2), SANS, 8.8, tw);
		text_box(SANS, 8.8, AU_X, y + AU_ROW_H - 38, tw, 28, LEFT, DARK, l2);
		double cy = y + AU_ROW_H / 2.0;
		ring(c_del, cy, r - 1.5, 2.0, DARK);
		icon_trash(c_del, cy + 1, 22, DARK);
		if (k + 1 < AU_PER && i + 1 < n) hline(AU_X, DW - MARGIN, y + AU_ROW_H - 1, 1, LIGHT);
		hot(HOT_AU_ROW0 + i, AU_X - 6, y + 2, tw + 12, AU_ROW_H - 4, 12);
		hot_shape(HOT_AU_ACT0 + i, c_del - r - 8, y, 2 * r + 16, AU_ROW_H, c_del - r, cy - r, 2 * r, 2 * r, r);
	}
	draw_full_pager(au_page[2], pages);
}

static void draw_podcasts_tab(void) {
	Pods *P = podcasts_state();
	if (au_show_id[0]) {
		PodShow *s = find_show(au_show_id);
		if (!s) au_show_id[0] = 0;
		else {
			small_button(HOT_AU_SHBACK, AU_X, AU_SUB_Y, 112, AU_SUB_H, "\xe2\x80\xb9 Shows", 0);
			podcasts_art_draw(s, AU_X + 124, AU_SUB_Y + (AU_SUB_H - 38.0) / 2.0, 38.0);
			char stitle[200];
			snprintf(stitle, sizeof(stitle), "%s", s->title[0] ? s->title : s->feed);
			fit_text(stitle, sizeof(stitle), BOLD, 11.0, AU_W - 236);
			text_box(BOLD, 11.0, AU_X + 172, AU_SUB_Y, AU_W - 236, AU_SUB_H, LEFT, BLACK, stitle);
			small_button(HOT_AU_SHMORE, DW - MARGIN - 54, AU_SUB_Y, 54, AU_SUB_H, "\xe2\x80\xa6", 0);

			int pages = cur_total_pages();
			if (au_show_ep_page >= pages) au_show_ep_page = pages - 1;
			if (!s->nep) {
				text_box(SANS, 11, AU_X, AU_LIST_Y + 130, AU_W, 50, CENTRE, DARK, "Checking feed\xe2\x80\xa6");
				return;
			}
			for (int k = 0, i = au_show_ep_page * AU_PER; k < AU_PER && i < s->nep; k++, i++)
				draw_ep_row(i, s, &s->ep[i], AU_LIST_Y + k * AU_ROW_H, 0, k + 1 == AU_PER || i + 1 == s->nep);
			draw_full_pager(au_show_ep_page, pages);
			return;
		}
	}
	static const char *SUBS[] = {"Episodes", "Shows", "Clips"};
	segmented_pill(HOT_AU_SUB0, AU_X, AU_SUB_Y, 432.0, AU_SUB_H, SUBS, NULL, 3, au_pod_sub);
	draw_pod_status();

	if (au_pod_sub == 2) { draw_clips_list(); return; }
	if (au_pod_sub == 0) {
		int n = podcasts_ep_count(), pages = cur_total_pages();
		if (au_page[0] >= pages) au_page[0] = pages - 1;
		if (!n) {
			text_box(SEMI, 13, AU_X, AU_LIST_Y + 120, AU_W, 48, CENTRE, BLACK, !P->n ? "No podcasts yet" : "Nothing new");
			text_wrap(SANS, 9.8, AU_X + 120, AU_LIST_Y + 174, AU_W - 240, 3, 0, CENTRE, DARK,
				  !P->n ? "Tap + in the top bar to search Apple's directory or subscribe to an RSS feed."
					: "New episodes appear here automatically. Switch to Shows for full back catalogs.");
			return;
		}
		for (int k = 0, i = au_page[0] * AU_PER; k < AU_PER && i < n; k++, i++) {
			PodEp *ep = NULL;
			PodShow *s = podcasts_ep_at(i, &ep);
			if (s && ep) draw_ep_row(i, s, ep, AU_LIST_Y + k * AU_ROW_H, 1, k + 1 == AU_PER || i + 1 == n);
		}
		draw_full_pager(au_page[0], pages);
		return;
	}

	int *ord = NULL, n = podcasts_shows_build(&ord), pages = cur_total_pages();
	if (au_page[1] >= pages) au_page[1] = pages - 1;
	if (!n) {
		text_box(SEMI, 13, AU_X, AU_LIST_Y + 120, AU_W, 48, CENTRE, BLACK, "No shows subscribed");
		text_wrap(SANS, 9.8, AU_X + 120, AU_LIST_Y + 174, AU_W - 240, 3, 0, CENTRE, DARK,
			  "Tap + in the top bar to find podcasts or import an OPML file.");
		return;
	}
	double cw = AU_W / AU_SHOW_COLS, rh = 232.0, art_s = 144.0;
	for (int k = 0, i = au_page[1] * AU_SHOW_PER; k < AU_SHOW_PER && i < n; k++, i++) {
		PodShow *s = &P->s[ord[i]];
		double cx = AU_X + (k % AU_SHOW_COLS) * cw, ry = AU_LIST_Y + 6 + (k / AU_SHOW_COLS) * rh;
		double ax = cx + (cw - art_s) / 2.0;
		podcasts_art_draw(s, ax, ry + 6, art_s);
		int inn = 0;
		for (int j = 0; j < s->nep; j++) inn += s->ep[j].added && !s->ep[j].played;
		if (inn > 0) {
			char b[12];
			snprintf(b, sizeof(b), "%d", inn);
			double bw = text_w(SEMI, 8.5, b) + 18, bh = 30, bx = ax + art_s - bw + 6, by = ry;
			round_rect(bx - 2, by - 2, bw + 4, bh + 4, (bh + 4) / 2, WHITE);
			round_rect(bx, by, bw, bh, bh / 2, BLACK);
			text_box(SEMI, 8.5, bx, by, bw, bh, CENTRE, WHITE, b);
		}
		char ttl[160];
		snprintf(ttl, sizeof(ttl), "%s", s->title[0] ? s->title : "Checking\xe2\x80\xa6");
		fit_text(ttl, sizeof(ttl), SEMI, 9.2, cw - 14);
		text_box(SEMI, 9.2, cx + 7, ry + art_s + 14, cw - 14, 36, CENTRE, BLACK, ttl);
		hot(HOT_AU_ROW0 + i, cx + 4, ry, cw - 8, rh - 10, 14);
	}
	draw_full_pager(au_page[1], pages);
}

/* ---- Tab 2 & Tab 3: Audiobooks and YouTube ----------------------------------------------------------------------- */
static void draw_ab_filtered_tab(int want_yt) {
	int total = filtered_book_count(want_yt), pslot = want_yt ? 4 : 3;
	char cnt[96];
	if (ab_nbk < 0 || (ab_nbk == 0 && ab_indexing)) snprintf(cnt, sizeof(cnt), "Indexing audio library\xe2\x80\xa6");
	else if (want_yt) snprintf(cnt, sizeof(cnt), "%d YouTube %s%s", total, total == 1 ? "download" : "downloads", ab_indexing ? " \xc2\xb7 updating" : "");
	else snprintf(cnt, sizeof(cnt), "%d %s%s", total, total == 1 ? "audiobook" : "audiobooks", ab_indexing ? " \xc2\xb7 updating" : "");
	text_box(SANS, 9.2, AU_X, AU_SUB_Y, 420, AU_SUB_H, LEFT, DARK, cnt);
	small_button(HOT_AU_ACTION, DW - MARGIN - 272.0, AU_SUB_Y, 272.0, AU_SUB_H,
		     want_yt ? "+ Search YouTube" : "+ Add audiobook", 0);

	if (total == 0) {
		text_box(SEMI, 13, AU_X, AU_LIST_Y + 120, AU_W, 48, CENTRE, BLACK,
			 (ab_nbk < 0 || ab_indexing) ? "Scanning audio folders\xe2\x80\xa6"
			 : want_yt ? "No YouTube audio downloads yet" : "No audiobooks yet");
		if (!(ab_nbk < 0 || ab_indexing))
			text_wrap(SANS, 9.8, AU_X + 120, AU_LIST_Y + 174, AU_W - 240, 3, 0, CENTRE, DARK,
				  want_yt ? "Tap + Search YouTube to search and save any YouTube talk, lecture, or essay for offline listening."
					  : "Tap + Add audiobook to send M4B/MP3 audiobooks over Wi-Fi or LocalSend, or copy them to /mnt/onboard/audiobooks.");
		return;
	}

	int pages = cur_total_pages();
	if (au_page[pslot] >= pages) au_page[pslot] = pages - 1;
	int ord0 = au_page[pslot] * AU_PER;
	for (int k = 0; k < AU_PER && ord0 + k < total; k++) {
		int bi = filtered_book_idx(want_yt, ord0 + k);
		if (bi < 0) continue;
		AbBook *b = &ab_bk[bi];
		if (ab_is_playing_book(b)) b->file = ab_pb.file, b->at = ab_pb.at, b->finished = ab_pb.finished, b->when = ab_pb.when;
		double y = AU_LIST_Y + k * AU_ROW_H, r = 22.0, c_more = DW - MARGIN - r;
		int active = ab_is_playing_book(b);
		if (active) round_rect(14, y + 8, 6, AU_ROW_H - 18, 3, BLACK);

		double art_w = 104.0, tx = AU_X + art_w + 18.0, tw = (c_more - r - 18.0) - tx;
		if (b->cover && b->cover[0] && exists(b->cover)) {
			if (strcmp(au_th_for[k], b->id)) {
				gray_free(&au_th[k]);
				snprintf(au_th_for[k], sizeof(au_th_for[k]), "%s", b->id);
				au_th[k] = image_load(b->cover, px(art_w), px(72));
			}
			if (au_th[k].px) {
				double cw = au_th[k].w / U, ch = au_th[k].h / U;
				double ix = AU_X + (art_w - cw) / 2.0, iy = y + (AU_ROW_H - ch) / 2.0;
				image_draw(&au_th[k], (int)lround(X(ix)), (int)lround(Y(iy)));
				round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
			} else ab_cassette(b, AU_X, y + (AU_ROW_H - art_w * 0.62) / 2.0, art_w, art_w * 0.62);
		} else {
			ab_cassette(b, AU_X, y + (AU_ROW_H - art_w * 0.62) / 2.0, art_w, art_w * 0.62);
		}

		text_box(active ? BOLD : SEMI, 10.6, tx, y + 8, tw, 38, LEFT, b->finished ? GRAY : BLACK, b->title);
		char line2[240], prog[96];
		ab_book_line(b, prog, sizeof(prog));
		if (b->author && b->author[0]) snprintf(line2, sizeof(line2), "%s \xc2\xb7 %s", b->author, prog);
		else snprintf(line2, sizeof(line2), "%s", prog);
		double sy = y + AU_ROW_H - 38.0, mx = tx;
		if (active && ab_playing == 1) { icon_speaking_head(tx + 11, sy + 14, 22, BLACK); mx += 26; }
		fit_text(line2, sizeof(line2), SANS, 8.8, (c_more - r - 14.0) - mx);
		text_box(SANS, 8.8, mx, sy, (c_more - r - 14.0) - mx, 28, LEFT, DARK, line2);

		double cy = y + AU_ROW_H / 2.0;
		ring(c_more, cy, r - 1.5, 2.2, BLACK);
		glyph_dots(c_more, cy, BLACK);
		if (k + 1 < AU_PER && ord0 + k + 1 < total) hline(tx, DW - MARGIN, y + AU_ROW_H - 1, 1, LIGHT);

		hot(HOT_AU_ROW0 + bi, AU_X - 6, y + 2, (c_more - r - 6) - (AU_X - 6), AU_ROW_H - 4, 12);
		hot_shape(HOT_AU_ACT0 + bi, c_more - r - 8, y, 2 * r + 16, AU_ROW_H, c_more - r, cy - r, 2 * r, 2 * r, r);
	}
	draw_full_pager(au_page[pslot], pages);
}

/* ---- Tab 4: Music ------------------------------------------------------------------------------------------------ */
static void draw_music_tab(void) {
	char cnt[96];
	snprintf(cnt, sizeof(cnt), "%d %s", au_nsongs, au_nsongs == 1 ? "song" : "songs");
	text_box(SANS, 9.2, AU_X, AU_SUB_Y, 320, AU_SUB_H, LEFT, DARK, cnt);
	double rx = DW - MARGIN;
	if (au_nsongs > 1) {
		rx -= 164.0;
		small_button(HOT_AU_ACTION, rx, AU_SUB_Y, 164.0, AU_SUB_H, "Shuffle all", 0);
		rx -= 12.0;
	}
	small_button(HOT_AU_ACTION2, rx - 156.0, AU_SUB_Y, 156.0, AU_SUB_H, "+ Receive", 0);

	if (au_nsongs == 0) {
		text_box(SEMI, 13, AU_X, AU_LIST_Y + 120, AU_W, 48, CENTRE, BLACK, "No music files on this slate");
		text_wrap(SANS, 9.8, AU_X + 110, AU_LIST_Y + 174, AU_W - 220, 3, 0, CENTRE, DARK,
			  "Tap + Receive to send MP3, M4A, or WAV songs from your phone or computer via LocalSend, or copy them into cyberslate/music/library over USB.");
		return;
	}
	int pages = cur_total_pages();
	if (au_page[5] >= pages) au_page[5] = pages - 1;
	int i0 = au_page[5] * AU_PER;
	int mplaying = ab_pb_open && !strncmp(ab_pb.id, "musicqueue", 10);
	for (int k = 0; k < AU_PER && i0 + k < au_nsongs; k++) {
		int i = i0 + k;
		MusicTrack *t = &au_songs[i];
		int active = mplaying && ab_pb.file >= 0 && ab_pb.file < ab_pb.nf && !strcmp(ab_pb.f[ab_pb.file].path, t->path);
		double y = AU_LIST_Y + k * AU_ROW_H, r = 22.0, cx_play = DW - MARGIN - r, cy = y + AU_ROW_H / 2.0;
		double tw = (cx_play - r - 18.0) - AU_X;
		if (active) round_rect(14, y + 8, 6, AU_ROW_H - 18, 3, BLACK);
		text_box(active ? BOLD : SEMI, 10.6, AU_X, y + 8, tw, 38, LEFT, BLACK, t->title);
		double mx = AU_X;
		if (active && ab_playing == 1) { icon_speaking_head(AU_X + 11, y + AU_ROW_H - 24, 22, BLACK); mx += 26; }
		text_box(SANS, 8.8, mx, y + AU_ROW_H - 38, tw - (mx - AU_X), 28, LEFT, DARK, t->artist[0] ? t->artist : "Music Library");
		draw_play_disc(cx_play, cy, r, active && ab_playing == 1);
		if (k + 1 < AU_PER && i + 1 < au_nsongs) hline(AU_X, DW - MARGIN, y + AU_ROW_H - 1, 1, LIGHT);
		hot(HOT_AU_ROW0 + i, AU_X - 6, y + 2, (cx_play - r - 6) - (AU_X - 6), AU_ROW_H - 4, 12);
		hot_shape(HOT_AU_DL0 + i, cx_play - r - 8, y, 2 * r + 16, AU_ROW_H, cx_play - r, cy - r, 2 * r, 2 * r, r);
	}
	draw_full_pager(au_page[5], pages);
}

/* ---- Tab 5: Radio ------------------------------------------------------------------------------------------------ */
static void draw_radio_tab(void) {
	text_box(SANS, 9.2, AU_X, AU_SUB_Y, AU_W, AU_SUB_H, LEFT, DARK,
		 "Ambient synthesizer & live internet radio streams");
	for (int i = 0; i < NSTATIONS; i++) {
		double y = AU_LIST_Y + i * AU_ROW_H, r = 22.0, cx_play = DW - MARGIN - r, cy = y + AU_ROW_H / 2.0;
		double tw = (cx_play - r - 20.0) - AU_X;
		int active = STATIONS[i].url ? (ab_pb_open && ab_pb.nf > 0 && !strcmp(ab_pb.f[0].path, STATIONS[i].url))
					     : os_noise_playing();
		int playing = STATIONS[i].url ? (active && ab_playing == 1) : os_noise_playing();
		if (active) round_rect(14, y + 8, 6, AU_ROW_H - 18, 3, BLACK);
		text_box(active ? BOLD : SEMI, 10.8, AU_X, y + 8, tw, 38, LEFT, BLACK, STATIONS[i].name);
		double mx = AU_X;
		if (playing) { icon_speaking_head(AU_X + 11, y + AU_ROW_H - 24, 22, BLACK); mx += 26; }
		text_box(SANS, 8.8, mx, y + AU_ROW_H - 38, tw - (mx - AU_X), 28, LEFT, DARK, STATIONS[i].genre);
		draw_play_disc(cx_play, cy, r, playing);
		if (i + 1 < NSTATIONS) hline(AU_X, DW - MARGIN, y + AU_ROW_H - 1, 1, LIGHT);
		hot(HOT_AU_ROW0 + i, AU_X - 6, y + 2, (cx_play - r - 6) - (AU_X - 6), AU_ROW_H - 4, 12);
		hot_shape(HOT_AU_DL0 + i, cx_play - r - 8, y, 2 * r + 16, AU_ROW_H, cx_play - r, cy - r, 2 * r, 2 * r, r);
	}
}

/* ---- Main Audio Library Draw & Events ---------------------------------------------------------------------------- */
void audio_prog_repaint(void) {
	if (au_tab == TAB_PODS && !au_show_id[0] && !redraw_pending()) {
		char st[200];
		podcasts_status_line(st, sizeof(st), NULL);
		if (strcmp(st, au_st_shown)) {
			draw_pod_status();
			update(drect(AU_X + 444, AU_SUB_Y, DW - MARGIN - (AU_X + 444) + 4, AU_SUB_H), WF_GL16, 0);
		}
	}
}

static void au_draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{"+", HOT_AU_ADD}};
	header_n("Audio", hb, 1);
	ab_draw_now("Audio");

	static const char *TABS[NTABS] = {"Podcasts", "Audiobooks", "YouTube", "Music", "Radio"};
	segmented_pill(HOT_AU_TAB0, AU_X, AU_TAB_Y, AU_W, AU_TAB_H, TABS, NULL, NTABS, au_tab);

	if (au_tab == TAB_PODS) draw_podcasts_tab();
	else if (au_tab == TAB_BOOKS) draw_ab_filtered_tab(0);
	else if (au_tab == TAB_YOUTUBE) draw_ab_filtered_tab(1);
	else if (au_tab == TAB_MUSIC) draw_music_tab();
	else draw_radio_tab();
}

static void au_open_book(AbBook *b) {
	if (!b) return;
	if (ab_host != NULL) {
		ab_save_place(1);
		ab_use(NULL);
	}
	if (!ab_is_playing_book(b) || !ab_playing) ab_play_book(b);
	push(&audiobook_screen);
}

static void au_open_youtube_search(void) {
	if (!os_app_open("youtube", "")) toast("YouTube search is unavailable");
}

static void au_add_tap(void) {
	if (au_tab == TAB_PODS) {
		push(&podcast_search_screen);
	} else if (au_tab == TAB_YOUTUBE) {
		au_open_youtube_search();
	} else if (au_tab == TAB_MUSIC) {
		music_receive_tap();
	} else if (au_tab == TAB_RADIO) {
		if (!os_app_open("pinknoise", "")) toast("Pink Noise is unavailable");
	} else {
		if (ab_host != NULL) { ab_save_place(1); ab_use(NULL); }
		push(&ab_src_screen);
	}
}

static void au_page_step(int dir) {
	int *pg = cur_page_ptr(), pages = cur_total_pages();
	if (pages <= 1) return;
	int next = (*pg + dir + pages) % pages;
	if (next != *pg) {
		*pg = next;
		free_thumbs();
		redraw(RD_FAST);
	}
}

static void au_event(const Ev *e) {
	if (e->type == EV_KEY) {
		au_page_step(!strcmp(e->key, "pageup") ? -1 : 1);
		return;
	}
	if (e->type == EV_SWIPE) {
		if (e->dir == 'l' || e->dir == 'u') au_page_step(1);
		else if (e->dir == 'r' || e->dir == 'd') au_page_step(-1);
		return;
	}
	if (e->type == EV_HOLD && e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_DL0) {
		int idx = e->hot - HOT_AU_ROW0;
		if (au_tab == TAB_PODS) {
			if (au_show_id[0]) {
				PodShow *s = find_show(au_show_id);
				if (s && idx < s->nep) podcasts_actions_open(s, &s->ep[idx]);
			} else if (au_pod_sub == 0) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(idx, &ep);
				if (s && ep) podcasts_actions_open(s, ep);
			} else if (au_pod_sub == 1) {
				int *ord = NULL, n = podcasts_shows_build(&ord);
				if (idx < n) podcasts_actions_open(&podcasts_state()->s[ord[idx]], NULL);
			}
			return;
		}
		if ((au_tab == TAB_BOOKS || au_tab == TAB_YOUTUBE) && idx >= 0 && idx < ab_nbk) {
			snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[idx].id);
			push(&ab_actions_screen);
			return;
		}
	}
	if (e->type != EV_TAP) return;

	if (e->hot == HOT_BACK) {
		if (au_tab == TAB_PODS && au_show_id[0]) { au_show_id[0] = 0; redraw(RD_FAST); return; }
		pop();
		return;
	}
	if (e->hot == AB_HOT_MINI) {
		if (ab_pb_open) push(&audiobook_screen);
		return;
	}
	if (e->hot == AB_HOT_MINI_PLAY) {
		if (ab_pb_open) { ab_toggle_tap(); redraw(RD_FAST); }
		return;
	}
	if (e->hot == HOT_AU_ADD) { au_add_tap(); return; }
	if (e->hot >= HOT_AU_TAB0 && e->hot < HOT_AU_TAB0 + NTABS) {
		int nt = e->hot - HOT_AU_TAB0;
		if (nt != au_tab) {
			au_tab = nt;
			free_thumbs();
			if (au_tab == TAB_MUSIC) music_scan();
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot >= HOT_AU_SUB0 && e->hot < HOT_AU_SUB0 + 3) {
		au_pod_sub = e->hot - HOT_AU_SUB0;
		au_show_id[0] = 0;
		if (au_pod_sub == 2) podcasts_bm_reload();
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_AU_SHBACK) { au_show_id[0] = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_AU_SHMORE) {
		PodShow *s = find_show(au_show_id);
		if (s) podcasts_actions_open(s, NULL);
		return;
	}
	if (e->hot == HOT_AU_REFRESH) { podcasts_refresh_tap(); redraw(RD_FAST); return; }
	if (e->hot == HOT_AU_ACTION) {
		if (au_tab == TAB_YOUTUBE) au_open_youtube_search();
		else if (au_tab == TAB_BOOKS) au_add_tap();
		else if (au_tab == TAB_MUSIC) play_music_from(0, 1);
		return;
	}
	if (e->hot == HOT_AU_ACTION2 && au_tab == TAB_MUSIC) {
		music_receive_tap();
		return;
	}

	/* Row taps per tab */
	if (au_tab == TAB_PODS) {
		if (au_show_id[0]) {
			PodShow *s = find_show(au_show_id);
			if (!s) return;
			if (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + s->nep) {
				PodEp *ep = &s->ep[e->hot - HOT_AU_DL0];
				if (pod_have(s, ep) && ab_now() && !strcmp(ab_now()->id, ep->id) && ab_playing > 0) {
					ab_toggle_tap();
					redraw(RD_FAST);
					return;
				}
				podcasts_ep_dl_tap(s, ep, 0);
				return;
			}
			if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + s->nep) { podcasts_actions_open(s, &s->ep[e->hot - HOT_AU_ACT0]); return; }
			if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + s->nep) { podcasts_ep_row_tap(s, &s->ep[e->hot - HOT_AU_ROW0], 0); return; }
			return;
		}
		if (au_pod_sub == 0) {
			int n = podcasts_ep_count();
			if (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + n) {
				PodEp *ep = NULL;
				PodShow *s = podcasts_ep_at(e->hot - HOT_AU_DL0, &ep);
				if (s && ep) {
					if (pod_have(s, ep) && ab_now() && !strcmp(ab_now()->id, ep->id) && ab_playing > 0) {
						ab_toggle_tap();
						redraw(RD_FAST);
						return;
					}
					podcasts_ep_dl_tap(s, ep, 0);
				}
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
				if (s && ep) podcasts_ep_row_tap(s, ep, 0);
				return;
			}
			return;
		}
		if (au_pod_sub == 1) {
			int *ord = NULL, n = podcasts_shows_build(&ord);
			if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + n) {
				audio_open_show(podcasts_state()->s[ord[e->hot - HOT_AU_ROW0]].id);
				return;
			}
			return;
		}
		int n = podcasts_bm_reload();
		if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + n) {
			podcasts_bm_ask_delete(e->hot - HOT_AU_ACT0, e->y);
			return;
		}
		if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + n) {
			podcasts_bm_tap(e->hot - HOT_AU_ROW0, 0);
			return;
		}
		return;
	}
	if (au_tab == TAB_BOOKS || au_tab == TAB_YOUTUBE) {
		if (e->hot >= HOT_AU_ACT0 && e->hot < HOT_AU_ACT0 + ab_nbk) {
			snprintf(ab_act_id, sizeof(ab_act_id), "%s", ab_bk[e->hot - HOT_AU_ACT0].id);
			push(&ab_actions_screen);
			return;
		}
		if (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + ab_nbk) {
			au_open_book(&ab_bk[e->hot - HOT_AU_ROW0]);
			return;
		}
		return;
	}
	if (au_tab == TAB_MUSIC) {
		int idx = (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + au_nsongs) ? (e->hot - HOT_AU_DL0)
			: (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + au_nsongs) ? (e->hot - HOT_AU_ROW0) : -1;
		if (idx >= 0) {
			int is_btn = e->hot >= HOT_AU_DL0;
			int active = ab_pb_open && !strncmp(ab_pb.id, "musicqueue", 10) &&
				     ab_pb.file >= 0 && ab_pb.file < ab_pb.nf &&
				     !strcmp(ab_pb.f[ab_pb.file].path, au_songs[idx].path);
			if (active && is_btn && ab_playing > 0) {
				ab_toggle_tap();
				redraw(RD_FAST);
				return;
			}
			if (active && !is_btn && ab_playing > 0) {
				push(&audiobook_screen);
				return;
			}
			play_music_from(idx, 0);
			return;
		}
		return;
	}
	if (au_tab == TAB_RADIO) {
		int idx = (e->hot >= HOT_AU_DL0 && e->hot < HOT_AU_DL0 + NSTATIONS) ? (e->hot - HOT_AU_DL0)
			: (e->hot >= HOT_AU_ROW0 && e->hot < HOT_AU_ROW0 + NSTATIONS) ? (e->hot - HOT_AU_ROW0) : -1;
		if (idx >= 0) {
			int is_btn = e->hot >= HOT_AU_DL0;
			int active = STATIONS[idx].url && ab_pb_open && ab_pb.nf > 0 &&
				     !strcmp(ab_pb.f[0].path, STATIONS[idx].url);
			if (active && is_btn && ab_playing > 0) {
				ab_toggle_tap();
				redraw(RD_FAST);
				return;
			}
			if (active && !is_btn && ab_playing > 0) {
				push(&audiobook_screen);
				return;
			}
			radio_tap_station(idx);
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
	if (pe && (!fb || pe->when >= fb->when)) podcasts_ep_cue(ps, pe);
	else if (fb) { ab_use(NULL); ab_cue(fb); }
}

static void au_enter(void) {
	memset(au_page, 0, sizeof(au_page));
	au_show_id[0] = 0, au_show_ep_page = 0;
	au_tab = au_want_tab >= 0 ? au_want_tab : TAB_PODS;
	au_want_tab = -1;
	au_pod_sub = 0;
	if (getenv("CYBERSLATE_AUDIO_TAB")) {
		int t = atoi(getenv("CYBERSLATE_AUDIO_TAB"));
		if (t >= 0 && t < NTABS) au_tab = t;
	}
	if (getenv("CYBERSLATE_POD_TAB")) {
		int s = atoi(getenv("CYBERSLATE_POD_TAB"));
		if (s >= 0 && s < 3) au_pod_sub = s;
	}
	podcasts_lib_enter(0);
	ab_reload();
	if (ab_nbk < 0 || abook_stale()) ab_index_start();
	music_scan();
	if (getenv("CYBERSLATE_PREVIEW")) ui_run_jobs(8000);
	if (!ab_pb_open) ab_use(podcasts_host());
	au_cue_initial();
}

static void au_resume(void) {
	ab_prog_shown = -1;
	free_thumbs();
	if (au_tab == TAB_PODS && au_pod_sub == 2) podcasts_bm_reload();
	if (au_tab == TAB_MUSIC) music_scan();
	if (ab_lib_added_flag(-1)) { ab_lib_added_flag(0); ab_index_start(); }
}

static void au_tick(void) {
	ab_tick();
	if (ab_host != podcasts_host()) podcasts_lib_tick();
}

static void au_leave(void) {
	ab_close();
	free_thumbs();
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
	y = setting_section(y, "AUDIO EFFECTS");
	y = setting_switch(y, HOT_AUS_SMART, "Smart Speed", "Shortens long pauses without changing pitch", ab_as.smart);
	y = setting_switch(y, HOT_AUS_BOOST, "Voice Boost", "Evens out loudness so quiet voices are clear", ab_as.boost);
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

/* ---- Its player, to the system (os.h: OsPlayer): Podcasts' episodes and Audiobooks' books play in the one ----------- */
static const char *pl_plays(const char *app) {
	return !strcmp(app, "podcasts") ? "Podcasts" : !strcmp(app, "audiobooks") ? "Audiobooks" : NULL;
}
static int pl_holds(const char *id) { return ab_pb_open && !strcmp(ab_pb.id, id); }
static void pl_show(void) {
	int at = stack_has(&audio_screen);
	if (!at) at = stack_has(&audiobook_screen);
	if (at) while (depth() > at) pop();
	else push(getenv("CYBERSLATE_ALL_APPS") ? &audiobook_screen : &audio_screen);
}
static const char *pl_open(const PlayerLast *l, int play, double s) {
	const char *all = getenv("CYBERSLATE_ALL_APPS");
	int pod = !strcmp(l->app, "podcasts");
	os_open(all && *all == '1' ? l->app : "audio");
	if (s < 0) return pod ? podcasts_resume(l->id, play) : audiobooks_resume(l->id, play);
	return pod ? podcasts_open_at(l->id, s * 1000) : audiobooks_open_at_s(l->id, s);
}
static void pl_again(const char *screen) {   /* (Audio itself shows what is in the player) */
	if (!strcmp(screen, "audiobook") && ab_pb_open && top() != &audio_screen) push(&audiobook_screen);
}
static const char *pl_fetching(void) { return podcasts_net_busy() ? "Podcasts is fetching" : NULL; }
static void pl_sync(void) { podcasts_sync(); }   /* (its downloads go on in the background) */
const OsPlayer ab_player = {
	.name = "the player", .state = ab_state, .release = audiobooks_release, .button = ab_media_button, .runs = ab_ticking,
	.face = &ab_standby_face, .bookmark = audiobooks_bookmark_now, .fetching = pl_fetching, .sync = pl_sync, .again = pl_again,
	.quit = podcasts_quit, .plays = pl_plays, .holds = pl_holds, .toggle = ab_toggle_play, .show = pl_show, .open = pl_open,
};
static double skip_settings(double y, const char *conf) {
	int b, f;
	player_skips(conf, &b, &f);
	return player_skip_settings_draw(y, b, f);
}
static int skip_settings_tap(const Ev *e, const char *conf) {
	int fwd = 0, secs = 0;
	if (!player_skip_settings_tap(e, &fwd, &secs)) return 0;
	player_set_skip(conf, fwd, secs);
	return 1;
}
double podcasts_settings(double y) { return skip_settings(y, "podcasts"); }
int podcasts_settings_tap(const Ev *e) { return skip_settings_tap(e, "podcasts"); }
double audiobooks_settings(double y) { return skip_settings(y, "audiobooks"); }
int audiobooks_settings_tap(const Ev *e) { return skip_settings_tap(e, "audiobooks"); }

void audio_setup(void) {
	audiobooks_play_cmd = os_program("play", "CYBERSLATE_PLAY_CMD");
	os_on_audiobook_added(audiobooks_added);
	os_recordings_register(audio_recordings, audio_transcript_dir);
	os_player(&ab_player);
}
