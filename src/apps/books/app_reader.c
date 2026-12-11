/*
 * app_reader.c — Read Along e-book reader (EPUB, AZW3, MOBI, KFX, arXiv papers) with TTS Listen.
 *
 * Books are ingested into cache/books/<sha256>/ by `rossini reader-ingest`, laid out by reader/layout.c,
 * and read aloud via rossini-tts (Amazon Joanna/Salli or ABVStudio voices) with sentence underlining,
 * automatic page turns, and a player sleep screen (reader_doze_screen). Position is stored per paragraph
 * in books/<sha256>.state; typography/voice preferences in books/reader.conf.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "apps.h"
#include "helper.h"
#include "icons.h"
#include "player_ui.h"
#include "speak.h"
#include "json.h"
#include "reader/reader.h"

/* ---- shared state ------------------------------------------------------------ */
static char rdir[1200];          /* the cache dir of the open book */
static char rsha[65];
static char rtitle[256] = "";
static int nchapters;
static int rchapter, rpage;      /* 0-based */
static int rblock;               /* the paragraph (block index) the page starts with: the real position */
static int lp_view = -1;         /* the page (1-based) shown when Listen stopped (or the book opened): still on it = resume */
static int lp_ch = -1, lp_blk = -1, lp_wi = -1;   /* Listen's place: the sentence last begun (chapter, block, its first
						   * word's place in the block; a relayout keeps it). Saved with the state */
/* where the last jump came from: the menu's "Back to N%". KEEP: a Journal bookmark's (reader_open_at), kept in the
 * book's state, so the way back outlasts the visit (the user, 2026-11-13: "reading listening position must be saved so
 * I can go back to it"); a later jump from elsewhere replaces it, as any Back */
static struct { int on, ch, page, blk, pct, keep; } back;
static struct { int on, ch, blk, wi; } open_mark;   /* reader_open_at's place, for reader_enter */
static Chapter *rchap;
static Layout *rlay;
static char rmsg[160];
static long *csize, ctotal;      /* the chapters' sizes, for the book's % */

/* a Contents entry: its chapter, the paragraph (block) in it, and that block's place in the chapter (0–1, by size) */
typedef struct { int level, chapter, off; double cf; char title[220]; } TocE;
static TocE *toc;
static int ntoc;
static int lay_gen;   /* a new layout (open_chapter): the scrubber's ticks are placed again */

/* the reading settings (all books): kapps/books/reader.conf */
static const double PT_STEPS[] = {8.0, 9.0, 10.0, 10.5, 11.0, 12.0, 13.0, 14.0, 16.0, 18.0};
#define NPT ((int)(sizeof(PT_STEPS) / sizeof(PT_STEPS[0])))
static const double SPACINGS[] = {1.05, 1.18, 1.4};
static const double MARGINS[] = {18.0, 34.0, 60.0};
static struct { double pt; int serif, spacing, margin, justify, bold, rate, expr, dark, voice, chr, ndeep, cdeep, vol; } rs = {
	10.5, 1, 1, 1, 1, 0, 2, 1, 0, 0, 0, 0, 1, 100};
static float vol_gain(void) { return player_vol_gain(rs.vol); }   /* (the player's volume: vol_set; full when the headset's own is what the pill sets) */
/* the Studio's voices (2026-11-09; docs/abvstudio-voice-api.md): ABVStudio's speech API reads the book over Wi-Fi in two of
 * Kokoro's voices, the narrator's and the characters'; the Kindle's own (Joanna, Salli) say what it can't get.
 * books/reader-voice.conf: "ON NARRATOR CHARACTERS" (voice ids). The English voices, as the Voice panel lists them */
static struct { int on; char nar[64], chr[64]; } stv = {1, "bm_george", "bf_emma"};
typedef struct { const char *id, *name; } StVoice;
static const StVoice ST_VOICES[] = {
	{"bm_george", "George"}, {"bm_daniel", "Daniel"}, {"bm_fable", "Fable"}, {"bm_lewis", "Lewis"},
	{"bf_emma", "Emma"}, {"bf_alice", "Alice"}, {"bf_isabella", "Isabella"}, {"bf_lily", "Lily"},
	{"am_michael", "Michael"}, {"am_adam", "Adam"}, {"am_echo", "Echo"}, {"am_eric", "Eric"}, {"am_fenrir", "Fenrir"},
	{"am_liam", "Liam"}, {"am_onyx", "Onyx"}, {"am_puck", "Puck"}, {"am_santa", "Santa"},
	{"af_heart", "Heart"}, {"af_alloy", "Alloy"}, {"af_aoede", "Aoede"}, {"af_bella", "Bella"}, {"af_jessica", "Jessica"},
	{"af_kore", "Kore"}, {"af_nicole", "Nicole"}, {"af_nova", "Nova"}, {"af_river", "River"}, {"af_sarah", "Sarah"},
	{"af_sky", "Sky"}};
#define NST ((int)(sizeof(ST_VOICES) / sizeof(ST_VOICES[0])))
/* a voice id: Kokoro's (bm_george: a language's letter, f or m, _name) or a cloned voice's, whatever the Studio names
 * it (e.g. mine:3f2a…): letters, digits and _ . : - (rossini-tts's voice_ok) */
static int st_id_ok(const char *v) {
	if (!*v || strlen(v) > 63) return 0;
	for (; *v; v++)
		if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') || (*v >= '0' && *v <= '9') || strchr("_.:-", *v))) return 0;
	return 1;
}
static int st_kokoro(const char *v) { return v[0] >= 'a' && v[0] <= 'z' && (v[1] == 'f' || v[1] == 'm') && v[2] == '_' && v[3]; }
/* the Studio's voices as it lists them (2026-11-09, the user: "I've cloned a few voices on the studio so I'd like those
 * available on the kindle as reading voices"): GET …/v1/audio/voices, kept in KAPPS_HOME/cache/studio-voices.json and
 * fetched again when the picker opens (pv_fetch: curl, the key through the environment and stdin, never a command
 * line). {"data": [{"id", "name"?, "kind"?}]}: a cloned voice is one whose kind says so or whose id isn't Kokoro's
 * shape; its name is the list's. Without a list: the 28 English voices above. Japanese and Mandarin (j, z) are left
 * out: not installed on the Studio */
enum { PG_MINE, PG_BM, PG_BF, PG_AM, PG_AF, PG_ES, PG_FR, PG_HI, PG_IT, PG_PT, PG_OTHER, NPG };
static const char *PG_LABEL[NPG] = {"Your voices", "British · men", "British · women", "American · men", "American · women",
				    "Spanish", "French", "Hindi", "Italian", "Portuguese", "Other"};
typedef struct { char id[64], name[48]; int group, rank; } PVoice;
static PVoice *pv;
static int npv, pv_loaded;
static unsigned pv_sig;   /* (the list's ids and names hashed: a fetch that changed nothing redraws nothing) */
static int pv_group(const char *id, const char *kind) {
	if ((kind && (strstr(kind, "clon") || !strcmp(kind, "mine"))) || !st_kokoro(id)) return PG_MINE;
	int f = id[1] == 'f';
	switch (id[0]) {
	case 'b': return f ? PG_BF : PG_BM;
	case 'a': return f ? PG_AF : PG_AM;
	case 'e': return PG_ES;
	case 'f': return PG_FR;
	case 'h': return PG_HI;
	case 'i': return PG_IT;
	case 'p': return PG_PT;
	case 'j': case 'z': return -1;
	}
	return PG_OTHER;
}
static void pv_add(const char *id, const char *name, const char *kind) {
	int g = pv_group(id, kind);
	if (g < 0 || !st_id_ok(id)) return;
	for (int i = 0; i < npv; i++)
		if (!strcmp(pv[i].id, id)) return;
	PVoice *n = realloc(pv, sizeof(PVoice) * (size_t)(npv + 1));
	if (!n) return;
	pv = n;
	PVoice *v = &pv[npv++];
	memset(v, 0, sizeof(*v));
	snprintf(v->id, sizeof(v->id), "%s", id);
	v->group = g, v->rank = 1000;
	for (int i = 0; i < NST; i++)
		if (!strcmp(ST_VOICES[i].id, id)) v->rank = i, name = name && *name ? name : ST_VOICES[i].name;
	if (name && *name) snprintf(v->name, sizeof(v->name), "%s", name);
	else if (st_kokoro(id)) snprintf(v->name, sizeof(v->name), "%s", id + 3), v->name[0] = (char)toupper((unsigned char)v->name[0]);
	else snprintf(v->name, sizeof(v->name), "%s", id);
	for (char *c = v->name; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
}
static int pv_cmp(const void *a, const void *b) {
	const PVoice *x = a, *y = b;
	if (x->group != y->group) return x->group - y->group;
	if (x->rank != y->rank) return x->rank - y->rank;
	return strcasecmp(x->name, y->name);
}
static void pv_load(void) {
	free(pv), pv = NULL, npv = 0, pv_loaded = 1;
	char p[1400], *b = malloc(65536);
	snprintf(p, sizeof(p), "%s/cache/studio-voices.json", kapps_home);
	int n = b ? read_file(p, b, 65536) : -1;
	if (n > 0) {
		jtok *t = malloc(sizeof(jtok) * 4096);
		int nt = t ? json_parse(b, (size_t)n, t, 4096) : -1, d = nt > 0 ? json_get(b, t, 0, "data") : -1;
		for (int k = 0, e; d >= 0 && t[d].type == J_ARR && (e = json_at(t, d, k)) >= 0; k++) {
			char id[64] = "", name[48] = "", kind[24] = "";
			if (t[e].type == J_STR) json_str(b, t, e, id, sizeof(id));   /* (a list of bare ids is taken too) */
			else if (t[e].type == J_OBJ) {
				int i = json_get(b, t, e, "id"), nm = json_get(b, t, e, "name"), kd = json_get(b, t, e, "kind");
				if (i >= 0 && t[i].type == J_STR && t[i].end - t[i].start < 64) json_str(b, t, i, id, sizeof(id));
				if (nm >= 0 && t[nm].type == J_STR) json_str(b, t, nm, name, sizeof(name));
				if (kd >= 0 && t[kd].type == J_STR) json_str(b, t, kd, kind, sizeof(kind));
			}
			if (id[0]) pv_add(id, name, kind);
		}
		free(t);
	}
	free(b);
	if (!npv)
		for (int i = 0; i < NST; i++) pv_add(ST_VOICES[i].id, ST_VOICES[i].name, NULL);
	if (npv) qsort(pv, (size_t)npv, sizeof(PVoice), pv_cmp);
	pv_sig = 2166136261u;
	for (int i = 0; i < npv; i++) {
		for (const char *c = pv[i].id; *c; c++) pv_sig = (pv_sig ^ (unsigned char)*c) * 16777619u;
		for (const char *c = pv[i].name; *c; c++) pv_sig = (pv_sig ^ (unsigned char)*c) * 16777619u;
	}
}
static const char *st_name(const char *id) {   /* (a voice not in the list: its id, or Kokoro's name out of it) */
	static char own[48];
	if (!pv_loaded) pv_load();
	for (int i = 0; i < npv; i++)
		if (!strcmp(pv[i].id, id)) return pv[i].name;
	if (!st_kokoro(id)) return id;
	snprintf(own, sizeof(own), "%s", id + 3);
	own[0] = (char)toupper((unsigned char)own[0]);
	return own;
}
/* Listen's speeds (rs.rate): 0.6–3.4 by 0.2 (the user, 2026-11-04: 0.6 "almost painful but might be useful to some",
 * so no slower); below 0.67 rossini-tts stretches the speech */
#define NBOLD 5   /* Bold 0–4 (text_bold) */

#define TOC_ROW 58.0   /* Contents: compact rows */
#define TOC_PER ((int)((PAGER_Y - LIST_Y) / TOC_ROW))
#define LIST_Y (HEADER_H + 16)
#define PAGER_Y (DH - 76)
#define TEXT_TOP 40.0
#define FOOT_Y (DH - 44)   /* the quiet footer: the voice's error (the chapter and % are at the top) */
#define FOOT_TALL 92.0     /* the footer while listening: the volume, the speed, pause|resume */
#define FOOT_REPAINT 80.0  /* what of it a footer-only repaint clears (the text reaches DH-84) */
static int foot_tall;      /* the page laid out above it (set_foot) */
/* the footer's room: while listening, and always where there is a voice (the Kindle Basic: the Read Along button
 * there while reading silently, the user 2026-11-07), so starting and stopping don't move the text */
static int foot_room(void) { return foot_tall || reader_tts_cmd; }
#define BAR_H HEADER_H     /* the menu's top bar */
#define SHEET_ROW 84.0
#define SHEET_H (6 * SHEET_ROW + 44)
enum {
	HOT_ASK = 60, HOT_CONTENTS, HOT_AA, HOT_PREVCH, HOT_NEXTCH, HOT_SHEET, HOT_SIZE, HOT_BOLD, HOT_RLIGHT = 69,
	HOT_FONT0 = 70, HOT_SPACING0 = 75, HOT_MARGIN0 = 80, HOT_JUSTIFY0 = 85, HOT_BOOK0 = 100, HOT_TOC0 = 200,
	HOT_LISTEN = 90, HOT_SLOWER, HOT_FASTER, HOT_PLAYPAUSE, HOT_STOP, HOT_EXPR, HOT_TOPLAYER, HOT_VOICE,
	HOT_FVOLDOWN = 900, HOT_FVOLUP, HOT_FSLOWER, HOT_FFASTER, HOT_FPLAY,   /* (the footer's, while listening) */
	HOT_FREADALONG,   /* (the footer's Read Along, reading silently) */
};
static int menu;   /* 0 reading, 1 the menu (top bar + the band under it), 2 the Aa sheet */
static int toc_resume;   /* Contents opened while playing (it pauses): play on when it closes */
static int scrubbing;    /* a finger on the menu's slider (draw_band) */

static const char *books_dirs(void) { return env_or("KAPPS_BOOKS", "/mnt/us/documents /mnt/us/books"); }
void reader_find_cmd(char *cmd, size_t n) {
	/* .azw: Send to Kindle's old MOBI, .kfx its new format (both DRM-free; store books are DRM'd and refused on
	 * open). Not the dictionaries, nor the .kfx sidecars Amazon keeps in <book>.sdr/assets/. */
	snprintf(cmd, n, "find %s -maxdepth 4 -type f \\( -iname '*.epub' -o -iname '*.azw3' -o -iname '*.mobi' -o -iname '*.azw'"
		 " -o -iname '*.kfx' \\) ! -path '*/dictionaries/*' ! -path '*.sdr/*' 2>/dev/null | sort",
		 books_dirs());
}

static void layout_opts(LayoutOpts *o) {
	memset(o, 0, sizeof(*o));
	o->pt = rs.pt;
	o->x = MARGINS[rs.margin];
	o->w = DW - 2 * MARGINS[rs.margin];
	o->top = TEXT_TOP;
	/* (room for the footer's controls or Read Along: to 6 above their tops, 2026-11-07: "another line would fit") */
	o->bottom = foot_room() ? DH - FOOT_TALL + 8 : FOOT_Y - 14;
	o->justify = rs.justify;
	o->serif = rs.serif;
	o->spacing = SPACINGS[rs.spacing];
	o->dir = rdir;   /* (its pictures, img/) */
}

/* ---- the cache, meta, toc, settings and position ---------------------------------------- */
static void state_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.state", kapps_home, rsha); }
static void settings_path(char *p, size_t n) { snprintf(p, n, "%s/books/reader.conf", kapps_home); }
static void books_dir(void) {
	char d[1200];
	snprintf(d, sizeof(d), "%s/books", kapps_home);
	mkdir(d, 0755);
}
static void save_settings(void) {   /* KEY=value (cfg.h) since 2026-11-12; before, 15 numbers in a row (load_settings) */
	books_dir();
	char p[1400], b[400];
	settings_path(p, sizeof(p));
	snprintf(b, sizeof(b),
		 "pt=%.2f\nserif=%d\nspacing=%d\nmargin=%d\njustify=%d\nbold=%d\nrate=%d\nexpression=%d\nlight_off=%d\nvoice=%d\n"
		 "character=%d\nnarrator_deep=%d\ncharacter_deep=%d\nvolume=%d\n",
		 rs.pt, rs.serif, rs.spacing, rs.margin, rs.justify, rs.bold, rs.rate, rs.expr, rs.dark, rs.voice, rs.chr, rs.ndeep,
		 rs.cdeep, rs.vol);
	write_file(p, b);
}
static void stv_path(char *p, size_t n) { snprintf(p, n, "%s/books/reader-voice.conf", kapps_home); }
static void save_stv(void) {
	books_dir();
	char p[1400], b[200];
	stv_path(p, sizeof(p));
	snprintf(b, sizeof(b), "on=%d\nnarrator=%s\ncharacter=%s\n", stv.on, stv.nar, stv.chr);
	write_file(p, b);
}
static void load_stv(void) {   /* KEY=value since 2026-11-12; before, "ON NARRATOR CHARACTER" */
	char p[1400], b[160], n[64] = "", c[64] = "";
	int on = 1;
	stv_path(p, sizeof(p));
	if (cfg_has_keys(p)) on = (int)cfg_int(p, "on", 1), cfg_get(p, "narrator", n, sizeof(n)), cfg_get(p, "character", c, sizeof(c));
	else if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%d %63s %63s", &on, n, c) < 1) return;
	stv.on = !!on;
	if (st_id_ok(n)) snprintf(stv.nar, sizeof(stv.nar), "%s", n);
	if (st_id_ok(c)) snprintf(stv.chr, sizeof(stv.chr), "%s", c);
}
static void load_settings(void) {
	char p[1400], b[96];
	load_stv();
	settings_path(p, sizeof(p));
	float pt = 10.5f;
	int se = 1, sp = 1, ma = 1, ju = 1, bo = 0, ra = 2, ex = 1, dk = 0, vo = 0, ch = 0, nd = 0, cd = 1, vl = 100, tb = 0, n = 0;
	if (cfg_has_keys(p)) {   /* (since 2026-11-12: KEY=value; n = 15, the newest of the formats below: nothing converted) */
		char v[32];
		if (cfg_get(p, "pt", v, sizeof(v))) pt = (float)atof(v);
		se = (int)cfg_int(p, "serif", se), sp = (int)cfg_int(p, "spacing", sp), ma = (int)cfg_int(p, "margin", ma);
		ju = (int)cfg_int(p, "justify", ju), bo = (int)cfg_int(p, "bold", bo), ra = (int)cfg_int(p, "rate", ra);
		ex = (int)cfg_int(p, "expression", ex), dk = (int)cfg_int(p, "light_off", dk), vo = (int)cfg_int(p, "voice", vo);
		ch = (int)cfg_int(p, "character", ch), nd = (int)cfg_int(p, "narrator_deep", nd);
		cd = (int)cfg_int(p, "character_deep", cd), vl = (int)cfg_int(p, "volume", vl);
		n = 15;
	} else if (read_file(p, b, sizeof(b)) > 0)   /* (the older formats: numbers in a row. The 15th, the speeds' table, read
						 too: without it every load looked like the 14-field format and took a step off the speed,
						 1.2 → 1.0 → 0.8, fixed 2026-11-07) */
		n = sscanf(b, "%f %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &pt, &se, &sp, &ma, &ju, &bo, &ra, &ex, &dk, &vo, &ch, &nd,
			   &cd, &vl, &tb);
	rs.vol = vl >= 0 && vl <= 100 ? vl : 100;
	if (n == 11) cd = ch == 3, ch = ch == 0 ? vo == 1 : ch == 2;   /* (before 2026-11-04 ~13:00: 0 Same 1 Joanna 2 Salli 3 Deep) */
	rs.chr = ch == 1, rs.ndeep = !!nd, rs.cdeep = !!cd;
	rs.dark = !!dk;
	rs.voice = vo == 1;
	if (n == 14 && ra > 0) ra--;   /* (14 fields, no table: 2026-11-04 ~13:12–13:20, when the speeds began at 0.4) */
	if (n < 14 && ra >= 0 && ra < 10) {   /* (the speeds before 2026-11-04 ~13:12: an index into these) */
		static const double OLD[] = {0.75, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0};
		ra = (int)lround((OLD[ra] - 0.6) / 0.2);
		if (ra < 0) ra = 0;
	}
	rs.rate = ra >= 0 && ra < PLAYER_NRATES ? ra : 2;
	rs.expr = !!ex;
	rs.bold = bo >= 0 && bo < NBOLD ? bo : 0;
	rs.pt = pt >= 6 && pt <= 30 ? pt : 10.5;
	rs.serif = !!se, rs.justify = !!ju;
	rs.spacing = sp >= 0 && sp < 3 ? sp : 1;
	rs.margin = ma >= 0 && ma < 3 ? ma : 1;
}
/* CHAPTER PAGE PT FIRST_BLOCK LAST_BLOCK PERCENT LISTEN_CHAPTER LISTEN_BLOCK LISTEN_WORD [BACK_CHAPTER BACK_PAGE
 * BACK_BLOCK BACK_PERCENT]: the blocks are the position (the page depends on the settings); BookChat reads the chapter
 * and the blocks (booktools.c) to know what is on the screen, Books the %; then Listen's place (-1: none); then the way
 * back from a Journal bookmark (back.keep; 2026-11-13), if there is one */
static double book_frac(void);
static void save_state(void) {
	if (!rsha[0]) return;
	books_dir();
	char p[1400], b[200];
	state_path(p, sizeof(p));
	int last = rlay ? layout_page_last_block(rlay, rpage + 1) : -1;
	int n = snprintf(b, sizeof(b), "%d\t%d\t%.2f\t%d\t%d\t%d\t%d\t%d\t%d", rchapter, rpage, rs.pt, rblock, last < 0 ? rblock : last,
			 (int)(book_frac() * 100 + 0.5), lp_ch, lp_blk, lp_wi);
	if (back.on && back.keep) n += snprintf(b + n, sizeof(b) - (size_t)n, "\t%d\t%d\t%d\t%d", back.ch, back.page, back.blk, back.pct);
	snprintf(b + n, sizeof(b) - (size_t)n, "\n");
	write_file(p, b);
}
static int load_state(void) {
	char p[1400], b[200];
	state_path(p, sizeof(p));
	lp_ch = lp_blk = lp_wi = -1;
	back.on = back.keep = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	int ch = 0, pg = 0, blk = -1, last, pct, lc = -1, lb = -1, lwi = -1, bc, bp, bb, bpc;
	float pt = 0;
	int n = sscanf(b, "%d\t%d\t%f\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d", &ch, &pg, &pt, &blk, &last, &pct, &lc, &lb, &lwi, &bc,
		       &bp, &bb, &bpc);
	if (n >= 9) lp_ch = lc, lp_blk = lb, lp_wi = lwi;   /* (Listen's place, 2026-11-04; older states: none) */
	if (n >= 13 && bc >= 0 && bc < nchapters) back.on = back.keep = 1, back.ch = bc, back.page = bp, back.blk = bb, back.pct = bpc;   /* (a bookmark's way back) */
	if (ch >= 0 && ch < nchapters) rchapter = ch;
	if (pg >= 0) rpage = pg;
	rblock = n >= 4 ? blk : -1;   /* (older states: the page only) */
	return 1;
}

static int meta_get(const char *buf, const char *key, char *out, size_t n) {
	size_t kl = strlen(key);
	for (const char *p = buf; *p;) {
		size_t len = strcspn(p, "\n");
		if (!strncmp(p, key, kl) && p[kl] == '=') {
			size_t v = len - kl - 1;
			if (v >= n) v = n - 1;
			memcpy(out, p + kl + 1, v);
			out[v] = 0;
			return 1;
		}
		p += len + (p[len] == '\n');
	}
	return 0;
}
static void load_meta(void) {
	char p[1400], buf[4096];
	rtitle[0] = 0, nchapters = 0;
	snprintf(p, sizeof(p), "%s/meta", rdir);
	if (read_file(p, buf, sizeof(buf)) <= 0) return;
	char t[256] = "", c[32] = "";
	meta_get(buf, "title", t, sizeof(t));
	meta_get(buf, "chapters", c, sizeof(c));
	snprintf(rtitle, sizeof(rtitle), "%s", t[0] ? t : "Reader");
	nchapters = atoi(c);
	free(csize);
	csize = calloc(nchapters > 0 ? nchapters : 1, sizeof(long));
	ctotal = 0;
	for (int i = 0; i < nchapters; i++) {
		struct stat st;
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rdir, i + 1);
		csize[i] = stat(p, &st) == 0 ? (long)st.st_size : 0;
		ctotal += csize[i];
	}
}
static void toc_add(int level, int ch, int off, const char *title, int *cap) {
	if (ntoc == *cap) { *cap = *cap ? *cap * 2 : 64; toc = realloc(toc, *cap * sizeof(TocE)); }
	toc[ntoc].level = level, toc[ntoc].chapter = ch >= 0 && ch < nchapters ? ch : -1, toc[ntoc].off = off > 0 ? off : 0;
	toc[ntoc].cf = 0;
	snprintf(toc[ntoc].title, sizeof(toc[ntoc].title), "%s", title);
	ntoc++;
}
/* plain text of a block (style marks dropped) */
static void block_plain(const char *s, char *out, size_t n) {
	size_t k = 0;
	for (; s && *s && k + 1 < n; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		out[k++] = *s == '\x1e' ? ' ' : *s;
	}
	out[k] = 0;
}
/* no TOC (old MOBI): a chapter's heading, or a short first paragraph ("CHAPTER 2" + the next one) */
static void chapter_title_guess(int ch, char *out, size_t n) {
	char p[1400], a[240] = "", b2[240] = "";
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", rdir, ch + 1);
	out[0] = 0;
	Chapter *c = chapter_load(p);
	if (!c) return;
	int got = 0;
	for (int k = 0; k < c->n && got < 2; k++) {
		if (!c->b[k].text) continue;
		char t[240];
		block_plain(c->b[k].text, t, sizeof(t));
		if (!t[0]) continue;
		if (c->b[k].kind >= BK_H1 && c->b[k].kind <= BK_H3 && !got) { snprintf(out, n, "%s", t); chapter_free(c); return; }
		snprintf(got ? b2 : a, sizeof(a), "%s", t);
		got++;
	}
	chapter_free(c);
	if (!a[0] || strlen(a) > 60) return;
	int bare = strlen(a) <= 12 && (!strncasecmp(a, "chapter", 7) || !strncasecmp(a, "part", 4) || (a[0] >= '0' && a[0] <= '9'));
	if (bare && b2[0] && strlen(b2) <= 80) snprintf(out, n, "%s: %s", a, b2);
	else snprintf(out, n, "%s", a);
}
/* lowercase letters and digits, one space between words: how a Contents title and a heading are compared */
static void norm_title(const char *s, char *o, size_t n) {
	size_t k = 0;
	int gap = 0;
	for (; s && *s && k + 2 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == 0x1f) { if (s[1]) s++; continue; }
		if (!isalnum(c) && c < 0x80) { gap = 1; continue; }
		if (gap && k) o[k++] = ' ';
		gap = 0;
		o[k++] = (char)tolower(c);
	}
	o[k] = 0;
}
static int title_match(const char *t, const char *h) {   /* (normalised) the same, or one begins with the other's words */
	size_t tl = strlen(t), hl = strlen(h);
	if (!tl || !hl) return 0;
	if (!strcmp(t, h)) return 1;
	if (hl >= 4 && hl < tl && !strncmp(t, h, hl) && t[hl] == ' ') return 1;   /* "Chapter 1" for "Chapter 1: The Start" */
	return tl >= 4 && tl < hl && !strncmp(h, t, tl) && h[tl] == ' ';
}
/* Entries that only name a chapter, several of them in one (a book that is one long document: Friendship is Optimal's
 * KFX, 2026-11-08; an EPUB whose sections are #anchors in one file): each found at its heading in that chapter, in
 * order, so Contents goes to the section and not to the chapter's start. Then every entry inside a chapter gets its
 * place in it (cf), for the scrubber's ticks and labels in chapters not laid out. */
static void toc_resolve(void) {
	for (int ch = 0; ch < nchapters; ch++) {
		int at0 = 0, deep = 0;
		for (int i = 0; i < ntoc; i++)
			if (toc[i].chapter == ch) toc[i].off > 0 ? deep++ : at0++;
		if (!deep && at0 < 2) continue;
		char p[1400], t[256], h[256];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rdir, ch + 1);
		Chapter *c = chapter_load(p);
		if (!c) continue;
		if (!deep) {   /* (headings first; then a short paragraph that is exactly the title, for books without headings) */
			int from = 0, found_n = 0;
			for (int i = 0; i < ntoc; i++) {
				if (toc[i].chapter != ch) continue;
				norm_title(toc[i].title, t, sizeof(t));
				int found = -1;
				for (int pass = 0; pass < 2 && found < 0; pass++)
					for (int k = from; k < c->n && found < 0; k++) {
						Block *b = &c->b[k];
						int head = b->kind >= BK_H1 && b->kind <= BK_H6;
						if (!b->text || (pass ? head || strlen(b->text) > 120 || strlen(t) < 4 : !head)) continue;
						norm_title(b->text, h, sizeof(h));
						if (pass ? !strcmp(t, h) : title_match(t, h)) found = k;
					}
				if (found >= 0) toc[i].off = found, from = found + 1, found_n++;
			}
			logm("reader: contents: %d of %d entries found in chapter %d", found_n, at0, ch + 1);
		}
		long tot = 0, *cum = malloc(sizeof(long) * (size_t)(c->n + 1));
		for (int k = 0; cum && k < c->n; k++) cum[k] = tot, tot += (long)(c->b[k].text ? strlen(c->b[k].text) : 0) + 1;
		for (int i = 0; cum && tot && i < ntoc; i++)
			if (toc[i].chapter == ch && toc[i].off < c->n) toc[i].cf = (double)cum[toc[i].off] / tot;
		free(cum);
		chapter_free(c);
	}
}
static void load_toc(void) {
	free(toc), toc = NULL, ntoc = 0;
	int cap = 0;
	char p[1400];
	snprintf(p, sizeof(p), "%s/toc", rdir);
	FILE *f = fopen(p, "r");
	if (f) {
		char line[512];
		while (fgets(line, sizeof(line), f)) {
			int level = 0, ch = -1, off = 0;
			char title[220] = "";
			if (sscanf(line, "%d\t%d\t%d\t%219[^\n]", &level, &ch, &off, title) < 4) continue;
			toc_add(level, ch, off, title, &cap);
		}
		fclose(f);
	}
	if (ntoc) { toc_resolve(); return; }
	for (int i = 0; i < nchapters; i++) {   /* no TOC: one entry per chapter that has a title */
		char t[220];
		chapter_title_guess(i, t, sizeof(t));
		if (t[0]) toc_add(0, i, 0, t, &cap);
	}
}
/* entries by place: <0 if entry A comes before chapter CH's block BLK, 0 there, >0 after */
static int toc_cmp(int a, int ch, int blk) { return toc[a].chapter != ch ? toc[a].chapter - ch : toc[a].off - blk; }
/* the section at chapter CH's block BLK: the last entry at or before it (-1: none, before the first) */
static int sec_at(int ch, int blk) {
	int best = -1;
	for (int i = 0; i < ntoc; i++)
		if (toc[i].chapter >= 0 && toc_cmp(i, ch, blk) <= 0 && (best < 0 || toc_cmp(i, toc[best].chapter, toc[best].off) >= 0)) best = i;
	return best;
}
static const char *sec_title_at(int ch, int blk) {
	int s = sec_at(ch, blk);
	return s >= 0 ? toc[s].title : "";
}
static double book_frac(void) {   /* how far into the book this page is */
	if (!ctotal || !rlay || rchapter >= nchapters) return 0;
	double before = 0;
	for (int i = 0; i < rchapter; i++) before += csize[i];
	int pages = layout_pages(rlay);
	return (before + csize[rchapter] * (double)(rpage + 1) / (pages > 0 ? pages : 1)) / ctotal;
}
static double frac_at(int ch, double g) {   /* chapter CH, G (0–1) into it, as a fraction of the book */
	if (!ctotal || ch < 0 || ch >= nchapters) return 0;
	double before = 0;
	for (int i = 0; i < ch; i++) before += csize[i];
	return (before + csize[ch] * g) / ctotal;
}
static int chapter_at(double f, double *g) {   /* F of the book: its chapter, and G how far into it */
	double at = f * ctotal, before = 0;
	int last = 0;
	for (int i = 0; i < nchapters; i++) {
		if (csize[i] <= 0) continue;
		last = i;
		if (at < before + csize[i]) { *g = at > before ? (at - before) / csize[i] : 0; return i; }
		before += csize[i];
	}
	*g = 1;
	return last;
}
static int npages(void) { int p = rlay ? layout_pages(rlay) : 1; return p > 0 ? p : 1; }
static int page_at(double g) { int p = (int)(g * npages()); return p < 0 ? 0 : p >= npages() ? npages() - 1 : p; }
static int page_last_block(int page) {   /* (0-based; a page without words: its first paragraph's) */
	int b = rlay ? layout_page_last_block(rlay, page + 1) : -1;
	return b >= 0 ? b : rblock;
}
static int block_page(int blk) { return blk > 0 && rlay ? layout_page_of_block(rlay, blk) - 1 : 0; }
/* the sections around this page: the one shown (its heading on this page or before), the next (its heading after
 * this page), the previous (its heading before this page's first paragraph: this section's start when past its first
 * page, else the one before). -1: none */
static int sec_here(void) { return sec_at(rchapter, page_last_block(rpage)); }
static int sec_next(void) {
	int best = -1, last = page_last_block(rpage);
	for (int i = 0; i < ntoc; i++)
		if (toc[i].chapter >= 0 && toc_cmp(i, rchapter, last) > 0 && (best < 0 || toc_cmp(i, toc[best].chapter, toc[best].off) < 0)) best = i;
	return best;
}
static int sec_prev(void) {
	int b = rlay ? layout_page_first_block(rlay, rpage + 1) : rblock;
	return sec_at(rchapter, (b >= 0 ? b : rblock) - 1);
}

/* ---- reading ------------------------------------------------------------------ */
static int listening;                /* Listen: 0 off, 1 speaking, 2 paused */
/* the state the pause|play button on the screen was drawn for (the user, 2026-11-07: paused but showing ⏸): the page's
 * and the player's ticks redraw when it differs, whatever changed it */
static int play_drawn = -1;
static int play_stale(void) { return play_drawn != listening && !redraw_pending(); }
/* the headphones (2026-11-07, rossini-tts's `out` lines): -1 not known (no word from the voice yet, or nothing watches
 * them), 0 none connected, 1 connected. With none Play opens the No-headphones card (audio_screen) instead */
static int out_state = -1;
static int out_want;      /* play as soon as they connect (Play, Connect or Bluetooth › while there were none) */
static int out_lost;      /* the card says they went while playing (else: there were none at Play) */
static int out_card_due;  /* the card waits for a panel over the page or the player to close */
static double out_asked;  /* when the card's Connect was tapped (0: not) */
static Screen audio_screen;
static void out_card(int lost);
void (*reader_bt_open)(void);
const char *(*reader_bt_last)(void);
void (*reader_bt_connect)(void);
int reader_listen_next;                    /* set by Books' Listen: the Reader opens with the player over it, playing */
char reader_cover[600], reader_author[256];   /* Books' cover thumbnail and author for the player ("" = none) */
static int st_known = -1;   /* the Studio's endpoint and key: -1 not looked at yet (reader_enter), 0 none, 1 there */
static int pick_who;        /* the Studio's voice being picked: 0 the narrator's, 1 the characters' */
static void ofl_load(void); /* (the book's saved chapters, for the voices chosen) */
static void ofl_start(void);
static void ofl_listen(void);
static void pk_ready(void);   /* (the voice picker: a sample waiting for the voice program) */
static void pk_nosay(void);
static int pk_auto;
static Screen player_screen, marks_screen, voice_screen, pick_screen, light_screen;   /* the audiobook-style player, its Bookmarks, the Voice panel */
static void voice_icon_button(int id, double x, double y, double s);
static void pl_light_sync(void);   /* (the light: dimmed while the player plays, with "Dim while listening") */
static void listen_bg_tick(void);  /* (the player's panels: the voice's output read, the timer checked) */
static int player_dirty;                   /* its progress moved (the tick repaints that part) */
static int pl_from_books_next;             /* (reader_enter → player_enter: opened by Books' Listen) */
static void listen_start(void);   /* (Books' Listen and Read Along: the Reader opens speaking) */
static void listen_from_page(void);  /* (the page changed by hand, or a chapter opened: read on from its top) */
static void scrub_preview(double f, int held);   /* (previews: the menu's slider) */
static void free_reading(void) {
	layout_free(rlay), rlay = NULL;
	chapter_free(rchap), rchap = NULL;
}
static void set_page(int p) {   /* and the position (its first paragraph) */
	if (!rlay) return;
	if (p >= layout_pages(rlay)) p = layout_pages(rlay) - 1;
	if (p < 0) p = 0;
	rpage = p;
	int b = layout_page_first_block(rlay, rpage + 1);
	if (b >= 0) rblock = b;
}
/* lay out chapter CH; open it at its end, or at block BLOCK (-1: the start) */
static void open_chapter(int ch, int at_end, int block) {
	if (ch < 0 || ch >= nchapters) return;
	free_reading();
	char p[1400];
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", rdir, ch + 1);
	rchap = chapter_load(p);
	if (!rchap) { snprintf(rmsg, sizeof(rmsg), "Cannot load chapter %d", ch + 1); return; }
	LayoutOpts o;
	layout_opts(&o);
	rlay = layout_chapter(rchap, &o);
	chapter_free(rchap), rchap = NULL;   /* the layout keeps its own copy of the text */
	rchapter = ch;
	lay_gen++;
	set_page(at_end ? layout_pages(rlay) - 1 : block > 0 ? layout_page_of_block(rlay, block) - 1 : 0);
	rmsg[0] = 0;
	if (listening) listen_from_page();   /* (the words are new: the voice starts again at the page) */
}
static void relayout(void) {   /* the settings changed: same paragraph, new page */
	int b = rblock;
	open_chapter(rchapter, 0, b);
	rblock = b;
	save_state();
}
static void set_foot(int tall) {   /* the footer's controls on or off: the page laid out again if its room changed */
	int was = foot_room();
	foot_tall = tall;
	if (foot_room() != was && rlay) relayout();
}
static void turn(int d) {
	if (!rlay) return;
	int p = rpage + d;
	if (p < 0) {
		if (rchapter > 0) { open_chapter(rchapter - 1, 1, -1); save_state(); redraw(RD_FULL); }
		return;
	}
	if (p >= layout_pages(rlay)) {
		if (rchapter + 1 < nchapters) { open_chapter(rchapter + 1, 0, -1); save_state(); redraw(RD_FULL); }
		return;
	}
	set_page(p);
	if (listening) listen_from_page();
	redraw_now(RD_FAST);   /* (the page first, then its place written: the file's write came before the refresh until 2026-11-15) */
	save_state();
}

static void mark_arrive(void);
static void reader_enter(void) {
	if (!rdir[0]) {   /* previews/tests: KAPPS_READER_DIR opens a cache dir directly */
		const char *d = getenv("KAPPS_READER_DIR");
		if (d) {
			snprintf(rdir, sizeof(rdir), "%s", d);
			snprintf(rsha, sizeof(rsha), "%s", getenv("KAPPS_READER_SHA") ? getenv("KAPPS_READER_SHA") : "preview");
		}
	}
	menu = 0;
	if (getenv("KAPPS_READER_TTS")) reader_tts_cmd = getenv("KAPPS_READER_TTS");   /* (tests: a stand-in voice program) */
	load_meta();
	load_toc();
	load_settings();
	st_known = -1;   /* (the Studio's endpoint and key: read again for each book opened) */
	ofl_load();
	if (nchapters < 1) { snprintf(rmsg, sizeof(rmsg), "This book has no readable chapters."); return; }
	rchapter = 0, rpage = 0, rblock = -1;
	load_state();
	int page = rpage, block = rblock;
	open_chapter(rchapter, 0, block);
	/* an older state: its page. Else the page itself while it still begins with that paragraph (the layout it was saved
	 * in): the paragraph's own start can be a page before, where a page that begins mid-paragraph reopened */
	if (block < 0 || (rlay && page < layout_pages(rlay) && layout_page_first_block(rlay, page + 1) == block)) set_page(page);
	if (getenv("KAPPS_READER_CHAPTER")) open_chapter(atoi(getenv("KAPPS_READER_CHAPTER")) - 1, 0, -1);   /* previews */
	if (getenv("KAPPS_READER_PAGE")) set_page(atoi(getenv("KAPPS_READER_PAGE")) - 1);
	if (getenv("KAPPS_READER_MENU")) menu = atoi(getenv("KAPPS_READER_MENU"));
	if (getenv("KAPPS_READER_JUMP") && rlay) scrub_preview(atof(getenv("KAPPS_READER_JUMP")), 0);   /* (previews: a slide to
						there and lifted, so Back shows; or still held: KAPPS_READER_SCRUB) */
	if (getenv("KAPPS_READER_SCRUB") && rlay) scrub_preview(atof(getenv("KAPPS_READER_SCRUB")), 1);
	if (open_mark.on) mark_arrive();
	if (getenv("KAPPS_READER_LISTEN") && rlay) set_foot(1), listening = atoi(getenv("KAPPS_READER_LISTEN"));   /* (previews: the
						footer while listening, 1 playing or 2 paused, no voice) */
	if (getenv("KAPPS_READER_PLAYER") && listening) reader_listen_next = 1, reader_tts_cmd = reader_tts_cmd ? reader_tts_cmd : "true";
	save_state();   /* (in the current format, with the page's paragraphs) */
	lp_view = rpage + 1;   /* (opened where it was left: Listen resumes at its place) */
	if (reader_listen_next == 2 && reader_tts_cmd && rlay) listen_start();   /* (Books' Listen and Read Along: the page) */
	else if (reader_listen_next && reader_tts_cmd && rlay) {   /* (Books' Listen: the player) */
		reader_listen_next = 0, pl_from_books_next = 1;
		push(&player_screen);
	}
	reader_listen_next = 0;
	if (getenv("KAPPS_READER_LIGHT") && top() == &reader_screen) push(&light_screen);   /* (previews) */
	if (getenv("KAPPS_READER_VOICE") && top() == &reader_screen) {   /* (previews: the Voice panel; 2, 3: picking the narrator's,
						the characters' voice. KAPPS_READER_STUDIO=1: as if the Studio's key were there) */
		int v = atoi(getenv("KAPPS_READER_VOICE"));
		reader_tts_cmd = reader_tts_cmd ? reader_tts_cmd : "true";
		push(&voice_screen);
		if (v > 1) pick_who = v == 3, push(&pick_screen);
	}
	const char *au = getenv("KAPPS_READER_AUTO");   /* (tests, with KAPPS_READER_TTS: "listen", "save" or both, as if tapped) */
	if (au && rlay && strstr(au, "listen")) listen_start();
	if (au && rlay && strstr(au, "save")) ofl_start();
	if (au && rlay && strstr(au, "pick")) push(&pick_screen), pk_auto = 1;   /* (the picker opened, and after 2 s one voice
						after another tapped: pk_auto_tick) */
}


/* ---- Listen (reader_tts_cmd: the Kindle Basic 2024's rossini-tts) --------------------------------------------- */
const char *reader_tts_cmd;
static Helper tts_h = HELPER_INIT;   /* the voice program (rossini-tts): helper.c */
static int tts_ready;
static char tts_err[160];
typedef struct { int id, a, b, *off; } Unit;   /* words a..b-1, each one's byte offset in the text sent (-1: not said) */
#define MAXSENT 3
static Unit sent[MAXSENT];
static int nsent, next_word = -1, serial, unit_k;
static int cur_a = -1, cur_b = -1;   /* the sentence being heard: underlined */

/* the layout whose words are cut into pieces: the open chapter's, or (wlay) a chapter being saved for offline */
static Layout *wlay;
static Layout *wl(void) { return wlay ? wlay : rlay; }
static int lw(int i, LayoutWord *w) { return layout_word(wl(), i, w); }
static int said(const LayoutWord *w) { return !w->caption && !w->sup && w->s[0]; }
static void tts_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void tts_send(const char *fmt, ...) {
	if (tts_h.wfd < 0) return;
	char b[6000];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	helper_send(&tts_h, b, (size_t)n);
}
/* Studio speech endpoint and key (voice.env, falling back to llm.env only when it points at ABVStudio) */
static char st_url[300], st_key[200];
static int st_up = -1;      /* cloud status: -1 unknown, 0 unreachable, 1 ok */
static int studio_here(void) {
	if (st_known >= 0) return st_known && reader_tts_cmd;
	st_url[0] = st_key[0] = 0;
	abv_studio_key(st_key, sizeof(st_key));
	if (!secret_get("voice.env", "VOICE_URL", st_url, sizeof(st_url))) snprintf(st_url, sizeof(st_url), "https://api.abvstudio.net/v1/audio/speech");
	st_known = st_key[0] != 0;
	if (getenv("KAPPS_READER_STUDIO")) st_known = atoi(getenv("KAPPS_READER_STUDIO"));
	return st_known && reader_tts_cmd;
}
static int studio_on(void) { return stv.on && studio_here(); }
static void ofl_voice_gone(void);
static void tts_kill(void) {
	ofl_voice_gone();   /* (the book's saver: its queue went with the program) */
	st_up = -1;
	helper_stop(&tts_h);
	tts_ready = 0, out_state = -1;
}
/* the voices (2026-11-04): Joanna, the Basic's own; Salli, the Oasis's, copied to KAPPS_DIR/voices/english/ (her .mpa
 * from its /mnt/us/voice, her json and lex from its firmware; the Basic's engine and language data load her). On the
 * Oasis 3 (2026-11-14) the other way round: Salli is its own, Joanna copied (speak.c's voice_files finds either). The
 * player's or the panel's voice name switches them (reader.conf's 10th field) */
static const char *VOICE_NAME[] = {"Joanna", "Salli"};
static int salli_here(void) {   /* both voices, so a choice */
	char j[700], m[700];
	return voice_files(1, j, sizeof(j), m, sizeof(m)) && voice_files(0, j, sizeof(j), m, sizeof(m));
}
static const char *voice_name(void) { return studio_on() ? st_name(stv.nar) : VOICE_NAME[rs.voice == 1 && salli_here()]; }
static int narrator(void) { return rs.voice == 1 && salli_here(); }   /* 0 Joanna, 1 Salli */
/* the characters' voice (rs.chr: 0 Joanna, 1 Salli), and whether rossini-tts needs it loaded as its voice 1 (not the
 * narrator's). Either can be Deep (rs.ndeep, rs.cdeep): lowered by our resampling so it sounds like a man's, Salli
 * further (her voice is higher: 0.78 left her a woman's, the user 2026-11-04) */
static int chr_base(void) { return rs.chr == 1 && salli_here(); }   /* 0 Joanna, 1 Salli */
static const float DEEP[] = {0.78f, 0.70f};
static int dialog_voice2(void) { return rs.expr && salli_here() && chr_base() != narrator(); }
static void tts_poll(void);
static int tts_spawn(void) {   /* the voice program, with a pipe each way (its stderr: our log's) */
	if (helper_running(&tts_h)) return 1;
	tts_kill();
	char vd[1400] = "";
	if (studio_on()) {   /* (the book's saved audio: KAPPS_HOME/voice/SHA/VOICE/HH/HASH.mp3, rossini-tts's) */
		snprintf(vd, sizeof(vd), "%s/voice", kapps_home);
		mkdir(vd, 0755);
		snprintf(vd, sizeof(vd), "%s/voice/%s", kapps_home, rsha);
	}
	char sv[700], sa[700], jv[700], ja[700];
	voice_files(1, sv, sizeof(sv), sa, sizeof(sa));
	int n = narrator(), k = 0;
	if (!voice_files(0, jv, sizeof(jv), ja, sizeof(ja))) n = 1;   /* (no Joanna here: Salli, whatever was picked) */
	const char *env[16];   /* (the voice program's settings: its environment) */
	env[k++] = "TTS_VOICE", env[k++] = n ? sv : jv, env[k++] = "TTS_ADDON", env[k++] = n ? sa : ja;
	if (dialog_voice2()) env[k++] = "TTS_VOICE2", env[k++] = n ? jv : sv, env[k++] = "TTS_ADDON2", env[k++] = n ? ja : sa;
	if (vd[0]) env[k++] = "TTS_CLOUD_URL", env[k++] = st_url, env[k++] = "TTS_CLOUD_KEY", env[k++] = st_key, env[k++] = "TTS_CLOUD_DIR", env[k++] = vd;
	env[k] = NULL;
	char *const av[] = {(char *)reader_tts_cmd, NULL};
	if (!helper_start(&tts_h, av, env)) return 0;
	helper_watch(&tts_h, tts_poll);
	logm("listen: %s started (pid %d)%s", reader_tts_cmd, (int)tts_h.pid, vd[0] ? ", the Studio's voices" : "");
	return 1;
}

/* where a sentence ends: after a word ending in . ! ? or … (closing quotes and brackets after it don't count), not an
 * abbreviation or an initial, and not when the next word begins in lowercase (e.g., i.e.) */
static int ends_sentence(const char *s, const char *next) {
	size_t n = strlen(s);
	while (n > 0) {   /* closers: " ' ) ] and the curly quotes ” ’ » */
		unsigned char c = (unsigned char)s[n - 1];
		if (c == '"' || c == '\'' || c == ')' || c == ']') { n--; continue; }
		if (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 &&
		    ((unsigned char)s[n - 1] == 0x9D || (unsigned char)s[n - 1] == 0x99)) { n -= 3; continue; }
		if (n >= 2 && (unsigned char)s[n - 2] == 0xC2 && c == 0xBB) { n -= 2; continue; }
		break;
	}
	if (!n) return 0;
	int ell = n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0xA6;
	char c = s[n - 1];
	if (c != '.' && c != '!' && c != '?' && !ell) return 0;
	if (next && *next >= 'a' && *next <= 'z') return 0;
	if (c == '.') {
		static const char *ABBR[] = {"mr", "mrs", "ms", "dr", "st", "jr", "sr", "prof", "mt", "vs", "etc", "no", "vol", "ch",
					     "pp", "fig", "cf", "gen", "col", "capt", "lt", "sgt", "rev", "hon", NULL};
		size_t k = n - 1, b = 0;
		while (b < k && !((s[b] >= 'A' && s[b] <= 'Z') || (s[b] >= 'a' && s[b] <= 'z'))) b++;   /* (an opening quote) */
		if (k - b == 1 && s[b] >= 'A' && s[b] <= 'Z') return 0;   /* an initial: J. */
		char w[8];
		if (k - b < sizeof(w)) {
			for (size_t i = b; i < k; i++) w[i - b] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
			w[k - b] = 0;
			for (int i = 0; ABBR[i]; i++)
				if (!strcmp(w, ABBR[i])) return 0;
		}
	}
	return 1;
}
static int ends_clause(const char *s) {   /* , ; : or a dash at the end: where a long sentence may be cut */
	size_t n = strlen(s);
	if (!n) return 0;
	char c = s[n - 1];
	return c == ',' || c == ';' || c == ':' ||
	       (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0x94);
}
/* ---- Expressive (2026-11-04, the user: "incredible"): each piece read with its own pace, loudness, pitch and pause.
 * The engine's neural voice takes only pace and loudness (pitch_factor and SSML prosody do nothing: NOTES), so pitch is
 * rossini-tts's own resampling (`sayx`). Dialogue is cut from its tags at the quotation marks and read in a spoken tone
 * (expr_of); narration moves a little as a reader's voice does; headings are slower and lower with a long pause;
 * pauses: ~0.1 s at a quote's edge, 0.22 s between
 * sentences, 0.55 s between paragraphs, 0.9 s after a heading, 1.1 s at a scene break (a block without words skipped),
 * 1.2 s at a chapter's end; "!" a touch louder and quicker, "?" a touch louder. Off: the plain `say` as before. */
static int is_open_q(const char *s) {   /* the word starts a quotation: " “ « */
	return s[0] == '"' || ((unsigned char)s[0] == 0xE2 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x9C) ||
	       ((unsigned char)s[0] == 0xC2 && (unsigned char)s[1] == 0xAB);
}
static int is_close_q(const char *s) {   /* the word ends one (punctuation after the mark allowed): " ” » */
	size_t n = strlen(s);
	while (n && strchr(".,;:!?)", s[n - 1])) n--;
	if (!n) return 0;
	if (s[n - 1] == '"') return n > 1 || !is_open_q(s);
	return (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0x9D) ||
	       (n >= 2 && (unsigned char)s[n - 2] == 0xC2 && (unsigned char)s[n - 1] == 0xBB);
}
static int in_quote_at(int a) {   /* inside a quotation at word A (its block read from the start) */
	LayoutWord w;
	if (!lw(a, &w)) return 0;
	int blk = w.blk, i = a, q = 0;
	while (i > 0 && lw(i - 1, &w) && w.blk == blk) i--;
	for (; i < a && lw(i, &w); i++) {
		if (is_open_q(w.s)) q = 1;
		if (is_close_q(w.s)) q = 0;
	}
	return q;
}
typedef struct { float rate, vol, pitch; int pause, voice, speech, head; } Expr;   /* voice: 0 the narrator's, 1 the second
										    * loaded; speech: inside quotation marks; head: a heading */
/* the piece's settings. The voice is steady: no movement of its own from sentence to sentence (the user, 2026-11-04,
 * after hearing them: "adding variations to the same voice in a long passage just sounds weird"; a ±1.5% pitch / ±2%
 * pace jitter, paragraphs beginning higher and winding down, and lower asides were dropped). Speech (inside quotation
 * marks) is told apart from the narration (the Voice panel's Characters): in the characters' voice (Joanna | Salli,
 * Deep or not), or, when that is the narrator's own, in its spoken tone (~6% deeper, a touch slower: the same for
 * everyone, as who speaks can't be known reliably). Only speech lifts for "!" and "?". Deep: our resampling, DEEP[] */
static void expr_of(int a, int b, Expr *e) {
	LayoutWord w, first, last, nx;
	int nw = layout_nwords(wl()), fi = -1, li = -1;
	for (int i = a; i < b && lw(i, &w); i++) if (said(&w)) { if (fi < 0) fi = i; li = i; }
	*e = (Expr){1, 1, 1, 220, 0, 0, 0};
	if (fi < 0 || !lw(fi, &first) || !lw(li, &last)) return;
	int head = first.kind >= BK_H1 && first.kind <= BK_H6, q = in_quote_at(fi) || is_open_q(first.s);
	int chap_end = b >= nw || !lw(b, &nx), blk_end = chap_end || nx.blk != first.blk;
	int skipped = !chap_end && nx.blk > first.blk + 1, sent_end = ends_sentence(last.s, blk_end ? NULL : nx.s);
	const char *t = last.s + strlen(last.s);
	int excl = 0, ques = 0;
	for (const char *c = last.s; c < t; c++) excl |= *c == '!', ques |= *c == '?';
	float np = rs.ndeep ? DEEP[narrator()] : 1, nr = rs.ndeep ? 0.97f : 1;   /* (the narrator's pitch and pace) */
	e->pitch = np, e->rate = nr;
	e->head = head, e->speech = q && !head;
	if (head) e->rate = 0.88f * nr;
	else if (q) {
		int c = chr_base();
		e->voice = dialog_voice2();
		if (c == narrator() && rs.cdeep == rs.ndeep) e->pitch = 0.94f * np, e->rate = 0.98f * nr;   /* its spoken tone */
		else e->pitch = rs.cdeep ? DEEP[c] : 1, e->rate = rs.cdeep ? 0.97f : 1;                    /* another voice */
		if (excl) e->vol = 1.15f, e->rate *= 1.03f, e->pitch *= 1.04f;
		else if (ques) e->vol = 1.05f, e->pitch *= 1.02f;
	}
	e->pause = chap_end ? 1200 : skipped ? 1100 : head ? 900 : blk_end ? 550 : sent_end ? 220 : 90;
}

/* the next sentence from word A: its end (exclusive), the text in OUT, each word's offset in OFF (b - a of them).
 * Expressive: a quotation's edges end a piece too (the dialogue apart from its "she said": its own tone or voice) */
static int unit_build(int a, char *out, size_t on, int **off) {
	int nw = layout_nwords(wl()), b = a, said_n = 0;
	LayoutWord w, wn;
	if (!lw(a, &w)) return a;
	int blk = w.blk;
	for (; b < nw && lw(b, &w) && w.blk == blk; b++) {
		int has_next = lw(b + 1, &wn) && wn.blk == blk;
		if (rs.expr && b > a && said_n && is_open_q(w.s)) break;   /* (a quotation starts) */
		if (said(&w)) said_n++;
		if (rs.expr && said(&w) && is_close_q(w.s) && has_next) { b++; break; }   /* (and ends) */
		if (said(&w) && ends_sentence(w.s, has_next ? wn.s : NULL)) { b++; break; }
		if (said_n >= 45 && ends_clause(w.s)) { b++; break; }   /* (a long one in parts: the voice starts sooner) */
		if (said_n >= 80) { b++; break; }
	}
	*off = malloc(sizeof(int) * (size_t)(b - a + 1));
	size_t k = 0;
	out[0] = 0;
	for (int i = a; i < b; i++) {
		(*off)[i - a] = -1;
		if (!lw(i, &w) || !said(&w)) continue;
		size_t len = strlen(w.s);
		if (k + len + 3 >= on) break;
		if (k && w.gap) out[k++] = ' ';
		(*off)[i - a] = (int)k;
		for (size_t j = 0; j < len; j++) out[k++] = w.s[j] == '\n' || w.s[j] == '\t' ? ' ' : w.s[j];
	}
	/* a heading or a list item without its own full stop: one, so the voice pauses after it */
	if (k && !strchr(".!?:;", out[k - 1]) && (b >= nw || !lw(b, &wn) || wn.blk != blk)) out[k++] = '.';
	out[k] = 0;
	return b;
}
static void unit_drop(int i) {
	free(sent[i].off);
	memmove(&sent[i], &sent[i + 1], sizeof(Unit) * (size_t)(nsent - i - 1));
	nsent--;
}
/* a piece in the Studio's voices: the characters' inside quotation marks (Expressive), else the narrator's; headings a
 * little slower. The rest of the Expr is the Kindle's own voice's, should the Studio not answer */
static const char *studio_voice(const Expr *e) { return rs.expr && e->speech ? stv.chr : stv.nar; }
static void studio_expr(int a, int b, Expr *e) {
	expr_of(a, b, e);
	if (!rs.expr) e->voice = 0, e->rate = e->vol = e->pitch = 1;   /* (as the engine reads; the pauses stay) */
}
/* the read-ahead (the Studio's voices): the FA_PIECES pieces after those with the voice are asked for ahead of it
 * (rossini-tts's `fetch`: saved, not played), so a gap in the Wi-Fi or a slow answer is not heard, and the radio works
 * in bursts. fa_word: the first word not asked for yet; fa_n: pieces asked for and not yet with the voice */
#define FA_PIECES 24
static int fa_word = -1, fa_n;
static void fetch_ahead(void) {
	if (!studio_on() || next_word < 0) return;
	int nw = layout_nwords(rlay);
	if (fa_word < next_word) fa_word = next_word, fa_n = 0;
	static char text[5000];
	while (fa_n < FA_PIECES && fa_word < nw) {
		int *off, b = unit_build(fa_word, text, sizeof(text), &off);
		free(off);
		if (b <= fa_word) break;
		if (text[0]) {
			Expr e;
			studio_expr(fa_word, b, &e);
			tts_send("fetch %s %s", studio_voice(&e), text);
		}
		fa_word = b, fa_n++;
	}
}
static void listen_fill(void) {   /* keep MAXSENT sentences with the voice */
	if (!tts_ready || listening == 0 || !rlay) return;
	static char text[5000];
	while (nsent < MAXSENT && next_word >= 0 && next_word < layout_nwords(rlay)) {
		Unit *u = &sent[nsent];
		u->a = next_word;
		u->b = unit_build(next_word, text, sizeof(text), &u->off);
		if (u->b <= u->a) { free(u->off); next_word = -1; break; }
		next_word = u->b < layout_nwords(rlay) ? u->b : -1;
		int any = 0;
		for (int i = 0; i < u->b - u->a; i++) any |= u->off[i] >= 0;
		if (!any) { free(u->off); continue; }   /* (nothing to say: a note mark alone) */
		u->id = serial * 10000 + (unit_k++ % 10000);
		nsent++;
		if (fa_n > 0 && u->a < fa_word) fa_n--;   /* (one of the read-ahead's is with the voice now) */
		Expr e;
		if (studio_on()) {
			studio_expr(u->a, u->b, &e);
			tts_send("sayc %d %d %.3f %.2f %.3f %d %s %.2f %s", u->id, e.voice, e.rate, e.vol, e.pitch, e.pause, studio_voice(&e),
				 rs.expr && e.head ? 0.88 : 1.0, text);
		} else if (rs.expr) {
			expr_of(u->a, u->b, &e);
			tts_send("sayx %d %d %.3f %.2f %.3f %d %s", u->id, e.voice, e.rate, e.vol, e.pitch, e.pause, text);
		} else tts_send("say %d %s", u->id, text);
	}
	fetch_ahead();
}
static int page_first_word(int page) {   /* the first word said on PAGE (1-based), else the next after it */
	LayoutWord w;
	for (int i = 0; lw(i, &w); i++)
		if (w.page >= page && said(&w)) return i;
	return -1;
}
static void lp_set(int word) {   /* Listen's place := the sentence beginning at WORD */
	LayoutWord w, x;
	if (word < 0 || !lw(word, &w)) return;
	int i = word, k = 0;
	while (i > 0 && lw(i - 1, &x) && x.blk == w.blk) i--, k++;
	lp_ch = rchapter, lp_blk = w.blk, lp_wi = k;
}
static int lp_word(void) {   /* Listen's place in this layout (-1: none, or another chapter) */
	if (lp_ch != rchapter || lp_blk < 0 || lp_wi < 0) return -1;
	LayoutWord w;
	int k = 0;
	for (int i = 0; lw(i, &w); i++) {
		if (w.blk > lp_blk) break;
		if (w.blk == lp_blk && k++ == lp_wi) return i;
	}
	return -1;
}
static void listen_restart(int word) {   /* forget what the voice has and read from WORD */
	tts_send("stop");
	if (studio_on()) tts_send("fetchstop");
	fa_word = -1, fa_n = 0;
	while (nsent) unit_drop(0);
	serial++, unit_k = 0, next_word = word, cur_a = cur_b = -1;
	if (listening == 2) tts_send("pause");   /* (paused stays paused: a page turned, a skip, the speed or voice changed
						 * read on from there only when Play is tapped; the user, 2026-11-07. `stop` unpaused rossini-tts) */
	pl_light_sync();
	listen_fill();
}
static void listen_from_page(void) { listen_restart(page_first_word(rpage + 1)); }
static void listen_start(void) {
	if (!reader_tts_cmd || !rlay) return;
	audio_claim("reader", AUDIO_READER);
	set_foot(1);   /* (before listening: the same paragraph on a page with room for the footer's controls) */
	tts_err[0] = 0;
	if (!tts_spawn()) { snprintf(tts_err, sizeof(tts_err), "The voice didn't start"); return; }
	listening = 1;
	player_now_playing("reader", rsha, rtitle, reader_author, reader_cover);   /* (the last played: the control center, the headphones) */
	ofl_listen();   /* (the voice program is Listen's now: it stays when a saving ends) */
	reader_screen.tick_ms = 100;
	pl_light_sync();
	/* where it stopped, if that's on this page (Stop, then Start: on from there, the user 2026-11-04); a page turned
	 * since (either way): from this page's top */
	int w = lp_word();
	LayoutWord x;
	/* (or a sentence begun a page back, as the voice left it; not just any place: after pages turned silently, or
	 * Contents, the book reopened at page 7 and the voice went back to its old place at 205: logs 2026-11-08 11:35) */
	int here = w >= 0 && lw(w, &x) && (x.page == rpage + 1 || (lp_view == rpage + 1 && x.page == rpage));
	if (here) listen_restart(w);
	else listen_from_page();
	logm("listen: from chapter %d page %d (%s) at %.2fx", rchapter + 1, rpage + 1, here ? "where it stopped" : "its top",
	     PLAYER_RATES[rs.rate]);
	if (out_state == 0) {   /* (no headphones, known already: ready and paused, the card says why) */
		tts_send("pause");
		listening = 2, out_want = 1;
		pl_light_sync();
		out_card(0);
	}
}
static void listen_stop(void) {
	if (!listening) return;
	tts_send("stop");
	if (studio_on()) tts_send("fetchstop");
	fa_word = -1, fa_n = 0;
	while (nsent) unit_drop(0);
	listening = 0, cur_a = cur_b = -1, next_word = -1, out_want = 0;
	reader_screen.tick_ms = 0;
	lp_view = rpage + 1;
	pl_light_sync();
	logm("listen: stopped");
}
/* (rossini.h, 2026-11-28) a call or a recording is about to use the headset: Listen stops (its place kept: Listen
 * goes on from it) and the voice program ends, so its audio stream goes (an open stream keeps A2DP started, and a
 * headset sends nothing on SCO then) */
void reader_release(void) {
	if (!helper_running(&tts_h)) return;
	logm("listen: let go of the audio (a call or a recording)");
	if (listening) listen_stop();
	tts_kill();
}
static void listen_pause(int on) {
	if (!listening || (listening == 2) == on) return;
	if (!on && out_state == 0) { out_want = 1; out_card(0); return; }   /* (nothing to hear it with: the card) */
	if (!on) audio_claim("reader", AUDIO_READER);
	tts_send(on ? "pause" : "resume");
	listening = on ? 2 : 1;
	pl_light_sync();
}
static void listen_rate(int d) {   /* a step slower or faster; re-read from the word being heard */
	int r = rs.rate + d;
	if (r < 0 || r >= PLAYER_NRATES) return;
	rs.rate = r;
	save_settings();
	tts_send("rate %.2f", PLAYER_RATES[rs.rate]);
	if (listening) listen_restart(cur_a >= 0 ? cur_a : page_first_word(rpage + 1));
}

static void voice_changed(void) {   /* the voices changed (narrator, dialogue): a new voice program, from the sentence heard */
	save_settings();
	logm("listen: expressive %d, narrator %s%s, characters %s%s", rs.expr, voice_name(), rs.ndeep ? " deep" : "",
	     VOICE_NAME[chr_base()], rs.cdeep ? " deep" : "");
	int was = listening, w = cur_a >= 0 ? cur_a : page_first_word(rpage + 1);
	if (listening) listen_stop();
	tts_kill();
	ofl_load();   /* (the saved chapters are per choice of voices) */
	if (was) {
		lp_set(w), lp_view = rpage + 1;
		listen_start();
	}
}

/* ---- a book saved for offline (2026-11-09; the user: "the option to pre-render a whole book and play it back offline")
 * The Voice panel's Save this book: every chapter, from the one being read and round, is laid out (its own layout: the
 * open chapter's changes under the reader's hands), cut into the very pieces Listen would say (unit_build: a piece's
 * saved audio is found by its voice and its text) and handed to rossini-tts's `save` queue, 120 pieces at a time; its
 * `saved DONE REFUSED LEFT` lines say how far it is. A chapter whose pieces are all in is marked in books/SHA.voice, a
 * line per choice of voices: "NARRATOR CHARACTERS EXPRESSIVE WANT 0110…" (a character per chapter). WANT: asked for
 * and not finished, so it goes on by itself whenever the voice runs for this book (Listen); alone it runs while the
 * book stays open, the Kindle kept awake, and the voice program ends with it. The audio is KAPPS_HOME/voice/SHA/
 * (all voices; ~16 kB a second of speech); Delete removes it all */
static struct {
	int on, want;         /* running; asked for and not finished (kept in the .voice file) */
	char *done;           /* a character per chapter: '1' = its pieces are all saved in these voices */
	int ch;               /* the chapter being fed to the voice program (-1: none yet) */
	Layout *lay;          /* its layout */
	int word, nw, pieces; /* fed up to this word; its words; its pieces */
	int fed, base;        /* `save` lines sent since the last savestop; how many when this chapter began */
	int count, left;      /* the voice's `saved`: done + refused; its queue (ours + what we sent since) */
	char note[64];        /* why it waits, or how it ended */
	long kb;              /* the saved audio's size (du, when the panel opens; -1: not known) */
	int synced;           /* the voice has answered our last savestop (`saved 0 0 0`): its `saved` lines are this queue's */
	int own;              /* the voice program was started for saving alone (no Listen since): it ends with the saving */
	int kill_due;         /* finished or stopped while not listening: the voice program ends at the next tick */
} ofl = {.ch = -1, .kb = -1};
static void ofl_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.voice", kapps_home, rsha); }
static void ofl_key(char *k, size_t n) { snprintf(k, n, "%s %s %d ", stv.nar, stv.chr, rs.expr); }
static char *ofl_file(size_t *cap) {   /* the .voice file (malloc'd, "" if none): a few lines of nchapters + ~60 */
	*cap = 8 * ((size_t)nchapters + 200) + 1;
	char p[1400], *b = malloc(*cap);
	ofl_path(p, sizeof(p));
	if (b && read_file(p, b, *cap) <= 0) b[0] = 0;
	return b;
}
static void ofl_load(void) {   /* this book's line for the voices chosen */
	free(ofl.done);
	ofl.done = malloc((size_t)nchapters + 1);
	ofl.want = 0;
	if (!ofl.done) return;
	memset(ofl.done, '0', (size_t)nchapters);
	ofl.done[nchapters] = 0;
	char key[160];
	size_t cap, kl;
	ofl_key(key, sizeof(key));
	kl = strlen(key);
	char *b = ofl_file(&cap);
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		if (!strncmp(l, key, kl)) {
			ofl.want = l[kl] == '1';
			const char *m = l[kl] && l[kl + 1] == ' ' ? l + kl + 2 : "";
			for (int i = 0; i < nchapters && (m[i] == '0' || m[i] == '1'); i++) ofl.done[i] = m[i];
		}
		l = e ? e + 1 : NULL;
	}
	free(b);
}
static void ofl_store(void) {   /* our line rewritten, the other voices' kept (the newest 6) */
	if (!ofl.done || !rsha[0]) return;
	books_dir();
	char key[160], p[1400];
	size_t cap, kl, k = 0;
	ofl_key(key, sizeof(key));
	kl = strlen(key);
	char *b = ofl_file(&cap), *o = malloc(cap + (size_t)nchapters + 200);
	if (!b || !o) { free(b), free(o); return; }
	int lines = 0;
	for (char *l = b; *l; l++) lines += *l == '\n';
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		size_t n = e ? (size_t)(e - l) + 1 : strlen(l);
		if (strncmp(l, key, kl) && lines-- <= 6 && e) memcpy(o + k, l, n), k += n;
		l = e ? e + 1 : NULL;
	}
	k += (size_t)sprintf(o + k, "%s%d %s\n", key, ofl.want, ofl.done);
	o[k] = 0;
	ofl_path(p, sizeof(p));
	write_file(p, o);
	free(b), free(o);
}
static int ofl_all(void) {   /* every chapter with text is saved */
	if (!ofl.done || !csize) return 0;
	for (int i = 0; i < nchapters; i++)
		if (csize[i] > 0 && ofl.done[i] != '1') return 0;
	return nchapters > 0;
}
static double ofl_frac(void) {   /* how much of the book is saved, by the chapters' sizes */
	if (!ofl.done || !csize || !ctotal) return 0;
	double d = 0;
	for (int i = 0; i < nchapters; i++)
		if (ofl.done[i] == '1') d += csize[i];
	if (ofl.on && ofl.lay && ofl.pieces > 0 && ofl.done[ofl.ch] != '1') {
		double g = (double)(ofl.count - ofl.base) / ofl.pieces;
		d += csize[ofl.ch] * (g < 0 ? 0 : g > 1 ? 1 : g);
	}
	return d / ctotal;
}
static void ofl_unfeed(void) {   /* nothing is with the voice program (any more): the chapter is fed again from its start */
	layout_free(ofl.lay), ofl.lay = NULL;
	ofl.synced = 0;
	ofl.word = ofl.nw = ofl.pieces = ofl.fed = ofl.base = ofl.count = ofl.left = 0;
}
static void ofl_voice_gone(void) {   /* (tts_kill) it goes on, if still wanted, when the voice next says `ready` */
	ofl_unfeed();
	ofl.on = ofl.own = 0;
}
static void ofl_listen(void) { ofl.own = 0; }
static void ofl_savestop(void) {   /* the voice's save queue emptied; its counts are ours again from its answer on */
	ofl_unfeed();
	tts_send("savestop");
}
static void ofl_step(void) {   /* what's next: a chapter finished, the next laid out, more pieces fed */
	if (!ofl.on || !tts_ready || !ofl.done) return;
	static char text[5000];
	for (;;) {
		if (ofl.lay && ofl.word >= ofl.nw && ofl.count >= ofl.fed) {   /* all of the chapter's pieces are in */
			ofl.done[ofl.ch] = '1';
			logm("listen: offline: chapter %d of %d saved (%d pieces)", ofl.ch + 1, nchapters, ofl.pieces);
			layout_free(ofl.lay), ofl.lay = NULL;
			ofl_store();
		}
		if (ofl.lay) break;
		int ch = -1;
		for (int k = 0; k < nchapters && ch < 0; k++) {   /* from the chapter being read (then the one last fed), round */
			int c = ((ofl.ch >= 0 ? ofl.ch : rchapter) + k) % nchapters;
			if (csize[c] > 0 && ofl.done[c] != '1') ch = c;
		}
		if (ch < 0) {   /* the book is saved */
			ofl.on = ofl.want = 0, ofl.kill_due = 1, ofl.kb = -1;
			snprintf(ofl.note, sizeof(ofl.note), "Saved");
			ofl_savestop();
			ofl_store();
			logm("listen: offline: the book is saved (%s, %s)", stv.nar, stv.chr);
			return;
		}
		char p[1400];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rdir, ch + 1);
		Chapter *c = chapter_load(p);
		LayoutOpts o;
		layout_opts(&o);
		ofl.ch = ch, ofl.lay = c ? layout_chapter(c, &o) : NULL;
		chapter_free(c);
		if (!ofl.lay) { ofl.done[ch] = '1'; continue; }   /* (unreadable: nothing of it to save) */
		ofl.word = ofl.pieces = 0, ofl.nw = layout_nwords(ofl.lay), ofl.base = ofl.fed;
		wlay = ofl.lay;
		for (int a = 0; a < ofl.nw;) {
			int *off, b = unit_build(a, text, sizeof(text), &off);
			free(off);
			if (b <= a) break;
			ofl.pieces += text[0] != 0, a = b;
		}
		wlay = NULL;
	}
	if (ofl.left > 40) return;   /* (enough with the voice program for now) */
	int n = 0;
	wlay = ofl.lay;
	while (n < 120 && ofl.word < ofl.nw) {
		int *off, b = unit_build(ofl.word, text, sizeof(text), &off);
		free(off);
		if (b <= ofl.word) { ofl.word = ofl.nw; break; }
		if (text[0]) {
			Expr e;
			studio_expr(ofl.word, b, &e);
			tts_send("save %s %s", studio_voice(&e), text);
			n++;
		}
		ofl.word = b;
	}
	wlay = NULL;
	ofl.fed += n, ofl.left += n;
}
static void ofl_start(void) {   /* Save this book */
	if (!studio_on() || !ofl.done || ofl.on) return;
	int own = tts_h.rfd < 0 || ofl.own;
	if (!tts_spawn()) { snprintf(ofl.note, sizeof(ofl.note), "The voice didn't start"); return; }
	ofl.on = ofl.want = 1, ofl.own = own, ofl.note[0] = 0, ofl.kill_due = 0;
	ofl_store();
	reader_screen.tick_ms = 100;   /* (the voice's lines are read on the tick, listening or not) */
	ofl_savestop();
	logm("listen: offline: saving the book (%s, %s; %.0f%% so far)", stv.nar, stv.chr, ofl_frac() * 100);
	ofl_step();
}
static void ofl_stop(int forget) {   /* paused by the user (FORGET: no longer wanted), or the voices changed */
	if (ofl.on) logm("listen: offline: stopped at %.0f%%", ofl_frac() * 100), ofl_savestop();
	ofl_unfeed();
	ofl.on = 0, ofl.kill_due = 1;
	if (forget && ofl.want) ofl.want = 0, ofl_store();
}
static void ofl_delete(void) {   /* the book's saved audio, every voice's */
	ofl_stop(1);
	char c[1500];
	snprintf(c, sizeof(c), "rm -rf '%s/voice/%s'", kapps_home, rsha);
	run_bg(c);
	ofl_path(c, sizeof(c));
	unlink(c);
	if (ofl.done) memset(ofl.done, '0', (size_t)nchapters);
	ofl.kb = 0, ofl.note[0] = 0;
	logm("listen: offline: the book's saved audio deleted");
}
static void ofl_close(void) {   /* the book is closed */
	ofl_unfeed();
	free(ofl.done), ofl.done = NULL;
	ofl.on = ofl.want = ofl.own = ofl.kill_due = 0, ofl.ch = -1, ofl.kb = -1, ofl.note[0] = 0;
}
static void ofl_tick(void) {   /* (the page's and the panels' ticks, after the voice's lines) */
	if (ofl.kill_due) {
		ofl.kill_due = 0;
		if (ofl.own && !listening && !ofl.on && tts_h.rfd >= 0) tts_kill(), logm("listen: offline: the voice program ended");
	}
	if (!ofl.on) return;
	keep_awake();   /* (it may run for half an hour untouched) */
	ofl_step();
}
static void stv_changed(void) {   /* another of the Studio's voices: read on in it from the sentence heard */
	save_stv();
	ofl_stop(0);   /* (a book is saved in the voices it was asked in) */
	ofl_load();
	logm("listen: the Studio's voices: narrator %s, characters %s", stv.nar, stv.chr);
	if (listening) listen_restart(cur_a >= 0 ? cur_a : page_first_word(rpage + 1));
}

/* the underline: under each word of the sentence on this page, joined across the spaces on a line */
static void unit_box(int a, int b, double *x0, double *y0, double *x1, double *y1) {   /* its extent on this page */
	LayoutWord w;
	*x0 = *y0 = 1e9, *x1 = *y1 = -1e9;
	for (int i = a; i < b && lw(i, &w); i++) {
		if (w.page != rpage + 1) continue;
		double tw = text_w(w.font, w.pt, w.s), lh = line_h(w.font, w.pt) * 1.25;
		if (w.x < *x0) *x0 = w.x;
		if (w.x + tw > *x1) *x1 = w.x + tw;
		if (w.y < *y0) *y0 = w.y;
		if (w.y + lh > *y1) *y1 = w.y + lh;
	}
}
static void draw_underline(void) {
	if (cur_a < 0) return;
	LayoutWord w, n;
	for (int i = cur_a; i < cur_b && lw(i, &w); i++) {
		if (w.page != rpage + 1 || !said(&w)) continue;
		double em = w.pt * DDPI / 72.0, y = w.y + ascent(w.font, w.pt) + em * 0.16, x1 = w.x + text_w(w.font, w.pt, w.s);
		if (i + 1 < cur_b && lw(i + 1, &n) && n.page == w.page && fabs(n.y - w.y) < 1 && n.x > x1) x1 = n.x;   /* (the space) */
		hline(w.x, x1, y, 2.5, BLACK);
	}
}
static void listen_show(int old_a, int old_b) {   /* the underline moved: refresh its lines (old and new) only */
	if (top() != &reader_screen || redraw_pending()) return;
	double x0, y0, x1, y1, a0, b0, a1, b1;
	unit_box(cur_a, cur_b, &x0, &y0, &x1, &y1);
	unit_box(old_a, old_b, &a0, &b0, &a1, &b1);
	if (a0 < x0) x0 = a0;
	if (b0 < y0) y0 = b0;
	if (a1 > x1) x1 = a1;
	if (b1 > y1) y1 = b1;
	if (x1 < x0) return;   /* (neither is on this page) */
	ui_draw_now();
	update(drect(0, y0 - 4, DW, y1 - y0 + 8), WF_GL16, 0);
}
static int unit_of(int id) {
	for (int i = 0; i < nsent; i++)
		if (sent[i].id == id) return i;
	return -1;
}
static void show_page_of(int word) {   /* the voice reached a word on another page: that page */
	LayoutWord w;
	if (!lw(word, &w) || w.page == rpage + 1) return;
	set_page(w.page - 1);
	save_state();
	if (top() == &reader_screen) redraw(RD_FAST);   /* (behind the player: the page just follows, for Read) */
	else player_dirty = 1;
}
static void listen_button(int code);   /* (after the player: a headphone button) */
/* `out 0` / `out 1 NAME`: the headphones gone or connected (at the voice's start, then on every change). Gone while
 * playing: paused, and the card. Connected: the card goes, and it plays if that was asked for (out_want) */
static void out_line(int on, const char *name) {
	int was = out_state;
	out_state = on;
	logm("listen: headphones %s%s%s", on ? "connected" : "not connected", on && *name ? ": " : "", on ? name : "");
	if (!on) {
		if (listening != 1) return;   /* (paused or stopped: the card when Play is tapped) */
		listen_pause(1);
		out_want = was != 1;   /* (none at Play: it plays when they come; gone mid-book: it waits to be told) */
		if (top() == &reader_screen || top() == &player_screen) redraw(RD_FAST);   /* (paused: drawn under the card) */
		out_card(was == 1);
		return;
	}
	int want = out_want;
	out_want = 0, out_asked = 0, out_card_due = 0;
	if (top() == &audio_screen) pop();
	if (want) {
		if (listening == 2) listen_pause(0);
		else if (!listening) listen_start();
	}
	if (top() == &reader_screen || top() == &player_screen) redraw(RD_FAST);
}
static void tts_line(char *l) {
	int id = -1;
	if (sscanf(l, "button %d", &id) == 1 && !strncmp(l, "button", 6)) { listen_button(id); return; }
	if (!strncmp(l, "out ", 4)) { out_line(l[4] == '1', l[5] == ' ' ? l + 6 : ""); return; }
	unsigned st = 0, en = 0;
	if (!strncmp(l, "ready", 5)) {
		tts_ready = 1;
		logm("listen: the voice is ready (%s)", l + 5);
		tts_send("rate %.2f", PLAYER_RATES[rs.rate]);
		tts_send("gain %.4f", vol_gain());
		listen_fill();
		if (ofl.want && !ofl.on && studio_on() && !ofl_all()) ofl.on = 1, logm("listen: offline: saving goes on (%.0f%%)", ofl_frac() * 100);
		if (ofl.on) ofl_savestop();   /* (a new voice program: its counts start with its answer) */
		ofl_step();
		pk_ready();
		return;
	}
	if (!strncmp(l, "nosay ", 6)) { pk_nosay(); return; }
	if (!strncmp(l, "cloud ", 6)) {   /* the Studio answers, or doesn't (the Kindle's own voice reads meanwhile) */
		st_up = l[6] == '1';
		logm("listen: the Studio %s%s", st_up ? "answers" : "doesn't answer: ", st_up ? "" : l + 8);
		if (top() == &voice_screen) redraw(RD_FAST);
		return;
	}
	if (!strncmp(l, "saved ", 6)) {
		int d = 0, bad = 0, left = 0;
		if (sscanf(l + 6, "%d %d %d", &d, &bad, &left) != 3) return;
		if (!ofl.synced) {   /* (lines from before our last savestop: another queue's counts) */
			if (d + bad + left == 0) ofl.synced = 1;
			return;
		}
		ofl.count = d + bad, ofl.left = left, ofl.note[0] = 0;
		ofl_step();
		return;
	}
	if (!strncmp(l, "savewait ", 9)) { snprintf(ofl.note, sizeof(ofl.note), "waiting for the Studio"); return; }
	if (!strncmp(l, "savefail ", 9)) {
		logm("listen: offline: %s", l + 9);
		ofl_stop(1);
		snprintf(ofl.note, sizeof(ofl.note), "%s", l + 9);
		return;
	}
	if (!strncmp(l, "err ", 4)) {
		logm("listen: voice error: %s", l + 4);
		if (!tts_ready) snprintf(tts_err, sizeof(tts_err), "The voice didn't start"), listening = 0, redraw(RD_FAST);
		return;
	}
	if (sscanf(l, "start %d", &id) == 1 && !strncmp(l, "start", 5)) {
		int u = unit_of(id);
		if (u < 0) return;
		while (u > 0) unit_drop(0), u--;   /* (the ones before it are over) */
		int oa = cur_a, ob = cur_b;
		cur_a = sent[0].a, cur_b = sent[0].b;
		lp_set(cur_a);  /* (listening holds the Kindle awake: awake.c reads reader_listen_state; no keep_awake) */
		  /* (the place Start comes back to; saved with the page below or here) */
		player_dirty = 1;
		save_state();
		LayoutWord w;
		int first = cur_a;   /* (its first word said: a sentence may begin with a note's mark) */
		for (int i = cur_a; i < cur_b && lw(i, &w); i++) if (said(&w)) { first = i; break; }
		if (lw(first, &w) && w.page != rpage + 1) show_page_of(first);
		else listen_show(oa, ob);
		return;
	}
	if (sscanf(l, "word %d %u %u", &id, &st, &en) == 3) {
		int u = unit_of(id);
		if (u < 0) return;
		int word = -1;
		for (int i = 0; i < sent[u].b - sent[u].a; i++)
			if (sent[u].off[i] >= 0 && (unsigned)sent[u].off[i] <= st) word = sent[u].a + i;
		if (word >= 0) show_page_of(word);
		return;
	}
	if (sscanf(l, "end %d", &id) == 1) {
		int u = unit_of(id);
		if (u < 0) return;
		while (u >= 0) unit_drop(0), u--;
		if (!nsent && next_word < 0) {   /* the chapter has been read: the next one, or the end of the book */
			int oa = cur_a, ob = cur_b;
			cur_a = cur_b = -1;
			if (rchapter + 1 < nchapters) {
				open_chapter(rchapter + 1, 0, -1);   /* (open_chapter starts the voice on its first page) */
				save_state();
				redraw(RD_FULL);
			} else {
				logm("listen: the end of the book");
				listen_stop();
				player_last_clear("reader", rsha);   /* (stops there: no last played) */
				listen_show(oa, ob);
				redraw(RD_FAST);
			}
			return;
		}
		listen_fill();
	}
}
static void tts_poll(void) {   /* the voice's lines (the loop's watch as they come; the tick, every 100 ms while listening) */
	if (helper_poll(&tts_h, tts_line) < 0) {   /* it died */
		logm("listen: the voice program ended");
		tts_kill();
		if (listening) listening = 0, cur_a = cur_b = -1, snprintf(tts_err, sizeof(tts_err), "The voice stopped"), pl_light_sync(), redraw(RD_FAST);
	}
}
static void out_card_check(void) {   /* (the page's or the player's tick: a card held back while a panel was open) */
	if (!out_card_due || (top() != &reader_screen && top() != &player_screen)) return;
	out_card_due = 0;
	if (out_state == 0 && listening == 2) out_card(out_lost);
}
static void scrub_rest(void);
/* how often the page and the player tick while the voice runs. Its lines come by themselves (helper_watch → tts_poll),
 * so once a second (0) does; 100 ms only while a finger scrubs (to see it come to rest), a book is being saved
 * (ofl_step feeds on the tick) or text for the voice waits in our buffer (helper_poll sends it on). (100 on the page
 * and 200 on the player for a whole listening session, until 2026-11-15) */
static int listen_tick_ms(void) { return scrubbing || ofl.on || tts_h.nout > 0 ? 100 : 0; }
static void reader_tick(void) {
	tts_poll();
	ofl_tick();
	out_card_check();
	if (top() == &reader_screen && play_stale()) logm("listen: the button showed %d, now %d", play_drawn, listening), redraw(RD_FAST);
	scrub_rest();
	reader_screen.tick_ms = listen_tick_ms();
}
/* the volume, the speed and the Voice button: the bottom row of the player and of the Reader's listening panel, drawn
 * by the same code. Both are one pill each, − in the middle + (the user, 2026-11-04: the speed "a denser and more
 * unified control"; 2026-11-07: the volume "a more streamlined all-in-one UI element like the - 1.2x +"): the volume's
 * middle is ten rising bars, filled up to the level. On the page's footer (PLAY) a wide pause|resume button takes the
 * rest of the row (2026-11-07: "a larger touch target"); elsewhere the Voice button is at the right and the volume
 * takes the rest */
#define VOL_PW 236.0  /* the volume's width beside a pause|resume button */
/* the volume (reader.conf's 14th field, 0–100, steps of 10, or a tap on a bar): our own gain in rossini-tts, the
 * square of the level (50 = −12 dB). audiomgrd's speakerVolume can't do it: with the headphones its 80 never moves (sets
 * of 1–8, Amazon's VolumeControlServiceImpl, or of 0–100 are accepted and ignored, 2026-11-04); the headphones' own
 * volume stays theirs */
static void vol_set(int v) {
	rs.vol = v < 0 ? 0 : v > 100 ? 100 : v;
	save_settings();
	tts_send("gain %.4f", vol_gain());
	logm("listen: volume %d", rs.vol);
}
/* the row's hotspots; RX its right edge (0: the margin), PLAY: a pause|resume button in the Voice button's place */
typedef struct { int down, up, slower, faster, voice; double rx; int play; } RowHots;
static double row_rx(const RowHots *h) { return h->rx > 0 ? h->rx : DW - MARGIN; }
static double speed_x(const RowHots *h) { return h->play ? PLAYER_VOL_X + VOL_PW + PLAYER_ROW_GAP : row_rx(h) - 72 - PLAYER_ROW_GAP - PLAYER_SPEED_W; }
static double vol_w(const RowHots *h) { return speed_x(h) - PLAYER_ROW_GAP - PLAYER_VOL_X; }
static void draw_volume(double ry, const RowHots *h) { player_volume(ry, vol_w(h), player_vol_now(rs.vol), h->down, h->up); }
static void draw_playpause(double ry, const RowHots *h) {   /* the footer's: a wide rounded rectangle, icon and word */
	double x = speed_x(h) + PLAYER_SPEED_W + PLAYER_ROW_GAP, w = row_rx(h) - x, hh = PLAYER_ROW_H;
	round_rect(x, ry - hh / 2, w, hh, 18, BLACK);
	const char *label = listening == 2 ? "Play" : "Pause";
	double tw = text_w(SEMI, 10.5, label), iw = 30, gx = x + (w - iw - 14 - tw) / 2;
	if (listening == 2) {
		double tri[] = {gx + 2, ry - 15, gx + 2, ry + 15, gx + iw, ry};
		polygon(tri, 3, WHITE);
	} else {
		round_rect(gx + 2, ry - 14, 9, 28, 2.5, WHITE);
		round_rect(gx + 19, ry - 14, 9, 28, 2.5, WHITE);
	}
	text_box(SEMI, 10.5, gx + iw + 14, ry - 25, tw + 4, 50, LEFT, WHITE, label);
	hot(h->play, x - PLAYER_ROW_GAP / 2, ry - hh / 2 - 4, w + PLAYER_ROW_GAP / 2 + MARGIN, DH - (ry - hh / 2 - 4), 0);   /* (to the screen's edges) */
}
static void bottom_row(double ry, const RowHots *h) {
	draw_volume(ry, h);
	player_speed(speed_x(h), ry, rs.rate, h->slower, h->faster);   /* the speed: one pill, − 1.2× + */
	if (h->play) draw_playpause(ry, h);
	else voice_icon_button(h->voice, row_rx(h) - 72, ry - 36, 72);
}
/* a tap on the volume's − or + (HOT): a step, and repaint only the volume; 0 if HOT isn't one of them */
static int volume_tap(const Ev *e, double ry, const RowHots *h) {
	double mx0 = PLAYER_VOL_X + PLAYER_VOL_SEG, mx1 = PLAYER_VOL_X + vol_w(h) - PLAYER_VOL_SEG;
	if (e->x > mx0 && e->x < mx1 && fabs(e->y - ry) < PLAYER_ROW_H / 2 + 8) return 1;   /* (the bars: no hotspot, so no
						highlight, and the tap goes nowhere: not a page turn, not the menu closing) */
	if (e->hot != h->down && e->hot != h->up) return 0;
	int v = rs.vol;
	if (player_vol_step(&v, e->hot == h->up ? 1 : -1)) vol_set(v);   /* (else the headset's own was stepped: player_ui.h) */
	if (!redraw_pending()) {
		draw_volume(ry, h);
		update(player_volume_area(ry, vol_w(h)), WF_GL16, 0);
	}
	return 1;
}
/* the waveform of the Voice button (and the Voice panel's way in) */
static void icon_wave(double cx, double cy, double s, int g) {
	static const double hgt[] = {0.18, 0.42, 0.62, 0.34, 0.5, 0.22};
	double bw = s * 0.07, gap = s * 0.115;
	for (int k = 0; k < 6; k++) {
		double h = s * hgt[k], bx = cx + (k - 2.5) * gap - bw / 2;
		round_rect(bx, cy - h / 2, bw, h, bw / 2, g);
	}
}
/* the Reader's menu while listening (the user, 2026-11-07: the footer's volume, speed and pause|play stay exactly as
 * they are, the menu only brings up the rest; no 30 s skips here, pages turn instead; Voice where play and the skips
 * were): a row over the footer, [🎧 Audiobook] (the player) and [≋ Voice] (the Voice panel) */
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
	hot(HOT_TOPLAYER, MARGIN - 8, cy - ah / 2 - 10, aw + 16, ah + 20, ah / 2);
	double vx = MARGIN + aw + PLAYER_ROW_GAP;   /* the Voice panel */
	round_frame(vx, cy - ah / 2, aw, ah, ah / 2, 2.5, BLACK);
	tw = text_w(SEMI, 10.5, "Voice"), ix = vx + (aw - 44 - 14 - tw) / 2;
	icon_wave(ix + 22, cy, 48, BLACK);
	text_box(SEMI, 10.5, ix + 58, cy - 30, tw + 4, 60, LEFT, BLACK, "Voice");
	hot(HOT_VOICE, vx - 8, cy - ah / 2 - 10, aw + 16, ah + 20, ah / 2);
}

/* ---- going places: sections, the menu's slider, and Back (2026-11-08) -------------------------------------------
 * The user: Friendship is Optimal reopened far from where they had stopped (Listen had read on while they slept) and
 * there was no quick way through it: one 200-page chapter, so ‹ › and Contents only went to its start. "Using the ToC
 * is best, but either way … a progress bar that can be slid … right below the top bar." */
static int menu_jumped;   /* jumped since the menu opened: Back keeps the place it was opened at */
static void jump_mark(void) {
	if (menu_jumped && back.on) return;
	menu_jumped = 1;
	back.keep = 0;   /* (a new way back: in this visit only, as before 2026-11-13) */
	back.on = 1, back.ch = rchapter, back.page = rpage, back.blk = rblock, back.pct = (int)(book_frac() * 100 + 0.5);
}
/* reader_open_at's place, as the book opens: there, the place it was at kept as Back to N% (back.keep: in its state, so
 * it outlasts the visit), the menu up to show it; Listen's place there too */
static void open_at(int ch, int blk);
static void mark_arrive(void) {
	open_mark.on = 0;
	if (!rlay || open_mark.ch < 0 || open_mark.ch >= nchapters) return;
	int was_ch = rchapter, was_pg = rpage;
	menu_jumped = 0;
	jump_mark();
	open_at(open_mark.ch, open_mark.blk);
	if (!rlay) return;
	if (rchapter != was_ch || rpage != was_pg) back.keep = 1, menu = 1;   /* (menu_jumped stays: this visit's Back is it) */
	else back.on = 0;   /* (the bookmark was on the page it was at: nothing to go back to) */
	lp_ch = open_mark.ch, lp_blk = open_mark.blk, lp_wi = open_mark.wi;
	logm("reader: a bookmark: chapter %d block %d (was chapter %d page %d)", rchapter + 1, open_mark.blk, was_ch + 1, was_pg + 1);
}
static int back_shown(void) { return back.on && (back.ch != rchapter || back.page != rpage); }
static int has_sections(void) {
	for (int i = 0; i < ntoc; i++)
		if (toc[i].chapter >= 0) return 1;
	return 0;
}
/* chapter CH laid out (unless it's the one open) at the page where its paragraph BLK begins. The voice is the
 * caller's: it knows where to read from */
static void open_at(int ch, int blk) {
	if (ch == rchapter && rlay) { set_page(block_page(blk)); return; }
	int was = listening;
	listening = 0;   /* (open_chapter would start the voice at the page it opens on) */
	open_chapter(ch, 0, blk);
	listening = was;
}
static int block_word(int blk) {   /* the first word said in paragraph BLK or after it (-1: none) */
	LayoutWord w;
	for (int i = 0; lw(i, &w); i++)
		if (w.blk >= blk && said(&w)) return i;
	return -1;
}
/* a section (Contents, ‹ ›, the player's ⏮ ⏭): its heading's page; the voice from the heading, or, not listening,
 * Listen's place put there (Read Along starts at the heading) */
static void go_section(int i) {
	if (i < 0 || i >= ntoc || toc[i].chapter < 0) return;
	open_at(toc[i].chapter, toc[i].off);
	if (!rlay) return;
	int w = block_word(toc[i].off);
	if (w < 0) w = page_first_word(rpage + 1);
	if (listening) listen_restart(w);
	else if (w >= 0) lp_set(w), lp_view = rpage + 1;
	save_state();
}
static void go_frac(double f) {   /* the slider let go at F of the book: that page, the voice reading on from its top */
	double g;
	int ch = chapter_at(f, &g);
	if (ch != rchapter || !rlay) open_at(ch, -1);
	if (!rlay) return;
	set_page(page_at(g));
	save_state();
	if (listening) listen_from_page();
}
static void go_back(void) {   /* Back: there, and Back then returns here */
	if (!back.on) return;
	int ch = back.ch, page = back.page, blk = back.blk;
	back.ch = rchapter, back.page = rpage, back.blk = rblock, back.pct = (int)(book_frac() * 100 + 0.5);
	menu_jumped = 0;   /* (a jump from where Back lands marks that place) */
	open_at(ch, blk);
	if (rlay && page < layout_pages(rlay) && layout_page_first_block(rlay, page + 1) == blk) set_page(page);
	save_state();
	if (listening) listen_from_page();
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
	if (tick_gen == lay_gen && tick_f) return;
	tick_gen = lay_gen;
	free(tick_f);
	tick_f = malloc(sizeof(double) * (size_t)(ntoc ? ntoc : 1));
	for (int i = 0; tick_f && i < ntoc; i++) {
		int ch = toc[i].chapter;
		tick_f[i] = ch < 0 ? -1 : ch == rchapter && rlay ? frac_at(ch, (double)block_page(toc[i].off) / npages()) : frac_at(ch, toc[i].cf);
	}
}
/* PAGE of the chapter open: its section (-1: before the first) and "Page 3 of 12 in this section" (a chapter without
 * sections inside it: "… in this chapter") */
static int page_info(int page, char *o, size_t n) {
	int last = page_last_block(page), s = sec_at(rchapter, last), from = 0, to = npages(), nb = -1;
	if (s >= 0 && toc[s].chapter == rchapter) from = block_page(toc[s].off);
	for (int i = 0; i < ntoc; i++)   /* (the next heading in this chapter) */
		if (toc[i].chapter == rchapter && toc[i].off > last && (nb < 0 || toc[i].off < nb)) nb = toc[i].off;
	if (nb >= 0) to = block_page(nb);
	if (to <= from) to = from + 1;
	snprintf(o, n, "Page %d of %d in this %s", page - from + 1, to - from, from == 0 && to == npages() ? "chapter" : "section");
	return s;
}
static int sec_at_frac(int ch, double g) {   /* the section G (0–1) into chapter CH, which isn't laid out (cf) */
	int best = -1;
	for (int i = 0; i < ntoc; i++) {
		if (toc[i].chapter < 0 || toc[i].chapter > ch || (toc[i].chapter == ch && toc[i].cf > g)) continue;
		if (best < 0 || toc_cmp(i, toc[best].chapter, toc[best].off) >= 0) best = i;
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
	int s = -1, ch = rchapter;
	double knob;
	if (scrubbing) {   /* (where the finger is: the page there, and its section) */
		double g;
		knob = scrub_f, ch = chapter_at(scrub_f, &g);
		if (ch == rchapter && rlay) {
			int p = page_at(g);
			s = page_info(p, info, sizeof(info));
			snprintf(pc, sizeof(pc), "%d%%", (int)(frac_at(ch, (p + 1.0) / npages()) * 100 + 0.5));
		} else {
			s = sec_at_frac(ch, g);
			info[0] = 0;
			snprintf(pc, sizeof(pc), "%d%% of the book", (int)(scrub_f * 100 + 0.5));
		}
	} else {
		knob = frac_at(rchapter, (rpage + 0.5) / npages());
		s = page_info(rpage, info, sizeof(info));
		snprintf(pc, sizeof(pc), "%d%%", (int)(book_frac() * 100 + 0.5));
	}
	const char *title = s >= 0 ? toc[s].title : "";
	if (!title[0]) {
		if (nchapters > 1) snprintf(tb, sizeof(tb), "Section %d of %d", ch + 1, nchapters);
		else snprintf(tb, sizeof(tb), "%s", rtitle);
		title = tb;
	}
	/* ‹ the section › */
	int secs = has_sections(), prev = secs ? sec_prev() >= 0 : rchapter > 0, next = secs ? sec_next() >= 0 : rchapter + 1 < nchapters;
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
	for (int i = 0; tick_f && i < ntoc; i++)
		if (tick_f[i] >= 0) nt++, top += !toc[i].level;
	int maxt = (int)((TRACK_X1 - TRACK_X0) / 7);
	for (int i = 0; tick_f && i < ntoc && (nt <= maxt || top <= maxt); i++) {
		if (tick_f[i] < 0 || (nt > maxt && toc[i].level)) continue;
		double tx = track_x(tick_f[i]), th = toc[i].level ? 8 : 12;
		line(tx, TRACK_Y - th, tx, TRACK_Y + th, 2, tx <= kx ? BLACK : GRAY);
	}
	disc(kx, TRACK_Y, 17, BLACK);
	disc(kx, TRACK_Y, 11, WHITE);
	hot_plain(HOT_SCRUB, 0, TRACK_Y - 30, DW, 60);
	/* where: the page in its section, the book's % */
	char where[240];
	if (info[0]) snprintf(where, sizeof(where), "%s  ·  %s", info, pc);
	else snprintf(where, sizeof(where), "%s", pc);
	text_box(SANS, 8.5, MARGIN, y + 110, DW - 2 * MARGIN, 32, CENTRE, scrubbing ? BLACK : DARK, where);
	if (scrubbing || !back_shown()) return;
	/* Back to where the last jump came from, under the band at the right */
	char b[40];
	snprintf(b, sizeof(b), "Back to %d%%", back.pct);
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
		touch_owned = 1, scrubbing = 1, scrub_f = track_f(e->x), scrub_moved = now_ms(), scrub_clean = 0;
		reader_screen.tick_ms = 100;   /* (to see the finger come to rest) */
		scrub_frame(WF_DU);
		return 1;
	}
	if (!scrubbing) return 0;
	if (e->type == EV_MOVE) {
		scrub_f = track_f(e->x);
		if (fabs(track_x(scrub_f) - scrub_kx) < 4) return 1;   /* (too little to show) */
		scrub_moved = now_ms(), scrub_clean = 0;
		scrub_frame(WF_DU);
		return 1;
	}
	if (e->type == EV_UP) {
		scrubbing = 0;
		scrub_f = track_f(e->x);
		int was_ch = rchapter, was_pg = rpage;
		jump_mark();
		go_frac(scrub_f);
		logm("reader: slid to %.1f%%: chapter %d page %d (was chapter %d page %d)", scrub_f * 100, rchapter + 1, rpage + 1,
		     was_ch + 1, was_pg + 1);
		redraw(rchapter != was_ch ? RD_FULL : RD_FAST);
		return 1;
	}
	return e->type == EV_HOLD;
}
static void scrub_rest(void) {   /* (the tick) the finger has stopped: the band once more, in grey */
	if (!scrubbing || scrub_clean || now_ms() - scrub_moved < SCRUB_REST_MS || redraw_pending() || top() != &reader_screen) return;
	scrub_clean = 1;
	scrub_frame(WF_GL16);
}
static void section_step(int d) {   /* the band's ‹ ›: the section before or after (a book without Contents: chapters) */
	int i = d < 0 ? sec_prev() : sec_next();
	if (i < 0 && (has_sections() || rchapter + d < 0 || rchapter + d >= nchapters)) return;
	jump_mark();
	if (i >= 0) go_section(i);
	else open_chapter(rchapter + d, 0, -1), save_state();
}
static void scrub_preview(double f, int held) {
	menu = 1;
	if (held) { scrubbing = 1, scrub_f = f; return; }
	jump_mark();
	go_frac(f);
}

/* ---- the menu and the Aa sheet ------------------------------------------------ */
/* a row of choices, the chosen one black; FONTS (or NULL) draws each label in its own face */
static void icon_button(int id, double x, double y, double s) {
	round_frame(x, y, s, s, 16, 2.5, BLACK);
	hot(id, x, y, s, s, 16);
}
static void draw_menu(void) {
	/* the top bar: back, the title, then Aa | Contents | Light | 🗣️ (the user, 2026-11-07: Chat out of it, the light in;
	 * without a voice, as on the PW2 and the Oasis, Chat stays where 🗣️ would be) */
	fill_rect(0, 0, DW, BAR_H, WHITE);
	hline(0, DW, BAR_H - 2, 2, BLACK);
	hot(HOT_BACK, 8, 10, 104, BAR_H - 20, 18);
	line(50, 28, 32, 44, 5, BLACK);
	line(32, 44, 50, 60, 5, BLACK);
	double s = 64, gap = 14, x = DW - MARGIN - 4 * s - 3 * gap, y = (BAR_H - s) / 2;
	text_box(SEMI, 13, 76, 0, x - 76 - 16, BAR_H, LEFT, BLACK, rtitle);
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
		if (listening) round_rect(x, y, s, s, 16, BLACK);   /* (on: filled) */
		icon_button(HOT_LISTEN, x, y, s);
		icon_speaking_head(x + s / 2, y + s / 2, s * 0.66, listening ? WHITE : BLACK);   /* (🗣️, 2026-11-07) */
	} else {
		icon_button(HOT_ASK, x, y, s);
		icon_bot_head(x + s / 2, y + s / 2, s * 0.62, BLACK);   /* (BookChat) */
	}
	/* under it the band: ‹ the section ›, the slider (2026-11-08: the bottom panel's ‹ chapter › and progress moved up
	 * into it, the panel gone); while listening the player's row at the bottom */
	draw_band();
	if (listening) draw_player();
}
/* a slider of N stops at SEL (the knob), with what it means at both ends; its row is hot ID */
#define KNOB 20.0
static void slider(int id, double x, double y, double w, double h, int n, int sel, const char *lo, const char *hi, int lo_f,
		   int hi_f, double lo_pt, double hi_pt) {
	double lw = 46, tx0 = x + lw + KNOB, tx1 = x + w - lw - KNOB, cy = y + h / 2;
	text_box(lo_f, lo_pt, x, y, lw, h, CENTRE, BLACK, lo);
	text_box(hi_f, hi_pt, x + w - lw, y, lw, h, CENTRE, BLACK, hi);
	double kx = tx0 + (tx1 - tx0) * sel / (n > 1 ? n - 1 : 1);
	line(tx0, cy, tx1, cy, 4, LIGHT);
	line(tx0, cy, kx, cy, 6, BLACK);
	for (int i = 0; i < n; i++) disc(tx0 + (tx1 - tx0) * i / (n - 1), cy, 4, i <= sel ? BLACK : GRAY);
	disc(kx, cy, KNOB, BLACK);
	disc(kx, cy, KNOB - 5, WHITE);
	hot(id, x + lw, y, w - 2 * lw, h, 0);
}
static int slider_stop(double ex, double x, double w, int n) {   /* the stop nearest a finger at EX */
	double lw = 46, tx0 = x + lw + KNOB, tx1 = x + w - lw - KNOB;
	int i = (int)lround((ex - tx0) / (tx1 - tx0) * (n - 1));
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}
static int pt_index(void) {
	int i = 0;
	for (int k = 0; k < NPT; k++) if (PT_STEPS[k] <= rs.pt + 0.01) i = k;
	return i;
}
#define SHEET_LX (MARGIN + 6)
#define SHEET_CX (MARGIN + 170)
#define SHEET_CW (DW - MARGIN - SHEET_CX)
static double sheet_row_y(int r) { return DH - SHEET_H + 4 + r * SHEET_ROW; }
static void draw_size_row(void) {
	double y = sheet_row_y(0), h = 60;
	char v[24];
	fill_rect(0, y - 12, DW, SHEET_ROW, WHITE);
	snprintf(v, sizeof(v), "Size %g", rs.pt);
	text_box(SANS, 10, SHEET_LX, y, 160, h, LEFT, DARK, v);
	int f = rs.serif ? SERIF : SANS;
	slider(HOT_SIZE, SHEET_CX, y, SHEET_CW, h, NPT, pt_index(), "A", "A", f, f, 8, 15);
}
static void draw_bold_row(void) {
	double y = sheet_row_y(1), h = 60;
	char v[24];
	fill_rect(0, y - 12, DW, SHEET_ROW, WHITE);
	if (rs.bold) snprintf(v, sizeof(v), "Bold %d", rs.bold);
	else snprintf(v, sizeof(v), "Bold off");
	text_box(SANS, 10, SHEET_LX, y, 160, h, LEFT, DARK, v);
	int f = rs.serif ? SERIF : SANS;
	slider(HOT_BOLD, SHEET_CX, y, SHEET_CW, h, NBOLD, rs.bold, "a", "a", f, rs.serif ? SERIF_B : BOLD, 12, 12);
}
static void draw_sheet(void) {
	double y0 = DH - SHEET_H;
	fill_rect(0, y0 - 24, DW, SHEET_H + 24, WHITE);
	round_rect(0, y0 - 24, DW, 48, 24, WHITE);
	hline(0, DW, y0 - 24, 2, BLACK);
	hot(HOT_SHEET, 0, y0 - 24, DW, SHEET_H + 24, 0);   /* (taps between the controls stay in the sheet) */
	draw_size_row();
	draw_bold_row();
	double lx = SHEET_LX, cx = SHEET_CX, cw = SHEET_CW, h = 60, y = sheet_row_y(2);
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Font");
	static const char *fl[] = {"Sans", "Serif"};
	static const int ff[] = {SANS, SERIF};
	segmented_pill(HOT_FONT0, cx, y, cw, h, fl, ff, 2, rs.serif);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Spacing");
	static const char *sl[] = {"Tight", "Normal", "Loose"};
	segmented_pill(HOT_SPACING0, cx, y, cw, h, sl, NULL, 3, rs.spacing);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Margins");
	static const char *ml[] = {"Narrow", "Normal", "Wide"};
	segmented_pill(HOT_MARGIN0, cx, y, cw, h, ml, NULL, 3, rs.margin);
	y += SHEET_ROW;
	text_box(SANS, 10, lx, y, 150, h, LEFT, DARK, "Align");
	static const char *jl[] = {"Left", "Justified"};
	segmented_pill(HOT_JUSTIFY0, cx, y, cw, h, jl, NULL, 2, rs.justify);
}

/* the footer while listening (the user, 2026-11-04: "a very minimal UI at the bottom of reading mode during TTS":
 * (volume) (speed) (pause|resume), "the same size elements" as the player's; 2026-11-07: pause|resume a wide rounded
 * rectangle to the margin, the book's % moved to the top right). The page gives up the room while listening (foot_tall:
 * laid out again at Listen and at Stop). The book's title is at the top, centred, its % at the top right */
static const RowHots F_ROW = {HOT_FVOLDOWN, HOT_FVOLUP, HOT_FSLOWER, HOT_FFASTER, 0, 0, HOT_FPLAY};
#define F_ROW_Y (DH - FOOT_TALL / 2)   /* (the pills DH-78…DH-14) */
static void draw_footer(void) {
	char pc[16];
	snprintf(pc, sizeof(pc), "%d%%", (int)(book_frac() * 100 + 0.5));
	double m = MARGINS[rs.margin];
	text_box(SANS, 7.5, DW / 2 - 200, 6, 400, 30, CENTRE, GRAY, rtitle);   /* (top, centred: the book's title, 2026-11-07) */
	text_box(SANS, 7.5, DW - m - 90, 6, 90, 30, RIGHT, GRAY, pc);   /* (top right: 2026-11-07, the user) */
	/* the book's progress, ambient: a hairline along the screen's top edge, filled as far as the book is read (the user,
	 * 2026-11-07: at the top, not the bottom) */
	double f = book_frac();
	hline(0, DW, 2, 1.5, LIGHT);
	if (f > 0) fill_rect(0, 0, DW * f, 5, BLACK);
	if (listening) {   /* (with the menu up too: it only adds the rest) */
		bottom_row(F_ROW_Y, &F_ROW);
		return;
	}
	double bx = DW - MARGIN;   /* (the Read Along button's right edge; centred unless there is an error beside it) */
	if (tts_err[0]) text_box(SANS, 7.5, m, reader_tts_cmd ? F_ROW_Y - 15 : FOOT_Y, DW - 2 * m - (reader_tts_cmd ? 300 : 0), 30,
				 LEFT, DARK, tts_err);
	if (!reader_tts_cmd || listening) return;
	/* Read Along, reading silently (the user, 2026-11-07): 🗣️ and the words, a pill like the speed's */
	double bw = 268, hh = PLAYER_ROW_H, x = tts_err[0] ? bx - bw : (DW - bw) / 2;
	round_frame(x, F_ROW_Y - hh / 2, bw, hh, hh / 2, 2.5, BLACK);
	icon_speaking_head(x + 46, F_ROW_Y, 44, BLACK);
	text_box(SEMI, 10.5, x + 78, F_ROW_Y - 25, bw - 94, 50, LEFT, BLACK, "Read Along");
	hot(HOT_FREADALONG, x - 12, F_ROW_Y - hh / 2 - 4, bw + 24, DH - (F_ROW_Y - hh / 2 - 4), hh / 2);
}
static void footer_refresh(void) {   /* only the footer, GL16 */
	play_drawn = listening;
	if (redraw_pending()) return;
	fill_rect(0, DH - FOOT_REPAINT, DW, FOOT_REPAINT, WHITE);   /* (below the page's text: it ends at DH-84) */
	draw_footer();
	update(drect(0, DH - FOOT_REPAINT, DW, FOOT_REPAINT), WF_GL16, 0);
}
static int footer_tap(const Ev *e) {   /* reading, listening: the footer's controls; 1 = handled */
	if (e->hot == HOT_FREADALONG && !listening) { listen_start(); redraw(RD_FAST); return 1; }
	if (!listening) return 0;
	if (volume_tap(e, F_ROW_Y, &F_ROW)) return 1;
	switch (e->hot) {
	case HOT_FSLOWER: case HOT_FFASTER: listen_rate(e->hot == HOT_FFASTER ? 1 : -1); break;
	case HOT_FPLAY: listen_pause(listening == 1); break;
	default: return 0;
	}
	footer_refresh();
	return 1;
}
static void reader_draw(void) {
	clear_screen(WHITE);
	play_drawn = listening;
	if (!rlay) {
		header(rtitle[0] ? rtitle : "Reader", NULL, 0);
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, rmsg[0] ? rmsg : "Loading…");
		return;
	}
	text_bold = rs.bold;
	layout_draw(rlay, rpage + 1);
	text_bold = 0;
	if (listening) draw_underline();
	draw_footer();   /* (the quiet footer: the chapter and %, or while listening the small controls and %) */
	if (menu == 1) draw_menu();
	if (menu == 2) draw_sheet();
}
/* the Aa sheet's sliders: the knob follows the finger (only its row redrawn, DU); the page is laid out
 * again when the finger lifts. 1 = the event was the slider's. */
static int sliding;   /* 0, HOT_SIZE or HOT_BOLD */
static int drag_slider(const Ev *e) {
	if (e->type == EV_DOWN && (e->hot == HOT_SIZE || e->hot == HOT_BOLD)) sliding = e->hot, touch_owned = 1;
	if (!sliding) return 0;
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP) {
		int bold = sliding == HOT_BOLD, i = slider_stop(e->x, SHEET_CX, SHEET_CW, bold ? NBOLD : NPT);
		int was = bold ? rs.bold : pt_index();
		if (i != was) {
			if (bold) rs.bold = i, draw_bold_row();
			else rs.pt = PT_STEPS[i], draw_size_row();
			double y = sheet_row_y(bold ? 1 : 0);
			update(drect(0, y - 12, DW, SHEET_ROW), WF_DU, 0);
		}
		if (e->type == EV_UP) {
			sliding = 0;
			save_settings();
			if (!bold) relayout();
			redraw(RD_FAST);
		}
		return 1;
	}
	return e->type == EV_TAP || e->type == EV_HOLD || e->type == EV_SWIPE;   /* (the end of the same touch) */
}
static void set_menu(int m) {
	if (m != menu && (m == 1 || m == 0)) menu_jumped = 0;   /* (a visit begins or ends: the next jump marks Back afresh) */
	if (m != 1) scrubbing = 0;
	menu = m;
	redraw(RD_FAST);
}
static void reader_event(const Ev *e) {
	/* a touch that began on a slider is the slider's to its end: lifted after a long slide it is also a swipe, which
	 * closed the menu (and the Aa sheet after a long slide of Size) */
	if (e->type == EV_DOWN) touch_owned = 0;
	if (!rlay) {   /* ("Loading…" or what went wrong, under a header: its ‹ and a swipe right leave; nothing did until 2026-11-15) */
		if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
		return;
	}
	if (menu == 1 && scrub_event(e)) return;
	if (touch_owned && (e->type == EV_TAP || e->type == EV_SWIPE || e->type == EV_HOLD)) return;
	if (e->type == EV_KEY) {
		if (menu) { set_menu(0); return; }
		turn(!strcmp(e->key, "pageup") ? -1 : 1);
		return;
	}
	if (e->type == EV_SWIPE) {
		if (menu) { set_menu(0); return; }
		turn(e->dir == 'l' || e->dir == 'u' ? 1 : -1);
		return;
	}
	if (menu == 2 && drag_slider(e)) return;
	if (e->type != EV_TAP) return;
	if (menu == 1) {
		if (footer_tap(e)) return;   /* (the footer's controls, the same with the menu up; Read Along too) */
		switch (e->hot) {
		case HOT_BACK: pop(); return;
		case HOT_LISTEN:
			if (listening) listen_stop(), set_foot(0);
			else listen_start();
			set_menu(0);
			return;
		case HOT_TOPLAYER: menu = 0; push(&player_screen); return;
		case HOT_VOICE: menu = 1; push(&voice_screen); return;
		case HOT_ASK:
			menu = 0;
			listen_pause(1);   /* (the Agent's turn: the voice waits; play goes on from the menu) */
			save_state();
			if (reader_from_chat) pop();   /* (opened from that chat's Read ›: back to it, not a new one on top) */
			else agent_ask(rdir, rtitle);
			return;
		case HOT_RLIGHT: menu = 0; push(&light_screen); return;   /* (the Light panel, as the player's) */
		case HOT_CONTENTS: menu = 0; toc_resume = listening == 1; listen_pause(1); push(&reader_toc_screen); return;
		case HOT_AA: set_menu(2); return;
		case HOT_PREVCH: case HOT_NEXTCH: section_step(e->hot == HOT_NEXTCH ? 1 : -1); set_menu(1); return;
		case HOT_JUMPBACK: go_back(); set_menu(1); return;
		case HOT_BAND: case HOT_SCRUB: return;
		default: set_menu(0); return;   /* a tap on the page closes the menu */
		}
	}
	if (menu == 2) {
		int h = e->hot, changed = 1;
		if (h == HOT_SIZE || h == HOT_BOLD) return;   /* (the sliders: drag_slider) */
		if (h >= HOT_FONT0 && h < HOT_FONT0 + 2) rs.serif = h - HOT_FONT0;
		else if (h >= HOT_SPACING0 && h < HOT_SPACING0 + 3) rs.spacing = h - HOT_SPACING0;
		else if (h >= HOT_MARGIN0 && h < HOT_MARGIN0 + 3) rs.margin = h - HOT_MARGIN0;
		else if (h >= HOT_JUSTIFY0 && h < HOT_JUSTIFY0 + 2) rs.justify = h - HOT_JUSTIFY0;
		else if (h == HOT_SHEET) return;
		else { set_menu(0); return; }   /* a tap above the sheet closes it */
		if (changed) save_settings(), relayout(), redraw(RD_FAST);
		return;
	}
	if (footer_tap(e)) return;
	/* reading: the left third back, the right third forward, the middle opens the menu */
	if (e->x < DW * 0.3) turn(-1);
	else if (e->x > DW * 0.7) turn(1);
	else set_menu(1);
}
static void reader_resume(void) { menu = 0, scrubbing = 0, menu_jumped = 0; }   /* back from Contents or BookChat */
int reader_from_chat;   /* opened from BookChat's book bar (Read ›): Ask goes back to that chat */
static void reader_leave(void) {
	listen_stop();
	tts_kill();
	ofl_close();
	foot_tall = 0;
	reader_cover[0] = reader_author[0] = 0;
	tts_err[0] = 0;
	reader_from_chat = 0;
	save_state();
	free_reading();
	back.on = 0, scrubbing = 0;
	free(tick_f), tick_f = NULL, tick_gen = -1;
	free(toc), toc = NULL, ntoc = 0;
	free(csize), csize = NULL, ctotal = 0;
	rdir[0] = 0, rsha[0] = 0;
}

/* ---- the table of contents ---------------------------------------------------- */
static int toc_page;
static int toc_pages(void) { return ntoc ? (ntoc + TOC_PER - 1) / TOC_PER : 1; }
static void toc_enter(void) {   /* open at the section shown */
	int cur = sec_here();
	toc_page = (cur > 0 ? cur : 0) / TOC_PER;
}
static void toc_draw(void) {
	clear_screen(WHITE);
	header("Contents", NULL, 0);
	if (!ntoc) { text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "This book has no table of contents."); return; }
	int first = toc_page * TOC_PER, cur = sec_here();
	for (int i = 0; i < TOC_PER && first + i < ntoc; i++) {
		TocE *t = &toc[first + i];
		double y = LIST_Y + i * TOC_ROW;
		int here = first + i == cur;
		if (here) round_rect(MARGIN, y + 12, 6, TOC_ROW - 24, 3, BLACK);   /* where you are */
		double ind = (t->level > 3 ? 3 : t->level) * 24;
		text_box(here ? SEMI : SANS, 9.5, MARGIN + 20 + ind, y, DW - 2 * MARGIN - 20 - ind, TOC_ROW, LEFT, t->level ? DARK : BLACK,
			 t->title);
		if (i + 1 < TOC_PER && first + i + 1 < ntoc) hline(MARGIN + 20, DW - MARGIN, y + TOC_ROW, 1, LIGHT);
		hot(HOT_TOC0 + i, MARGIN, y, DW - 2 * MARGIN, TOC_ROW, 0);
	}
	pager(PAGER_Y, toc_page, toc_pages());
}
static void toc_event(const Ev *e) {
	if (pager_event(e, &toc_page, toc_pages(), PG_WRAP | PG_POP1)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { if (toc_resume) listen_pause(0); toc_resume = 0; pop(); return; }
	if (e->hot >= HOT_TOC0 && e->hot < HOT_TOC0 + TOC_PER) {
		int i = toc_page * TOC_PER + (e->hot - HOT_TOC0);
		if (i < ntoc && toc[i].chapter >= 0) {
			jump_mark();
			go_section(i);
			if (toc_resume) listen_pause(0);   /* (it was playing when Contents opened: on from the section) */
			toc_resume = 0;
			pop();
			redraw(RD_FULL);
		}
	}
}

/* ---- opening a book file (from Books) ------------------------------------------ */
static void index_path(char *p, size_t n) { snprintf(p, n, "%s/cache/books/index.tsv", kapps_home); }
static int index_find(const char *path, long size, long mtime, char sha[65]) {
	char ip[1200], line[1400];
	index_path(ip, sizeof(ip));
	FILE *f = fopen(ip, "r");
	if (!f) return 0;
	int found = 0;
	while (fgets(line, sizeof(line), f)) {
		long sz, mt;
		char h[65], *p;
		if (sscanf(line, "%ld\t%ld\t%64s\t", &sz, &mt, h) != 3 || !(p = strchr(line, '\t'))) continue;
		p = strchr(p + 1, '\t'), p = p ? strchr(p + 1, '\t') : NULL;
		if (!p) continue;
		p[strcspn(p, "\n")] = 0;
		if (sz == size && mt == mtime && !strcmp(p + 1, path)) memcpy(sha, h, 65), found = 1;
	}
	fclose(f);
	return found;
}
int reader_cached(const char *path, char sha[65]) {
	struct stat st;
	char meta[1400];
	if (stat(path, &st) != 0 || !index_find(path, (long)st.st_size, (long)st.st_mtime, sha)) return 0;
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", kapps_home, sha);
	return exists(meta);
}
void reader_remember(const char *path, const char *sha) {
	struct stat st;
	char ip[1200];
	if (stat(path, &st) != 0) return;
	index_path(ip, sizeof(ip));
	FILE *f = fopen(ip, "a");
	if (f) fprintf(f, "%ld\t%ld\t%s\t%s\n", (long)st.st_size, (long)st.st_mtime, sha, path), fclose(f);
}
static char ingest_path[1200], preparing[300], ingest_title[300];
static long ingest_size, ingest_mtime;
static void (*ingest_failed)(const char *why);
static void (*ingest_ready)(const char *dir, const char *title);   /* reader_prepare's; NULL: open the Reader */
const char *reader_preparing(void) { return preparing[0] ? preparing : NULL; }
static void open_cached(const char *sha) {
	snprintf(rsha, sizeof(rsha), "%s", sha);
	snprintf(rdir, sizeof(rdir), "%s/cache/books/%s", kapps_home, rsha);
	push(&reader_screen);
}
static void ingest_done(int st, const char *out, void *ctx) {
	Screen *from = (Screen *)ctx;   /* (the screen that asked: Books) */
	preparing[0] = 0;
	const char *h = out ? strstr(out, "sha256: ") : NULL;
	char sha[65] = "";
	if (h) snprintf(sha, sizeof(sha), "%.64s", h + 8);
	if (st == 0 && strlen(sha) == 64) {
		char ip[1200];
		index_path(ip, sizeof(ip));
		FILE *f = fopen(ip, "a");
		if (f) fprintf(f, "%ld\t%ld\t%s\t%s\n", ingest_size, ingest_mtime, sha, ingest_path), fclose(f);
		if (top() != from) return;
		if (ingest_ready) {
			char d[1300];
			snprintf(d, sizeof(d), "%s/cache/books/%s", kapps_home, sha);
			ingest_ready(d, ingest_title);
		} else open_cached(sha);
		return;
	}
	char why[300];
	const char *r = out ? strstr(out, "REFUSED: ") : NULL;
	if (r) snprintf(why, sizeof(why), "Our reader can't open this book: %.*s", (int)strcspn(r + 9, "\n"), r + 9);
	else snprintf(why, sizeof(why), "Our reader couldn't read this book (kapps/cache/books/%s/ingest.log).", sha);
	if (top() == from && ingest_failed) ingest_failed(why);
	else if (top() == from) redraw(RD_FULL);
}
/* PATH made ready for our Reader (ingested once, in a child: the calling screen shows reader_preparing() meanwhile;
 * FAILED gets the reason if our reader can't read it), then READY(its cache dir, TITLE), or with READY NULL the book
 * opened in the Reader */
void reader_prepare(const char *path, const char *title, void (*ready)(const char *dir, const char *title),
		    void (*failed)(const char *why)) {
	struct stat st;
	if (preparing[0] || stat(path, &st) != 0) return;
	char sha[65], meta[1400];
	if (index_find(path, (long)st.st_size, (long)st.st_mtime, sha)) {
		snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", kapps_home, sha);
		if (exists(meta)) {   /* already ingested */
			if (!ready) { open_cached(sha); return; }
			snprintf(meta, sizeof(meta), "%s/cache/books/%s", kapps_home, sha);
			ready(meta, title ? title : "");
			return;
		}
	}
	snprintf(ingest_path, sizeof(ingest_path), "%s", path);
	snprintf(ingest_title, sizeof(ingest_title), "%s", title ? title : "");
	snprintf(preparing, sizeof(preparing), "Preparing %s…", title && *title ? title : "the book");
	ingest_size = (long)st.st_size, ingest_mtime = (long)st.st_mtime, ingest_failed = failed, ingest_ready = ready;
	char cache[1200], exe[700], ep[1400], ca[1300], cmd[3600];
	snprintf(cache, sizeof(cache), "%s/cache/books", kapps_home);
	sh_quote(exe, sizeof(exe), self_exe);
	sh_quote(ep, sizeof(ep), path);
	sh_quote(ca, sizeof(ca), cache);
	snprintf(cmd, sizeof(cmd), "mkdir -p %s; %s reader-ingest %s %s", ca, exe, ep, ca);
	spawn(cmd, ingest_done, top());
	redraw(RD_FAST);
}
/* open PATH in the Reader: at once if it's in the cache, else ingest it in a child first */
void reader_open(const char *path, const char *title, void (*failed)(const char *why)) {
	reader_prepare(path, title, NULL, failed);
}
/* open PATH in the Reader jumped straight to a reading assignment's passage QUOTE (or CHAPTER_TITLE fallback),
 * keeping the user's prior spot in Back to N% (Academy Reading Assignments, 2026-12-10). */
static char find_q[180], find_ch[180];
static void norm_alnum_copy(const char *s, char *out, size_t n) {
	size_t k = 0;
	int sp = 1;
	for (; s && *s && k + 1 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = (char)c, sp = 0;
		else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c + 32), sp = 0;
		else if (!sp) out[k++] = ' ', sp = 1;
	}
	while (k > 0 && out[k - 1] == ' ') k--;
	out[k] = 0;
}
static void find_ready(const char *dir, const char *title) {
	(void)title;
	const char *sha = strrchr(dir, '/');
	sha = sha ? sha + 1 : dir;
	char meta_p[1400], mbuf[2048] = "";
	snprintf(meta_p, sizeof(meta_p), "%s/meta", dir);
	int nc = 0;
	if (read_file(meta_p, mbuf, sizeof(mbuf)) > 0) {
		const char *p = strstr(mbuf, "chapters=");
		if (p) nc = atoi(p + 9);
	}
	char nq[120] = "", nch[120] = "";
	if (find_q[0]) {
		norm_alnum_copy(find_q, nq, sizeof(nq));
		if (strlen(nq) > 48) {
			nq[48] = 0;
			char *sp = strrchr(nq, ' ');
			if (sp && sp - nq >= 24) *sp = 0;
		}
	}
	if (find_ch[0]) norm_alnum_copy(find_ch, nch, sizeof(nch));
	int hit_ch = -1, hit_blk = 0;
	if (nc > 0 && (nq[0] || nch[0])) {
		char *nb = malloc(4096);
		if (nb) {
			for (int pass = 0; pass < 2 && hit_ch < 0; pass++) {
				const char *needle = pass == 0 ? nq : nch;
				if (!needle[0] || strlen(needle) < 4) continue;
				for (int ch = 0; ch < nc && hit_ch < 0; ch++) {
					char cp[1400];
					snprintf(cp, sizeof(cp), "%s/ch/%04d.blk", dir, ch + 1);
					Chapter *c = chapter_load(cp);
					if (!c) continue;
					for (int k = 0; k < c->n && hit_ch < 0; k++) {
						Block *b = &c->b[k];
						if (!b->text) continue;
						if (pass == 1 && !(b->kind >= BK_H1 && b->kind <= BK_H6) && strlen(b->text) > 140) continue;
						norm_alnum_copy(b->text, nb, 4096);
						if (strstr(nb, needle)) hit_ch = ch, hit_blk = k;
					}
					chapter_free(c);
				}
			}
			free(nb);
		}
	}
	find_q[0] = find_ch[0] = 0;
	if (hit_ch >= 0) {
		open_mark.on = 1, open_mark.ch = hit_ch, open_mark.blk = hit_blk, open_mark.wi = 0;
		logm("reader: open_find matched ch %d blk %d", hit_ch + 1, hit_blk);
	}
	open_cached(sha);
}
void reader_open_find(const char *path, const char *title, const char *quote, const char *chapter_title,
		      void (*failed)(const char *why)) {
	snprintf(find_q, sizeof(find_q), "%s", quote ? quote : "");
	snprintf(find_ch, sizeof(find_ch), "%s", chapter_title ? chapter_title : "");
	reader_prepare(path, title, find_ready, failed);
}
/* open an ingested book's cache dir directly (an arXiv paper, cache/books/arxiv-<id>: Papers on the Kindle Basic 2024);
 * its position goes under the dir's name, as booktools.c looks for it */
void reader_open_dir(const char *dir) {
	const char *b = strrchr(dir, '/');
	snprintf(rsha, sizeof(rsha), "%s", b ? b + 1 : dir);
	snprintf(rdir, sizeof(rdir), "%s", dir);
	push(&reader_screen);
}
/* a Journal bookmark's Read from here (2026-11-13): the book SHA (cache/books/SHA) opened at chapter CH, paragraph BLK,
 * Listen's place there (word WI of it). 0: it isn't in the cache (any more) */
/* (apps.h) Read Along's Listen for the control center's play row and the headphones' Play (2026-11-13) */
int reader_listen_state(void) { return rdir[0] ? listening : 0; }
int reader_hears_buttons(void) { return rdir[0] && tts_h.rfd >= 0; }   /* (its voice program runs: it hears the headphones) */
const char *reader_open_sha(void) { return rdir[0] && rsha[0] ? rsha : NULL; }
void reader_listen_toggle(void) {
	if (!rdir[0]) return;
	if (!listening) listen_start();
	else listen_pause(listening == 1);
	if (top() == &reader_screen || top() == &player_screen) redraw(RD_FAST);
}
int reader_resume_last(const char *sha, const char *author, const char *cover, int play) {
	char meta[1400];
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", kapps_home, sha);
	if (strlen(sha) != 64 || !exists(meta)) return 0;
	snprintf(reader_author, sizeof(reader_author), "%s", author ? author : "");
	snprintf(reader_cover, sizeof(reader_cover), "%s", cover ? cover : "");
	reader_listen_next = play ? 1 : 0;   /* (the player over it, playing, as Books' Listen) */
	open_cached(sha);
	return 1;
}
int reader_open_at(const char *sha, int ch, int blk, int wi) {
	char meta[1400];
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", kapps_home, sha);
	if (strlen(sha) != 64 || !exists(meta)) { logm("reader: a bookmark's book %s isn't in the cache", sha); return 0; }
	open_mark.on = 1, open_mark.ch = ch, open_mark.blk = blk, open_mark.wi = wi;
	open_cached(sha);
	return 1;
}
/* the Reader's last position in a cached book: % of the book (-1 = never opened here) and when */
int reader_progress(const char *sha, long *when) {
	char p[1400], b[128];
	snprintf(p, sizeof(p), "%s/books/%s.state", kapps_home, sha);
	struct stat st;
	if (stat(p, &st) != 0 || read_file(p, b, sizeof(b)) <= 0) return -1;
	int ch, pg, b0, b1, pct = -1;
	float pt;
	if (sscanf(b, "%d\t%d\t%f\t%d\t%d\t%d", &ch, &pg, &pt, &b0, &b1, &pct) < 6) return -1;
	if (when) *when = (long)st.st_mtime;
	return pct;
}

/* ---- screens ------------------------------------------------------------------ */
Screen reader_screen = {.name = "reader", .enter = reader_enter, .draw = reader_draw, .event = reader_event,
			.tick = reader_tick, .resume = reader_resume, .leave = reader_leave, .moves = 1};
Screen reader_toc_screen = {.name = "reader_toc", .enter = toc_enter, .draw = toc_draw, .event = toc_event};

/* ---- the player: listening without the page (2026-11-04, the user: "an Audible-like experience for listening only") --
 * Books' Listen opens the Reader with this over it (playing); the Reader's player panel has Player ›. The cover (Books'
 * thumbnail, else a title card), the title and author, the chapter, its progress and the time played and left in it
 * (estimated: WPS words a second at 1×; to the nearest 30 s, the band redrawn only then), then ⏮ (this chapter's start, or the one before if near it), 30 s back, play/pause, 30 s
 * on (skips land on a sentence's start), ⏭; speed, Bookmark, Contents | Bookmarks, the Voice panel. Read › shows the page being read
 * (the voice goes on: the Reader's page followed it); ‹ goes back where it came from (from Books: to the Library, which
 * stops it). Bookmarks: KAPPS_HOME/books/<sha>.marks, "CHAPTER BLOCK WORD EPOCH SNIPPET" a line. */
#define WPS 2.6   /* Joanna's words a second at 1× (8.1 s for 22 words, tts-bench) */
static Gray pl_cover;
static int pl_from_books;   /* opened by Books' Listen: ‹ goes back to the Library */
static char pl_note[80];
static double pl_note_until;
enum { HOT_PL_READ = 1, HOT_PL_PREVCH, HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_FWD30, HOT_PL_NEXTCH, HOT_PL_SLOWER, HOT_PL_FASTER,
       HOT_PL_MARK, HOT_PL_MARKS, HOT_PL_EXPR, HOT_PL_LIGHT, HOT_PL_AUTO, HOT_PL_VOLDOWN, HOT_PL_VOLUP, HOT_PL_VOLBAR };
static const RowHots PL_ROW = {HOT_PL_VOLDOWN, HOT_PL_VOLUP, HOT_PL_SLOWER, HOT_PL_FASTER, HOT_PL_EXPR, 0, 0};
#define PL_COVER_Y (HEADER_H + 30)
#define PL_COVER_H 390.0
#define PL_COVER_W 277.0
#define PL_INFO_Y (PL_COVER_Y + PL_COVER_H + 24)
#define PL_PROG_Y (PL_INFO_Y + 150)
#define PL_CTRL_Y (PL_PROG_Y + 154)   /* the big row's centre (its play disc clear of the progress band's repaint) */
#define PL_ROW2_Y (PL_CTRL_Y + 116)   /* (down to ~40 above the bottom: the status line went, 2026-11-04) */
static int pl_word(void) {   /* where it is: the sentence being heard, else Listen's place, else the page's top */
	if (cur_a >= 0) return cur_a;
	int w = lp_word();
	return w >= 0 ? w : page_first_word(rpage + 1);
}
static int sec_heard(void) {   /* the section of the sentence being heard (else the page's) */
	LayoutWord w;
	return lw(pl_word(), &w) ? sec_at(rchapter, w.blk) : sec_here();
}
/* the chapter's time played and left, to the nearest 30 s (the user, 2026-11-04: a time changing every sentence was
 * too many e-ink updates): the band is drawn again only when one of them changes (pl_key) */
static void pl_times(double *el, double *rem) {
	int nw = layout_nwords(rlay), w = pl_word();
	if (w < 0) w = 0;
	double wps = WPS * PLAYER_RATES[rs.rate];
	*el = 30 * floor(w / wps / 30 + 0.5), *rem = 30 * floor((nw - w) / wps / 30 + 0.5);
}
static long pl_shown = -1;   /* the times last drawn (pl_key) */
static long pl_key(void) {
	double el, rem;
	pl_times(&el, &rem);
	return (long)(el / 30) * 100000L + (long)(rem / 30) * 10 + rchapter % 10;
}
static void pl_draw_progress(void) {
	fill_rect(0, PL_PROG_Y - 6, DW, 80, WHITE);
	double el, rem;
	pl_times(&el, &rem);
	pl_shown = pl_key();
	progress_bar(MARGIN, PL_PROG_Y, DW - 2 * MARGIN, 14, el + rem > 0 ? el / (el + rem) : 0);
	char a[24], b[32], c[64];
	fmt_clock(el * 1000, a, sizeof(a));
	fmt_clock(rem * 1000, b + 1, sizeof(b) - 1), b[0] = '-';
	text_box(SANS, 9, MARGIN, PL_PROG_Y + 24, 200, 40, LEFT, DARK, a);
	text_box(SANS, 9, DW - MARGIN - 200, PL_PROG_Y + 24, 200, 40, RIGHT, DARK, b);
	/* the centre: how far into the book, or for a moment a note ("Bookmarked") or the voice's error (the player's
	 * status line at the bottom went, 2026-11-04: the sound-wave button opens the Voice panel) */
	const char *st = now_ms() < pl_note_until ? pl_note : tts_err;
	snprintf(c, sizeof(c), "%d%% of the book", (int)(book_frac() * 100 + 0.5));
	text_box(SANS, 9, MARGIN + 160, PL_PROG_Y + 24, DW - 2 * MARGIN - 320, 40, CENTRE, st[0] ? DARK : GRAY, st[0] ? st : c);
}
/* the light (the user, 2026-11-04: off while listening, to save battery; a widget at the top to adjust it): powerd's
 * flIntensity 0–flMaxIntensity (24 on the Basic). With "Dim while listening" (reader.conf's 9th field; "Off" until
 * 2026-11-13: now a slow fade to 1, statusrow.c light_mode) it is dimmed while
 * the player is open and the audio plays; its level comes back on a pause or a stop, while the Light panel is open,
 * and as the player goes (Read, ‹, the app closing: player_leave). pl_light_sync decides, at each of those */
#define LIGHT_X (DW - MARGIN - 34)
#define LIGHT_Y (HEADER_H / 2)   /* (in the header, where Read was: 2026-11-07) */
static int pl_light_saved = -1;   /* the level the player turned off (-1: it didn't) */
static void pl_dark_restore(void) { player_light_hold(0, &pl_light_saved, "listen"); }
/* the player's sides and bottom row (the user, 2026-11-04: Bookmark and Contents left of the cover; along the bottom
 * the volume, "like a progress bar with - and + buttons on each side", then the speed as one pill, then Voice) */
#define PL_SIDE_X (MARGIN + 34)
#define PL_SIDE_Y (PL_COVER_Y + 28)
#define PL_SIDE_GAP 100.0
/* Read Along (the user, 2026-11-07: "an open book button with 'Read' inside it on the right hand side of the cover art
 * under the brightness indicator", then: it says "Read\nAlong"): the page being read, the voice going on */
#define PL_BOOK_W 168.0
#define PL_BOOK_H 112.0
#define PL_BOOK_X ((DW + PL_COVER_W) / 4 + (DW - MARGIN) / 2)   /* (its centre: between the cover and the margin) */
#define PL_BOOK_Y (PLAYER_SIDE_TOP + PL_BOOK_H / 2)   /* (the right column's top) */
static void book_edge(double *pt, int k, double x, double y) { pt[2 * k] = x, pt[2 * k + 1] = y; }
static void pl_draw_readalong(void) {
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
	text_box(SEMI, 10.5, x0 + 8, y0 + 52, w - 16, 38, CENTRE, BLACK, "Along");
	hot(HOT_PL_READ, x0 - 14, y0 - 14, w + 28, h + 30, 16);
}
static int pl_open;   /* the player is open (perhaps under its panels) */
static int rz_dozing, rz_held;   /* its sleep screen is up; the power button is ours (reader_powerkey said) */
int reader_dozing(void) { return rz_dozing; }   /* (apps.h) */
static void rz_pk_sync(void) {   /* the power button: ours while the player is open and the voice reads, or the sleep screen is up */
	int want = (pl_open && listening == 1) || rz_dozing;
	if (!reader_powerkey || want == rz_held) return;
	rz_held = want;
	reader_powerkey(want);
}
static void pl_light_sync(void) {
	rz_pk_sync();
	if (rz_dozing) return;   /* (the sleep screen: off, rz_enter) */
	player_light_hold(rs.dark && pl_open && listening == 1 && top() != &light_screen, &pl_light_saved, "listen");
}
/* the paused player's own sleep (the user, 2026-11-04: paused 10 minutes, the Kindle sleeps) went 2026-11-21: one
 * sleep for everything, awake.c's. Saving a book (ofl) is a job there: keep_awake (tts_tick). Before any sleep: */
void reader_sleep_prep(void) {   /* (apps.h) the sleep screen closed (rz_leave gives the button back): the wake shows the player */
	if (top() == &reader_doze_screen) pop(), logm("listen: the sleep screen closed first: the wake shows the player");
	if (reader_powerkey && rz_held) rz_held = 0, reader_powerkey(0);
}
static void listen_bg_tick(void) { tts_poll(); ofl_tick(); }
static void player_draw(void) {
	clear_screen(WHITE);
	play_drawn = listening;
	header("", NULL, 0);   /* (the title drawn here; the header's indicator at the right, as in every app: 2026-11-13) */
	double dim_x = player_dim_button(rs.dark, HOT_PL_LIGHT);   /* (Playback Dimming, in the header) */
	double auto_x = player_auto_button(HOT_PL_AUTO, dim_x);    /* (Auto Sleep beside it: player_ui.h) */
	player_header_title(rtitle[0] ? rtitle : "Listening", auto_x);
	/* the cover */
	if (pl_cover.px) {
		double cw = pl_cover.w / U, ch = pl_cover.h / U, x = (DW - cw) / 2, y = PL_COVER_Y + (PL_COVER_H - ch) / 2;
		image_draw(&pl_cover, (int)lround(X(x)), (int)lround(Y(y)));
		round_frame(x - 1, y - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else {
		double x = (DW - PL_COVER_W) / 2;
		round_rect(x, PL_COVER_Y, PL_COVER_W, PL_COVER_H, 10, WHITE);
		round_frame(x, PL_COVER_Y, PL_COVER_W, PL_COVER_H, 10, 3, BLACK);
		text_wrap(SEMI, 14, x + 20, PL_COVER_Y + 40, PL_COVER_W - 40, 7, 0, CENTRE, BLACK, rtitle);
	}
	pl_draw_readalong();
	/* the title, the author, the chapter */
	text_box(BOLD, 14, MARGIN, PL_INFO_Y, DW - 2 * MARGIN, 52, CENTRE, BLACK, rtitle);
	if (reader_author[0]) text_box(SANS, 10.5, MARGIN, PL_INFO_Y + 50, DW - 2 * MARGIN, 40, CENTRE, DARK, reader_author);
	int s = sec_heard();
	const char *ct = s >= 0 ? toc[s].title : "";
	char cb[96];
	if (!ct[0]) snprintf(cb, sizeof(cb), "Section %d of %d", rchapter + 1, nchapters), ct = cb;
	text_box(SEMI, 10.5, MARGIN, PL_INFO_Y + 92, DW - 2 * MARGIN, 44, CENTRE, BLACK, ct);
	pl_draw_progress();
	/* ⏮ 30 ⏯ 30 ⏭ */
	static const PlayerHots TH = {HOT_PL_PREVCH, HOT_PL_BACK30, HOT_PL_PLAY, HOT_PL_FWD30, HOT_PL_NEXTCH, 30, 30};
	player_transport(PL_CTRL_Y, listening, BLACK, &TH);
	if (listening == 1 && reader_powerkey) player_power_tab("LOCK");   /* (the power button: the sleep screen now; 2026-11-13) */
	/* Bookmark and Contents | Bookmarks: left of the cover (the light is on its right) */
	player_contents_icon(PL_SIDE_X, PL_SIDE_Y, HOT_PL_MARKS);
	player_bookmark_icon(PL_SIDE_X, PL_SIDE_Y + PL_SIDE_GAP, HOT_PL_MARK);   /* a ribbon with a + in it: add a bookmark */
	/* the bottom row: the volume, the speed, the Voice panel */
	bottom_row(PL_ROW2_Y, &PL_ROW);
}
/* 30 s back or on, at the speed: that many words, to a sentence's start */
static int sentence_start_from(int w, int dir) {
	LayoutWord x, p;
	int nw = layout_nwords(rlay);
	if (w < 0) w = 0;
	if (w >= nw) w = nw - 1;
	if (dir < 0) {
		while (w > 0 && lw(w - 1, &p) && lw(w, &x) && p.blk == x.blk && !ends_sentence(p.s, x.s)) w--;
	} else {
		while (w < nw - 1 && lw(w - 1, &p) && lw(w, &x) && p.blk == x.blk && !ends_sentence(p.s, x.s)) w++;
	}
	return w;
}
static void pl_go(int w) {   /* listen from word W (starting the voice if it was stopped) */
	if (w < 0) return;
	if (listening) { listen_restart(w); return; }
	lp_set(w), lp_view = rpage + 1;
	LayoutWord x;
	if (lw(w, &x)) set_page(x.page - 1);
	lp_view = rpage + 1;
	listen_start();
}
static void pl_note_set(const char *s) {
	snprintf(pl_note, sizeof(pl_note), "%s", s);
	pl_note_until = now_ms() + 3000;
}
/* bookmarks: KAPPS_HOME/books/SHA.marks, a line each: CH \t BLK \t WI \t WHEN \t SNIPPET \t NOTE (the note typed on its
 * card: here since 2026-11-29, in Journal until then) */
static void marks_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.marks", kapps_home, rsha); }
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
	if (w < 0 || !rsha[0]) return;
	int keep_ch = lp_ch, keep_b = lp_blk, keep_w = lp_wi;
	lp_set(w);
	char snip[90] = "", p[1400];
	LayoutWord x;
	for (int i = w; lw(i, &x) && strlen(snip) < 60; i++) {
		if (!said(&x)) continue;
		if (snip[0] && x.gap) strncat(snip, " ", sizeof(snip) - strlen(snip) - 1);
		strncat(snip, x.s, sizeof(snip) - strlen(snip) - 1);
	}
	for (char *c = snip; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
	books_dir();
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%d\t%d\t%d\t%ld\t%s\n", lp_ch, lp_blk, lp_wi, (long)time(NULL), snip), fclose(f);
	logm("listen: bookmark at chapter %d block %d", lp_ch + 1, lp_blk);
	int m_ch = lp_ch, m_blk = lp_blk, m_wi = lp_wi;
	lm_ch = m_ch, lm_blk = m_blk, lm_wi = m_wi;
	lp_ch = keep_ch, lp_blk = keep_b, lp_wi = keep_w;
	if (cur_a >= 0) lp_set(cur_a);
	pl_note_set("Bookmarked");
	if (rz_dozing) player_doze_note("Bookmarked");
	else if (ask) {   /* (the card: "Bookmarked at" the section) */
		char sec[300];
		rz_section(sec, sizeof(sec));
		player_mark_card(sec, reader_listen_state, reader_listen_toggle, mark_undo, mark_note);
	}
}
int reader_bookmark_now(int dry) {   /* (apps.h) Listen's place now (the power button's screenshot): 1 there is one */
	if (!rdir[0] || tts_h.rfd < 0 || !rsha[0] || pl_word() < 0) return 0;
	if (!dry) bookmark_add(0);
	return 1;
}
/* ⏯ and the skips, tapped on the screen (the player's, its sleep screen's): a short sound with each (rossini-tts'
 * `click`; the user, 2026-11-13: "when I tap the screen I don't get any audio feedback"; not the headphones' buttons) */
static int sentence_start_from(int w, int dir);
static void pl_go(int w);
static void pl_toggle_tap(void) {
	int was = listening == 1;
	if (!listening) listen_start();
	else listen_pause(listening == 1);
	if (listening) tts_send("click %s", was ? "pause" : "play");
}
static void pl_skip_tap(int d, int secs) {   /* D: 1 on, -1 back; SECS of the voice at this speed (by words) */
	int nw = layout_nwords(rlay), n = (int)(secs * WPS * PLAYER_RATES[rs.rate]), w = pl_word() + d * n;
	if (w < 0) w = 0;
	if (w >= nw) {
		if (rchapter + 1 < nchapters) { open_chapter(rchapter + 1, 0, -1); if (!listening) listen_start(); save_state(); }
	} else pl_go(sentence_start_from(w, d < 0 ? -1 : 1));
	if (listening) tts_send("click %s", d > 0 ? "fwd" : "back");
}
static void player_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (volume_tap(e, PL_ROW2_Y, &PL_ROW)) return;
	int nw = layout_nwords(rlay);
	switch (e->hot) {
	case HOT_BACK:
		if (pl_from_books) { pl_from_books = 0; pop(); pop(); }   /* (to the Library: leaving the Reader stops it) */
		else pop();
		return;
	case HOT_PL_READ: pl_from_books = 0; pop(); return;   /* (the page being read; the voice goes on) */
	case HOT_PL_PLAY: pl_toggle_tap(); break;
	case HOT_PL_BACK30: case HOT_PL_FWD30: pl_skip_tap(e->hot == HOT_PL_FWD30 ? 1 : -1, 30); break;
	case HOT_PL_PREVCH: case HOT_PL_NEXTCH: {   /* by sections (2026-11-08: in a one-chapter book ⏮ went to its start) */
		int fwd = e->hot == HOT_PL_NEXTCH, secs = has_sections(), s = !secs ? -1 : fwd ? sec_next() : sec_prev();
		if (s >= 0) go_section(s);
		else {   /* (no sections: this chapter's start, or the one before if near it; the next) */
			int ch = fwd ? rchapter + 1 : !secs && pl_word() <= nw / 20 && rchapter > 0 ? rchapter - 1 : rchapter;
			if ((fwd && secs) || ch >= nchapters) break;
			open_at(ch, 0);
			save_state();
			if (listening) listen_from_page();
		}
		if (!listening) listen_start();
		break;
	}
	case HOT_PL_SLOWER: listen_rate(-1); break;
	case HOT_PL_FASTER: listen_rate(1); break;
	case HOT_PL_EXPR: push(&voice_screen); return;
	case HOT_PL_MARK: bookmark_add(1); break;
	case HOT_PL_MARKS: push(&marks_screen); return;
	case HOT_PL_AUTO: player_auto_tap(); return;   /* Auto Sleep, on or off */
	case HOT_PL_LIGHT:   /* Dim while listening, on or off */
		rs.dark = !rs.dark, save_settings();
		logm("listen: dim while listening %s", rs.dark ? "on" : "off");
		pl_light_sync();
		redraw(RD_FAST);
		return;
	default: return;
	}
	redraw(RD_FAST);
}
static void player_tick(void) {
	player_screen.tick_ms = listen_tick_ms();
	tts_poll();
	out_card_check();
	if (top() != &player_screen) return;
	if (play_stale()) { logm("listen: the button showed %d, now %d", play_drawn, listening); redraw(RD_FAST); return; }
	if (player_dirty && !redraw_pending()) {   /* (a new sentence: the progress, a small GL16, if its 30 s moved) */
		player_dirty = 0;
		if (pl_key() != pl_shown) {
			pl_draw_progress();
			update(drect(0, PL_PROG_Y - 6, DW, 80), WF_GL16, 0);
		}
	}
	static int was_note;
	int note = now_ms() < pl_note_until;
	if (note != was_note && !redraw_pending()) {
		was_note = note;
		pl_draw_progress();
		update(drect(0, PL_PROG_Y - 6, DW, 80), WF_GL16, 0);
	}
}
static void player_enter(void) {
	pl_from_books = pl_from_books_next, pl_from_books_next = 0;
	pl_open = 1;
	pl_light_sync();
	if (reader_cover[0]) pl_cover = image_load(reader_cover, px(PL_COVER_W), px(PL_COVER_H));
	player_screen.tick_ms = 200;
	if (!listening) listen_start();
}
static void player_leave(void) { gray_free(&pl_cover); pl_open = 0; pl_dark_restore(); rz_pk_sync(); }
static void player_resume(void) { player_dirty = 0; }   /* (back from Bookmarks or Light) */
static Screen player_screen = {.name = "player", .enter = player_enter, .draw = player_draw, .event = player_event,
			       .tick = player_tick, .leave = player_leave, .resume = player_resume};

/* ---- Listen's sleep screen (2026-11-13; the user: "the UI adjustments should be universal now across our listening
 * experience"): as Podcasts' and Audiobooks' (player_ui.c's): while the voice reads, the power button is ours
 * (reader_powerkey) and a press opens this: the three small buttons, the book's cover full width, the section, WAKE.
 * Power there: always back to the player. Paused, the button is powerd's: the Kindle sleeps. The light: off here; on
 * leaving, dimmed again (Dim while listening, still reading) or back up. */
enum { HOT_RZ_BACK = 1, HOT_RZ_PLAY, HOT_RZ_FWD };
static Gray rz_art;
static int rz_shown = -1;
Screen reader_doze_screen;
static const char *rz_section(char *b, size_t n) {
	int s = sec_heard();
	if (s >= 0 && toc[s].title[0]) snprintf(b, n, "%s", toc[s].title);
	else snprintf(b, n, "Section %d of %d", rchapter + 1, nchapters);
	return b;
}
static void rz_draw(void) {
	clear_screen(WHITE);
	double side = player_doze_side();
	if (!rz_art.px && reader_cover[0]) rz_art = image_load(reader_cover, px(DW), px(side));
	if (rz_art.px) image_draw(&rz_art, (int)lround(X((DW - rz_art.w / U) / 2)), (int)lround(Y(PLAYER_DZ_TOP + (side - rz_art.h / U) / 2)));
	else text_wrap(SEMI, 18, MARGIN + 30, PLAYER_DZ_TOP + side / 3, DW - 2 * MARGIN - 60, 5, 0, CENTRE, BLACK, rtitle);
	char sec[300];
	player_doze_lines(rtitle, rz_section(sec, sizeof(sec)));
	player_doze_buttons(listening == 1, HOT_RZ_BACK, PLAYER_DZ_SKIP_MS / 1000, PLAYER_DZ_SKIP_MS / 1000);
	rz_shown = listening * 32 + player_doze_noting();
}
static void rz_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_RZ_PLAY) pl_toggle_tap();
	else if (e->hot == HOT_RZ_BACK || e->hot == HOT_RZ_FWD) pl_skip_tap(e->hot == HOT_RZ_FWD ? 1 : -1, PLAYER_DZ_SKIP_MS / 1000);
	else return;
	redraw(RD_FAST);
}
static void rz_tick(void) {   /* (the headphones' buttons: ⏯ as it is now; the voice stopped: back to the player) */
	listen_bg_tick();
	if (!listening) { pop(); return; }
	if (rz_shown != listening * 32 + player_doze_noting() && !redraw_pending()) redraw(RD_FAST);
}
static void rz_enter(void) {
	rz_dozing = 1;
	light_mode(LIGHT_OFF, "listen's sleep screen");
	rz_pk_sync();
	logm("listen: the sleep screen");
}
static void rz_leave(void) {
	rz_dozing = 0;
	gray_free(&rz_art);
	pl_light_saved = -1;   /* (from off: to 1 if it still reads with Dim while listening, else back to the level) */
	if (rs.dark && pl_open && listening == 1) pl_light_saved = 1, light_mode(LIGHT_DIM, "listen's sleep screen over");
	else light_mode(LIGHT_NORMAL, "listen's sleep screen over");
	rz_pk_sync();
	logm("listen: the sleep screen: over");
}
Screen reader_doze_screen = {.name = "listen_sleep", .enter = rz_enter, .leave = rz_leave, .draw = rz_draw, .event = rz_event,
			     .tick = rz_tick, .tick_ms = 500};
/* main.c's `powerkey` line while it's ours (reader_powerkey): the sleep screen from the player while the voice reads;
 * back from it, always; paused (a press just after the pause): the Kindle sleeps */
void (*reader_powerkey)(int on);
void reader_power_key(void) {
	if (rz_dozing) {
		if (top() != &reader_doze_screen) return;
		logm("listen: power button: back to the player");
		pop();
		redraw(RD_FLASH);
		return;
	}
	if (listening != 1 || !pl_open) {
		awake_sleep("listen", "power button, not reading");
		return;
	}
	logm("listen: power button: the sleep screen");
	while (top() && top()->overlay) pop();
	if (top() != &player_screen) return;
	push(&reader_doze_screen);
	redraw(RD_FLASH);
}

/* ---- Contents | Bookmarks (the user, 2026-11-04: the list button "should be a table of contents button … alternate
 * between viewing saved bookmarks or seeing the table of contents"): two tabs. Contents: the book's chapters (the one
 * playing marked), a tap plays from that chapter's start; Bookmarks: newest first, a tap plays from there, ✕ removes */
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
static int mk_armed = -1;   /* the bookmark whose × was tapped once: "Delete?" (no single-tap delete: the user's rule, 2026-11-13) */
enum { HOT_MK_TAB0 = 900, HOT_CT0 = 1000 };
static void contents_draw(void) {
	if (!ntoc) { text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "This book has no table of contents."); return; }
	int pages = (ntoc + CT_PER - 1) / CT_PER, cur = sec_heard();
	if (mk_page >= pages) mk_page = pages - 1;
	for (int k = 0; k < CT_PER; k++) {
		int i = mk_page * CT_PER + k;
		if (i >= ntoc) break;
		TocE *t = &toc[i];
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
	int n = mk_tab ? nmk : ntoc, per = mk_tab ? MK_PER : CT_PER;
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
		const char *ct = mk[i].ch >= 0 ? sec_title_at(mk[i].ch, mk[i].blk) : "";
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
		if (i == mk_armed) {
			round_rect(DW - MARGIN - 130, y + 14, 130, MK_ROW - 36, (MK_ROW - 36) / 2, BLACK);
			text_box(SEMI, 9.5, DW - MARGIN - 130, y + 14, 130, MK_ROW - 36, CENTRE, WHITE, "Delete?");
		} else text_box(SEMI, 13, DW - MARGIN - 60, y, 60, MK_ROW - 8, CENTRE, BLACK, "×");
		/* (armed: the tap is the pill, all of it: its left 50 were the row's until 2026-11-15, and played the bookmark) */
		hot(300 + i, MARGIN - 10, y, DW - 2 * MARGIN - (i == mk_armed ? 130 : 70), MK_ROW - 6, 12);
		if (i == mk_armed) hot(600 + i, DW - MARGIN - 130, y + 14, 130, MK_ROW - 36, (MK_ROW - 36) / 2);
		else hot(600 + i, DW - MARGIN - 70, y, 80, MK_ROW - 6, 12);
		hline(MARGIN, DW - MARGIN, y + MK_ROW - 3, 1, LIGHT);
	}
	pager(PAGER_Y, mk_page, pages);
}
static void marks_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (mk_armed >= 0 && e->hot != 600 + mk_armed) { mk_armed = -1, redraw(RD_FAST); return; }   /* (another tap disarms it, and does nothing else) */
	int pages = mk_pages();
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_MK_TAB0 || e->hot == HOT_MK_TAB0 + 1) { mk_tab = e->hot - HOT_MK_TAB0, mk_page = 0; redraw(RD_FAST); return; }
	if (e->hot >= HOT_CT0 && e->hot < HOT_CT0 + ntoc) {   /* a section: play from its heading */
		int i = e->hot - HOT_CT0;
		if (toc[i].chapter < 0) return;
		pop();
		jump_mark();
		go_section(i);
		if (!listening) listen_start();
		else if (listening == 2) listen_pause(0);   /* (a section tapped: play from it) */
		redraw(RD_FAST);
		return;
	}
	if (pager_event(e, &mk_page, pages, PG_WRAP | PG_TAPS)) return;
	if (e->hot >= 600 && e->hot < 600 + nmk) {   /* remove: a second tap */
		int i = e->hot - 600;
		if (mk_armed != i) { mk_armed = i; redraw(RD_FAST); return; }
		mk_armed = -1;
		logm("listen: a bookmark deleted (chapter %d block %d)", mk[i].ch + 1, mk[i].blk);
		memmove(&mk[i], &mk[i + 1], sizeof(mk[0]) * (size_t)(nmk - i - 1));
		nmk--;
		marks_save();
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= 300 && e->hot < 300 + nmk) {   /* play from it */
		int i = e->hot - 300;
		pop();
		if (mk[i].ch != rchapter && mk[i].ch >= 0 && mk[i].ch < nchapters) {
			if (listening) listen_stop();
			open_chapter(mk[i].ch, 0, mk[i].blk);
			save_state();
		}
		lp_ch = mk[i].ch, lp_blk = mk[i].blk, lp_wi = mk[i].wi;
		pl_go(lp_word());
		if (listening == 2) listen_pause(0);   /* (a bookmark tapped: play from it) */
		redraw(RD_FAST);
	}
}
static void marks_enter(void) {
	marks_load();
	mk_armed = -1;
	mk_page = 0;
	if (!mk_tab && sec_heard() > 0) mk_page = sec_heard() / CT_PER;   /* (Contents: open at the section playing) */
}
static Screen marks_screen = {.name = "contents", .enter = marks_enter, .draw = marks_draw, .event = marks_event,
			      .tick = listen_bg_tick, .tick_ms = 200};

/* a headphone button (rossini-tts's `button N`, AVRCP through acsbtfd's broadcast; 2026-11-04): Play (0) toggles
 * play/pause, or starts at Listen's place; Pause (1) pauses, Stop (2) pauses (never loses the place); Next (3) and
 * Previous (4) skip 30 s, as the player's buttons do. On the page or in the player alike */
static void listen_button(int code) {
	if (!rossini_awake()) { logm("listen: headphone button %d: the Kindle sleeps: nothing", code); return; }   /* (as Audiobooks') */
	logm("listen: headphone button %d", code);
	if (code == 0) {
		if (!listening) listen_start();
		else listen_pause(listening == 1);
	} else if (code == 1 || code == 2) listen_pause(1);
	else if ((code == 3 || code == 4) && rlay) {
		int nw = layout_nwords(rlay), d = code == 3 ? 1 : -1, w = pl_word() + d * (int)(30 * WPS * PLAYER_RATES[rs.rate]);
		if (w < 0) w = 0;
		if (w >= nw) w = nw - 1;
		pl_go(sentence_start_from(w, d));
	} else return;
	if (top() == &player_screen || top() == &reader_screen) redraw(RD_FAST);
}

/* ---- Light: a panel by the player's light icon: − level +, and "Dim while listening" ------------------------------ */
static LightCard light_card(void) {   /* (Dim while listening: the player's only) */
	return (LightCard){.y = LIGHT_Y + 46, .off_while = pl_open ? &rs.dark : NULL, .changed = save_settings, .saved = &pl_light_saved};
}
static Rect light_area(void) { LightCard c = light_card(); return light_card_area(&c); }
static void light_draw(void) { LightCard c = light_card(); light_card_draw(&c); }
static void light_event(const Ev *e) {
	LightCard c = light_card();
	if (!light_card_event(&c, e)) pop();   /* (outside: closed) */
}
static void light_enter(void) { pl_light_sync(); light_card_open(); }   /* (on while it's open: what's adjusted is seen) */
static void light_leave(void) { pl_light_sync(); }   /* (pop: the player is on top again) */
static Screen light_screen = {.name = "light", .enter = light_enter, .leave = light_leave, .draw = light_draw,
			      .event = light_event, .overlay = 1, .area = light_area, .tick = listen_bg_tick, .tick_ms = 200};

/* ---- the Voice panel (the user, 2026-11-04: "an expressiveness button that opens a modal with all our settings. Use
 * an icon for it"; then, simpler: "remove the presets and have Narrator and Character with an option for Joanna | Salli
 * with a (deep) checkbox. Expressive can be a check mark too that enables or disables the majority of the modal"; the
 * speed is the player's): its icon is a sound wave in a rounded square, on the player's second row and the Reader's
 * player panel; the voice name opens it too. Expressive (a checkbox), then Narrator and Characters, each Joanna | Salli
 * and Deep. Off, Expressive greys out what needs it (the characters, Deep: the engine reads as it is, our pitch
 * processing off); the narrator's voice stays. A change re-reads from the sentence being heard, with a new voice
 * program when the voices it needs changed */
static void voice_icon_button(int id, double x, double y, double s) {
	round_frame(x, y, s, s, 16, 2.5, BLACK);
	icon_wave(x + s / 2, y + s / 2, s, BLACK);
	hot(id, x - 6, y - 6, s + 12, s + 12, 18);
}
#define VP_X 26.0
#define VP_W (DW - 2 * VP_X)
#define VP_ROW 100.0
/* with the Studio's voices to choose (2026-11-09) the panel is taller, whichever is chosen (an overlay keeps its area):
 * Voices Studio | Kindle on top, and under Characters the book's Offline row and a line of status */
#define VP_H (92 + (studio_here() ? 4 * VP_ROW + 170 : 3 * VP_ROW) + 8)
#define VP_Y ((DH - VP_H) / 2)
enum { HOT_VP_EXPR = 1, HOT_VP_NAR0, HOT_VP_NAR1, HOT_VP_NDEEP, HOT_VP_CHR0, HOT_VP_CHR1, HOT_VP_CDEEP, HOT_VP_SHEET,
       HOT_VP_SRC0, HOT_VP_SRC1, HOT_VP_NPICK, HOT_VP_CPICK, HOT_VP_SAVE, HOT_VP_DEL };
static Rect voice_area(void) { return drect(VP_X - 8, VP_Y - 8, VP_W + 16, VP_H + 16); }
static void vp_check(int id, double x, double y, double h, int on, int live, const char *label, double lw) {
	double bs = 44, by = y + (h - bs) / 2;
	int g = live ? BLACK : LIGHT;
	round_rect(x, by, bs, bs, 8, on ? g : WHITE);
	round_frame(x, by, bs, bs, 8, 3, g);
	if (on) line(x + 10, by + 23, x + 19, by + 32, 5, WHITE), line(x + 19, by + 32, x + 35, by + 13, 5, WHITE);
	text_box(SEMI, 10, x + bs + 14, y, lw, h, LEFT, live ? BLACK : GRAY, label);
	if (live) hot(id, x - 10, y, bs + 14 + lw + 10, h, 12);
}
static void vp_voices(int hot0, double x, double y, double w, double h, int sel, int live) {   /* Joanna | Salli */
	static const char *L[] = {"Joanna", "Salli"};
	int n = salli_here() ? 2 : 1;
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
	text_box(SEMI, 10.5, x + 30, y, w - 90, h, LEFT, live ? BLACK : GRAY, st_name(voice));
	line(x + w - 40, y + h / 2 - 11, x + w - 29, y + h / 2, 4, g), line(x + w - 29, y + h / 2, x + w - 40, y + h / 2 + 11, 4, g);
	if (live) hot(id, x, y, w, h, h / 2);
}
static void fmt_mb(long kb, char *o, size_t n) {
	if (kb >= 1000 * 1024) snprintf(o, n, "%.1f GB", kb / 1048576.0);
	else snprintf(o, n, "%ld MB", kb < 1024 ? (kb > 0) : (kb + 512) / 1024);
}
static int vp_pct(void) { return (int)(ofl_frac() * 100); }
static long vp_shown = -1;   /* what the Offline row last showed (vp_key): the tick redraws on a change */
static long vp_key(void) { return ofl.on + 2 * (ofl.note[0] != 0) + 4 * (st_up == 0) + 8 * ofl_all() + 16 * (long)vp_pct() + 4096 * (ofl.kb / 1024 + 1); }
static void voice_draw(void) {
	int here = studio_here(), st = studio_on(), on = rs.expr;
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
	if (st) vp_pick(HOT_VP_NPICK, cx, y, rx - cx, h, stv.nar, 1);
	else {
		vp_voices(HOT_VP_NAR0, cx, y, sw, h, narrator(), 1);
		vp_check(HOT_VP_NDEEP, rx - dw + 6, y, h, rs.ndeep, on, "Deep", dw - 64);
	}
	y += VP_ROW;
	text_box(SEMI, 10, lx, y, 170, h, LEFT, on ? DARK : LIGHT, "Characters");
	if (st) vp_pick(HOT_VP_CPICK, cx, y, rx - cx, h, stv.chr, on);
	else {
		vp_voices(HOT_VP_CHR0, cx, y, sw, h, chr_base(), on);
		vp_check(HOT_VP_CDEEP, rx - dw + 6, y, h, rs.cdeep, on, "Deep", dw - 64);
	}
	if (!here) return;
	y += VP_ROW;
	hline(lx, rx, y - 18, 1.5, LIGHT);
	vp_shown = vp_key();
	char t[200], mb[24] = "";
	if (ofl.kb > 0) fmt_mb(ofl.kb, mb, sizeof(mb));
	if (!st) {
		text_wrap(SANS, 9.5, lx, y + 6, rx - lx, 3, 0, LEFT, GRAY,
			  "The Kindle's own voices: no Wi-Fi needed. They also read whatever the Studio can't be reached for.");
		return;
	}
	/* Offline: Save this book | Pause, Delete (twice); under it how far it is */
	text_box(SEMI, 10, lx, y, 170, h, LEFT, DARK, "Offline");
	int all = ofl_all(), del = !ofl.on && (all || ofl.kb > 0 || ofl_frac() > 0);
	double bw = rx - cx, dwid = del && !all ? 178 : 0;
	if (!all) button(HOT_VP_SAVE, cx, y, bw - (dwid ? dwid + 12 : 0), h, ofl.on ? "Pause saving" : ofl_frac() > 0 ? "Save the rest" : "Save this book", !ofl.on);
	if (del) button(HOT_VP_DEL, all ? cx : rx - dwid, y, all ? bw : dwid, h, all ? "Delete saved audio" : "Delete", 0);
	if (ofl.on) snprintf(t, sizeof(t), "Saving for offline: %d%%%s%s. Keep the book open; listening is fine.", vp_pct(), ofl.note[0] ? ", " : "", ofl.note);
	else if (all) snprintf(t, sizeof(t), "Saved%s%s: this book plays without Wi-Fi, at any speed.", mb[0] ? ", " : "", mb);
	else if (ofl.note[0] && strcmp(ofl.note, "Saved")) snprintf(t, sizeof(t), "Saving stopped: %s.", ofl.note);
	else if (ofl_frac() > 0) snprintf(t, sizeof(t), "%d%% saved%s%s. The rest is read over Wi-Fi.", vp_pct(), mb[0] ? ", " : "", mb);
	else if (st_up == 0) snprintf(t, sizeof(t), "The Studio isn't answering: the Kindle's voice reads for now.");
	else if (!st_kokoro(stv.nar) || (on && !st_kokoro(stv.chr)))
		snprintf(t, sizeof(t), "A cloned voice takes the Studio longer to make: save the book to listen without waits.");
	else snprintf(t, sizeof(t), "Read over Wi-Fi%s%s%s. A saved book plays without it.", mb[0] ? " (" : "", mb, mb[0] ? " kept)" : "");
	text_wrap(SANS, 9.5, lx, y + h + 22, rx - lx, 2, 0, LEFT, GRAY, t);
}
static void vp_du(int status, const char *out, void *ctx) {   /* the saved audio's size */
	(void)status, (void)ctx;
	ofl.kb = out ? atol(out) : 0;
	if (top() == &voice_screen && !redraw_pending() && vp_key() != vp_shown) redraw(RD_FAST);
}
static void voice_enter(void) {
	if (!studio_here() || !rsha[0]) return;
	char c[1500];
	snprintf(c, sizeof(c), "du -sk '%s/voice/%s' 2>/dev/null | cut -f1", kapps_home, rsha);
	spawn(c, vp_du, NULL);
}
static void voice_tick(void) {
	listen_bg_tick();
	if (top() == &voice_screen && studio_here() && vp_key() != vp_shown && !redraw_pending()) redraw(RD_FAST);
}
static void ofl_del_yes(void *ctx) { (void)ctx; ofl_delete(); redraw(RD_FAST); }
static void voice_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot, was2 = dialog_voice2(), wasn = narrator(), wasc = chr_base(), wasst = studio_on();
	if (h == HOT_VP_EXPR) rs.expr = !rs.expr;
	else if (h == HOT_VP_NAR0 || h == HOT_VP_NAR1) rs.voice = h - HOT_VP_NAR0;
	else if (h == HOT_VP_CHR0 || h == HOT_VP_CHR1) rs.chr = h - HOT_VP_CHR0;
	else if (h == HOT_VP_NDEEP) rs.ndeep = !rs.ndeep;
	else if (h == HOT_VP_CDEEP) rs.cdeep = !rs.cdeep;
	else if (h == HOT_VP_SRC0 || h == HOT_VP_SRC1) stv.on = h == HOT_VP_SRC0, save_stv();
	else if (h == HOT_VP_NPICK || h == HOT_VP_CPICK) { pick_who = h == HOT_VP_CPICK; push(&pick_screen); return; }
	else if (h == HOT_VP_SAVE) {
		if (ofl.on) ofl_stop(1);
		else ofl_start();
		redraw(RD_FAST);
		return;
	} else if (h == HOT_VP_DEL) {
		ui_confirm(e->y, "Delete saved audio?", "The book will stream over Wi-Fi again.", "Delete", ofl_del_yes, NULL);
		return;
	} else if (h == HOT_VP_SHEET) return;
	else { pop(); return; }   /* (outside: closed) */
	if (h == HOT_VP_EXPR && studio_on()) ofl_stop(0);   /* (the pieces are cut differently: another line of the .voice file) */
	if (dialog_voice2() != was2 || narrator() != wasn || (dialog_voice2() && chr_base() != wasc) || studio_on() != wasst) voice_changed();
	else {
		save_settings();
		if (h == HOT_VP_EXPR) ofl_load();
		if (listening) listen_restart(cur_a >= 0 ? cur_a : page_first_word(rpage + 1));
	}
	redraw(RD_FAST);
}
static Screen voice_screen = {.name = "voice", .enter = voice_enter, .draw = voice_draw, .event = voice_event, .overlay = 1,
			      .area = voice_area, .tick = voice_tick, .tick_ms = 200};

/* ---- one of the Studio's voices picked (2026-11-09): a full screen (the user: "have the voice selector take up the
 * full screen as there are quite a few options"), the Studio's own list (pv_load) in groups: the owner's cloned voices
 * first (three to a row, their names can be long), then British and American, men and women; the other languages on
 * the next page. The list is fetched again as the screen opens (once a minute at most) and drawn again if it changed.
 * A tap takes the voice AND speaks a sample in it (the user: "I'd like each voice to speak a sample while I tap on it
 * … so that I can really tell if it's something I like"): the same sentence for every voice, at the speed set, through
 * the voice program (started if it isn't running) as a `sayc` with no fallback (VOICE -1: a sample is that voice or
 * nothing, `nosay`). The screen stays open to try others; Done or ‹ goes back. A book being read aloud stops as the
 * screen opens and reads on, in the voice chosen, from the sentence it was at, when it closes (paused stays paused) */
#define PK_SAMPLE "It was the best of times, it was the worst of times, it was the age of wisdom, it was the age of foolishness."
#define PK_ID0 990000000   /* the samples' ids (the book's pieces are far below) */
static int pk_was, pk_n, pk_due = -1;   /* Listen's state as the screen opened; samples sent; a voice to sample at `ready` */
static char pk_note[120];
#define PK_CELL 52.0
#define PK_GAP 8.0
#define PK_LABEL 38.0
#define PK_NOTE 34.0
#define PK_TOP (HEADER_H + 10 + PK_NOTE)
#define PK_BOTTOM (DH - 84)
enum { HOT_PK_DONE = 1, HOT_KV0 = 2, HOT_PK0 = 10 };
static int pk_page, pk_pages = 1;
/* (2026-11-14, vibe code ticket #16: the Bot's read aloud, "allow all voices available like in read along") the picker
 * for another app: voice_pick. Its voice chosen (pk_ext_cur), the Kindle's own voices first ("kindle:joanna",
 * "kindle:salli", whichever are here), then the Studio's if its key is here; a tap calls pk_ext with the id (the app
 * speaks its own sample). Read Along's Listen isn't touched */
static void (*pk_ext)(const char *id);
static char pk_ext_cur[64], pk_ext_title[64];
static int pk_ext_studio;   /* (voice_pick_studio: the Studio's voices only, the Agent's Voice mode, 2026-11-30) */
static const char *const KV_ID[] = {"kindle:joanna", "kindle:salli"};
static double pv_fetched = -1e12;
/* the groups laid out page by page; DRAW: this page's drawn and its voices made tappable. Returns the pages; *SEL_PAGE
 * (if not NULL): the page with the voice chosen now */
static int pk_layout(int draw, int *sel_page) {
	const char *cur = pk_ext ? pk_ext_cur : pick_who ? stv.chr : stv.nar;
	double lx = MARGIN, w = DW - 2 * MARGIN, y = PK_TOP;
	int page = 0;
	if (!pv_loaded) pv_load();
	if (pk_ext && pk_ext_studio && !studio_here()) {
		if (draw) text_wrap(SANS, 9, lx, y + 10, w, 3, 0, LEFT, GRAY, "The Studio's voices need the Studio's key on this Kindle.");
		return 1;
	}
	if (pk_ext && !pk_ext_studio) {   /* the Kindle's own */
		double cw = (w - 3 * PK_GAP) / 4;
		if (draw) text_box(SEMI, 9, lx, y, w, PK_LABEL - 4, LEFT, DARK, "On this Kindle");
		y += PK_LABEL;
		for (int v = 0, c = 0; v < 2; v++) {
			char j[700], m[700];
			if (!voice_files(v, j, sizeof(j), m, sizeof(m)) && !getenv("KAPPS_PREVIEW")) continue;   /* (previews: both) */
			int sel = !strcmp(KV_ID[v], cur);
			double x = lx + c++ * (cw + PK_GAP);
			if (sel && sel_page) *sel_page = 0;
			if (!draw || pk_page != 0) continue;
			if (sel) round_rect(x, y, cw, PK_CELL, PK_CELL / 2, BLACK);
			else round_frame(x, y, cw, PK_CELL, PK_CELL / 2, 2.5, BLACK);
			text_box(sel ? SEMI : SANS, 10, x, y, cw, PK_CELL, CENTRE, sel ? WHITE : BLACK, VOICE_NAME[v]);
			hot(HOT_KV0 + v, x, y, cw, PK_CELL, PK_CELL / 2);
		}
		y += PK_CELL + PK_GAP + 4;
		if (!studio_here()) {
			if (draw)
				text_wrap(SANS, 9, lx, y + 10, w, 3, 0, LEFT, GRAY,
					  "The Studio's voices, as in Read Along, need the Studio's key on this Kindle.");
			return 1;
		}
	}
	for (int g = 0, i = 0; g < NPG; g++) {
		int n = 0;
		while (i + n < npv && pv[i + n].group == g) n++;
		if (!n && g != PG_MINE) continue;
		int cols = g == PG_MINE ? 3 : 4, rows = (n + cols - 1) / cols;
		double cw = (w - (cols - 1) * PK_GAP) / cols;
		/* a new page: the other languages start one; a group that doesn't fit whole here but would on a page of its
		 * own; and a group's label goes with its first row */
		double gh = PK_LABEL + (n ? rows * (PK_CELL + PK_GAP) - PK_GAP : 2 * PK_LABEL - 16);
		if (y > PK_TOP && (g == PG_ES || (y + gh > PK_BOTTOM && gh <= PK_BOTTOM - PK_TOP))) page++, y = PK_TOP;
		else if (y + PK_LABEL + PK_CELL > PK_BOTTOM) page++, y = PK_TOP;
		if (draw && page == pk_page) {
			text_box(SEMI, 9, lx, y, w, PK_LABEL - 4, LEFT, DARK, PG_LABEL[g]);
			if (g == PG_MINE && n) text_box(SANS, 8, lx + 200, y, w - 200, PK_LABEL - 4, RIGHT, GRAY, "Cloned on the Studio · slower to make");
		}
		y += PK_LABEL;
		if (!n) {   /* (no cloned voice in the Studio's list) */
			if (draw && page == pk_page)
				text_wrap(SANS, 9, lx, y - 6, w, 2, 0, LEFT, GRAY,
					  "None yet. A voice you clone in the Studio's Voices is listed here once the Studio shares it with this Kindle.");
			y += 2 * PK_LABEL - 16;
		}
		for (int r = 0; r < rows; r++) {
			if (y + PK_CELL > PK_BOTTOM) page++, y = PK_TOP;
			for (int c = 0; c < cols && r * cols + c < n; c++) {
				int k = i + r * cols + c, sel = !strcmp(pv[k].id, cur);
				if (sel && sel_page) *sel_page = page;
				if (!draw || page != pk_page) continue;
				double x = lx + c * (cw + PK_GAP);
				char nm[48];
				snprintf(nm, sizeof(nm), "%s", pv[k].name);
				fit_text(nm, sizeof(nm), sel ? SEMI : SANS, 10, cw - 28);
				if (sel) round_rect(x, y, cw, PK_CELL, PK_CELL / 2, BLACK);
				else round_frame(x, y, cw, PK_CELL, PK_CELL / 2, 2.5, BLACK);
				text_box(sel ? SEMI : SANS, 10, x, y, cw, PK_CELL, CENTRE, sel ? WHITE : BLACK, nm);
				hot(HOT_PK0 + k, x, y, cw, PK_CELL, PK_CELL / 2);
			}
			y += PK_CELL + PK_GAP;
		}
		i += n;
		y += 4;
	}
	return page + 1;
}
extern Screen app_info_screen;   /* (app_apps.c: an app's page in Apps) */
static void pv_got(int status, const char *out, void *ctx) {   /* the Studio's list is here (or isn't) */
	(void)out, (void)ctx;
	unsigned was = pv_sig;
	if (status != 0) { logm("listen: the Studio's voice list: not fetched (%d)", status); return; }
	pv_load();
	int mine = 0;
	for (int i = 0; i < npv; i++) mine += pv[i].group == PG_MINE;
	if (pv_sig != was) logm("listen: the Studio's voices: %d, %d of them cloned", npv, mine);
	if (pv_sig != was && top() == &app_info_screen) redraw(RD_FAST);   /* (an app's voice setting shows them) */
	if (pv_sig == was || top() != &pick_screen) return;
	pk_pages = pk_layout(0, NULL);
	if (pk_page >= pk_pages) pk_page = pk_pages - 1;
	redraw(RD_FAST);
}
static void pv_fetch(void) {
	if (!studio_here() || !st_key[0] || getenv("KAPPS_PREVIEW") || now_ms() - pv_fetched < 60000 || strchr(st_url, '\'')) return;
	char url[320], cmd[3400];
	snprintf(url, sizeof(url) - 8, "%s", st_url);
	char *sl = strrchr(url, '/');   /* …/v1/audio/speech → …/v1/audio/voices */
	if (!sl) return;
	strcpy(sl, "/voices");
	pv_fetched = now_ms();
	/* the key: in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "mkdir -p '%s/cache' && printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | "
		 "curl -sS -f -m 20 -H @- -o '%s/cache/studio-voices.json.tmp' '%s' 2>/dev/null && "
		 "mv '%s/cache/studio-voices.json.tmp' '%s/cache/studio-voices.json'", kapps_home, kapps_home, url, kapps_home, kapps_home);
	setenv("ST_KEY", st_key, 1);
	spawn(cmd, pv_got, NULL);
	unsetenv("ST_KEY");
}
/* (rossini.h) the Studio's voices for an app's voice setting (pyapp.c, kit.VoicePick): voice I's id and name, its
 * group's (MINE: a cloned voice); 0 past the last. The list as kept; studio_voices_fetch asks the Studio again (at
 * most once a minute) */
int studio_voice_at(int i, const char **id, const char **name, int *mine) {
	if (!pv_loaded) pv_load();
	if (i < 0 || i >= npv) return 0;
	*id = pv[i].id, *name = pv[i].name, *mine = pv[i].group == PG_MINE;
	return 1;
}
void studio_voices_fetch(void) { pv_fetch(); }
static void pk_sample(int k) {   /* voice K of the list speaks the sample */
	if (k < 0 || k >= npv) return;
	pk_note[0] = 0, pk_due = -1;
	if (!tts_spawn()) { snprintf(pk_note, sizeof(pk_note), "The voice program didn't start: no sample."); return; }
	if (!tts_ready) { pk_due = k; return; }   /* (its speed and volume are set at `ready`: then) */
	if (out_state == 0) snprintf(pk_note, sizeof(pk_note), "No headphones connected: nothing to hear %s with.", pv[k].name);
	else if (pv[k].group == PG_MINE) snprintf(pk_note, sizeof(pk_note), "%s: a cloned voice's first words take a few seconds.", pv[k].name);
	tts_send("stop");
	tts_send("sayc %d -1 1 1 1 0 %s 1.00 %s", PK_ID0 + pk_n++ % 1000000, pv[k].id, PK_SAMPLE);
	logm("listen: a sample of %s (%s)", pv[k].name, pv[k].id);
}
static void pk_ready(void) {   /* (the voice program said `ready`) */
	if (pk_due >= 0 && top() == &pick_screen) pk_sample(pk_due);
	pk_due = -1;
}
static void pk_nosay(void) {   /* (`nosay`: the Studio didn't give the sample) */
	if (top() != &pick_screen) return;
	snprintf(pk_note, sizeof(pk_note), "No sample: the Studio %s.", st_up == 0 ? "isn't answering" : "didn't give one");
	redraw(RD_FAST);
}
static void pick_enter(void) {
	pv_load();
	pv_fetch();
	int sp = 0;
	pk_pages = pk_layout(0, &sp);
	pk_page = sp < pk_pages ? sp : 0;
	pk_note[0] = 0, pk_due = -1;
	if (pk_ext) return;   /* (another app's: Listen as it is) */
	pk_was = listening;
	if (listening) listen_stop();   /* (the book waits: its place is the sentence it was at) */
}
static void pick_leave(void) {
	pk_due = -1;
	if (pk_ext) { pk_ext = NULL, pk_ext_studio = 0; return; }
	if (pk_n) tts_send("stop");   /* (a sample still being said) */
	int was = pk_was;
	pk_was = 0;
	if (!was || !rlay) return;
	listen_start();   /* (where it stopped, in the voice chosen) */
	if (was == 2) listen_pause(1);
}
static void pick_draw(void) {
	clear_screen(WHITE);
	header(pk_ext ? pk_ext_title : pick_who ? "The characters' voice" : "The narrator's voice", "Done", HOT_PK_DONE);
	text_box(SANS, 9, MARGIN, HEADER_H + 6, DW - 2 * MARGIN, PK_NOTE, LEFT, pk_note[0] ? BLACK : GRAY,
		 pk_note[0] ? pk_note : "Tap a voice to hear it and choose it.");
	pk_pages = pk_layout(1, NULL);
	if (pk_pages > 1) pager(DH - 76, pk_page, pk_pages);
}
static void pick_event(const Ev *e) {
	if (e->type == EV_SWIPE && pk_pages > 1 && (e->dir == 'l' || e->dir == 'r')) {
		pk_page = (pk_page + (e->dir == 'l' ? 1 : -1) + pk_pages) % pk_pages;
		redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK || e->hot == HOT_PK_DONE) { pop(); return; }
	if (e->hot == HOT_PREV || e->hot == HOT_NEXT) {
		pk_page = (pk_page + (e->hot == HOT_NEXT ? 1 : -1) + pk_pages) % pk_pages;
		redraw(RD_FAST);
		return;
	}
	if (pk_ext && ((e->hot >= HOT_KV0 && e->hot < HOT_KV0 + 2) || (e->hot >= HOT_PK0 && e->hot < HOT_PK0 + npv))) {
		snprintf(pk_ext_cur, sizeof(pk_ext_cur), "%s", e->hot < HOT_PK0 ? KV_ID[e->hot - HOT_KV0] : pv[e->hot - HOT_PK0].id);
		pk_ext(pk_ext_cur);   /* (the app's: kept, and a sample said) */
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= HOT_PK0 && e->hot < HOT_PK0 + npv) {   /* chosen, and heard (again, if it was the one chosen) */
		int k = e->hot - HOT_PK0;
		char *v = pick_who ? stv.chr : stv.nar;
		if (strcmp(v, pv[k].id)) snprintf(v, sizeof(stv.nar), "%s", pv[k].id), stv_changed();
		pk_sample(k);
		redraw(RD_FAST);
	}
}
static void pick_tick(void) {
	listen_bg_tick();
	static double next;
	if (!pk_auto || now_ms() < next) return;   /* (tests, KAPPS_READER_AUTO=pick: three voices tapped 2 s apart, then Done) */
	next = now_ms() + 2000;
	Ev e = {.type = EV_TAP, .hot = pk_auto > 3 ? HOT_PK_DONE : HOT_PK0 + (pk_auto - 1) * 5 % (npv ? npv : 1)};
	pk_auto = pk_auto > 3 ? 0 : pk_auto + 1;
	pick_event(&e);
}
static Screen pick_screen = {.name = "voice-pick", .enter = pick_enter, .leave = pick_leave, .draw = pick_draw,
			     .event = pick_event, .tick = pick_tick, .tick_ms = 200};
void voice_pick(const char *title, const char *cur, void (*chose)(const char *id)) {
	snprintf(pk_ext_title, sizeof(pk_ext_title), "%s", title);
	snprintf(pk_ext_cur, sizeof(pk_ext_cur), "%s", cur ? cur : KV_ID[0]);
	pk_ext = chose, pk_ext_studio = 0;
	push(&pick_screen);
}
void voice_pick_studio(const char *title, const char *cur, void (*chose)(const char *id)) {
	snprintf(pk_ext_title, sizeof(pk_ext_title), "%s", title);
	snprintf(pk_ext_cur, sizeof(pk_ext_cur), "%s", cur ? cur : "bm_george");
	pk_ext = chose, pk_ext_studio = 1;
	push(&pick_screen);
}
int studio_voice_key(const char **url, const char **key) {   /* the Studio's speech URL and key (0: no key here) */
	if (!studio_here()) return 0;
	*url = st_url, *key = st_key;
	return 1;
}
const char *voice_label(const char *id) {   /* a voice's name: "Joanna", or the Studio's for its id */
	if (!strcmp(id, KV_ID[1])) return VOICE_NAME[1];
	if (!strncmp(id, "kindle:", 7)) return VOICE_NAME[0];
	return st_name(id);
}

/* ---- No headphones (2026-11-07; the user: the headphones' battery ran out mid-story and the Reader went on
 * underlining in silence, "we don't have headphones connected and need a differentiated UI - perhaps one that can
 * switch us to the bluetooth app"): the Kindle Basic has no speaker. A card over the page or the player when Play has
 * nothing to play into, or the headphones went while playing (paused, rossini-tts holds the audio). Connect NAME (the
 * headphones last used: Bluetooth turned on first if it's off; reader_bt_connect), Bluetooth › (rossini's app, which
 * comes back here by itself when they connect), Not now (or a tap outside). After Play, Connect or Bluetooth › it plays
 * as soon as they connect (out_want); after "disconnected" alone it waits for Play */
static const OutCard OC = {.who = "listen", .paused = "Listening is paused. This Kindle plays only through Bluetooth headphones.",
			  .waiting = "This Kindle plays only through Bluetooth headphones. Listening starts when they connect.",
			  .lost = &out_lost, .want = &out_want, .asked = &out_asked};
static void out_card(int lost) {
	out_lost = lost;
	out_card_auto(&OC);
	if (top() == &audio_screen) { redraw(RD_FAST); return; }
	if (top() == &reader_screen || top() == &player_screen) {
		if (redraw_pending()) redraw_now(RD_FAST);   /* (what changed below first: a fresh overlay refreshes only itself) */
		push(&audio_screen);
	} else out_card_due = 1;   /* (a panel is open: the card when it closes, out_card_check) */
}
static Rect ac_area(void) { return out_card_area(); }
static int ac_shown;   /* the state last drawn: connecting, given up */
static void ac_draw(void) { ac_shown = out_card_look(&OC); out_card_draw(&OC); }
static void ac_event(const Ev *e) {
	out_card_event(&OC, e);
}
static void ac_tick(void) {
	listen_bg_tick();
	if (top() == &audio_screen && out_card_look(&OC) != ac_shown && !redraw_pending()) redraw(RD_FAST);
}
static Screen audio_screen = {.name = "no-headphones", .draw = ac_draw, .event = ac_event, .overlay = 1, .area = ac_area, .blur = 1,
			      .tick = ac_tick, .tick_ms = 500};
