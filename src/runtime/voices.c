/*
 * voices.c — the voices the slate reads aloud in (voices.h): the Studio's key and address, its list of voices and the
 * cache it is kept in.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "json.h"
#include "os.h"
#include "ui.h"
#include "voices.h"

const char *const VOICE_OWN_ID[2] = {"kindle:joanna", "kindle:salli"};
const char *const VOICE_OWN_NAME[2] = {"Joanna", "Salli"};

/* the Studio's speech endpoint and key (voice.env, falling back to llm.env only when it points at ABVStudio) */
static char st_url[300], st_key[200];
static int st_known = -1;   /* -1 not looked at yet, 0 none, 1 there */
int studio_here(void) {
	if (st_known >= 0) return st_known && speak_cmd;
	st_url[0] = st_key[0] = 0;
	abv_studio_key(st_key, sizeof(st_key));
	if (!secret_get("voice.env", "VOICE_URL", st_url, sizeof(st_url))) {
		char orig[220];
		abv_studio_origin(orig, sizeof(orig));
		snprintf(st_url, sizeof(st_url), "%s/v1/audio/speech", orig);
	}
	st_known = st_key[0] != 0;
	if (getenv("CYBERSLATE_READER_STUDIO")) st_known = atoi(getenv("CYBERSLATE_READER_STUDIO"));
	return st_known && speak_cmd;
}
void studio_look(void) { st_known = -1; }
int studio_voice_key(const char **url, const char **key) {
	if (!studio_here()) return 0;
	*url = st_url, *key = st_key;
	return 1;
}

/* the Studio's voices (docs/abvstudio-voice-api.md): Kokoro's, and cloned ones. The English ones of Kokoro's, for when
 * there is no list: */
static const struct { const char *id, *name; } ST_VOICES[] = {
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
int studio_voice_id_ok(const char *v) {
	if (!*v || strlen(v) > 63) return 0;
	for (; *v; v++)
		if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') || (*v >= '0' && *v <= '9') || strchr("_.:-", *v))) return 0;
	return 1;
}
int studio_voice_kokoro(const char *v) { return v[0] >= 'a' && v[0] <= 'z' && (v[1] == 'f' || v[1] == 'm') && v[2] == '_' && v[3]; }
/* the Studio's voices as it lists them: GET …/v1/audio/voices, cached in CYBERSLATE_HOME/cache/studio-voices.json and
 * refreshed when the picker opens (studio_voices_fetch: curl, the key through the environment and stdin, never a command
 * line). {"data": [{"id", "name"?, "kind"?}]}: a cloned voice is one whose kind says so or whose id isn't Kokoro's
 * shape; its name is the list's. Without a list: the 28 English voices above. Japanese and Mandarin (j, z) are left
 * out: not installed on the Studio */
const char *const VOICE_GROUP[VG_N] = {"Your voices", "British · men", "British · women", "American · men", "American · women",
				    "Spanish", "French", "Hindi", "Italian", "Portuguese", "Other"};
static StudioVoice *pv;
static int npv, pv_loaded;
static unsigned pv_sig;   /* (the list's ids and names hashed: a fetch that changed nothing redraws nothing) */
static int pv_group(const char *id, const char *kind) {
	if ((kind && (strstr(kind, "clon") || !strcmp(kind, "mine"))) || !studio_voice_kokoro(id)) return VG_MINE;
	int f = id[1] == 'f';
	switch (id[0]) {
	case 'b': return f ? VG_BF : VG_BM;
	case 'a': return f ? VG_AF : VG_AM;
	case 'e': return VG_ES;
	case 'f': return VG_FR;
	case 'h': return VG_HI;
	case 'i': return VG_IT;
	case 'p': return VG_PT;
	case 'j': case 'z': return -1;
	}
	return VG_OTHER;
}
static void pv_add(const char *id, const char *name, const char *kind) {
	int g = pv_group(id, kind);
	if (g < 0 || !studio_voice_id_ok(id)) return;
	for (int i = 0; i < npv; i++)
		if (!strcmp(pv[i].id, id)) return;
	StudioVoice *n = realloc(pv, sizeof(StudioVoice) * (size_t)(npv + 1));
	if (!n) return;
	pv = n;
	StudioVoice *v = &pv[npv++];
	memset(v, 0, sizeof(*v));
	snprintf(v->id, sizeof(v->id), "%s", id);
	v->group = g, v->rank = 1000;
	for (int i = 0; i < NST; i++)
		if (!strcmp(ST_VOICES[i].id, id)) v->rank = i, name = name && *name ? name : ST_VOICES[i].name;
	if (name && *name) snprintf(v->name, sizeof(v->name), "%s", name);
	else if (studio_voice_kokoro(id)) snprintf(v->name, sizeof(v->name), "%s", id + 3), v->name[0] = (char)toupper((unsigned char)v->name[0]);
	else snprintf(v->name, sizeof(v->name), "%s", id);
	for (char *c = v->name; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
}
static int pv_cmp(const void *a, const void *b) {
	const StudioVoice *x = a, *y = b;
	if (x->group != y->group) return x->group - y->group;
	if (x->rank != y->rank) return x->rank - y->rank;
	return strcasecmp(x->name, y->name);
}
void studio_voices_load(void) {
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
	if (npv) qsort(pv, (size_t)npv, sizeof(StudioVoice), pv_cmp);
	pv_sig = 2166136261u;
	for (int i = 0; i < npv; i++) {
		for (const char *c = pv[i].id; *c; c++) pv_sig = (pv_sig ^ (unsigned char)*c) * 16777619u;
		for (const char *c = pv[i].name; *c; c++) pv_sig = (pv_sig ^ (unsigned char)*c) * 16777619u;
	}
}
const StudioVoice *studio_voices(int *n) {
	if (!pv_loaded) studio_voices_load();
	*n = npv;
	return pv;
}
const StudioVoice *studio_voice(const char *id) {
	if (!pv_loaded) studio_voices_load();
	for (int i = 0; i < npv; i++)
		if (!strcmp(pv[i].id, id)) return &pv[i];
	return NULL;
}
const char *studio_voice_name(const char *id) {   /* (a voice not in the list: its id, or Kokoro's name out of it) */
	static char own[48];
	const StudioVoice *v = studio_voice(id);
	if (v) return v->name;
	if (!studio_voice_kokoro(id)) return id;
	snprintf(own, sizeof(own), "%s", id + 3);
	own[0] = (char)toupper((unsigned char)own[0]);
	return own;
}
static double pv_fetched = -1e12;
static void pv_got(int status, const char *out, void *ctx) {   /* the Studio's list is here (or isn't) */
	(void)out, (void)ctx;
	unsigned was = pv_sig;
	if (status != 0) { logm("listen: the Studio's voice list: not fetched (%d)", status); return; }
	studio_voices_load();
	int mine = 0;
	for (int i = 0; i < npv; i++) mine += pv[i].group == VG_MINE;
	if (pv_sig != was) logm("listen: the Studio's voices: %d, %d of them cloned", npv, mine);
	if (pv_sig == was) return;
	if (os_settings_page_up()) redraw(RD_FAST);   /* (an app's voice setting shows them) */
	voice_pick_list_changed();
}
void studio_voices_fetch(void) {
	if (!studio_here() || !st_key[0] || getenv("CYBERSLATE_PREVIEW") || now_ms() - pv_fetched < 60000 || strchr(st_url, '\'')) return;
	char url[320], cmd[3400];
	snprintf(url, sizeof(url) - 8, "%s", st_url);
	char *sl = strrchr(url, '/');   /* …/v1/audio/speech → …/v1/audio/voices */
	if (!sl) return;
	strcpy(sl, "/voices");
	pv_fetched = now_ms();
	/* the key: in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "mkdir -p '%s/cache' && printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | "
		 "curl -sS -f -m 20 -H @- -o '%s/cache/studio-voices.json.tmp' '%s' 2>/dev/null && "
		 "mv '%s/cache/studio-voices.json.tmp' '%s/cache/studio-voices.json'", cs_home, cs_home, url, cs_home, cs_home);
	setenv("ST_KEY", st_key, 1);
	spawn(cmd, pv_got, NULL);
	unsetenv("ST_KEY");
}
const char *voice_label(const char *id) {
	if (!strcmp(id, VOICE_OWN_ID[1])) return VOICE_OWN_NAME[1];
	if (!strncmp(id, "kindle:", 7)) return VOICE_OWN_NAME[0];
	return studio_voice_name(id);
}
