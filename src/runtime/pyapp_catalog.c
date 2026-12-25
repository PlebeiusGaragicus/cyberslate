/*
 * pyapp_catalog.c — Python app discovery, manifests, sleep faces, background sync,
 * switches, declared settings, per-app inbox, and LocalSend receive bridge.
 */
#include "pyapp_internal.h"

static PyApp **PA;
static int NPA, PA_CAP, pa_scanned, pa_scans;
static char pa_dir[600];      /* (the CYBERSLATE_DIR the folders were looked for in) */
static void pa_scan(void);
/* (CYBERSLATE_DIR as main set it at its start: an app is asked for by name (prog_start_parse) before ui_init sets cs_dir) */
const char *pa_root(void) { return env_or("CYBERSLATE_DIR", cs_dir); }
int pa_npa(void) {        /* the slots in use (the folders looked for at the first ask, and if CYBERSLATE_DIR was set since) */
	if (!pa_scanned || strcmp(pa_dir, pa_root())) pa_scan();
	return NPA;
}
int pyapp_count(void) {
	int n = 0;
	for (int i = 0; i < pa_npa(); i++)
		if (!PA[i]->gone) n++;
	return n;
}
int pyapp_scans(void) { return pa_npa(), pa_scans; }   /* (cyberslate.h) how often the folders were read: Apps' table is as old */

PyApp *pa_by_screen(const Screen *s) {
	for (int i = 0; s && i < pa_npa(); i++)
		if (PA[i]->screen == s) return PA[i];
	return NULL;
}
int pyapp_has(const Screen *s) { return pa_by_screen(s) != NULL; }   /* (cyberslate.h) S is a Python app's */
const char *pyapp_sync_slot(const Screen *s) {   /* (cyberslate.h; calsync.c) its frame asked for the sync arrows */
	PyApp *a = pa_by_screen(s);
	return a && a->state == PA_RUNNING && a->sync_slot ? a->id : NULL;
}
int pyapp_depth(const Screen *s) {   /* (cyberslate.c's closes_app: ✕ or ‹) the app's own depth; 0: not an app here */
	PyApp *a = pa_by_screen(s);
	return a && a->state == PA_RUNNING ? (a->depth ? a->depth : 1) : 0;
}
PyApp *pa_at(int i) { return PA[i]; }

/* ---- the apps found: CYBERSLATE_DIR/pyapps/ID/ with a main.py is an app; its app.json (optional) says the rest ----------- */
int pa_id_ok(const char *s) {   /* a folder's name that is an app's id: a letter, then letters, digits, - _ (31 at most) */
	size_t n = 0;
	if (!(*s >= 'a' && *s <= 'z')) return 0;
	for (; *s; s++, n++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
	return n < 32;   /* (so not ID.good, ID.caps, ID.face: on the slate they are in the same folder) */
}
int pa_mf_flag(const char *b, const jtok *t, const char *key, int def) {   /* 1, true: 1; 0, false: 0; not there: DEF */
	int k = json_get(b, t, 0, key);
	if (k < 0 || t[k].type != J_PRIM) return def;
	return b[t[k].start] == 't' || (b[t[k].start] != 'f' && json_int(b, t, k) != 0);
}
static void mf_str(const char *b, const jtok *t, const char *key, char *o, size_t n) {
	int k = json_get(b, t, 0, key);
	o[0] = 0;
	if (k >= 0 && t[k].type == J_STR) json_str(b, t, k, o, n);
}
static void manifest_load(PyApp *a) {
	char p[800], nm[40];
	static char b[64 * 1024];
	static jtok t[4096];
	snprintf(p, sizeof(p), "%s/%s/%s/app.json", pa_root(), PA_ROOT(a->vibe), a->id);
	a->name[0] = a->what[0] = a->settings[0] = a->after[0] = a->icon[0] = a->icon_svg[0] = 0;
	a->sleep_id[0] = a->parent[0] = 0;
	free(a->icon_ops), a->icon_ops = NULL;
	a->net = a->notile = a->online = a->core = a->sleep_face = a->sleep_sync = a->color_ref = a->flash_back = a->roles = 0;
	a->nsw = a->nroutes = a->nset_sc = a->first = a->last = a->util = 0;
	int n = read_file(p, b, sizeof(b)), nt = n > 0 ? json_parse(b, (size_t)n, t, 4096) : -1;
	if (n > 0 && (nt < 1 || t[0].type != J_OBJ)) logm("pyapp %s: its app.json isn't a JSON object: its folder's name stands for it", a->id);
	else if (n > 0) {
		mf_str(b, t, "name", a->name, sizeof(a->name));
		mf_str(b, t, "what", a->what, sizeof(a->what));
		mf_str(b, t, "after", a->after, sizeof(a->after));
		mf_str(b, t, "settings", nm, sizeof(nm));
		if (nm[0]) snprintf(a->settings, sizeof(a->settings), "%s:%s", a->id, nm);
		int k = json_get(b, t, 0, "icon");
		if (k >= 0 && t[k].type == J_STR) {
			json_str(b, t, k, a->icon, sizeof(a->icon));
			size_t il = strlen(a->icon);   /* ("icon": "icon.svg": a picture in its folder, a plain name) */
			if (il > 4 && !strcmp(a->icon + il - 4, ".svg") && !strchr(a->icon, '/') && a->icon[0] != '.')
				snprintf(a->icon_svg, sizeof(a->icon_svg), "%s/%s/%s/%s", pa_root(), PA_ROOT(a->vibe), a->id, a->icon);
		}
		else if (k >= 0 && t[k].type == J_ARR) a->icon_ops = strndup(b + t[k].start, (size_t)(t[k].end - t[k].start));
		if (!a->icon_svg[0]) {   /* optional color-panel icon-color.svg beside inline icon ops */
			char cp[700];
			snprintf(cp, sizeof(cp), "%s/%s/%s/icon-color.svg", pa_root(), PA_ROOT(a->vibe), a->id);
			if (access(cp, R_OK) == 0) snprintf(a->icon_svg, sizeof(a->icon_svg), "%s", cp);
		}
		a->net = pa_mf_flag(b, t, "net", 0), a->notile = !pa_mf_flag(b, t, "tile", 1), a->online = pa_mf_flag(b, t, "online", 0);
		a->core = pa_mf_flag(b, t, "core", 0);
		a->sleep_face = pa_mf_flag(b, t, "sleep", 0), a->sleep_sync = pa_mf_flag(b, t, "sleep_sync", 0);
		a->color_ref = pa_mf_flag(b, t, "color_ref", 0);
		a->flash_back = pa_mf_flag(b, t, "flash_back", 0);
		a->first = !a->vibe && pa_mf_flag(b, t, "first", 0);
		a->last = !a->vibe && pa_mf_flag(b, t, "last", 0), a->util = !a->vibe && pa_mf_flag(b, t, "util", 0);
		if (!a->vibe) {
			if (pa_mf_flag(b, t, "voice_memo", 0)) a->roles |= PA_ROLE_VOICE_MEMO;
			if (pa_mf_flag(b, t, "quick_note", 0)) a->roles |= PA_ROLE_QUICK_NOTE;
			if (pa_mf_flag(b, t, "image_inbox", 0)) a->roles |= PA_ROLE_IMAGE_INBOX;
			if (pa_mf_flag(b, t, "headset_call", 0)) a->roles |= PA_ROLE_HEADSET_CALL;
			mf_str(b, t, "sleep_id", a->sleep_id, sizeof(a->sleep_id));
			mf_str(b, t, "parent", a->parent, sizeof(a->parent));
			k = json_get(b, t, 0, "routes");
			for (int i = 0, e; k >= 0 && t[k].type == J_ARR && a->nroutes < 8 && (e = json_at(t, k, i)) >= 0; i++)
				if (t[e].type == J_STR) json_str(b, t, e, a->routes[a->nroutes++], sizeof(a->routes[0]));
			k = json_get(b, t, 0, "settings_screens");
			for (int i = 0, e; k >= 0 && t[k].type == J_ARR && a->nset_sc < 4 && (e = json_at(t, k, i)) >= 0; i++)
				if (t[e].type == J_STR) json_str(b, t, e, a->set_sc[a->nset_sc++], sizeof(a->set_sc[0]));
		}
		if (a->util) {   /* "util": 2 places the tile in the Beta folder */
			int k = json_get(b, t, 0, "util");
			if (k >= 0 && t[k].type == J_PRIM && json_int(b, t, k) == 2) a->util = 2;
		}
		k = json_get(b, t, 0, "switches");
		for (int i = 0, e; k >= 0 && t[k].type == J_ARR && a->nsw < PA_NSW && (e = json_at(t, k, i)) >= 0; i++) {
			if (t[e].type != J_OBJ) continue;
			int kk = json_get(b, t, e, "key"), kn = json_get(b, t, e, "name"), ks = json_get(b, t, e, "sub"), ko = json_get(b, t, e, "on");
			if (kk < 0 || kn < 0 || t[kk].type != J_STR || t[kn].type != J_STR) continue;
			json_str(b, t, kk, a->sw[a->nsw].key, sizeof(a->sw[0].key));
			if (!pa_id_ok(a->sw[a->nsw].key)) continue;   /* (a word: it is a key in a file) */
			json_str(b, t, kn, a->sw[a->nsw].name, sizeof(a->sw[0].name));
			a->sw[a->nsw].sub[0] = 0;
			if (ks >= 0 && t[ks].type == J_STR) json_str(b, t, ks, a->sw[a->nsw].sub, sizeof(a->sw[0].sub));
			a->sw[a->nsw].def = ko >= 0 && t[ko].type == J_PRIM && (b[t[ko].start] == 't' || b[t[ko].start] == '1');
			a->nsw++;
		}
	}
	if (!a->name[0]) {   /* (no manifest, or no name in it: "tally" is Tally) */
		snprintf(a->name, sizeof(a->name), "%s", a->id);
		a->name[0] = (char)(a->name[0] - 32);
	}
}
static unsigned long long pa_stamp;   /* (what pa_scan saw: the folders and their manifests' sizes and times) */
/* the app folders, by name: pyapps/ (core: shipped, never changed on the slate), then vibe/ (vibe-coded: the examples
 * shipped and whatever the slate's agent makes; VIBE[i] 1). A name in both is the core one: a vibe-coded app can't take
 * a core app's place */
static int pa_names(char (**names_out)[32], int **vibe_out, unsigned long long *stamp) {
	char d[700], p[1100];
	char (*names)[32] = NULL;
	int *vibe = NULL, n = 0, cap = 0;
	for (int v = 0; v < 2; v++) {
		int n0 = n;
		snprintf(d, sizeof(d), "%s/%s", pa_root(), PA_ROOT(v));
		DIR *dir = opendir(d);
		struct dirent *e;
		while (dir && (e = readdir(dir))) {
			if (!pa_id_ok(e->d_name)) continue;
			snprintf(p, sizeof(p), "%s/%s/main.py", d, e->d_name);
			if (!exists(p)) {   /* (no code yet: an app being written, if its folder says so) */
				snprintf(p, sizeof(p), "%s/%s/.building", d, e->d_name);
				if (!v || !exists(p)) continue;
			}
			int dup = 0;
			for (int i = 0; i < n0; i++) dup |= !strcmp(names[i], e->d_name);
			if (dup) continue;
			if (n == cap) {
				int nc = cap ? cap * 2 : 64;
				char (*nn)[32] = realloc(names, (size_t)nc * sizeof(*names));
				int *nv = realloc(vibe, (size_t)nc * sizeof(*vibe));
				if (!nn || !nv) {
					if (nn) names = nn;
					if (nv) vibe = nv;
					break;
				}
				names = nn, vibe = nv, cap = nc;
			}
			snprintf(names[n++], 32, "%s", e->d_name);
		}
		if (dir) closedir(dir);
		if (n > n0) qsort(names + n0, (size_t)(n - n0), 32, (int (*)(const void *, const void *))strcmp);   /* (readdir's order isn't stable) */
		for (int i = n0; i < n; i++) vibe[i] = v;
	}
	*stamp = 1469598103934665603ULL;
	for (int i = 0; i < n; i++) {
		struct stat st = {0};
		char k[200];
		snprintf(p, sizeof(p), "%s/%s/%s/app.json", pa_root(), PA_ROOT(vibe[i]), names[i]);
		int has = !stat(p, &st);
		char bp[1100], bv[16] = "", mp[1100];
		snprintf(bp, sizeof(bp), "%s/%s/%s/.building", pa_root(), PA_ROOT(vibe[i]), names[i]);
		snprintf(mp, sizeof(mp), "%s/%s/%s/main.py", pa_root(), PA_ROOT(vibe[i]), names[i]);
		if (!vibe[i] || read_file(bp, bv, sizeof(bv)) <= 0) bv[0] = 0;
		bv[strcspn(bv, "\n")] = 0;
		int kl = snprintf(k, sizeof(k), "%s|%d|%d|%lld|%lld|%s|%d;", names[i], vibe[i], has, has ? (long long)st.st_size : 0,
				  has ? (long long)st.st_mtime : 0, bv, exists(mp));
		for (int j = 0; j < kl; j++) *stamp = (*stamp ^ (unsigned char)k[j]) * 1099511628211ULL;
	}
	if (names_out) *names_out = names;
	else free(names);
	if (vibe_out) *vibe_out = vibe;
	else free(vibe);
	return n;
}
static void pa_scan(void) {
	char (*names)[32] = NULL;
	int *vibe = NULL;
	int first = !pa_scanned, n = pa_names(&names, &vibe, &pa_stamp);
	pa_scanned = 1, pa_scans++;
	snprintf(pa_dir, sizeof(pa_dir), "%s", pa_root());
	for (int i = 0; i < NPA; i++) PA[i]->gone = 1;
	for (int k = 0; k < n; k++) {
		PyApp *a = NULL;
		for (int i = 0; i < NPA && !a; i++)
			if (!strcmp(PA[i]->id, names[k])) a = PA[i];
		if (!a) {
			a = calloc(1, sizeof(PyApp));
			if (!a) continue;
			a->h = (Helper)HELPER_INIT;
			snprintf(a->id, sizeof(a->id), "%s", names[k]);
			pa_screen_init(a);
			if (NPA == PA_CAP) {
				int nc = PA_CAP ? PA_CAP * 2 : 64;
				PyApp **np = realloc(PA, (size_t)nc * sizeof(*PA));
				if (!np) { free(a); continue; }
				PA = np, PA_CAP = nc;
			}
			PA[NPA++] = a;
			if (!first) logm("pyapp: a new app: %s", a->id);
		}
		a->gone = 0, a->vibe = vibe[k];
		manifest_load(a);
		char bp[1100], bv[16] = "";
		snprintf(bp, sizeof(bp), "%s/%s/%s/.building", pa_root(), PA_ROOT(a->vibe), a->id);
		a->making = a->vibe && read_file(bp, bv, sizeof(bv)) > 0 ? fmin(1, fmax(0, atof(bv))) : -1;
		snprintf(bp, sizeof(bp), "%s/%s/%s/main.py", pa_root(), PA_ROOT(a->vibe), a->id);
		a->unmade = !exists(bp);
	}
	free(names);
	free(vibe);
}
int pyapp_rescan(void) {   /* (cyberslate.h) the folders looked at again (Apps comes to the front): 1 = something changed */
	unsigned long long now;
	if (!pa_scanned || strcmp(pa_dir, pa_root())) { pa_scan(); return 1; }
	pa_names(NULL, NULL, &now);
	if (now == pa_stamp) return 0;
	pa_scan();
	return 1;
}
int pyapp_rows(PyRow *out, int max) {   /* (cyberslate.h) the installed apps as Apps shows them, in the order found */
	int n = 0;
	for (int i = 0; i < pa_npa() && n < max; i++) {
		PyApp *a = PA[i];
		if (a->gone) continue;
		out[n++] = (PyRow){a->id, a->name, a->what, a->settings[0] ? a->settings : NULL, a->after, a->icon, a->icon_ops, a->net,
				   !a->notile, a->screen, a->vibe, a->first, a->last, a->icon_svg[0] ? a->icon_svg : NULL, a->making, a->unmade, a->util,
				   a->flash_back, a->core || a->sleep_sync};
	}
	return n;
}
Screen *pyapp_screen(const char *id) {   /* (cyberslate.h) app ID's Screen; NULL: not installed */
	PyApp *a = pa_by_id(id);
	return a ? a->screen : NULL;
}
int pa_grant(PyApp *a) {   /* its grant as it is now (SECRETS/grants/ID, the system's): 1 = it has one */
	char p[800];
	snprintf(p, sizeof(p), "%s/grants/%s", secrets_dir(), a->id);
	a->keys[0] = a->key_host[0] = 0;
	cfg_get(p, "keys", a->keys, sizeof(a->keys));
	cfg_get(p, "host", a->key_host, sizeof(a->key_host));
	return a->keys[0] != 0;
}

/* `cyberslate shot quizme+qdeck`: a name past a Python app's is its own screen's (sent to it; slate's goto_NAME) */
void pyapp_open_at(Screen *s, const char *names) {   /* a deep link: the app's screens NAMES ("album:alb01:1", '+' between),
							  * opened at its next start (sent with its hello), or now if it runs */
	PyApp *a = pa_by_screen(s);
	if (!a) return;
	snprintf(a->goto_first, sizeof(a->goto_first), "%s", names);
	if (a->state != PA_RUNNING || !pa_alive(a)) return;
	char *save = NULL;
	for (char *n = strtok_r(a->goto_first, "+", &save); n; n = strtok_r(NULL, "+", &save)) {
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"goto\",\"screen\":", 22), json_quote(&o, &ol, &oc, n, strlen(n)), json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o);
		free(o);
	}
	a->goto_first[0] = 0;
}
void pyapp_push_at(Screen *s, const char *names) {   /* over whatever is in front (a quick note): its close comes back here */
	PyApp *a = pa_by_screen(s);
	if (!a) return;
	if (stack_has(s)) {   /* (open already: its screens go on in it. A screen can be on the stack once, so what was opened
				 * over it closes first: a recording asked for from a Settings page over Journal began with
				 * nowhere to show it, and was let go after 10 s with what had been said) */
		for (int i = 0; i < 8 && top_base() != s && depth() > 1; i++) {
			logm("pyapp %s: open under %s, which closes for %s", a->id, top()->name ? top()->name : "a screen", names);
			pop();
		}
		if (top_base() == s) pyapp_open_at(s, names);
		return;
	}
	snprintf(a->goto_first, sizeof(a->goto_first), "%s", names);
	free(a->backdrop), a->backdrop = blur_take();   /* (what was in front, for a sheet over it) */
	a->over = 1;
	push(s);
}
int pyapp_goto(const char *name) {
	PyApp *a = pa_by_screen(top());
	if (!a || a->state != PA_RUNNING) return 0;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"goto\",\"screen\":", 22), json_quote(&o, &ol, &oc, name, strlen(name)), json_put(&o, &ol, &oc, "}", 1);
	unsigned f0 = a->frames;
	if (o) pa_send_json(a, o);
	free(o);
	pa_wait(a, f0, PA_FIRST_MS);
	return 1;
}
int pyapp_capture_active(void) {
	PyApp *a = pa_by_screen(top());
	return a && a->state == PA_RUNNING && pa_alive(a) && a->capturing;
}
/* (pyapp.h) the Python screen in front is a voice session (Journal's voice notebook, a conversation: its screen says
 * `voice = True`): 1; its app is still starting and has drawn nothing yet: -1; anything else: 0 */
int pyapp_voice_session(void) {
	PyApp *a = pa_by_screen(top_base());
	if (!a || !pa_alive(a)) return 0;
	return a->state != PA_RUNNING || !a->screen_name[0] ? -1 : a->screen_voice;
}
int pyapp_screen_is(const char *app_id, const char *screen_name) {
	PyApp *a = pa_by_screen(top_base());   /* (in front, under any card or pill over it) */
	return a && a->state == PA_RUNNING && pa_alive(a) && !strcmp(a->id, app_id) && !strcmp(a->screen_name, screen_name);
}
int pyapp_headset_press(const char *app_id) {
	PyApp *a = pa_by_screen(top());
	if (!a || a->state != PA_RUNNING || !pa_alive(a) || strcmp(a->id, app_id) != 0) return 0;
	pa_send_json(a, "{\"ev\":\"headset_press\"}");
	return 1;
}
const char *pyapp_role(int role) {
	for (int i = 0; i < pa_npa(); i++)
		if (!PA[i]->gone && !PA[i]->vibe && (PA[i]->roles & role)) return PA[i]->id;
	return NULL;
}
int pyapp_headset_call_press(void) {
	for (int i = 0; i < pa_npa(); i++)
		if (!PA[i]->gone && !PA[i]->vibe && (PA[i]->roles & PA_ROLE_HEADSET_CALL) && pyapp_headset_press(PA[i]->id)) return 1;
	return 0;
}
const char *pyapp_by_sleep_id(const char *mode) {
	for (int i = 0; mode && *mode && i < pa_npa(); i++)
		if (!PA[i]->gone && !PA[i]->vibe && PA[i]->sleep_id[0] && !strcmp(PA[i]->sleep_id, mode)) return PA[i]->id;
	return NULL;
}
int pyapp_has_sleep_id(const char *id) {
	PyApp *a = pa_by_id(id);
	return a && a->sleep_id[0] != 0;
}
const char *pyapp_route(const char *app, char *buf, size_t n) {
	if (!app || !*app) return app;
	/* Exact matches first (including "todo:settings=todosettings"), then prefix "route:..." */
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < pa_npa(); i++) {
			PyApp *a = PA[i];
			if (a->gone || a->vibe) continue;
			for (int k = 0; k < a->nroutes; k++) {
				const char *r = a->routes[k], *eq = strchr(r, '=');
				size_t rl = eq ? (size_t)(eq - r) : strlen(r);
				if (pass == 0 && strlen(app) == rl && !strncmp(app, r, rl)) {
					const char *dst = eq ? eq + 1 : r;
					if (*dst) snprintf(buf, n, "%s:%s", a->id, dst);
					else snprintf(buf, n, "%s", a->id);
					return buf;
				}
				if (pass == 1 && !eq && !strncmp(app, r, rl) && app[rl] == ':') {
					snprintf(buf, n, "%s:%s", a->id, app + rl + 1);
					return buf;
				}
			}
		}
	return app;
}
const char *pyapp_settings_owner(const char *front) {
	if (!front || !*front) return front;
	PyApp *f = pa_by_id(front);
	if (f && f->parent[0]) return f->parent;
	for (int i = 0; i < pa_npa(); i++) {
		PyApp *a = PA[i];
		if (a->gone || a->vibe) continue;
		for (int k = 0; k < a->nroutes; k++) {
			const char *r = a->routes[k], *eq = strchr(r, '=');
			size_t rl = eq ? (size_t)(eq - r) : strlen(r);
			if (strlen(front) == rl && !strncmp(front, r, rl)) return a->id;
		}
	}
	return front;
}
int pyapp_on_settings_screen(void) {
	PyApp *a = pa_by_screen(top_base());
	if (!a || a->state != PA_RUNNING || !pa_alive(a) || !a->screen_name[0]) return 0;
	if (!strcmp(a->screen_name, "settings")) return 1;
	for (int i = 0; i < a->nset_sc; i++)
		if (!strcmp(a->screen_name, a->set_sc[i])) return 1;
	return 0;
}

/* ---- sleep faces: an app using `slate.App(…, sleep=Face, sleep_sync=fn)` declares its capabilities at start
 * ({"c":"caps"} → CYBERSLATE_HOME/pyapps/ID.caps) and appears in Screensaver. On sleep, `cyberslate sleepscreen ID` launches
 * the app with {"mode":"sleep"} to render one frame and exit, saving its ops to pyapps/ID.face as a fallback if a
 * future render crashes or times out (if no saved face exists, the caller falls back to Today). On scheduled sleep
 * wakes, `cyberslate sleep-sync` runs {"mode":"sleep_sync"} first with Wi-Fi up so the face has fresh data. */
PyApp *pa_by_id(const char *id) {
	for (int i = 0; id && i < pa_npa(); i++)
		if (!PA[i]->gone && !strcmp(PA[i]->id, id)) return PA[i];
	return NULL;
}
static void caps_path(const char *id, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.caps", cs_home, id); }
void pa_caps_save(PyApp *a, int face, int sync, int bg) {
	char p[700], want[64], have[64] = "";
	caps_path(a->id, p, sizeof(p));
	snprintf(want, sizeof(want), "face=%d\nsync=%d\nbg=%d\n", face, sync, bg);
	if (read_file(p, have, sizeof(have)) > 0 && !strcmp(have, want)) return;
	char d[700];
	snprintf(d, sizeof(d), "%s/pyapps", cs_home);
	mkdir(d, 0755);
	if (write_file(p, want)) pa_log(a, "can't write %s", p);
	else pa_log(a, "it offers: %s%s%s", face ? "a sleep face" : "no sleep face", sync ? ", synced at the sleep's wakes" : "",
		    bg ? ", a sync of its own" : "");
}
int pyapp_sleep_caps(const char *id) {   /* (cyberslate.h) 1: ID has a sleep face, |2 and its sleep sync */
	PyApp *a = pa_by_id(id);
	if (!a) { pyapp_rescan(); a = pa_by_id(id); }
	if (!a) return 0;
	char p[700], b[64] = "";
	caps_path(id, p, sizeof(p));
	if (read_file(p, b, sizeof(b)) > 0) {
		int face = strstr(b, "face=1") != NULL;
		return face | (face && strstr(b, "sync=1") ? 2 : 0);
	}
	/* Cold-start fallback before the app has ever run: read declarative flags from app.json. */
	return (a->sleep_face ? 1 : 0) | ((a->sleep_face && a->sleep_sync) ? 2 : 0);
}
const char *pyapp_name(const char *id) { PyApp *a = pa_by_id(id); return a ? a->name : NULL; }
void pyapp_sleep_faces(const char **ids, int *n, int max) {   /* (cyberslate.h) the apps that offer a sleep face, PA[]'s order */
	*n = 0;
	for (int i = 0; i < pa_npa() && *n < max; i++)
		if (!PA[i]->gone && (pyapp_sleep_caps(PA[i]->id) & 1)) ids[(*n)++] = PA[i]->id;
}
static void face_path(const char *id, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.face", cs_home, id); }
static void face_save(PyApp *a) {   /* its frame's ops, a line each (the tmp file renamed: never half a face) */
	char p[700], q[720];
	face_path(a->id, p, sizeof(p));
	snprintf(q, sizeof(q), "%s.tmp", p);
	FILE *f = fopen(q, "w");
	if (!f) { pa_log(a, "can't write %s", q); return; }
	for (int i = 0; i < a->nframe; i++) fprintf(f, "%s\n", a->frame[i]);
	if (fclose(f) || rename(q, p)) pa_log(a, "can't keep its face in %s", p);
}
static int face_load(PyApp *a) {   /* the kept face → its frame; 0: none */
	char p[700];
	face_path(a->id, p, sizeof(p));
	FILE *f = fopen(p, "r");
	if (!f) return 0;
	pa_frame_clear(a);
	char *l = NULL;
	size_t lc = 0;
	int cap = 0;
	while (getline(&l, &lc, f) > 0) {
		l[strcspn(l, "\n")] = 0;
		if (!l[0]) continue;
		if (a->nframe == cap) {
			char **v = realloc(a->frame, (size_t)(cap = cap ? cap * 2 : 64) * sizeof(char *));
			if (!v) break;
			a->frame = v;
		}
		if ((a->frame[a->nframe] = strdup(l))) a->nframe++;
	}
	free(l);
	fclose(f);
	return a->nframe > 0;
}
static PyApp *sleep_app;
static void pysleep_draw(void) {   /* the face's ops as drawn (no layer, no rows: one still frame) */
	PyApp *a = sleep_app;
	if (!a) return;
	clear_screen(WHITE);
	for (int i = 0; i < a->nframe; i++)
		if (!pa_is_layer(a->frame[i]) && !pa_is_row(a->frame[i]) && strncmp(a->frame[i], "[\"scroll\",", 10)) pa_draw_op(a, a->frame[i]);
}
static Screen pysleep_screen = {.name = "pysleep", .draw = pysleep_draw};
Screen *pyapp_sleep_screen(const char *id) {   /* (cyberslate.h) ID's sleep face, drawn now or the kept one; NULL: none */
	PyApp *a = pa_by_id(id);
	if (!a) return NULL;
	a->mode = PA_SLEEP, a->visible = 0;
	double t = now_ms();
	int ok = 0;
	for (int k = 0; k < 2 && !ok; k++) {   /* (a second go when the first marked its version bad: the good copy) */
		unsigned long long was = a->ver;
		pa_start(a, NULL);
		ok = a->frames > 0 && a->nframe > 0;
		pa_wait_end(a, 2000);
		if (ok || !was || pa_bad_ver(a) != was) break;   /* (marked bad just now: once more, which runs the good copy) */
	}
	if (ok) {
		face_save(a);
		pa_log(a, "its sleep face drawn (%d ops, %.0f ms)", a->nframe, now_ms() - t);
	} else if (face_load(a)) pa_log(a, "its sleep face failed (%s): the kept one drawn", a->err[0] ? a->err : "no frame");
	else {
		pa_log(a, "its sleep face failed (%s), and none is kept", a->err[0] ? a->err : "no frame");
		a->mode = PA_APP;
		return NULL;
	}
	a->mode = PA_APP;
	sleep_app = a;
	return &pysleep_screen;
}
static int run_headless(PyApp *a, int mode, double ms, const char *what) {   /* (a sync with no screen, waited for: 0 done) */
	a->mode = mode, a->visible = 0, a->sync_ok = 0, a->sync_busy = 1, a->sync_started = now_ms();
	double t = now_ms(), end = t + ms;
	unsigned m = spawn_mark();
	if (!pa_start(a, NULL)) { a->mode = PA_APP, a->sync_busy = 0; return 1; }
	while (!quit && pa_alive(a) && now_ms() < end) {   /* its lines, and its jobs' answers (its web requests) */
		ui_run_since(m, 50);
		struct pollfd p = {a->h.rfd, POLLIN, 0};
		if (a->h.rfd >= 0 && poll(&p, 1, 100) > 0) pa_poll(a);
		else if (a->h.rfd < 0) break;
	}
	if (pa_alive(a)) pa_stop(a, "its sync went on too long"), a->sync_ok = 0;
	int r = a->exiting && !a->crashed && a->sync_ok ? 0 : 1;
	pa_log(a, "%s %s (%.0f s)", what, r ? "failed" : "done", (now_ms() - t) / 1000);
	a->mode = PA_APP, a->sync_busy = 0;
	return r;
}
int pyapp_sleep_sync(const char *id, double ms) {   /* (cyberslate.h) ID's sleep sync, waited for (≤ MS): 0 done, 1 failed, -1 none */
	PyApp *a = pa_by_id(id);
	if (!a || !(pyapp_sleep_caps(id) & 2)) return -1;
	return run_headless(a, PA_SLEEP_SYNC, ms, "its sleep sync");
}
void pyapp_sleep_sync_now(const char *id) {   /* non-blocking sleep_sync bootstrap when a face is chosen with empty cache */
	PyApp *a = pa_by_id(id);
	if (!a || a->sync_busy || pa_alive(a) || !(pyapp_sleep_caps(id) & 2)) return;
	a->mode = PA_SLEEP_SYNC, a->visible = 0, a->sync_ok = 0, a->sync_busy = 1, a->sync_started = now_ms();
	a->hidden_at = 0;
	pa_log(a, "its sleep sync, asked for (no screen)");
	if (!pa_start(a, NULL)) a->mode = PA_APP, a->sync_busy = 0, a->sync_res = 0 + 2;
}
int pyapp_sleep_has_data(const char *id) {   /* 1 if ID has no sleep_sync or its cache/ folder holds at least one non-empty file */
	if (!(pyapp_sleep_caps(id) & 2)) return 1;
	if (!pa_data_ok(id)) return 0;
	char d[700], p[900];
	struct stat dst;
	pa_data(id, d, sizeof(d));
	snprintf(p, sizeof(p), "%s/cache", d);
	if (lstat(p, &dst) != 0 || !S_ISDIR(dst.st_mode)) return 0;
	DIR *dir = opendir(p);
	if (!dir) return 0;
	int found = 0;
	struct dirent *e;
	while ((e = readdir(dir))) {
		if (e->d_name[0] == '.') continue;
		size_t nl = strlen(e->d_name);
		if (nl > 4 && !strcmp(e->d_name + nl - 4, ".tmp")) continue;
		char fp[1100];
		struct stat st;
		snprintf(fp, sizeof(fp), "%s/%s", p, e->d_name);
		if (lstat(fp, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) { found = 1; break; }
	}
	closedir(dir);
	return found;
}

/* ---- background app sync (slate's App(sync=fn), e.g. To-do's CalDAV) -----------------------------------------------
 * The app may run sync while open; the system also triggers it from C screens showing the app's data and from the
 * control center's sync (pyapp_sync_now). Never asleep: a sleep has forgotten the keys. While syncing, the app reports {"c":"sync_state"} so
 * header sync indicators animate. */
/* A has a sync of its own to run with no screen. Its manifest says so: "online" and "core" are each of its sync, and say
 * when the system runs it, in a home where it has never run too. An app that declares neither (its sync runs when it is
 * opened, and at the control center's Sync) said so at a start: ID.caps, bg=1. */
static int syncs(const PyApp *a) {
	char p[700], b[64] = "";
	if (a->online || a->core) return 1;
	caps_path(a->id, p, sizeof(p));
	return read_file(p, b, sizeof(b)) > 0 && strstr(b, "bg=1");
}
/* (cyberslate.h) the apps with a sync of their own; CORE_OR: only those of the core sync ("core": 1 in app.json) and the
 * app CORE_OR (the sleep face's) */
void pyapp_sync_ids(const char **ids, int *n, int max, const char *core_or) {
	*n = 0;
	for (int i = 0; i < pa_npa() && *n < max; i++)
		if (!PA[i]->gone && syncs(PA[i]) && (!core_or || PA[i]->core || !strcmp(PA[i]->id, core_or))) ids[(*n)++] = PA[i]->id;
}
void pyapp_sync_now(const char *id) {   /* (cyberslate.h) now: the running app is asked; else it runs with no screen, not waited for */
	PyApp *a = pa_by_id(id);
	if (!a || a->sync_busy) return;
	if (a->state == PA_RUNNING && pa_alive(a) && a->mode == PA_APP) { pa_send_json(a, "{\"ev\":\"sync\"}"); return; }
	if (!syncs(a) || pa_alive(a)) return;
	a->mode = PA_BG_SYNC, a->visible = 0, a->sync_ok = 0, a->sync_busy = 1, a->sync_started = now_ms();
	a->hidden_at = 0;   /* clear stale close time so pyapp_tick's idle-close check doesn't kill a freshly started sync */
	pa_log(a, "its sync, asked for (no screen)");
	if (!pa_start(a, NULL)) a->mode = PA_APP, a->sync_busy = 0, a->sync_res = 0 + 2;
}
void sw_path(const char *id, char *p, size_t n) { pa_data(id, p, n), strncat(p, "/settings.conf", n - strlen(p) - 1); }
int pyapp_switch(const char *id, int i, const char **name, const char **sub, int *on) {   /* (cyberslate.h) its switch I: 0 none */
	PyApp *a = pa_by_id(id);
	if (!a || i < 0 || i >= a->nsw) return 0;
	char p[740];
	sw_path(id, p, sizeof(p));
	*name = a->sw[i].name, *sub = a->sw[i].sub, *on = cfg_int(p, a->sw[i].key, a->sw[i].def) != 0;
	return 1;
}
void pyapp_switch_flip(const char *id, int i) {   /* (cyberslate.h) switch I turned over; its sync runs (it may want to act) */
	const char *nm, *sub;
	int on;
	if (!pyapp_switch(id, i, &nm, &sub, &on) || !pa_data_ok(id)) return;
	PyApp *a = pa_by_id(id);
	char p[740];
	struct stat st;
	sw_path(id, p, sizeof(p));
	if (lstat(p, &st) == 0 && !S_ISREG(st.st_mode)) return;
	cfg_set(p, a->sw[i].key, on ? "0" : "1");
	pa_log(a, "%s %s", nm, on ? "off" : "on");
	pyapp_sync_now(id);
}
/* ---- declared app settings (kit.Settings): displayed directly on the app's long-press page in Apps rather than in a
 * nested submenu. At startup the app sends {"c":"settings","fields":[...]} with kinds "choice", "model" (populated from
 * cache/models.txt), "voice", "switch", "date" (opens month picker with years), "number" (min/max/step stepper), or
 * "text" (single-line editor). The schema is cached in CYBERSLATE_HOME/pyapps/ID.settings; values are stored in
 * ID/settings.conf, and running apps receive {"ev":"setting","key"}. Uncached or modified apps are probed once headless. */
static void set_path(const char *id, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.settings", cs_home, id); }
void pa_settings_keep(PyApp *a, const char *l, const jtok *t) {
	int f = json_get(l, t, 0, "fields");
	char p[700], tmp[740], d[700];
	static char have[32 << 10];
	if (f < 0 || t[f].type != J_ARR) return;
	size_t n = (size_t)(t[f].end - t[f].start);
	if (n >= sizeof(have)) return;
	set_path(a->id, p, sizeof(p));
	int hn = read_file(p, have, sizeof(have));
	if (hn == (int)n && !memcmp(have, l + t[f].start, n)) return;
	snprintf(d, sizeof(d), "%s/pyapps", cs_home), mkdir(d, 0755);
	snprintf(tmp, sizeof(tmp), "%s.tmp.%d", p, (int)getpid());
	FILE *o = fopen(tmp, "wb");
	if (!o) return;
	int ok = fwrite(l + t[f].start, 1, n, o) == n;
	ok = fclose(o) == 0 && ok;
	if (!ok || rename(tmp, p) != 0) { unlink(tmp); return; }
	pa_log(a, "its settings: kept (%d bytes)", (int)n);
	if (top() == &app_info_screen) redraw(RD_FAST);   /* (its page is open: the rows are there now) */
}
static int mf_field(const char *b, const jtok *t, int obj, const char *key, char *o, size_t n) {   /* a text there; "" if none */
	int k = json_get(b, t, obj, key);
	o[0] = 0;
	return k >= 0 && t[k].type == J_STR ? (int)json_str(b, t, k, o, n) : 0;
}
/* setting I of ID as kept, its choices' own texts in VALS, and what it is set to (ID/settings.conf; its default) */
static int setting_load(const char *id, int i, PySetting *o, char vals[PYSET_MAX][200]) {
	static char b[32 << 10];
	static jtok t[2048];
	char p[740], v[200] = "", kind[16], def[200];
	set_path(id, p, sizeof(p));
	int n = read_file(p, b, sizeof(b)), nt = n > 0 ? json_parse(b, (size_t)n, t, 2048) : -1;
	int f = nt > 0 && t[0].type == J_ARR ? json_at(t, 0, i) : -1;
	if (f < 0 || t[f].type != J_OBJ) return 0;
	memset(o, 0, sizeof(*o));
	mf_field(b, t, f, "kind", kind, sizeof(kind)), mf_field(b, t, f, "key", o->key, sizeof(o->key));
	mf_field(b, t, f, "label", o->label, sizeof(o->label)), mf_field(b, t, f, "heading", o->heading, sizeof(o->heading));
	mf_field(b, t, f, "note", o->note, sizeof(o->note)), mf_field(b, t, f, "default", def, sizeof(def));
	o->kind = kind[0] == 's' ? 's' : kind[0] == 'm' ? 'm' : kind[0] == 'v' ? 'v' : kind[0] == 'd' ? 'd' : kind[0] == 'n' ? 'n' : kind[0] == 't' ? 't' : 'c';
	if (!pa_id_ok(o->key)) return 0;   /* (a word: it is a key in a file) */
	int kv = json_get(b, t, f, "values"), kn = json_get(b, t, f, "names"), ko = json_get(b, t, f, "notes");
	for (int k = 0; o->kind != 'm' && o->kind != 'v' && kv >= 0 && t[kv].type == J_ARR && k < t[kv].size && o->n < PYSET_MAX; k++) {
		int e = json_at(t, kv, k), en = kn >= 0 && t[kn].type == J_ARR ? json_at(t, kn, k) : -1;
		vals[o->n][0] = 0;
		if (e >= 0 && t[e].type == J_STR) json_str(b, t, e, vals[o->n], sizeof(vals[0]));
		snprintf(o->names[o->n], sizeof(o->names[0]), "%s", vals[o->n]);
		if (en >= 0 && t[en].type == J_STR) json_str(b, t, en, o->names[o->n], sizeof(o->names[0]));
		o->n++;
	}
	if (o->kind == 'm') {   /* self-hosted Studio models from cache/models.txt (ID \t NAME …); Claude models are
				 * excluded from app defaults and only selected per-use */
		static char all[64 << 10];
		snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
		if (read_file(p, all, sizeof(all)) <= 0) all[0] = 0;
		for (char *ln = all; *ln && o->n < PYSET_MAX;) {
			char *e = ln + strcspn(ln, "\n"), *nx = *e ? e + 1 : e, *tb;
			*e = 0;
			if ((tb = strchr(ln, '\t')) && !llm_is_claude(ln)) {
				*tb = 0;
				char *nm = tb + 1, *t2 = strchr(nm, '\t');
				if (t2) *t2 = 0;
				snprintf(vals[o->n], sizeof(vals[0]), "%s", ln);
				snprintf(o->names[o->n], sizeof(o->names[0]), "%s", nm[0] ? nm : ln);
				o->n++;
			}
			ln = nx;
		}
		if (!def[0]) snprintf(def, sizeof(def), "default");   /* (none chosen: the endpoint's own default, if it lists one) */
	}
	if (o->kind == 'v') {   /* voice picker (kit.VoicePick): "No voice", then Studio voices (user voices first) as in
				 * Books' picker, plus the app's default if absent from the current list */
		int nv;
		const StudioVoice *sv = studio_voices(&nv);
		int have_def = !def[0] || !strcmp(def, "none");
		for (int k = 0; !have_def && k < nv; k++) have_def = !strcmp(sv[k].id, def);
		snprintf(vals[0], sizeof(vals[0]), "none"), snprintf(o->names[0], sizeof(o->names[0]), "No voice"), o->n = 1;
		if (!have_def) {   /* (next, with the app's name for it: "names"[0], else its id) */
			int e = kn >= 0 && t[kn].type == J_ARR ? json_at(t, kn, 0) : -1;
			snprintf(vals[1], sizeof(vals[0]), "%s", def), snprintf(o->names[1], sizeof(o->names[0]), "%s", def);
			if (e >= 0 && t[e].type == J_STR) json_str(b, t, e, o->names[1], sizeof(o->names[0]));
			o->n = 2;
		}
		for (int k = 0; o->n < PYSET_MAX && k < nv; k++) {
			snprintf(vals[o->n], sizeof(vals[0]), "%s", sv[k].id);
			snprintf(o->names[o->n], sizeof(o->names[0]), "%s%s", sv[k].name, sv[k].group == VG_MINE ? " (yours)" : "");
			o->n++;
		}
		if (!def[0]) snprintf(def, sizeof(def), "none");
	}
	sw_path(id, p, sizeof(p));
	if (!cfg_get(p, o->key, v, sizeof(v))) snprintf(v, sizeof(v), "%s", def);
	if (o->kind == 'd' || o->kind == 'n' || o->kind == 't') {   /* (a value of its own, not one of a list) */
		char nb[40];
		snprintf(o->value, sizeof(o->value), "%s", v);
		o->lo = mf_field(b, t, f, "min", nb, sizeof(nb)) ? strtod(nb, NULL) : 0;
		o->hi = mf_field(b, t, f, "max", nb, sizeof(nb)) ? strtod(nb, NULL) : 100;
		o->step = mf_field(b, t, f, "step", nb, sizeof(nb)) ? strtod(nb, NULL) : 1;
		if (!(o->step > 0)) o->step = 1;
		if (o->kind == 'd' && o->value[0] && (strlen(o->value) != 10 || o->value[4] != '-' || o->value[7] != '-')) o->value[0] = 0;
		return 1;
	}
	if (o->kind == 's') o->cur = v[0] && strcmp(v, "0");
	else {
		o->cur = -1;
		for (int k = 0; k < o->n; k++)
			if (!strcmp(vals[k], v)) o->cur = k;
		for (int k = 0; o->cur < 0 && k < o->n; k++)
			if (!strcmp(vals[k], def)) o->cur = k;
		if ((o->kind == 'm' || o->kind == 'v') && o->cur < 0 && o->n) o->cur = 0;   /* (none chosen, no "default" listed: the first) */
	}
	int e = ko >= 0 && t[ko].type == J_ARR && o->cur >= 0 ? json_at(t, ko, o->cur) : -1;
	if (e >= 0 && t[e].type == J_STR) json_str(b, t, e, o->note, sizeof(o->note));   /* (a note that depends on the value) */
	return 1;
}
int pyapp_setting(const char *id, int i, PySetting *o) {   /* (cyberslate.h) its setting I and what it is set to; 0: none */
	static char vals[PYSET_MAX][200];
	return setting_load(id, i, o, vals);
}
static void setting_put(PyApp *a, const PySetting *s, const char *val);
void pyapp_setting_pick(const char *id, int i, int k) {   /* (cyberslate.h) its setting I: choice K taken, a switch turned over,
							   * a number stepped down (K 0) or up (K 1) */
	static char vals[PYSET_MAX][200];
	PySetting s;
	PyApp *a = pa_by_id(id);
	char val[200];
	if (!a || !pa_data_ok(id) || !setting_load(id, i, &s, vals)) return;
	if (s.kind == 's') snprintf(val, sizeof(val), "%d", !s.cur);
	else if (s.kind == 'n') {
		double v = strtod(s.value, NULL) + (k ? s.step : -s.step);
		v = v < s.lo ? s.lo : v > s.hi ? s.hi : v;
		snprintf(val, sizeof(val), "%.10g", v);
	} else if (s.kind == 'd' || s.kind == 't') return;   /* (set by pyapp_setting_set) */
	else if (k >= 0 && k < s.n) snprintf(val, sizeof(val), "%s", vals[k]);
	else return;
	setting_put(a, &s, val);
}
void pyapp_setting_set(const char *id, int i, const char *text) {   /* (cyberslate.h) its setting I, a date or a text: set to TEXT */
	static char vals[PYSET_MAX][200];
	PySetting s;
	PyApp *a = pa_by_id(id);
	char val[200];
	if (!a || !pa_data_ok(id) || !setting_load(id, i, &s, vals) || (s.kind != 'd' && s.kind != 't')) return;
	snprintf(val, sizeof(val), "%s", text);
	if (s.kind == 'd' && val[0] && (strlen(val) != 10 || val[4] != '-' || val[7] != '-')) return;
	setting_put(a, &s, val);
}
static void setting_put(PyApp *a, const PySetting *sp, const char *val) {
	PySetting s = *sp;
	char p[740];
	const char *id = a->id;
	if (strpbrk(val, "\r\n")) return;
	struct stat st;
	sw_path(id, p, sizeof(p));
	if (lstat(p, &st) == 0 && !S_ISREG(st.st_mode)) return;
	cfg_set(p, s.key, val);
	pa_log(a, "%s: %s", s.label[0] ? s.label : s.key, val);
	if (a->state == PA_RUNNING && pa_alive(a) && a->mode == PA_APP) {   /* (it runs: told, so it can act on it) */
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"setting\",\"key\":", 22), json_quote(&o, &ol, &oc, s.key, strlen(s.key)), json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o);
		free(o);
	}
}
void pyapp_settings_want(const char *id) {   /* (cyberslate.h) its page opens: its settings asked of it if none are kept, or its code is newer */
	PyApp *a = pa_by_id(id);
	char p[740], c[740], m[800];
	struct stat sp, sm;
	if (!a || a->gone || pa_alive(a)) return;
	set_path(id, p, sizeof(p));
	pa_cur_dir(a, c, sizeof(c));
	snprintf(m, sizeof(m), "%s/main.py", c);
	if (!stat(p, &sp) && !stat(m, &sm) && sp.st_mtime >= sm.st_mtime) return;
	if (stat(p, &sp)) { FILE *o = fopen(p, "wb"); if (o) fputs("[]", o), fclose(o); }   /* (asked once: an app with none says nothing) */
	else utimes(p, NULL);
	if (a->sync_busy) return;
	/* a run with no screen (as its sync's: slate's mode "sync"): it says its settings as it starts, runs its sync if it
	 * has one, and ends */
	a->mode = PA_BG_SYNC, a->visible = 0, a->sync_ok = 0, a->sync_busy = 1, a->sync_started = now_ms();
	a->hidden_at = 0;   /* (as pyapp_sync_now) */
	pa_log(a, "its settings asked of it (no screen)");
	if (!pa_start(a, NULL)) a->mode = PA_APP, a->sync_busy = 0;
}
void pyapp_online(void) {   /* (cyberslate.h; shell.c, Wi-Fi changed) it reaches the internet: the apps that asked ("online": 1) sync */
	if (!wifi_online()) return;
	for (int i = 0; i < pa_npa(); i++)
		if (!PA[i]->gone && PA[i]->online) pyapp_sync_now(PA[i]->id);
}
void pyapp_piggyback(void) {   /* (cyberslate.h; piggyback.c) a phone's page is linked: the same apps sync, through it */
	for (int i = 0; i < pa_npa(); i++)
		if (!PA[i]->gone && PA[i]->online) pyapp_sync_now(PA[i]->id);
}
int pyapp_sync_state(const char *id, int *busy) {   /* (cyberslate.h) 1 worked, 0 failed, -1 waits, 2 not set up / not known */
	PyApp *a = pa_by_id(id);
	if (busy) *busy = a && a->sync_busy;
	return a && a->sync_res ? a->sync_res - 2 : 2;
}


/* ---- per-app inbox: delivers items from the system or other apps (bookmarks, screenshots, handoffs) without C code
 * touching app-internal storage. Each item is CYBERSLATE_HOME/ID/inbox/<ms>-<n>.json (with companion files via
 * pyapp_inbox_path); the app drains them in order via slate's App(inbox=fn) at start and on {"ev":"inbox"}. */
static unsigned inbox_n;
static int inbox_dir(const char *id, char *p, size_t n) {   /* 1: there, a real folder of the app's (not a link it left) */
	struct stat st;
	if (!pa_data_ok(id)) { p[0] = 0; return 0; }
	snprintf(p, n, "%s/%s/inbox", cs_home, id), mkdir(p, 0755), pa_own(id, p);
	return !lstat(p, &st) && S_ISDIR(st.st_mode);
}
int pyapp_inbox_path(const char *id, const char *name, char *p, size_t n) {   /* (cyberslate.h) a file to send with an item */
	char d[700];
	p[0] = 0;
	if (!inbox_dir(id, d, sizeof(d))) return -1;
	snprintf(p, n, "%s/%s", d, name);
	return 0;
}
/* ---- {"c":"localsend","kinds":"audio,image","max_files":N,"max_bytes":B}: opens the LocalSend receive overlay
 * (localsend.c) so a phone can send matching files. On close, delivers
 * {"ev":"localsend","why":"done"|"cancel"|"timeout","files":[NAME…],"texts":[…]}, with received files moved into
 * CYBERSLATE_HOME/ID/inbox/localsend/ (kept separate from inbox/ JSON items); the app never sees ports or addresses.
 * In sandboxed app-check runs, skips the overlay and injects two stock images and/or a sample text immediately so
 * receive paths are exercised (books/audio-only requests reply "cancel"). */
static char ls_id[32];
static void pa_ls_done(const LsItem *it, int n, const char *why, void *ctx) {
	(void)ctx;
	PyApp *a = pa_by_id(ls_id);
	char d[700], dir[760], dst[1200], *o = NULL, *texts = NULL, *t = malloc(8001);
	size_t ol = 0, oc = 0, tl = 0, tc = 0;
	int nf = 0, nt = 0, have = inbox_dir(ls_id, d, sizeof(d));
	snprintf(dir, sizeof(dir), "%s/localsend", d);
	if (have) {
		struct stat lst;
		mkdir(dir, 0755), pa_own(ls_id, dir);
		if (lstat(dir, &lst) != 0 || !S_ISDIR(lst.st_mode)) have = 0;
	}
#define PUT(s_) json_put(&o, &ol, &oc, s_, strlen(s_))
	PUT("{\"ev\":\"localsend\",\"why\":\""), PUT(why), PUT("\",\"files\":[");
	for (int i = 0; i < n && have; i++) {
		if (it[i].kind == LS_TEXT) {
			int fd = open(it[i].path, O_RDONLY | O_NOFOLLOW);
			ssize_t r = t && fd >= 0 ? read(fd, t, 8000) : -1;
			if (fd >= 0) close(fd);
			if (r <= 0) continue;
			if (nt++) json_put(&texts, &tl, &tc, ",", 1);
			json_quote(&texts, &tl, &tc, t, (size_t)r);
		} else if (!localsend_move(it[i].path, dir, dst, sizeof(dst))) {
			pa_own(ls_id, dst);
			const char *sl = strrchr(dst, '/'), *b = sl ? sl + 1 : dst;
			if (it[i].kind == LS_BOOK && a && !a->vibe) {
				/* Mirror received EPUBs into CyberSlate's own books folder so Books & every app sees them without mixing into stock folders */
				char bdir[700], bdst[1200], btmp[1220];
				pa_book_write_dir(bdir, sizeof(bdir));
				mkdir(bdir, 0755);
				snprintf(bdst, sizeof(bdst), "%s/%s", bdir, b);
				struct stat bst;
				if (!lstat(bdst, &bst)) {
					logm("pyapp %s: book already in library: %s", ls_id, bdst);
				} else {
					snprintf(btmp, sizeof(btmp), "%s/.%s.tmp", bdir, b);
					FILE *in = fopen(dst, "rb"), *out = in ? fopen(btmp, "wb") : NULL;
					if (in && out) {
						char buf[65536];
						size_t r;
						int ok = 1;
						while ((r = fread(buf, 1, sizeof(buf), in)) > 0)
							if (fwrite(buf, 1, r, out) != r) { ok = 0; break; }
						if (fclose(out) != 0) ok = 0;
						fclose(in);
						if (ok && !rename(btmp, bdst)) logm("pyapp %s: book saved to library: %s", ls_id, bdst);
						else unlink(btmp);
					} else {
						if (in) fclose(in);
						if (out) fclose(out);
					}
				}
			}
			if (nf++) PUT(",");
			json_quote(&o, &ol, &oc, b, strlen(b));
		}
	}
	PUT("],\"texts\":[");
	if (texts) json_put(&o, &ol, &oc, texts, tl);
	PUT("]}");
#undef PUT
	logm("pyapp %s: localsend: %s, %d files, %d texts", ls_id, why, nf, nt);
	if (a && o && a->state == PA_RUNNING && pa_alive(a)) pa_send_json(a, o);
	free(o), free(texts), free(t);
}
static int ls_sample(const char *id, const char *rel, const char *name) {   /* CYBERSLATE_DIR/REL into the check's inbox/localsend/NAME: 1 */
	char dd[700], dir[760], src[760], dst[860], b[65536];
	pa_data(id, dd, sizeof(dd));
	snprintf(dir, sizeof(dir), "%s/inbox", dd), mkdir(dir, 0755), pa_own(id, dir);
	snprintf(dir, sizeof(dir), "%s/inbox/localsend", dd), mkdir(dir, 0755), pa_own(id, dir);
	snprintf(src, sizeof(src), "%s/%s", pa_root(), rel), snprintf(dst, sizeof(dst), "%s/%s", dir, name);
	FILE *in = fopen(src, "rb"), *out = in ? fopen(dst, "wb") : NULL;
	size_t r, ok = out != NULL;
	while (ok && (r = fread(b, 1, sizeof(b), in)) > 0) ok = fwrite(b, 1, r, out) == r;
	if (in) fclose(in);
	if (out && fclose(out) != 0) ok = 0;
	if (ok) pa_own(id, dst);
	return (int)ok;
}
void pa_localsend(PyApp *a, const char *l, const jtok *t) {
	int k = json_get(l, t, 0, "kinds"), mf = json_get(l, t, 0, "max_files"), mb = json_get(l, t, 0, "max_bytes");
	char kinds[60] = "any";
	if (k >= 0 && t[k].type == J_STR) json_str(l, t, k, kinds, sizeof(kinds));
	LsAsk ask = {.who = a->name[0] ? a->name : a->id, .kinds = kinds, .max_files = mf >= 0 ? (int)json_int(l, t, mf) : 0,
		     .max_bytes = mb >= 0 ? json_int(l, t, mb) : 0};
	if (pa_sandboxed()) {
		int m = localsend_kinds(kinds), txt = m & (LS_TEXT | LS_ANY);
		int img = (m & (LS_IMAGE | LS_ANY)) && ls_sample(a->id, "icons/world.png", "sample-1.png") && ls_sample(a->id, "icons/socrates.png", "sample-2.png");
		char j[240];
		snprintf(j, sizeof(j), "{\"ev\":\"localsend\",\"why\":\"%s\",\"files\":[%s],\"texts\":[%s]}", img || txt ? "done" : "cancel",
			 img ? "\"sample-1.png\",\"sample-2.png\"" : "", txt ? "\"A sample text, sent from a phone.\"" : "");
		pa_send_json(a, j);
		return;
	}
	snprintf(ls_id, sizeof(ls_id), "%s", a->id);
	if (!a->visible || top() != a->screen || !localsend_receive(&ask, pa_ls_done, NULL))
		pa_send_json(a, "{\"ev\":\"localsend\",\"why\":\"cancel\",\"files\":[],\"texts\":[]}");
}

void pyapp_inbox(const char *id, const char *json) {   /* (cyberslate.h) an item for app ID */
	char d[700], dd[700], p[760];
	pa_data(id, dd, sizeof(dd));
	if (!inbox_dir(id, d, sizeof(d))) { logm("pyapp %s: no inbox (its data folder isn't its own)", id); return; }
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);   /* (the wall clock: in order across processes too) */
	snprintf(p, sizeof(p), "%s/%013lld-%04u.json", d, (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, inbox_n++ % 10000);
	if (write_beneath(dd, p, json, strlen(json))) { logm("pyapp %s: an inbox item not written (%s)", id, p); return; }
	pa_own(id, p);
	PyApp *a = pa_by_id(id);
	if (a && a->state == PA_RUNNING && pa_alive(a) && a->mode == PA_APP) pa_send_json(a, "{\"ev\":\"inbox\"}");
}

