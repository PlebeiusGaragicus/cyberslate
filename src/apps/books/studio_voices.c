/*
 * studio_voices.c — ABVStudio voice catalog cache, voice fetcher, and full-screen Studio voice picker.
 */
#include "reader_int.h"

/* the Studio's voices (docs/abvstudio-voice-api.md): ABVStudio's speech API reads the book over Wi-Fi in two of
 * Kokoro's voices (or cloned voices), the narrator's and the characters'; the Kindle's own (Joanna, Salli) say what
 * it can't get. Stored in books/reader-voice.conf (on, narrator, character). Fallback English voices list: */
RdStv rd_stv = {1, "bm_george", "bf_emma"};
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
 * it (e.g. mine:3f2a…): letters, digits and _ . : - (cyberslate-tts's voice_ok) */
int rd_st_id_ok(const char *v) {
	if (!*v || strlen(v) > 63) return 0;
	for (; *v; v++)
		if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') || (*v >= '0' && *v <= '9') || strchr("_.:-", *v))) return 0;
	return 1;
}
int rd_st_kokoro(const char *v) { return v[0] >= 'a' && v[0] <= 'z' && (v[1] == 'f' || v[1] == 'm') && v[2] == '_' && v[3]; }
/* the Studio's voices as it lists them: GET …/v1/audio/voices, cached in CYBERSLATE_HOME/cache/studio-voices.json and
 * refreshed when the picker opens (pv_fetch: curl, the key through the environment and stdin, never a command
 * line). {"data": [{"id", "name"?, "kind"?}]}: a cloned voice is one whose kind says so or whose id isn't Kokoro's
 * shape; its name is the list's. Without a list: the 28 English voices above. Japanese and Mandarin (j, z) are left
 * out: not installed on the Studio */
enum { PG_MINE, PG_BM, PG_BF, PG_AM, PG_AF, PG_ES, PG_FR, PG_HI, PG_IT, PG_PT, PG_OTHER, NPG };
static const char *PG_LABEL[NPG] = {"Your voices", "British · men", "British · women", "American · men", "American · women",
				    "Spanish", "French", "Hindi", "Italian", "Portuguese", "Other"};
static PVoice *pv;
static int npv, pv_loaded;
static unsigned pv_sig;   /* (the list's ids and names hashed: a fetch that changed nothing redraws nothing) */
static int pv_group(const char *id, const char *kind) {
	if ((kind && (strstr(kind, "clon") || !strcmp(kind, "mine"))) || !rd_st_kokoro(id)) return PG_MINE;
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
	if (g < 0 || !rd_st_id_ok(id)) return;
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
	else if (rd_st_kokoro(id)) snprintf(v->name, sizeof(v->name), "%s", id + 3), v->name[0] = (char)toupper((unsigned char)v->name[0]);
	else snprintf(v->name, sizeof(v->name), "%s", id);
	for (char *c = v->name; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
}
static int pv_cmp(const void *a, const void *b) {
	const PVoice *x = a, *y = b;
	if (x->group != y->group) return x->group - y->group;
	if (x->rank != y->rank) return x->rank - y->rank;
	return strcasecmp(x->name, y->name);
}
void rd_pv_load(void) {
	free(pv), pv = NULL, npv = 0, pv_loaded = 1;
	char p[1400], *b = malloc(65536);
	snprintf(p, sizeof(p), "%s/cache/studio-voices.json", cs_home);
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
const char *rd_st_name(const char *id) {   /* (a voice not in the list: its id, or Kokoro's name out of it) */
	static char own[48];
	if (!pv_loaded) rd_pv_load();
	for (int i = 0; i < npv; i++)
		if (!strcmp(pv[i].id, id)) return pv[i].name;
	if (!rd_st_kokoro(id)) return id;
	snprintf(own, sizeof(own), "%s", id + 3);
	own[0] = (char)toupper((unsigned char)own[0]);
	return own;
}
/* Listen's speeds (rs.rate): 0.6–3.4 by 0.2; below 0.67 cyberslate-tts stretches the speech */

/* ---- Studio voice picker -----------------------------------------------------------------------------------------
 * Full-screen grouped picker from the Studio's voice list (pv_load): cloned voices first (three per row for longer
 * names), then British and American men/women, then other languages on subsequent pages. Refreshes on open (at most
 * once per minute) and redraws if the list changed. Tapping a voice selects it and speaks PK_SAMPLE at the current
 * rate via `sayc` with no fallback (VOICE -1, emitting `nosay` on failure). Stays open to audition voices; Done or ‹
 * returns. Active book playback pauses while open and resumes in the chosen voice on close (paused stays paused). */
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
/* external picker entry point (voice_pick): shows the Kindle's own voices ("kindle:joanna", "kindle:salli", whichever
 * are installed) then Studio voices if a key is configured; tapping calls pk_ext with the id (the caller speaks its
 * own sample) without touching Read Along's Listen state */
static void (*pk_ext)(const char *id);
static char pk_ext_cur[64], pk_ext_title[64];
static int pk_ext_studio;   /* voice_pick_studio: list Studio voices only (e.g. for the Agent's Voice mode) */
static const char *const KV_ID[] = {"kindle:joanna", "kindle:salli"};
static double pv_fetched = -1e12;
/* the groups laid out page by page; DRAW: this page's drawn and its voices made tappable. Returns the pages; *SEL_PAGE
 * (if not NULL): the page with the voice chosen now */
static int pk_layout(int draw, int *sel_page) {
	const char *cur = pk_ext ? pk_ext_cur : rd_pick_who ? rd_stv.chr : rd_stv.nar;
	double lx = MARGIN, w = DW - 2 * MARGIN, y = PK_TOP;
	int page = 0;
	if (!pv_loaded) rd_pv_load();
	if (pk_ext && pk_ext_studio && !rd_studio_here()) {
		if (draw) text_wrap(SANS, 9, lx, y + 10, w, 3, 0, LEFT, GRAY, "The Studio's voices need the Studio's key on this Kindle.");
		return 1;
	}
	if (pk_ext && !pk_ext_studio) {   /* the Kindle's own */
		double cw = (w - 3 * PK_GAP) / 4;
		if (draw) text_box(SEMI, 9, lx, y, w, PK_LABEL - 4, LEFT, DARK, "On this Kindle");
		y += PK_LABEL;
		for (int v = 0, c = 0; v < 2; v++) {
			char j[700], m[700];
			if (!voice_files(v, j, sizeof(j), m, sizeof(m)) && !getenv("CYBERSLATE_PREVIEW")) continue;   /* (previews: both) */
			int sel = !strcmp(KV_ID[v], cur);
			double x = lx + c++ * (cw + PK_GAP);
			if (sel && sel_page) *sel_page = 0;
			if (!draw || pk_page != 0) continue;
			if (sel) round_rect(x, y, cw, PK_CELL, PK_CELL / 2, BLACK);
			else round_frame(x, y, cw, PK_CELL, PK_CELL / 2, 2.5, BLACK);
			text_box(sel ? SEMI : SANS, 10, x, y, cw, PK_CELL, CENTRE, sel ? WHITE : BLACK, RD_VOICE_NAME[v]);
			hot(HOT_KV0 + v, x, y, cw, PK_CELL, PK_CELL / 2);
		}
		y += PK_CELL + PK_GAP + 4;
		if (!rd_studio_here()) {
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
/* app_info_screen declared in cyberslate.h */
static void pv_got(int status, const char *out, void *ctx) {   /* the Studio's list is here (or isn't) */
	(void)out, (void)ctx;
	unsigned was = pv_sig;
	if (status != 0) { logm("listen: the Studio's voice list: not fetched (%d)", status); return; }
	rd_pv_load();
	int mine = 0;
	for (int i = 0; i < npv; i++) mine += pv[i].group == PG_MINE;
	if (pv_sig != was) logm("listen: the Studio's voices: %d, %d of them cloned", npv, mine);
	if (pv_sig != was && top() == &app_info_screen) redraw(RD_FAST);   /* (an app's voice setting shows them) */
	if (pv_sig == was || top() != &rd_pick_screen) return;
	pk_pages = pk_layout(0, NULL);
	if (pk_page >= pk_pages) pk_page = pk_pages - 1;
	redraw(RD_FAST);
}
static void pv_fetch(void) {
	if (!rd_studio_here() || !rd_st_key[0] || getenv("CYBERSLATE_PREVIEW") || now_ms() - pv_fetched < 60000 || strchr(rd_st_url, '\'')) return;
	char url[320], cmd[3400];
	snprintf(url, sizeof(url) - 8, "%s", rd_st_url);
	char *sl = strrchr(url, '/');   /* …/v1/audio/speech → …/v1/audio/voices */
	if (!sl) return;
	strcpy(sl, "/voices");
	pv_fetched = now_ms();
	/* the key: in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "mkdir -p '%s/cache' && printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | "
		 "curl -sS -f -m 20 -H @- -o '%s/cache/studio-voices.json.tmp' '%s' 2>/dev/null && "
		 "mv '%s/cache/studio-voices.json.tmp' '%s/cache/studio-voices.json'", cs_home, cs_home, url, cs_home, cs_home);
	setenv("ST_KEY", rd_st_key, 1);
	spawn(cmd, pv_got, NULL);
	unsetenv("ST_KEY");
}
/* (cyberslate.h) the Studio's voices for an app's voice setting (pyapp.c, kit.VoicePick): voice I's id and name, its
 * group's (MINE: a cloned voice); 0 past the last. The list as kept; studio_voices_fetch asks the Studio again (at
 * most once a minute) */
int studio_voice_at(int i, const char **id, const char **name, int *mine) {
	if (!pv_loaded) rd_pv_load();
	if (i < 0 || i >= npv) return 0;
	*id = pv[i].id, *name = pv[i].name, *mine = pv[i].group == PG_MINE;
	return 1;
}
void studio_voices_fetch(void) { pv_fetch(); }
static void pk_sample(int k) {   /* voice K of the list speaks the sample */
	if (k < 0 || k >= npv) return;
	pk_note[0] = 0, pk_due = -1;
	if (!rd_tts_spawn()) { snprintf(pk_note, sizeof(pk_note), "The voice program didn't start: no sample."); return; }
	if (!rd_tts_ready) { pk_due = k; return; }   /* (its speed and volume are set at `ready`: then) */
	if (rd_out_state == 0) snprintf(pk_note, sizeof(pk_note), "No headphones connected: nothing to hear %s with.", pv[k].name);
	else if (pv[k].group == PG_MINE) snprintf(pk_note, sizeof(pk_note), "%s: a cloned voice's first words take a few seconds.", pv[k].name);
	rd_tts_send("stop");
	rd_tts_send("sayc %d -1 1 1 1 0 %s 1.00 %s", PK_ID0 + pk_n++ % 1000000, pv[k].id, PK_SAMPLE);
	logm("listen: a sample of %s (%s)", pv[k].name, pv[k].id);
}
void rd_pk_ready(void) {   /* (the voice program said `ready`) */
	if (pk_due >= 0 && top() == &rd_pick_screen) pk_sample(pk_due);
	pk_due = -1;
}
void rd_pk_nosay(void) {   /* (`nosay`: the Studio didn't give the sample) */
	if (top() != &rd_pick_screen) return;
	snprintf(pk_note, sizeof(pk_note), "No sample: the Studio %s.", rd_st_up == 0 ? "isn't answering" : "didn't give one");
	redraw(RD_FAST);
}
static void pick_enter(void) {
	rd_pv_load();
	pv_fetch();
	int sp = 0;
	pk_pages = pk_layout(0, &sp);
	pk_page = sp < pk_pages ? sp : 0;
	pk_note[0] = 0, pk_due = -1;
	if (pk_ext) return;   /* (another app's: Listen as it is) */
	pk_was = rd_listening;
	if (rd_listening) rd_listen_stop();   /* (the book waits: its place is the sentence it was at) */
}
static void pick_leave(void) {
	pk_due = -1;
	if (pk_ext) { pk_ext = NULL, pk_ext_studio = 0; return; }
	if (pk_n) rd_tts_send("stop");   /* (a sample still being said) */
	int was = pk_was;
	pk_was = 0;
	if (!was || !rd_rlay) return;
	rd_listen_start();   /* (where it stopped, in the voice chosen) */
	if (was == 2) rd_listen_pause(1);
}
static void pick_draw(void) {
	clear_screen(WHITE);
	header(pk_ext ? pk_ext_title : rd_pick_who ? "The characters' voice" : "The narrator's voice", "Done", HOT_PK_DONE);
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
		char *v = rd_pick_who ? rd_stv.chr : rd_stv.nar;
		if (strcmp(v, pv[k].id)) snprintf(v, sizeof(rd_stv.nar), "%s", pv[k].id), rd_stv_changed();
		pk_sample(k);
		redraw(RD_FAST);
	}
}
static void pick_tick(void) {
	rd_listen_bg_tick();
	static double next;
	if (!rd_pk_auto || now_ms() < next) return;   /* (tests, CYBERSLATE_READER_AUTO=pick: three voices tapped 2 s apart, then Done) */
	next = now_ms() + 2000;
	Ev e = {.type = EV_TAP, .hot = rd_pk_auto > 3 ? HOT_PK_DONE : HOT_PK0 + (rd_pk_auto - 1) * 5 % (npv ? npv : 1)};
	rd_pk_auto = rd_pk_auto > 3 ? 0 : rd_pk_auto + 1;
	pick_event(&e);
}
Screen rd_pick_screen = {.name = "voice-pick", .enter = pick_enter, .leave = pick_leave, .draw = pick_draw,
			     .event = pick_event, .tick = pick_tick, .tick_ms = 200};
void voice_pick(const char *title, const char *cur, void (*chose)(const char *id)) {
	snprintf(pk_ext_title, sizeof(pk_ext_title), "%s", title);
	snprintf(pk_ext_cur, sizeof(pk_ext_cur), "%s", cur ? cur : KV_ID[0]);
	pk_ext = chose, pk_ext_studio = 0;
	push(&rd_pick_screen);
}
void voice_pick_studio(const char *title, const char *cur, void (*chose)(const char *id)) {
	snprintf(pk_ext_title, sizeof(pk_ext_title), "%s", title);
	snprintf(pk_ext_cur, sizeof(pk_ext_cur), "%s", cur ? cur : "bm_george");
	pk_ext = chose, pk_ext_studio = 1;
	push(&rd_pick_screen);
}
int studio_voice_key(const char **url, const char **key) {   /* the Studio's speech URL and key (0: no key here) */
	if (!rd_studio_here()) return 0;
	*url = rd_st_url, *key = rd_st_key;
	return 1;
}
const char *voice_label(const char *id) {   /* a voice's name: "Joanna", or the Studio's for its id */
	if (!strcmp(id, KV_ID[1])) return RD_VOICE_NAME[1];
	if (!strncmp(id, "kindle:", 7)) return RD_VOICE_NAME[0];
	return rd_st_name(id);
}

