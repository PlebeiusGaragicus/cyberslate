/*
 * pyapp_audio.c — SDK Audio Player bridge (cyberslate-play IPC, audiobook/podcast library RPCs,
 * ownnet hotspot, abook-serve upload server, transcript AI/read-along, and OsPlayer / recordings registration)
 * for pyapps/audio/.
 */
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <sys/stat.h>

#include "abook.h"
#include "bookdirs.h"
#include "btstate.h"
#include "chatdoor.h"
#include "media_session.h"
#include "os.h"
#include "player_ui.h"
#include "pod.h"
#include "pyapp_internal.h"
#include "transcript.h"

/* ---- cyberslate-play helper IPC (multi-file audiobook & podcast playback) ---------------------------------------- */
static OsPlayer pa_audio_player;
static Helper ab_ply_h = HELPER_INIT;
static PyApp *ab_ply_app;
static PyApp *ab_owner_app;        /* stays set while Audio holds a loaded book (even across Voice Memo release) */
static int ab_ply_st;               /* 0 stopped, 1 playing, 2 paused */
static char ab_cur_app[20], ab_cur_id[80], ab_cur_title[300], ab_cur_sub[300], ab_cur_cover[600];

static const char *play_cmd_path(char *buf, size_t n) {
	const char *env = getenv("CYBERSLATE_PLAY_CMD");
	if (env && *env) return env;
	snprintf(buf, n, "%s/bin/cyberslate-play", cs_dir);
	return exists(buf) ? buf : NULL;
}

static void ab_ply_emit(PyApp *a, const char *line) {
	if (!a || !pa_alive(a)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"ab_play\",\"line\":", 23);
	json_quote(&o, &ol, &oc, line, strlen(line));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}

static void ab_ply_line(char *l) {
	PyApp *a = ab_ply_app;
	if (!a || !pa_alive(a)) return;
	ab_ply_emit(a, l);
}

static void ab_ply_poll(void) {
	if (helper_poll(&ab_ply_h, ab_ply_line) < 0) {
		PyApp *a = ab_ply_app;
		helper_stop(&ab_ply_h);
		ab_ply_app = NULL;
		ab_ply_st = 0;
		if (a && pa_alive(a)) ab_ply_emit(a, "ended");
	}
}

void pa_ab_play_stop_any(int send_pause) {
	if (helper_running(&ab_ply_h)) {
		if (send_pause) {
			helper_sendf(&ab_ply_h, "pause"), helper_flush(&ab_ply_h, 80);
			if (ab_ply_h.wfd >= 0) close(ab_ply_h.wfd), ab_ply_h.wfd = -1;
			double end = now_ms() + 150.0;
			while (helper_running(&ab_ply_h) && now_ms() < end) usleep(5000);
		}
		helper_stop(&ab_ply_h);
	}
	ab_ply_app = NULL;
	ab_ply_st = 0;
}
void pa_ab_play_leave(const PyApp *a) {
	if (ab_owner_app == a) ab_owner_app = NULL;
	if (ab_ply_app == a) pa_ab_play_stop_any(1);
}
void pa_ab_set_cur(const char *app, const char *id) {
	if (app) snprintf(ab_cur_app, sizeof(ab_cur_app), "%s", app);
	if (id) snprintf(ab_cur_id, sizeof(ab_cur_id), "%s", id);
}

int pa_ab_play_active_for(const PyApp *a) { return ab_owner_app == a || (ab_ply_app == a && helper_running(&ab_ply_h)); }

void pa_ab_play_start(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int fk = json_get(l, t, 0, "files"), ak = json_get(l, t, 0, "add");
	if (fk < 0 || t[fk].type != J_ARR || t[fk].size <= 0) return;
	int add_mode = ak >= 0 && json_int(l, t, ak) != 0;
	char pbuf[700];
	const char *cmd = play_cmd_path(pbuf, sizeof(pbuf));
	if (!cmd) { ab_ply_emit(a, "err no player"); return; }
	pa_ab_play_stop_any(0);
	audio_claim("audio", &pa_audio_player);
	int nf = t[fk].size;
	if (nf > 256) nf = 256;
	char **files = calloc((size_t)(nf + 2), sizeof(char *));
	if (!files) return;
	int k = 0;
	for (int i = 0; i < nf; i++) {
		int e = json_at(t, fk, i);
		if (e >= 0 && t[e].type == J_STR) {
			char *s = json_strdup(l, t, e);
			if (s && s[0] && !strstr(s, "..")) files[k++] = s;
			else free(s);
		}
	}
	if (k < 1) {
		free(files);
		ab_ply_emit(a, "err no files");
		return;
	}
	/* cyberslate-play reads its playlist over stdin (`add <path>`), regardless of add_mode. */
	(void)add_mode;
	char *av[2] = {(char *)cmd, NULL};
	if (!helper_start(&ab_ply_h, av, NULL)) {
		for (int i = 0; i < k; i++) free(files[i]);
		free(files);
		ab_ply_emit(a, "err player failed to start");
		return;
	}
	ab_ply_app = a;
	ab_owner_app = a;
	ab_ply_st = 1;
	for (int i = 0; i < k; i++) helper_sendf(&ab_ply_h, "add %s", files[i]);
	for (int i = 0; i < k; i++) free(files[i]);
	free(files);
	helper_watch(&ab_ply_h, ab_ply_poll);
}

void pa_ab_play_send(PyApp *a, const char *l, const jtok *t) {
	if (ab_ply_app != a || ab_ply_h.wfd < 0) return;
	int lk = json_get(l, t, 0, "line");
	if (lk < 0) return;
	char *s = json_strdup(l, t, lk);
	if (!s) return;
	if (!strncmp(s, "go ", 3) || !strcmp(s, "resume")) {
		ab_ply_st = 1;
		audio_claim("audio", &pa_audio_player);
	} else if (!strcmp(s, "pause")) ab_ply_st = 2;
	size_t n = strlen(s);
	char *buf = malloc(n + 2);
	if (buf) {
		memcpy(buf, s, n);
		buf[n] = '\n', buf[n + 1] = 0;
		helper_send(&ab_ply_h, buf, n + 1);
		free(buf);
	}
	free(s);
}

/* Async 60 s clip maker: `cyberslate-play clip FILE FROM_MS TO_MS OUT` */
typedef struct { PyApp *a; long id; unsigned gen; char clip[160]; } ClipJob;
static void clip_done(int st, const char *out, void *ctx) {
	(void)out;
	ClipJob *j = (ClipJob *)ctx;
	if (j->a && j->a->state == PA_RUNNING && pa_alive(j->a) && j->a->jobs_gen == j->gen) {
		char *o = NULL, hd[96];
		size_t ol = 0, oc = 0;
		int n = snprintf(hd, sizeof(hd), "{\"ev\":\"job\",\"id\":%ld,\"status\":%d,\"out\":", j->id, st == 0 ? 0 : 1);
		json_put(&o, &ol, &oc, hd, (size_t)n);
		json_quote(&o, &ol, &oc, j->clip, strlen(j->clip));
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(j->a, o), free(o);
	}
	free(j);
}

void pa_ab_play_clip(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int ik = json_get(l, t, 0, "id"), fk = json_get(l, t, 0, "file"), dk = json_get(l, t, 0, "dir");
	int ck = json_get(l, t, 0, "clip"), ak = json_get(l, t, 0, "from_ms"), bk = json_get(l, t, 0, "to_ms");
	if (ik < 0 || fk < 0 || dk < 0 || ck < 0) return;
	long id = (long)json_int(l, t, ik);
	char file[1200] = "", dir[32] = "", clip[160] = "", pbuf[700];
	json_str(l, t, fk, file, sizeof(file));
	json_str(l, t, dk, dir, sizeof(dir));
	json_str(l, t, ck, clip, sizeof(clip));
	long a_ms = ak >= 0 ? (long)json_int(l, t, ak) : 0;
	long b_ms = bk >= 0 ? (long)json_int(l, t, bk) : 60000;
	const char *cmd = play_cmd_path(pbuf, sizeof(pbuf));
	if (!cmd || !file[0] || strstr(file, "..") || strstr(clip, "..") || strchr(clip, '/') ||
	    (strcmp(dir, "podcasts") && strcmp(dir, "audiobooks"))) return;
	char cdir[1000], outp[1200], qc[800], qf[1300], qo[1300], sh[4096];
	snprintf(cdir, sizeof(cdir), "%s/%s", cs_home, dir), mkdir(cdir, 0755);
	snprintf(cdir, sizeof(cdir), "%s/%s/clips", cs_home, dir), mkdir(cdir, 0755);
	snprintf(outp, sizeof(outp), "%s/%s", cdir, clip);
	sh_quote(qc, sizeof(qc), cmd);
	sh_quote(qf, sizeof(qf), file);
	sh_quote(qo, sizeof(qo), outp);
	snprintf(sh, sizeof(sh), "%s clip %s %ld %ld %s", qc, qf, a_ms, b_ms, qo);
	ClipJob *j = calloc(1, sizeof(*j));
	if (!j) return;
	j->a = a, j->id = id, j->gen = a->jobs_gen;
	snprintf(j->clip, sizeof(j->clip), "%s", clip);
	if (spawn(sh, clip_done, j) < 0) {
		clip_done(1, "", j);
	}
}

/* ---- Audiobooks & Podcasts library queries ----------------------------------------------------------------------- */
void pa_q_abooks_load(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "{\"stale\":0,\"books\":[]}", 22); return; }
	AbBook *bk = NULL;
	int nb = abook_load(&bk);
	int stale = (nb < 0 || abook_stale()) ? 1 : 0;
	if (nb < 0) nb = 0;
	char num[128];
	int n = snprintf(num, sizeof(num), "{\"stale\":%d,\"books\":[", stale);
	json_put(o, ol, oc, num, (size_t)n);
	for (int i = 0; i < nb; i++) {
		AbBook *b = &bk[i];
		if (i) json_put(o, ol, oc, ",", 1);
		json_put(o, ol, oc, "{\"id\":", 6), json_quote(o, ol, oc, b->id, strlen(b->id));
		json_put(o, ol, oc, ",\"dir\":", 7), json_quote(o, ol, oc, b->dir ? b->dir : "", b->dir ? strlen(b->dir) : 0);
		json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, b->title ? b->title : "", b->title ? strlen(b->title) : 0);
		json_put(o, ol, oc, ",\"author\":", 10), json_quote(o, ol, oc, b->author ? b->author : "", b->author ? strlen(b->author) : 0);
		json_put(o, ol, oc, ",\"cover\":", 9), json_quote(o, ol, oc, b->cover ? b->cover : "", b->cover ? strlen(b->cover) : 0);
		n = snprintf(num, sizeof(num), ",\"ms\":%.0f,\"file\":%d,\"at\":%.0f,\"finished\":%d,\"when\":%ld,\"files\":[",
			     b->ms, b->file, b->at, b->finished, b->when);
		json_put(o, ol, oc, num, (size_t)n);
		for (int j = 0; j < b->nf; j++) {
			if (j) json_put(o, ol, oc, ",", 1);
			json_put(o, ol, oc, "[", 1);
			json_quote(o, ol, oc, b->f[j].path ? b->f[j].path : "", b->f[j].path ? strlen(b->f[j].path) : 0);
			json_put(o, ol, oc, ",", 1);
			json_quote(o, ol, oc, b->f[j].name ? b->f[j].name : "", b->f[j].name ? strlen(b->f[j].name) : 0);
			n = snprintf(num, sizeof(num), ",%.0f,%.0f]", b->f[j].ms, b->f[j].start);
			json_put(o, ol, oc, num, (size_t)n);
		}
		json_put(o, ol, oc, "],\"chs\":[", 9);
		for (int j = 0; j < b->nch; j++) {
			if (j) json_put(o, ol, oc, ",", 1);
			json_put(o, ol, oc, "[", 1);
			json_quote(o, ol, oc, b->ch[j].name ? b->ch[j].name : "", b->ch[j].name ? strlen(b->ch[j].name) : 0);
			n = snprintf(num, sizeof(num), ",%.0f]", b->ch[j].ms);
			json_put(o, ol, oc, num, (size_t)n);
		}
		json_put(o, ol, oc, "]}", 2);
	}
	json_put(o, ol, oc, "]}", 2);
	abook_free(bk, nb);
}

typedef struct { char path[1024], artist[160], title[240]; } MTrack;
static int mtrack_ext_ok(const char *nm) {
	const char *dot = strrchr(nm, '.');
	if (!dot) return 0;
	return !strcasecmp(dot, ".mp3") || !strcasecmp(dot, ".m4a") || !strcasecmp(dot, ".wav") ||
	       !strcasecmp(dot, ".flac") || !strcasecmp(dot, ".ogg") || !strcasecmp(dot, ".opus");
}
static void mtrack_trim(char *s) {
	char *p = s;
	while (*p == ' ' || *p == '\t') p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}
static void mtrack_scan_dir(const char *dir, const char *leaf, int depth, MTrack **out, int *n, int *cap) {
	if (depth > 4) return;
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s", dir, de->d_name);
		struct stat st;
		if (stat(fp, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			mtrack_scan_dir(fp, de->d_name, depth + 1, out, n, cap);
		} else if (S_ISREG(st.st_mode) && mtrack_ext_ok(de->d_name)) {
			if (*n >= *cap) {
				int nc = *cap ? *cap * 2 : 64;
				MTrack *nt = realloc(*out, (size_t)nc * sizeof(*nt));
				if (!nt) break;
				*out = nt, *cap = nc;
			}
			MTrack *t = &(*out)[(*n)++];
			memset(t, 0, sizeof(*t));
			snprintf(t->path, sizeof(t->path), "%s", fp);
			char base[240];
			snprintf(base, sizeof(base), "%s", de->d_name);
			char *dot = strrchr(base, '.');
			if (dot) *dot = 0;
			char *sep = strstr(base, " - ");
			if (sep) {
				*sep = 0;
				snprintf(t->artist, sizeof(t->artist), "%s", base);
				snprintf(t->title, sizeof(t->title), "%s", sep + 3);
				mtrack_trim(t->artist), mtrack_trim(t->title);
			} else {
				const char *fld = (leaf && strcmp(leaf, "library") && strcmp(leaf, "music") && strcmp(leaf, "Music")) ? leaf : "";
				snprintf(t->artist, sizeof(t->artist), "%s", fld);
				snprintf(t->title, sizeof(t->title), "%s", base);
				mtrack_trim(t->title);
			}
		}
	}
	closedir(d);
}
static int mtrack_cmp(const void *a, const void *b) {
	const MTrack *x = (const MTrack *)a, *y = (const MTrack *)b;
	int c = strcasecmp(x->artist[0] ? x->artist : "zzz", y->artist[0] ? y->artist : "zzz");
	return c ? c : strcasecmp(x->title, y->title);
}
void pa_q_music_scan(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "[]", 2); return; }
	MTrack *tr = NULL;
	int n = 0, cap = 0;
	char d1[900], d2[900];
	snprintf(d1, sizeof(d1), "%s/music/library", cs_home);
	mtrack_scan_dir(d1, "library", 0, &tr, &n, &cap);
	snprintf(d2, sizeof(d2), "%s/Music", audiobooks_dir());
	mtrack_scan_dir(d2, "Music", 0, &tr, &n, &cap);
	if (n > 1) qsort(tr, (size_t)n, sizeof(*tr), mtrack_cmp);
	json_put(o, ol, oc, "[", 1);
	for (int i = 0; i < n; i++) {
		if (i) json_put(o, ol, oc, ",", 1);
		json_put(o, ol, oc, "{\"path\":", 8), json_quote(o, ol, oc, tr[i].path, strlen(tr[i].path));
		json_put(o, ol, oc, ",\"artist\":", 10), json_quote(o, ol, oc, tr[i].artist, strlen(tr[i].artist));
		json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, tr[i].title, strlen(tr[i].title));
		json_put(o, ol, oc, "}", 1);
	}
	json_put(o, ol, oc, "]", 1);
	free(tr);
}

void pa_abook_save_place_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	AbBook b;
	memset(&b, 0, sizeof(b));
	int ik = json_get(l, t, 0, "id"), fk = json_get(l, t, 0, "file"), ak = json_get(l, t, 0, "at"), fnk = json_get(l, t, 0, "finished");
	if (ik < 0) return;
	json_str(l, t, ik, b.id, sizeof(b.id));
	b.file = fk >= 0 ? (int)json_int(l, t, fk) : 0;
	b.at = ak >= 0 ? strtod(l + t[ak].start, NULL) : 0.0;
	b.finished = fnk >= 0 ? (int)json_int(l, t, fnk) : 0;
	abook_save_place(&b);
}

typedef struct { PyApp *a; long id; unsigned gen; char log_pfx[64], tmp[900]; } SimpleJob;
static void simple_job_done(int st, const char *out, void *ctx) {
	SimpleJob *j = (SimpleJob *)ctx;
	if (j->tmp[0]) unlink(j->tmp);
	if (j->log_pfx[0]) {
		char msg[320] = "";
		if (out) {
			snprintf(msg, sizeof(msg), "%s", out);
			size_t n = strlen(msg);
			while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = 0;
		}
		if (st == 0) {
			if (!strcmp(j->log_pfx, "podcasts: the feed") && !strncmp(msg, "ok ", 3)) {
				int ne = atoi(msg + 3);
				const char *sp = strchr(msg + 3, ' ');
				logm("podcasts: %s: %d episodes, refreshed", sp ? sp + 1 : "", ne);
			} else logm("%s: %s", j->log_pfx, msg);
		} else logm("%s failed (%d): %s", j->log_pfx, st, msg);
	}
	if (j->a && j->a->state == PA_RUNNING && pa_alive(j->a) && j->a->jobs_gen == j->gen) {
		char *o = NULL, hd[96];
		size_t ol = 0, oc = 0;
		int n = snprintf(hd, sizeof(hd), "{\"ev\":\"job\",\"id\":%ld,\"status\":%d,\"out\":", j->id, st);
		json_put(&o, &ol, &oc, hd, (size_t)n);
		json_quote(&o, &ol, &oc, out ? out : "", out ? strlen(out) : 0);
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(j->a, o), free(o);
	}
	free(j);
}

void pa_abook_index_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int ik = json_get(l, t, 0, "id");
	SimpleJob *j = calloc(1, sizeof(*j));
	if (!j) return;
	j->a = a, j->id = ik >= 0 ? (long)json_int(l, t, ik) : 0, j->gen = a->jobs_gen;
	snprintf(j->log_pfx, sizeof(j->log_pfx), "audiobooks: index");
	os_sub(NULL, (const char *const[]){"abook-index", NULL}, simple_job_done, j);
}

/* ---- Podcasts library queries & mutations ------------------------------------------------------------------------ */
typedef struct { char name[80]; long long size; } PodDirEnt;

static int pde_cmp(const void *a, const void *b) {
	return strcmp(((const PodDirEnt *)a)->name, ((const PodDirEnt *)b)->name);
}

static PodDirEnt *scan_show_dir(const char *sdir, int *out_n) {
	*out_n = 0;
	DIR *d = opendir(sdir);
	if (!d) return NULL;
	PodDirEnt *v = NULL;
	int n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		const char *nm = de->d_name;
		if (nm[0] == '.') continue;
		size_t nl = strlen(nm);
		int is_part = (nl > 5 && !strcmp(nm + nl - 5, ".part"));
		int is_aud = (nl > 4 && (!strcasecmp(nm + nl - 4, ".mp3") || !strcasecmp(nm + nl - 4, ".m4a")));
		if (!is_part && !is_aud) continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 32;
			PodDirEnt *nv = realloc(v, sizeof(PodDirEnt) * (size_t)cap);
			if (!nv) break;
			v = nv;
		}
		snprintf(v[n].name, sizeof(v[n].name), "%s", nm);
		v[n].size = 1;
		if (is_part || is_aud) {
			char fp[1024];
			struct stat st;
			snprintf(fp, sizeof(fp), "%s/%s", sdir, nm);
			v[n].size = stat(fp, &st) == 0 ? (long long)st.st_size : 0;
		}
		n++;
	}
	closedir(d);
	if (n > 1) qsort(v, (size_t)n, sizeof(PodDirEnt), pde_cmp);
	*out_n = n;
	return v;
}

static const PodDirEnt *find_show_ent(const PodDirEnt *v, int n, const char *name) {
	int lo = 0, hi = n - 1;
	while (lo <= hi) {
		int m = (lo + hi) >> 1;
		int c = strcmp(v[m].name, name);
		if (c < 0) lo = m + 1;
		else if (c > 0) hi = m - 1;
		else return &v[m];
	}
	return NULL;
}

void pa_q_pods_load(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "{\"saved\":0,\"shows\":[]}", 22); return; }
	Pods p;
	memset(&p, 0, sizeof(p));
	pod_load(&p);
	pod_have_reset(&p);
	char num[160], artp[800], artb[800], fpath[1000], sdir[800];
	int n = snprintf(num, sizeof(num), "{\"saved\":%.0f,\"root\":", p.saved);
	json_put(o, ol, oc, num, (size_t)n);
	const char *rt = pod_root();
	json_quote(o, ol, oc, rt, strlen(rt));
	json_put(o, ol, oc, ",\"shows\":[", 10);
	for (int i = 0; i < p.n; i++) {
		PodShow *s = &p.s[i];
		if (i) json_put(o, ol, oc, ",", 1);
		pod_art(s, artp, sizeof(artp));
		pod_art_big(s, artb, sizeof(artb));
		snprintf(sdir, sizeof(sdir), "%s/%s", rt, s->id);
		int nd = 0;
		PodDirEnt *dent = scan_show_dir(sdir, &nd);
		json_put(o, ol, oc, "{\"id\":", 6), json_quote(o, ol, oc, s->id, strlen(s->id));
		json_put(o, ol, oc, ",\"feed\":", 8), json_quote(o, ol, oc, s->feed ? s->feed : "", s->feed ? strlen(s->feed) : 0);
		json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, s->title ? s->title : "", s->title ? strlen(s->title) : 0);
		json_put(o, ol, oc, ",\"author\":", 10), json_quote(o, ol, oc, s->author ? s->author : "", s->author ? strlen(s->author) : 0);
		json_put(o, ol, oc, ",\"art\":", 7), json_quote(o, ol, oc, s->art ? s->art : "", s->art ? strlen(s->art) : 0);
		json_put(o, ol, oc, ",\"art_path\":", 12), json_quote(o, ol, oc, exists(artp) ? artp : "", exists(artp) ? strlen(artp) : 0);
		json_put(o, ol, oc, ",\"art_big\":", 11), json_quote(o, ol, oc, exists(artb) ? artb : "", exists(artb) ? strlen(artb) : 0);
		n = snprintf(num, sizeof(num), ",\"since\":%ld,\"checked\":%ld,\"latest\":%ld,\"eps\":[", s->since, s->checked, s->latest);
		json_put(o, ol, oc, num, (size_t)n);
		int emitted = 0;
		for (int j = 0; j < s->nep; j++) {
			PodEp *e = &s->ep[j];
			pod_file(s, e, fpath, sizeof(fpath));
			const char *bn = strrchr(fpath, '/');
			bn = bn ? bn + 1 : fpath;
			const PodDirEnt *fe = dent ? find_show_ent(dent, nd, bn) : NULL;
			int hv = (fe && fe->size > 0) ? 1 : 0;
			long long pt = -1;
			if (!hv && dent) {
				char pbn[96];
				snprintf(pbn, sizeof(pbn), "%s.part", bn);
				const PodDirEnt *pe = find_show_ent(dent, nd, pbn);
				if (pe) pt = pe->size;
			}
			/* Always emit downloaded/partial/active/recent episodes; skip ancient unplayed back-catalog past 60 */
			int keep = (j < 60) || hv || pt >= 0 || e->played || e->at > 0 || e->when || e->added;
			if (!keep) continue;
			if (emitted++) json_put(o, ol, oc, ",", 1);
			json_put(o, ol, oc, "{\"id\":", 6), json_quote(o, ol, oc, e->id, strlen(e->id));
			json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, e->title ? e->title : "", e->title ? strlen(e->title) : 0);
			json_put(o, ol, oc, ",\"url\":", 7), json_quote(o, ol, oc, e->url ? e->url : "", e->url ? strlen(e->url) : 0);
			json_put(o, ol, oc, ",\"file\":", 8), json_quote(o, ol, oc, fpath, strlen(fpath));
			n = snprintf(num, sizeof(num), ",\"pub\":%ld,\"ms\":%.0f,\"size\":%lld,\"played\":%d,\"at\":%.0f,\"when\":%ld,\"added\":%ld,\"have\":%d,\"part\":%lld}",
				     e->pub, e->ms, e->size, e->played, e->at, e->when, e->added, hv, pt);
			json_put(o, ol, oc, num, (size_t)n);
		}
		free(dent);
		json_put(o, ol, oc, "]}", 2);
	}
	json_put(o, ol, oc, "]}", 2);
	pod_free(&p);
}

void pa_q_pod_notes(PyApp *a, const char *sid, const char *eid, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !sid[0] || !eid[0]) { json_put(o, ol, oc, "\"\"", 2); return; }
	PodShow s;
	PodEp e;
	memset(&s, 0, sizeof(s)), memset(&e, 0, sizeof(e));
	snprintf(s.id, sizeof(s.id), "%s", sid);
	snprintf(e.id, sizeof(e.id), "%s", eid);
	char *nt = pod_notes(&s, &e);
	if (nt) json_quote(o, ol, oc, nt, strlen(nt)), free(nt);
	else json_put(o, ol, oc, "\"\"", 2);
}

void pa_pod_mutate(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int opk = json_get(l, t, 0, "op");
	if (opk < 0) return;
	char op[32] = "";
	json_str(l, t, opk, op, sizeof(op));
	Pods p;
	memset(&p, 0, sizeof(p));
	pod_load(&p);
	if (!strcmp(op, "ep_state")) {
		char sid[24] = "", eid[24] = "";
		int sk = json_get(l, t, 0, "sid"), ek = json_get(l, t, 0, "eid");
		if (sk >= 0) json_str(l, t, sk, sid, sizeof(sid));
		if (ek >= 0) json_str(l, t, ek, eid, sizeof(eid));
		for (int i = 0; i < p.n; i++) {
			if (strcmp(p.s[i].id, sid)) continue;
			for (int j = 0; j < p.s[i].nep; j++) {
				PodEp *e = &p.s[i].ep[j];
				if (strcmp(e->id, eid)) continue;
				int k;
				if ((k = json_get(l, t, 0, "at")) >= 0) e->at = strtod(l + t[k].start, NULL);
				if ((k = json_get(l, t, 0, "ms")) >= 0) e->ms = strtod(l + t[k].start, NULL);
				if ((k = json_get(l, t, 0, "played")) >= 0) e->played = (int)json_int(l, t, k);
				if ((k = json_get(l, t, 0, "when")) >= 0) e->when = (long)json_int(l, t, k);
				if ((k = json_get(l, t, 0, "added")) >= 0) e->added = (long)json_int(l, t, k);
				if ((k = json_get(l, t, 0, "saved")) >= 0) p.saved = strtod(l + t[k].start, NULL);
				pod_save_state(&p);
				break;
			}
			break;
		}
	} else if (!strcmp(op, "add")) {
		char feed[600] = "", title[240] = "", author[240] = "", art[600] = "";
		int k;
		if ((k = json_get(l, t, 0, "feed")) >= 0) json_str(l, t, k, feed, sizeof(feed));
		if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
		if ((k = json_get(l, t, 0, "author")) >= 0) json_str(l, t, k, author, sizeof(author));
		if ((k = json_get(l, t, 0, "art")) >= 0) json_str(l, t, k, art, sizeof(art));
		if (feed[0]) pod_add(&p, feed, title, author, art), pod_save(&p);
	} else if (!strcmp(op, "remove")) {
		char sid[24] = "";
		int sk = json_get(l, t, 0, "sid");
		if (sk >= 0) json_str(l, t, sk, sid, sizeof(sid));
		for (int i = 0; i < p.n; i++)
			if (!strcmp(p.s[i].id, sid)) { pod_remove(&p, i), pod_save(&p); break; }
	} else if (!strcmp(op, "drop_file")) {
		char sid[24] = "", eid[24] = "";
		int sk = json_get(l, t, 0, "sid"), ek = json_get(l, t, 0, "eid");
		if (sk >= 0) json_str(l, t, sk, sid, sizeof(sid));
		if (ek >= 0) json_str(l, t, ek, eid, sizeof(eid));
		for (int i = 0; i < p.n; i++) {
			if (strcmp(p.s[i].id, sid)) continue;
			for (int j = 0; j < p.s[i].nep; j++)
				if (!strcmp(p.s[i].ep[j].id, eid)) { pod_drop_file(&p.s[i], &p.s[i].ep[j]); break; }
			break;
		}
	} else if (!strcmp(op, "checked")) {
		char sid[24] = "";
		int sk = json_get(l, t, 0, "sid"), tk = json_get(l, t, 0, "ts");
		if (sk >= 0) json_str(l, t, sk, sid, sizeof(sid));
		long ts = tk >= 0 ? (long)json_int(l, t, tk) : (long)time(NULL);
		for (int i = 0; i < p.n; i++)
			if (!strcmp(p.s[i].id, sid)) {
				pod_read_eps(&p.s[i]);
				pod_info(&p.s[i]);
				p.s[i].checked = ts;
				if (p.s[i].nep > 0 && p.s[i].ep[0].pub > p.s[i].latest) p.s[i].latest = p.s[i].ep[0].pub;
				pod_save(&p);
				break;
			}
	}
	pod_free(&p);
}

void pa_pod_sub_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int ik = json_get(l, t, 0, "id"), kk = json_get(l, t, 0, "kind"), sk = json_get(l, t, 0, "sid"), fk = json_get(l, t, 0, "file");
	if (ik < 0 || kk < 0 || sk < 0 || fk < 0) return;
	char kind[24] = "", sid[24] = "", file[800] = "";
	json_str(l, t, kk, kind, sizeof(kind));
	json_str(l, t, sk, sid, sizeof(sid));
	json_str(l, t, fk, file, sizeof(file));
	if (strstr(file, "..") || strchr(sid, '/') || strstr(sid, "..")) return;
	SimpleJob *j = calloc(1, sizeof(*j));
	if (!j) return;
	j->a = a, j->id = (long)json_int(l, t, ik), j->gen = a->jobs_gen;
	if (!strcmp(kind, "feed")) {
		snprintf(j->log_pfx, sizeof(j->log_pfx), "podcasts: the feed");
		os_sub(NULL, (const char *const[]){"pod-feed", sid, file, NULL}, simple_job_done, j);
	} else if (!strcmp(kind, "fetch_feed")) {
		char pdir[800], qt[1000], qu[1000], pre[2400];
		snprintf(pdir, sizeof(pdir), "%s/podcasts", cs_home), mkdir(pdir, 0755);
		snprintf(j->tmp, sizeof(j->tmp), "%s/podcasts/%s.rss", cs_home, sid);
		snprintf(j->log_pfx, sizeof(j->log_pfx), "podcasts: the feed");
		sh_quote(qt, sizeof(qt), j->tmp), sh_quote(qu, sizeof(qu), file);
		snprintf(pre, sizeof(pre), "curl -fsSL -m 20 -o %s %s", qt, qu);
		os_sub(pre, (const char *const[]){"pod-feed", sid, j->tmp, NULL}, simple_job_done, j);
	} else if (!strcmp(kind, "art") || !strcmp(kind, "fetch_art")) {
		PodShow s;
		memset(&s, 0, sizeof(s));
		snprintf(s.id, sizeof(s.id), "%s", sid);
		char dst[800], big[800];
		pod_art(&s, dst, sizeof(dst));
		pod_art_big(&s, big, sizeof(big));
		if (!strcmp(kind, "fetch_art")) {
			char pdir[800], qt[1000], qu[1000], pre[2400];
			snprintf(pdir, sizeof(pdir), "%s/podcasts", cs_home), mkdir(pdir, 0755);
			snprintf(j->tmp, sizeof(j->tmp), "%s/podcasts/%s.dl", cs_home, sid);
			sh_quote(qt, sizeof(qt), j->tmp), sh_quote(qu, sizeof(qu), file);
			snprintf(pre, sizeof(pre), "curl -fsSL -m 20 -o %s %s", qt, qu);
			os_sub(pre, (const char *const[]){"pod-art", j->tmp, dst, big, "360", "1024", NULL}, simple_job_done, j);
		} else {
			os_sub(NULL, (const char *const[]){"pod-art", file, dst, big, "360", "1024", NULL}, simple_job_done, j);
		}
	} else if (!strcmp(kind, "fetch_ep")) {
		/* file = "<dst_path>\t<url>" -> download atomically into <dst>.part and rename to <dst> */
		char *tab = strchr(file, '\t');
		const char *rt = pod_root();
		size_t rtl = strlen(rt);
		if (!tab || !tab[1] || strncmp(file, rt, rtl) || file[rtl] != '/') {
			free(j);
			return;
		}
		*tab = 0;
		const char *dst = file, *url = tab + 1;
		char sdir[800], part[900], qd[1100], qp[1100], qu[1100], cmd[3600];
		snprintf(sdir, sizeof(sdir), "%s/%s", rt, sid);
		mkdir(rt, 0755), mkdir(sdir, 0755);
		snprintf(part, sizeof(part), "%s.part", dst);
		sh_quote(qd, sizeof(qd), dst), sh_quote(qp, sizeof(qp), part), sh_quote(qu, sizeof(qu), url);
		snprintf(cmd, sizeof(cmd), "curl -fsSL -C - -m 600 -o %s %s && mv %s %s", qp, qu, qp, qd);
		snprintf(j->log_pfx, sizeof(j->log_pfx), "podcasts: download");
		spawn(cmd, simple_job_done, j);
	} else {
		free(j);
	}
}

/* ---- audio_store_get/set/clip_drop ($CYBERSLATE_HOME/{podcasts,audiobooks,config}/<name>) ------------------------ */
static int audio_dir_ok(const char *d) {
	return d && (!strcmp(d, "podcasts") || !strcmp(d, "audiobooks") || !strcmp(d, "config"));
}
static int audio_name_ok(const char *s) {
	if (!s || !s[0] || s[0] == '.' || strlen(s) > 120) return 0;
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
			return 0;
	}
	return 1;
}

void pa_q_audio_store_list(PyApp *a, const char *dir, const char *suffix, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !audio_dir_ok(dir)) { json_put(o, ol, oc, "[]", 2); return; }
	char dp[1000];
	snprintf(dp, sizeof(dp), "%s/%s", cs_home, dir);
	DIR *d = opendir(dp);
	if (!d) { json_put(o, ol, oc, "[]", 2); return; }
	json_put(o, ol, oc, "[", 1);
	struct dirent *de;
	size_t sl = suffix ? strlen(suffix) : 0;
	int n = 0;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		size_t nl = strlen(de->d_name);
		if (sl && (nl < sl || strcmp(de->d_name + nl - sl, suffix))) continue;
		if (n++) json_put(o, ol, oc, ",", 1);
		json_quote(o, ol, oc, de->d_name, nl);
	}
	closedir(d);
	json_put(o, ol, oc, "]", 1);
}

void pa_q_audio_store_get(PyApp *a, const char *dir, const char *name, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !audio_dir_ok(dir) || !audio_name_ok(name)) { json_put(o, ol, oc, "\"\"", 2); return; }
	char p[1400];
	snprintf(p, sizeof(p), "%s/%s/%s", cs_home, dir, name);
	FILE *f = fopen(p, "rb");
	if (!f) { json_put(o, ol, oc, "\"\"", 2); return; }
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	if (sz < 0 || sz > 512 * 1024) { fclose(f); json_put(o, ol, oc, "\"\"", 2); return; }
	fseek(f, 0, SEEK_SET);
	char *b = malloc((size_t)sz + 1);
	if (!b) { fclose(f); json_put(o, ol, oc, "\"\"", 2); return; }
	size_t n = fread(b, 1, (size_t)sz, f);
	fclose(f);
	b[n] = 0;
	json_quote(o, ol, oc, b, n);
	free(b);
}

void pa_audio_store_set(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int dk = json_get(l, t, 0, "dir"), nk = json_get(l, t, 0, "name"), tk = json_get(l, t, 0, "text");
	if (dk < 0 || nk < 0 || tk < 0) return;
	char dir[32] = "", name[140] = "";
	json_str(l, t, dk, dir, sizeof(dir));
	json_str(l, t, nk, name, sizeof(name));
	if (!audio_dir_ok(dir) || !audio_name_ok(name)) return;
	char *txt = json_strdup(l, t, tk);
	if (!txt) return;
	char dp[1000], p[1400];
	snprintf(dp, sizeof(dp), "%s/%s", cs_home, dir), mkdir(dp, 0755);
	snprintf(p, sizeof(p), "%s/%s", dp, name);
	if (!txt[0]) unlink(p);
	else write_file(p, txt);
	free(txt);
}

void pa_audio_clip_drop(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int dk = json_get(l, t, 0, "dir"), ck = json_get(l, t, 0, "clip");
	if (dk < 0 || ck < 0) return;
	char dir[32] = "", clip[160] = "";
	json_str(l, t, dk, dir, sizeof(dir));
	json_str(l, t, ck, clip, sizeof(clip));
	if ((!strcmp(dir, "podcasts") || !strcmp(dir, "audiobooks")) && audio_name_ok(clip)) {
		char p[1400];
		snprintf(p, sizeof(p), "%s/%s/clips/%s", cs_home, dir, clip);
		unlink(p);
	}
}

/* ---- OwnNet Direct Wi-Fi hotspot + abook-serve HTTP upload server ------------------------------------------------ */
static Helper ab_srv_h = HELPER_INIT;
static PyApp *ab_srv_app;

static void ab_srv_line(char *l) {
	if (!ab_srv_app || !pa_alive(ab_srv_app)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"ab_serve\",\"line\":", 24);
	json_quote(&o, &ol, &oc, l, strlen(l));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(ab_srv_app, o), free(o);
}
static void ab_srv_poll(void) {
	if (helper_poll(&ab_srv_h, ab_srv_line) < 0) {
		helper_stop(&ab_srv_h);
		ab_srv_app = NULL;
	}
}
void pa_ab_serve_stop_any(void) {
	if (helper_running(&ab_srv_h)) helper_stop(&ab_srv_h);
	ab_srv_app = NULL;
}

void pa_ownnet_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int ok = json_get(l, t, 0, "on"), wk = json_get(l, t, 0, "who");
	char who[32] = "audiobooks";
	if (wk >= 0) json_str(l, t, wk, who, sizeof(who));
	ownnet_onoff_for(ok >= 0 && json_int(l, t, ok) ? 1 : 0, who);
}

void pa_q_ownnet_get(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "{}", 2); return; }
	const OsOwnNet *s = ownnet_state();
	char b[128];
	int n = snprintf(b, sizeof(b), "{\"state\":%d,\"ssid\":", s->state);
	json_put(o, ol, oc, b, (size_t)n);
	json_quote(o, ol, oc, s->ssid, strlen(s->ssid));
	json_put(o, ol, oc, ",\"psk\":", 7), json_quote(o, ol, oc, s->psk, strlen(s->psk));
	json_put(o, ol, oc, ",\"ip\":", 6), json_quote(o, ol, oc, s->ip, strlen(s->ip));
	json_put(o, ol, oc, ",\"why\":", 7), json_quote(o, ol, oc, s->why, strlen(s->why));
	json_put(o, ol, oc, "}", 1);
}

void pa_ab_serve_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int ok = json_get(l, t, 0, "on");
	if (!(ok >= 0 && json_int(l, t, ok))) { pa_ab_serve_stop_any(); return; }
	pa_ab_serve_stop_any();
	int ck = json_get(l, t, 0, "code"), pk = json_get(l, t, 0, "port"), mk = json_get(l, t, 0, "mode");
	char code[32] = "0000", port[16] = "8088", mode[32] = "";
	if (ck >= 0) json_str(l, t, ck, code, sizeof(code));
	if (pk >= 0) json_str(l, t, pk, port, sizeof(port));
	if (mk >= 0) json_str(l, t, mk, mode, sizeof(mode));
	const char *root = !strcmp(mode, "podcasts") ? pod_root() : audiobooks_dir();
	mkdir(root, 0755);
	const char *av[6] = {"abook-serve", root, code, port, mode[0] ? mode : NULL, NULL};
	if (os_sub_start(&ab_srv_h, av)) {
		ab_srv_app = a;
		helper_watch(&ab_srv_h, ab_srv_poll);
	}
}

/* ---- Transcript AI & Read-along RPCs ----------------------------------------------------------------------------- */
void pa_q_transcript_info(PyApp *a, const char *key, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !key || !key[0]) { json_put(o, ol, oc, "{}", 2); return; }
	char dir[1200], why[160] = "", pmd[1300];
	transcript_dir_of(key, dir, sizeof(dir));
	int pct = 0, st = transcript_state(dir, &pct, why, sizeof(why));
	int busy = transcript_busy();
	const char *about = strrchr(dir, '/');
	about = about ? about + 1 : dir;
	char b[128];
	int n = snprintf(b, sizeof(b), "{\"state\":%d,\"pct\":%d,\"busy\":%d,\"dir\":", st, pct, busy);
	json_put(o, ol, oc, b, (size_t)n);
	json_quote(o, ol, oc, dir, strlen(dir));
	json_put(o, ol, oc, ",\"about\":", 9), json_quote(o, ol, oc, about, strlen(about));
	json_put(o, ol, oc, ",\"why\":", 7), json_quote(o, ol, oc, why, strlen(why));
	/* Existing Blank Slate chats about this recording */
	char ckey[128];
	chat_key_of(dir, ckey, sizeof(ckey));
	ChatRef rows[24];
	int nc = chat_list(ckey, rows, 24);
	json_put(o, ol, oc, ",\"chats\":[", 10);
	for (int i = 0; i < nc; i++) {
		if (i) json_put(o, ol, oc, ",", 1);
		json_put(o, ol, oc, "{\"id\":", 6), json_quote(o, ol, oc, rows[i].id, strlen(rows[i].id));
		json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, rows[i].title, strlen(rows[i].title));
		n = snprintf(b, sizeof(b), ",\"when\":%ld}", rows[i].when);
		json_put(o, ol, oc, b, (size_t)n);
	}
	json_put(o, ol, oc, "],\"paper\":", 10);
	snprintf(pmd, sizeof(pmd), "%s/paper.md", dir);
	FILE *f = fopen(pmd, "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		if (sz > 0 && sz <= 512 * 1024) {
			fseek(f, 0, SEEK_SET);
			char *txt = malloc((size_t)sz + 1);
			if (txt) {
				size_t rd = fread(txt, 1, (size_t)sz, f);
				txt[rd] = 0;
				json_quote(o, ol, oc, txt, rd);
				free(txt);
			} else json_put(o, ol, oc, "\"\"", 2);
		} else json_put(o, ol, oc, "\"\"", 2);
		fclose(f);
	} else {
		json_put(o, ol, oc, "\"\"", 2);
	}
	json_put(o, ol, oc, ",\"sents\":", 9);
	snprintf(pmd, sizeof(pmd), "%s/sentences.tsv", dir);
	f = fopen(pmd, "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		if (sz > 0 && sz <= 512 * 1024) {
			fseek(f, 0, SEEK_SET);
			char *txt = malloc((size_t)sz + 1);
			if (txt) {
				size_t rd = fread(txt, 1, (size_t)sz, f);
				txt[rd] = 0;
				json_quote(o, ol, oc, txt, rd);
				free(txt);
			} else json_put(o, ol, oc, "\"\"", 2);
		} else json_put(o, ol, oc, "\"\"", 2);
		fclose(f);
	} else {
		json_put(o, ol, oc, "\"\"", 2);
	}
	json_put(o, ol, oc, "}", 1);
}

void pa_transcript_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int opk = json_get(l, t, 0, "op");
	if (opk < 0) return;
	char op[32] = "", key[128] = "", title[256] = "", author[200] = "", app[32] = "", url[600] = "", cid[80] = "";
	json_str(l, t, opk, op, sizeof(op));
	int k;
	if ((k = json_get(l, t, 0, "key")) >= 0) json_str(l, t, k, key, sizeof(key));
	if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
	if ((k = json_get(l, t, 0, "author")) >= 0) json_str(l, t, k, author, sizeof(author));
	if ((k = json_get(l, t, 0, "app")) >= 0) json_str(l, t, k, app, sizeof(app));
	if ((k = json_get(l, t, 0, "url")) >= 0) json_str(l, t, k, url, sizeof(url));
	if ((k = json_get(l, t, 0, "chat_id")) >= 0) json_str(l, t, k, cid, sizeof(cid));
	double secs = (k = json_get(l, t, 0, "secs")) >= 0 ? strtod(l + t[k].start, NULL) : 0.0;
	char dir[1200] = "";
	if (!strcmp(op, "start") || !strcmp(op, "redo") || !strcmp(op, "chat")) {
		int fk = json_get(l, t, 0, "files");
		TrFile tf[64];
		int nf = 0;
		if (fk >= 0 && t[fk].type == J_ARR) {
			double acc_s = 0;
			for (int i = 0; i < t[fk].size && nf < 64; i++) {
				int e = json_at(t, fk, i);
				if (e < 0 || t[e].type != J_ARR || t[e].size < 2) continue;
				int ep = json_at(t, e, 0), es = json_at(t, e, 1);
				if (ep < 0) continue;
				tf[nf].path = json_strdup(l, t, ep);
				tf[nf].start_s = acc_s;
				acc_s += es >= 0 ? strtod(l + t[es].start, NULL) : 0.0;
				if (tf[nf].path) nf++;
			}
		}
		if (nf > 0)
			transcript_prepare(key, title, author, app[0] ? app : "podcasts", nf == 1 ? url : "", tf, nf, secs, dir, sizeof(dir));
		else
			transcript_dir_of(key, dir, sizeof(dir));
		for (int i = 0; i < nf; i++) free((void *)tf[i].path);
		if (!strcmp(op, "redo")) {
			char pmd[1300];
			snprintf(pmd, sizeof(pmd), "%s/paper.md", dir), unlink(pmd);
		}
		if (!strcmp(op, "start") || !strcmp(op, "redo") || transcript_state(dir, NULL, NULL, 0) != TR_DONE) {
			int r = transcript_start(dir);
			if (r == TR_START_NOKEY) toast("No Studio key for transcripts");
			else if (r == TR_START_BUSY) toast("Another recording is being transcribed");
		}
		if (!strcmp(op, "chat")) {
			if (cid[0]) logm("audiobooks: AI: %s, thread %s", title, cid), chat_take(cid);
			else logm("audiobooks: AI: %s", title), chat_about(dir, title, 1);
		}
	}
}

/* ---- System registrations: recordings picker, audiobook-added rescan, and OsPlayer ------------------------------- */
static void pa_audio_recordings(void (*add)(const char *key, const char *title, const char *sub, long when)) {
	Pods p;
	memset(&p, 0, sizeof(p));
	pod_load(&p);
	pod_have_reset(&p);
	for (int i = 0; i < p.n; i++) {
		PodShow *s = &p.s[i];
		for (int j = 0; j < s->nep; j++) {
			PodEp *e = &s->ep[j];
			if (!pod_have(s, e)) continue;
			char key[48];
			snprintf(key, sizeof(key), "podcast:%s", e->id);
			add(key, e->title && e->title[0] ? e->title : e->id, s->title ? s->title : "Podcasts", e->when ? e->when : e->pub);
		}
	}
	pod_free(&p);
	AbBook *bk = NULL;
	int nb = abook_load(&bk);
	for (int i = 0; i < nb; i++) {
		char key[48];
		snprintf(key, sizeof(key), "audiobook:%s", bk[i].id);
		add(key, bk[i].title && bk[i].title[0] ? bk[i].title : bk[i].id, bk[i].author ? bk[i].author : "Audiobooks", bk[i].when);
	}
	abook_free(bk, nb);
}

static int pa_audio_transcript_dir(const char *key, char *dir, size_t n) {
	if (!key || !*key) return 0;
	if (!strncmp(key, "podcast:", 8)) {
		const char *eid = key + 8;
		Pods p;
		memset(&p, 0, sizeof(p));
		pod_load(&p);
		for (int i = 0; i < p.n; i++) {
			for (int j = 0; j < p.s[i].nep; j++) {
				PodEp *e = &p.s[i].ep[j];
				if (strcmp(e->id, eid)) continue;
				char fp[1000];
				pod_file(&p.s[i], e, fp, sizeof(fp));
				TrFile tf = {.path = fp, .start_s = 0.0};
				int ok = transcript_prepare(key, e->title ? e->title : eid, p.s[i].title ? p.s[i].title : "",
							    "podcasts", e->url ? e->url : "", &tf, 1, e->ms / 1000.0, dir, n);
				pod_free(&p);
				return ok == 0;
			}
		}
		pod_free(&p);
		return 0;
	}
	if (!strncmp(key, "audiobook:", 10)) {
		const char *bid = key + 10;
		AbBook *bk = NULL;
		int nb = abook_load(&bk);
		for (int i = 0; i < nb; i++) {
			if (strcmp(bk[i].id, bid)) continue;
			TrFile tf[64];
			int nf = bk[i].nf < 64 ? bk[i].nf : 64;
			double acc_s = 0;
			for (int j = 0; j < nf; j++) { tf[j] = (TrFile){.path = bk[i].f[j].path, .start_s = acc_s}; acc_s += bk[i].f[j].ms / 1000.0; }
			int ok = transcript_prepare(key, bk[i].title ? bk[i].title : bid, bk[i].author ? bk[i].author : "",
						    "audiobooks", "", tf, nf, bk[i].ms / 1000.0, dir, n);
			abook_free(bk, nb);
			return ok == 0;
		}
		abook_free(bk, nb);
		return 0;
	}
	return 0;
}

static void on_ab_idx_bg(int st, const char *out, void *ctx) { (void)st, (void)out, (void)ctx; }
static void pa_on_audiobook_added(void) {
	os_sub(NULL, (const char *const[]){"abook-index", NULL}, on_ab_idx_bg, NULL);
}

/* Direct background/standby player resume (keeps standby_screen untouched on top when headset Play pressed in standby!) */
static int pa_audio_row_state(void) { return ab_ply_st; }
static void pa_audio_row_release(void) {
	if (ab_owner_app && pa_alive(ab_owner_app)) ab_ply_emit(ab_owner_app, "release");
	pa_ab_play_stop_any(1);
}
static int pa_audio_row_runs(void) { return helper_running(&ab_ply_h); }
static int pa_audio_row_button(int b) {
	if (ab_owner_app && pa_alive(ab_owner_app)) {
		logm("audiobooks: headphone button %d", b);
		char bs[32];
		snprintf(bs, sizeof(bs), "button %d %d", b, os_media_by_hand ? 1 : 0);
		ab_ply_emit(ab_owner_app, bs);
		return 1;
	}
	if (!helper_running(&ab_ply_h)) return 0;
	/* Headless standby-resumed playback (no visible Audio UI yet) */
	if (b == 0 || b == 5) helper_sendf(&ab_ply_h, "resume"), ab_ply_st = 1;
	else if (b == 1 || b == 2) helper_sendf(&ab_ply_h, "pause"), ab_ply_st = 2;
	return 1;
}
static const char *pa_audio_row_plays(const char *app) {
	return !strcmp(app, "podcasts") ? "Podcasts" : !strcmp(app, "audiobooks") ? "Audiobooks" : !strcmp(app, "audio") ? "Audio" : NULL;
}
static int pa_audio_row_holds(const char *id) {
	return (helper_running(&ab_ply_h) || (ab_owner_app && pa_alive(ab_owner_app))) && id && !strcmp(ab_cur_id, id);
}
static void pa_audio_row_toggle(void) { pa_audio_row_button(ab_ply_st == 1 ? 1 : 5); }

static int start_headless_last(const PlayerLast *l, double at_s) {
	/* Find the episode or audiobook file directly and launch cyberslate-play without touching the screen stack (for standby Play!). */
	char fpath[1000] = "", pbuf[700];
	double start_ms = at_s >= 0 ? at_s * 1000.0 : -1;
	int start_file = 0;
	if (!strcmp(l->app, "podcasts")) {
		Pods p;
		memset(&p, 0, sizeof(p));
		pod_load(&p);
		for (int i = 0; i < p.n && !fpath[0]; i++)
			for (int j = 0; j < p.s[i].nep; j++)
				if (!strcmp(p.s[i].ep[j].id, l->id)) {
					pod_file(&p.s[i], &p.s[i].ep[j], fpath, sizeof(fpath));
					if (start_ms < 0) start_ms = p.s[i].ep[j].at;
					break;
				}
		pod_free(&p);
	} else {
		AbBook *bk = NULL;
		int nb = abook_load(&bk);
		for (int i = 0; i < nb; i++)
			if (!strcmp(bk[i].id, l->id) && bk[i].nf > 0) {
				snprintf(fpath, sizeof(fpath), "%s", bk[i].f[0].path);
				start_file = bk[i].file;
				if (start_ms < 0) start_ms = bk[i].at;
				break;
			}
		abook_free(bk, nb);
	}
	if (!fpath[0]) return 0;
	const char *cmd = play_cmd_path(pbuf, sizeof(pbuf));
	if (!cmd) return 0;
	pa_ab_play_stop_any(0);
	char *const av[] = {(char *)cmd, fpath, NULL};
	if (!helper_start(&ab_ply_h, av, NULL)) return 0;
	helper_watch(&ab_ply_h, ab_ply_poll);
	ab_ply_st = 1;
	snprintf(ab_cur_app, sizeof(ab_cur_app), "%s", l->app);
	snprintf(ab_cur_id, sizeof(ab_cur_id), "%s", l->id);
	snprintf(ab_cur_title, sizeof(ab_cur_title), "%s", l->title);
	snprintf(ab_cur_sub, sizeof(ab_cur_sub), "%s", l->sub);
	snprintf(ab_cur_cover, sizeof(ab_cur_cover), "%s", l->cover);
	helper_sendf(&ab_ply_h, "go %d %.0f", start_file, start_ms > 0 ? start_ms : 0.0);
	return 1;
}

static const char *pa_audio_row_open(const PlayerLast *l, int play, double s) {
	if (!l || !l->id[0]) return "nothing played yet";
	/* In standby, start playback headless so standby_screen stays on top undisturbed (sound-test 1h). */
	if (slate_standby() && play) {
		if (start_headless_last(l, s)) return NULL;
		return "couldn't resume in standby";
	}
	Screen *sc = pyapp_screen("audio");
	if (!sc) return "Audio app not installed";
	char *o = NULL, b[128];
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"kind\":\"resume\",\"app\":", 23);
	json_quote(&o, &ol, &oc, l->app, strlen(l->app));
	json_put(&o, &ol, &oc, ",\"id\":", 6), json_quote(&o, &ol, &oc, l->id, strlen(l->id));
	json_put(&o, &ol, &oc, ",\"title\":", 9), json_quote(&o, &ol, &oc, l->title, strlen(l->title));
	int n = snprintf(b, sizeof(b), ",\"play\":%d,\"at_s\":%.3f}", play ? 1 : 0, s);
	json_put(&o, &ol, &oc, b, (size_t)n);
	if (o) pyapp_inbox("audio", o), free(o);
	/* Open Audio (or standalone Podcasts if ALL_APPS and app=="podcasts" -> handled by inbox open_route!) */
	pyapp_push_at(sc, "open");
	return NULL;
}

static OsPlayer pa_audio_player = {
	.name = "Audio",
	.state = pa_audio_row_state,
	.release = pa_audio_row_release,
	.button = pa_audio_row_button,
	.runs = pa_audio_row_runs,
	.plays = pa_audio_row_plays,
	.holds = pa_audio_row_holds,
	.toggle = pa_audio_row_toggle,
	.open = pa_audio_row_open,
};

void pyapp_audio_setup(void) {
	pa_audio_player.face = pyapp_standby_face();
	os_recordings_register(pa_audio_recordings, pa_audio_transcript_dir);
	os_on_audiobook_added(pa_on_audiobook_added);
	os_player(&pa_audio_player);
}
