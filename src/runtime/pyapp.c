/*
 * pyapp.c — Python app runtime core: fingerprints, data jails, framing, lifecycle, fallback, and tick.
 */
#include "pyapp_internal.h"
#include "tickets.h"

/* ---- the folders, the fingerprint -------------------------------------------------------------------------------- */
void pa_cur_dir(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/%s/%s", cs_dir, PA_ROOT(a->vibe), a->id); }
static void pa_good_dir(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.good", cs_home, a->id); }
void pa_bad_file(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.bad", cs_home, a->id); }
void pa_fp_walk(const char *dir, const char *rel, unsigned long long *h, int depth) {
	DIR *d = opendir(dir);
	if (!d || depth > 4) { if (d) closedir(d); return; }
	struct dirent *e;
	char names[256][128];
	int n = 0;
	while ((e = readdir(d)) && n < 256) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "__pycache__") || strlen(e->d_name) >= 128) continue;
		snprintf(names[n++], 128, "%s", e->d_name);
	}
	closedir(d);
	qsort(names, (size_t)n, 128, (int (*)(const void *, const void *))strcmp);   /* (readdir's order isn't stable) */
	for (int i = 0; i < n; i++) {
		char p[1200], r[600];
		struct stat st;
		snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
		snprintf(r, sizeof(r), "%s/%s", rel, names[i]);
		if (stat(p, &st)) continue;
		if (S_ISDIR(st.st_mode)) { pa_fp_walk(p, r, h, depth + 1); continue; }
		char k[800];
		int kl = snprintf(k, sizeof(k), "%s|%lld|%lld;", r, (long long)st.st_size, (long long)st.st_mtime);
		for (int j = 0; j < kl && j < (int)sizeof(k); j++) *h = (*h ^ (unsigned char)k[j]) * 1099511628211ULL;
	}
}
unsigned long long pa_fingerprint(const char *dir) {   /* FNV-1a over name|size|mtime; 0: no main.py there */
	char m[700];
	snprintf(m, sizeof(m), "%s/main.py", dir);
	if (!exists(m)) return 0;
	unsigned long long h = 1469598103934665603ULL;
	pa_fp_walk(dir, "", &h, 0);
	return h ? h : 1;
}
unsigned long long pa_bad_ver(const PyApp *a) {
	char p[700], b[40];
	pa_bad_file(a, p, sizeof(p));
	return read_file(p, b, sizeof(b)) > 0 ? strtoull(b, NULL, 16) : 0;
}

/* ---- an app's data folder: CYBERSLATE_HOME/ID/, the one place its process can write (app.data). The system makes it and
 * marks it (.pyapp in it). A folder of that name with no mark is something else's (config/, bin/, another program's
 * files): never given to an app, which then doesn't start. CYBERSLATE_HOME is /mnt/onboard/cyberslate on the Kobo (a Kindle's: /mnt/us/cyberslate) */
int pa_checking;   /* (`cyberslate app-check`: the newest version run once to see that it starts; nothing marked or kept) */
static char crash_app[40], crash_tb[3200], crash_ev[320];   /* (the last crash an app told: crash_ticket) */
int pa_check_closed;  /* (app-check: app requested close; reported in check output without closing anything) */
/* App-check runs against an empty sandboxed data folder (CYBERSLATE_HOME/.check/ID), never the app's real data, because
 * check output and screenshots are sent to a model and simulated taps press its buttons. */
int pa_sandboxed(void) {   /* (the check itself, and the processes it starts: `pyapp-exec` makes the app's namespace,				   * and must bind the check's folder there, not the real one; CYBERSLATE_APP_CHECK says so) */
	static int env = -1;
	if (env < 0) env = getenv("CYBERSLATE_APP_CHECK") != NULL;
	return pa_checking || env;
}
/* System-owned folder names under CYBERSLATE_HOME / CYBERSLATE_DIR that no app may claim as its data folder. */
int pa_reserved(const char *id) {
	static const char *const RES[] = {
		"audiobooks", "bin", "books", "cache", "chats", "config", "dict", "documents", "examples", "fonts",
		"icons", "inbox", "library", "localsend", "logs", "memos", "migrations", "notes", "pages",
		"pictures", "podcasts", "py", "pyapps", "spoken", "ssh", "tickets", "touchlog", "vault",
		"vibe", "vibecode", "voice", "whitenoise",
	};
	for (size_t i = 0; i < sizeof(RES) / sizeof(RES[0]); i++)
		if (!strcmp(id, RES[i])) return 1;
	return 0;
}
int pa_uid_taken(const char *id) {
	uid_t u = jail_uid(id);
	for (int i = 0; i < pa_npa(); i++)
		if (!pa_at(i)->gone && strcmp(pa_at(i)->id, id) != 0 && jail_uid(pa_at(i)->id) == u) return 1;
	return 0;
}
static const char *pa_uid_conflict(const PyApp *a) {
	uid_t u = jail_uid(a->id);
	for (int i = 0; i < pa_npa(); i++) {
		PyApp *o = pa_at(i);
		if (o == a || o->gone || jail_uid(o->id) != u) continue;
		/* Core apps take precedence over vibe apps; ties break alphabetically so at most one app can run per uid. */
		if ((!o->vibe && a->vibe) || (!o->vibe == !a->vibe && strcmp(o->id, a->id) < 0)) return o->id;
	}
	return NULL;
}
void pa_data(const char *id, char *p, size_t n) { snprintf(p, n, pa_sandboxed() ? "%s/.check/%s" : "%s/%s", cs_home, id); }
void pa_own(const char *id, const char *p) {   /* on POSIX/ext4 homes (Kobo), give the app's jail_uid ownership */
	if (geteuid() != 0 || !id || !id[0] || !p || !p[0]) return;
	uid_t u = jail_uid(id);
	if (chown(p, u, u) != 0) {}
}
int pa_data_ok(const char *id) {   /* 1: there and the app's own (made now if there was none) */
	if (pa_reserved(id)) return 0;
	char d[700], m[720];
	struct stat st;
	pa_data(id, d, sizeof(d));
	snprintf(m, sizeof(m), "%s/.pyapp", d);
	if (lstat(d, &st)) {
		if (mkdir(d, 0755) || write_file(m, "")) return 0;
	} else if (!S_ISDIR(st.st_mode) || lstat(m, &st) || !S_ISREG(st.st_mode)) return 0;
	if (geteuid() == 0) {
		uid_t u = jail_uid(id);
		if (stat(d, &st) == 0 && st.st_uid != u) pa_own(id, d), chmod(d, 0755);
	}
	return 1;
}
/* ---- what an app's process can reach (jail.h; the slate: a mount namespace of its own, as cyberslate is root there):
 * the Python and the SDK read-only, its folder DIR read-only but for its __pycache__, its data folder; and by its
 * grant (SECRETS/grants/ID "reads=ID2 …": the user's word, root's file) other apps' data folders, read-only. Nothing
 * else of /mnt/us exists for it: not the Journal, not another app's files, not what root runs */
const char *pa_py_find(void) {
	const char *py = getenv("CYBERSLATE_PYTHON");
	static const char *const TRY[] = {"/opt/python3/bin/python3.14", "/opt/homebrew/bin/python3.14",
					  "/usr/local/bin/python3.14", "/mnt/base-us/python3/bin/python3.14", "/mnt/us/python3/bin/python3.14"};
	for (size_t i = 0; !py && i < sizeof(TRY) / sizeof(TRY[0]); i++)
		if (!access(TRY[i], X_OK)) py = TRY[i];
	return py ? py : "python3";
}

int pa_builder(const char *id) {
	char p[800];
	static char b[64 * 1024];
	static jtok t[1024];
	snprintf(p, sizeof(p), "%s/pyapps/%s/app.json", env_or("CYBERSLATE_DIR", cs_dir), id);
	int n = read_file(p, b, sizeof(b));
	return n > 0 && json_parse(b, (size_t)n, t, 1024) > 0 && t[0].type == J_OBJ && pa_mf_flag(b, t, "builder", 0);
}
int pa_jail_paths(const char *id, const char *dir, JailPath *jp) {   /* DIR NULL: a helper's (the data folder only) */
	static char s[JP_MAX][700];
	int n = 0;
	if (dir) {
		snprintf(s[n], sizeof(s[0]), "%s", pa_py_find());   /* …/python3/bin/python3.14 → …/python3 */
		for (int k = 0; k < 2; k++) {
			char *e = strrchr(s[n], '/');
			if (e && e != s[n]) *e = 0;
		}
		if (s[n][0] == '/' && strcmp(s[n], "/")) jp[n] = (JailPath){s[n], 0}, n++;
		snprintf(s[n], sizeof(s[0]), "%s/py", env_or("CYBERSLATE_DIR", cs_dir)), jp[n] = (JailPath){s[n], 0}, n++;
		snprintf(s[n], sizeof(s[0]), "%s", dir), jp[n] = (JailPath){s[n], 0}, n++;
		snprintf(s[n], sizeof(s[0]), "%s/__pycache__", dir), jp[n] = (JailPath){s[n], 1}, n++;
		if (pa_builder(id)) {   /* (the Vibe code app: the vibe-coded apps' folder, to write; the store's apps, to read) */
			snprintf(s[n], sizeof(s[0]), "%s/vibe", env_or("CYBERSLATE_DIR", cs_dir)), mkdir(s[n], 0755);
			pa_own("vibecoder", s[n]);
			jp[n] = (JailPath){s[n], 1}, n++;
			snprintf(s[n], sizeof(s[0]), "%s/examples", env_or("CYBERSLATE_DIR", cs_dir));
			if (exists(s[n])) jp[n] = (JailPath){s[n], 0}, n++;
		}
	}
	pa_data(id, s[n], sizeof(s[0])), jp[n] = (JailPath){s[n], 1}, n++;
	char g[800], reads[300] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), id);
	cfg_get(g, "reads", reads, sizeof(reads));
	char *save = NULL;
	for (char *r = strtok_r(reads, " ,", &save); dir && r && n < JP_MAX; r = strtok_r(NULL, " ,", &save)) {
		char m[720];
		struct stat st;
		pa_data(r, s[n], sizeof(s[0]));
		snprintf(m, sizeof(m), "%s/.pyapp", s[n]);
		if (strchr(r, '/') || r[0] == '.' || lstat(m, &st)) continue;   /* (an app's data folder, nothing else) */
		jp[n] = (JailPath){s[n], 0}, n++;
	}
	return n;
}

/* ---- the log: logs/pyapp-ID.txt (its stderr and our lines about it) ---------------------------------------------- */
void pa_log(const PyApp *a, const char *fmt, ...) {
	char m[900], p[700];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m, sizeof(m), fmt, ap);
	va_end(ap);
	logm("pyapp %s: %s", a->id, m);
	snprintf(p, sizeof(p), "%s/logs/pyapp-%s.txt", cs_home, a->id);
	FILE *f = fopen(p, "a");
	if (!f) return;
	time_t t = time(NULL);
	struct tm tm;
	char ts[32];
	localtime_r(&t, &tm);
	strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
	fprintf(f, "--- %s cyberslate: %s\n", ts, m);
	fclose(f);
}

/* ---- the frame ---------------------------------------------------------------------------------------------------- */
void pa_lines_free(char **v, int n) {
	for (int i = 0; i < n; i++) free(v[i]);
	free(v);
}
void pa_frame_clear(PyApp *a) {
	pa_lines_free(a->frame, a->nframe), a->frame = NULL, a->nframe = 0;
	pa_lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0, a->building = 0;
	pa_lines_free(a->sb_frame, a->nsb_frame), a->sb_frame = NULL, a->nsb_frame = 0, a->sb_on = 0, a->sb_back_s = a->sb_fwd_s = 0;
}

int pa_alive(PyApp *a) { return a->warm ? a->h.rfd >= 0 : helper_running(&a->h); }
void pa_send_json(PyApp *a, const char *s) {   /* (whole: helper_sendf cuts at 8 KB, and an AI's answer can be longer) */
	if (!pa_alive(a)) return;
	size_t n = strlen(s);
	char *b = malloc(n + 1);
	if (!b) return;
	memcpy(b, s, n), b[n] = '\n';
	helper_send(&a->h, b, n + 1);
	free(b);
	if (a->h.nout) helper_flush(&a->h, 2000);   /* (a line longer than its pipe takes at once: the app is reading it) */
}

char *pa_slurp_beneath(const char *root, const char *path, long max) {   /* a file of the app's, whole (malloc'd, NUL-terminated) */
	int fd = open_beneath(root, path, O_RDONLY | O_NONBLOCK, 0);
	struct stat st;
	if (fd < 0) return NULL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > max) { close(fd); return NULL; }
	char *b = malloc((size_t)st.st_size + 1);
	size_t k = 0;
	ssize_t r;
	while (b && k < (size_t)st.st_size && (r = read(fd, b + k, (size_t)st.st_size - k)) > 0) k += (size_t)r;
	close(fd);
	if (b) b[k] = 0;
	return b;
}

/* ---- starting, ending, falling back ------------------------------------------------------------------------------ */
static void pa_poll_all(void);
/* Automatically file a crash ticket (tickets_crash) with the app's traceback (from {"c":"crash"}) and a screenshot if
 * it was in front; duplicate open tickets for the same crash are deduplicated. Skipped for sandboxed app-check runs. */
static void crash_ticket(PyApp *a) {
	if (pa_checking || pa_sandboxed()) return;
	int mine = !strcmp(crash_app, a->id) && a->crashed;
	int shot = a->visible && top_base() == a->screen && a->frames;
	int n = tickets_crash(a->id, a->err, a->where, mine ? crash_ev : "", mine ? crash_tb : "", shot);
	crash_app[0] = 0;
	if (n > 0 && a->visible) {
		char m[80];
		snprintf(m, sizeof(m), "Ticket #%d filed", n);
		toast_note(m, "for this crash, with what it said");
	}
}
static void pa_ended(PyApp *a) {   /* the process is gone */
	pa_ws_close_all(a);
	pa_turn_close_all(a);
	pa_snd_gone(a);
	pa_cashu_rx_stop(a);
	pa_seeds_watch_stop(a);
	int clean = a->exiting && !a->crashed;
	double ran = a->first_at ? now_ms() - a->first_at : 0;
	pa_log(a, "%s (%s, %u frames, %.0f s after its first frame)", clean ? "ended" : "STOPPED", a->fallback ? "the good copy" : "the newest version",
	       a->frames, ran / 1000);
	a->state = PA_OFF, a->ed_on = 0, a->warm = 0;
	if (a->mode == PA_BG_SYNC || a->mode == PA_SLEEP_SYNC) {   /* (a background or sleep sync's end: what it said, or failed) */
		int sl = a->mode == PA_SLEEP_SYNC;
		if (!clean || !a->sync_ok) a->sync_res = 0 + 2;
		a->sync_busy = 0, a->mode = PA_APP;
		pa_log(a, "its %s %s (%.0f s)", sl ? "sleep sync" : "background sync", clean && a->sync_ok ? "done" : "failed",
		       (now_ms() - a->sync_started) / 1000);
		if (clean) { pa_frame_clear(a); return; }
	}
	if (clean) {
		if (a->frames && !a->fallback && !a->proven) a->proven = 2;   /* (a clean close counts: copied at the next tick) */
		if (a->mode != PA_SLEEP) pa_frame_clear(a);   /* (a sleep face's frame is what it ended for) */
		return;
	}
	if (!a->crashed) {
		snprintf(a->err, sizeof(a->err), "%s", a->frames ? "it stopped (no error from Python: killed, or out of memory?)"
								: "it stopped before showing anything");
		a->where[0] = 0;
	}
	crash_ticket(a);
	char good[700];
	pa_good_dir(a, good, sizeof(good));
	unsigned long long gv = pa_fingerprint(good);
	if (!pa_checking && !a->fallback && gv && gv != a->ver) {   /* the newest version failed: marked; the good copy from now on */
		char p[700], v[40];
		pa_bad_file(a, p, sizeof(p));
		snprintf(v, sizeof(v), "%llx\n", a->ver);
		if (write_file(p, v)) pa_log(a, "can't write %s", p);
		pa_log(a, "version %llx marked bad: %s; the good copy (%llx) runs instead", a->ver, a->err, gv);
		if (a->visible && stack_has(a->screen)) {
			if (pa_start(a, NULL)) toast("A new version failed: the last one runs");
		}
		return;
	}
	a->state = PA_FAILED;
	pa_frame_clear(a);
	if (a->visible && top_base() == a->screen) redraw(RD_FAST);
}
static PyApp *pa_cur;
static void pa_poll_line(char *l) { pa_on_line(pa_cur, l); }
void pa_poll(PyApp *a) {   /* save/restore `pa_cur` across nested polls and guard against re-entering the same
				   * app's pipe, which would corrupt helper.c's line buffer or drop trailing lines */
	if (!a->h.pid || a->in_poll) return;
	PyApp *was = pa_cur;
	pa_cur = a, a->in_poll = 1;
	int r = helper_poll(&a->h, pa_poll_line);
	pa_cur = was, a->in_poll = 0;
	if (r < 0) pa_ended(a);
}
static void pa_poll_all(void) {
	for (int i = 0; i < pa_npa(); i++) pa_poll(pa_at(i));
}
void pa_wait(PyApp *a, unsigned frames0, double ms) {   /* its lines read here until a new frame, quit, or MS */
	double end = now_ms() + ms;
	if (a->in_poll) return;   /* (asked from inside one of its own lines: they're read when that one is done) */
	while (!quit && a->state == PA_RUNNING && a->frames == frames0 && a->h.rfd >= 0) {
		double left = end - now_ms();
		if (left <= 0) break;
		struct pollfd p = {a->h.rfd, POLLIN, 0};
		if (poll(&p, 1, (int)(left + 1)) <= 0) continue;
		pa_poll(a);
	}
}
static void append_goto(char **o, size_t *ol, size_t *oc, const char *goto_names) {
	json_put(o, ol, oc, ",\"goto\":[", 9);
	char names[200];
	snprintf(names, sizeof(names), "%s", goto_names ? goto_names : "");
	int k = 0;
	for (char *s = names, *e; *s; s = e) {
		e = strchr(s, '+');
		if (e) *e++ = 0;
		else e = s + strlen(s);
		if (!*s) continue;
		if (k++) json_put(o, ol, oc, ",", 1);
		json_quote(o, ol, oc, s, strlen(s));
	}
	json_put(o, ol, oc, "]", 1);
}
void pa_send_show(PyApp *a, const char *goto_names) {
	char *o = NULL, b[64];
	size_t ol = 0, oc = 0;
	snprintf(b, sizeof(b), "{\"ev\":\"show\",\"over\":%d,\"sb\":%d", a->over, slate_standby());
	json_put(&o, &ol, &oc, b, strlen(b));
	append_goto(&o, &ol, &oc, goto_names);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
static void hello(PyApp *a, const char *goto_names) {
	char *o = NULL, b[1400];
	size_t ol = 0, oc = 0;
	char data[700];
	pa_data(a->id, data, sizeof(data));
	json_put(&o, &ol, &oc, "{\"ev\":\"hello\",\"app\":", 20), json_quote(&o, &ol, &oc, a->id, strlen(a->id));
	if (a->mode) {
		const char *m = a->mode == PA_SLEEP ? ",\"mode\":\"sleep\"" : a->mode == PA_SLEEP_SYNC ? ",\"mode\":\"sleep_sync\"" : ",\"mode\":\"sync\"";
		json_put(&o, &ol, &oc, m, strlen(m));
	}
	json_put(&o, &ol, &oc, ",\"data\":", 8), json_quote(&o, &ol, &oc, data, strlen(data));
	snprintf(b, sizeof(b), ",\"preview\":%d,\"touchlog\":%d,\"dw\":%.3f,\"dh\":%.3f,\"kb_top\":%.3f,\"kb_keys\":%.3f,\"fb_w\":%d,\"fb_h\":%d,\"color\":%d,\"version\":\"%llx\",\"fallback\":%d,\"over\":%d,\"sb\":%d",
		 getenv("CYBERSLATE_PREVIEW") || pa_sandboxed() ? 1 : 0, tlog_on ? 1 : 0, (double)DW, (double)DH, (double)KB_TOP, (double)KB_Y, W, H, fb_color ? 1 : 0, a->ver, a->fallback, a->over, slate_standby());   /* (a check is a
		  * preview too: nothing of it is done, so a call's screen shows its `preview` lines, not "Calling…" for ever) */
	json_put(&o, &ol, &oc, b, strlen(b));
	append_goto(&o, &ol, &oc, goto_names);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
int pa_start(PyApp *a, const char *goto_names) {   /* 1 = running (its first frame here, or coming) */
	if (pa_alive(a)) pa_halt(a);
	pa_frame_clear(a);
	a->jobs_gen++;
	a->state = PA_OFF, a->frames = 0, a->first_at = 0, a->exiting = a->crashed = 0, a->busy = 0, a->back_at = 0;
	a->depth = 1, a->ed_on = 0, a->err[0] = a->where[0] = 0, a->proven = 0;
	char c[700], g[700];
	pa_cur_dir(a, c, sizeof(c));
	pa_good_dir(a, g, sizeof(g));
	unsigned long long cv = pa_fingerprint(c), gv = pa_fingerprint(g), bv = pa_bad_ver(a);
	a->fallback = cv == 0 || (bv && bv == cv && !pa_checking);   /* (a check runs the newest, whatever was said of it) */
	if (a->fallback && !gv) {
		snprintf(a->err, sizeof(a->err), cv ? "its newest version failed, and there is no earlier one that worked" : "it isn't installed (%s)", c);
		pa_log(a, "can't start: %s", a->err);
		a->state = PA_FAILED;
		return 0;
	}
	if (cv && cv == gv) a->proven = 1;
	snprintf(a->dir, sizeof(a->dir), "%s", a->fallback ? g : c);
	a->ver = a->fallback ? gv : cv;
	const char *clash = pa_uid_conflict(a);
	if (clash) {
		snprintf(a->err, sizeof(a->err), "its app uid collides with %.40s", clash);
		pa_log(a, "can't start: %s", a->err);
		a->state = PA_FAILED;
		return 0;
	}
	if (!pa_data_ok(a->id)) {
		char d[700];
		pa_data(a->id, d, sizeof(d));
		snprintf(a->err, sizeof(a->err), "its data folder's name is taken: %.300s is something else's", d);
		pa_log(a, "can't start: %s", a->err);
		a->state = PA_FAILED;
		return 0;
	}
	snprintf(c, sizeof(c), "%.680s/__pycache__", a->dir), mkdir(c, 0755), pa_own(a->id, c);   /* (its .pyc: the one writable place in its folder) */
	char *argv[] = {self_exe, "pyapp-exec", a->id, a->dir, NULL};
	a->started = now_ms();
	a->h.line_max = PA_LINE_MAX;
	a->warm = pa_zygote_fork(a);   /* (a warm Python forked: ~10 ms; else a cold start, ~0.4 s on the slate) */
	if (!a->warm && !helper_start(&a->h, argv, NULL)) {
		snprintf(a->err, sizeof(a->err), "it couldn't be started");
		a->state = PA_FAILED;
		return 0;
	}
	helper_watch(&a->h, pa_poll_all);
	a->state = PA_RUNNING;
	char jm[64] = "";
	if (a->warm && pa_zjail_ms >= 0) snprintf(jm, sizeof(jm), " (its namespace: %.0f ms)", pa_zjail_ms);
	pa_log(a, "started %s (version %llx%s), pid %d%s%s", a->dir, a->ver, a->fallback ? ", the last good one" : "", (int)a->h.pid,
	       a->warm ? ", from the warm Python" : "", jm);
	hello(a, goto_names);
	if (a->mode != PA_SLEEP_SYNC && a->mode != PA_BG_SYNC) pa_wait(a, 0, PA_FIRST_MS);   /* (a sync draws nothing) */
	return a->state == PA_RUNNING || (a->mode == PA_SLEEP && a->nframe);
}
void pa_stop(PyApp *a, const char *why) {
	if (!pa_alive(a)) return;
	pa_log(a, "stopping it: %s", why);
	a->exiting = 1;   /* (stopped by us: not its crash) */
	pa_halt(a);
	a->state = PA_OFF;
	a->capturing = 0, a->screen_name[0] = 0, a->seen_screen[0] = 0, a->screen_voice = 0, a->ext_play_state = 0;
	if (a->screen) a->screen->name = a->id;
	pa_frame_clear(a);
	/* pa_ended isn't called for an explicit stop, so clear sync_busy here or later pyapp_sync_now calls will skip it */
	if (a->mode == PA_BG_SYNC) {
		a->sync_busy = 0, a->sync_res = 0 + 2, a->mode = PA_APP;
		pa_log(a, "its background sync failed (stopped, %.0f s)", (now_ms() - a->sync_started) / 1000);
	}
}
typedef struct { char id[32], c[700], g[700]; unsigned long long ver; } PromoteCtx;
static void promote_done(int status, const char *out, void *ctx) {
	(void)out;
	PromoteCtx *pc = ctx;
	char tmp[720], old[720], q[1600], cmd[1800];
	snprintf(tmp, sizeof(tmp), "%s.tmp", pc->g);
	snprintf(old, sizeof(old), "%s.old", pc->g);
	PyApp *a = pa_by_id(pc->id);
	/* Re-verify source fingerprint after the copy completes so edits during copy cannot corrupt .good. */
	if (status != 0 || pa_fingerprint(pc->c) != pc->ver || pa_fingerprint(tmp) != pc->ver) {
		sh_quote(q, sizeof(q), tmp);
		snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
		run_bg(cmd);
		if (a) pa_log(a, "not kept as the good copy: its folder changed during copy");
		free(pc);
		return;
	}
	int had = exists(pc->g);
	if (had) {
		sh_quote(q, sizeof(q), old);
		snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
		run(cmd, NULL, 0);
		if (rename(pc->g, old) != 0) {
			sh_quote(q, sizeof(q), tmp);
			snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
			run_bg(cmd);
			free(pc);
			return;
		}
	}
	if (rename(tmp, pc->g) != 0) {
		if (had) rename(old, pc->g);
		sh_quote(q, sizeof(q), tmp);
		snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
		run_bg(cmd);
		free(pc);
		return;
	}
	if (had) {
		sh_quote(q, sizeof(q), old);
		snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
		run_bg(cmd);
	}
	if (a) {
		char bp[700];
		pa_bad_file(a, bp, sizeof(bp));
		unlink(bp);
		pa_log(a, "version %llx works: kept as the good copy", pc->ver);
	}
	free(pc);
}
static void promote(PyApp *a) {   /* this version works: copy to .tmp, re-check fingerprint, then swap over .good */
	char c[700], g[700], qc[1500], qg[1500], cmd[4000];
	pa_cur_dir(a, c, sizeof(c));
	pa_good_dir(a, g, sizeof(g));
	if (pa_fingerprint(g) == a->ver) return;
	if (pa_fingerprint(c) != a->ver) { pa_log(a, "not kept as the good copy: its folder changed while it ran"); return; }
	char p[700];
	snprintf(p, sizeof(p), "%s/pyapps", cs_home);
	mkdir(p, 0755);
	PromoteCtx *pc = malloc(sizeof(PromoteCtx));
	if (!pc) return;
	snprintf(pc->id, sizeof(pc->id), "%s", a->id);
	snprintf(pc->c, sizeof(pc->c), "%s", c);
	snprintf(pc->g, sizeof(pc->g), "%s", g);
	pc->ver = a->ver;
	sh_quote(qc, sizeof(qc), c), sh_quote(qg, sizeof(qg), g);
	snprintf(cmd, sizeof(cmd), "rm -rf %s.tmp && cp -pPR %s %s.tmp && rm -rf %s.tmp/__pycache__", qg, qc, qg, qg);
	spawn(cmd, promote_done, pc);
}

/* the app's row's tick (each second, whatever is in front): versions proven, closed apps stopped */
void pyapp_tick(void) {
	pa_media_tick();
	pa_vault_bridge_tick();
	pa_zygote_tick();
	if (pa_turns_running()) awake_working("an agent is answering");   /* (a standby would sleep, and Wi-Fi with it) */
	pa_late_kills();
	pa_preload_tick();
	for (int i = 0; i < pa_npa(); i++) {
		PyApp *a = pa_at(i);
		if (a->h.nout) helper_flush(&a->h, 0);   /* (what a busy app hadn't read yet) */
		if (!a->fallback && a->proven != 1 && a->first_at &&
		    (a->proven == 2 || (a->state == PA_RUNNING && now_ms() - a->first_at > PA_PROVEN_MS))) {
			promote(a);
			a->proven = 1;
		}
		if (a->state != PA_RUNNING) continue;
		if ((a->mode == PA_BG_SYNC || a->mode == PA_SLEEP_SYNC) && now_ms() - a->sync_started > PA_BG_SYNC_MS) {
			int chg = powerd_charger();
			if (chg < 0) chg = batt_charging();
			if (now_ms() - a->sync_started > PA_BG_SYNC_PLUGGED_MS || !chg) {
				pa_stop(a, a->mode == PA_SLEEP_SYNC ? "its sleep sync went on too long" : "its background sync went on too long");
				a->sync_busy = 0, a->sync_res = 0 + 2, a->mode = PA_APP;
				continue;
			}
		}
		if (a->back_at && now_ms() - a->back_at > PA_BACK_MS) {
			pa_log(a, "Back unanswered for %d s: where it is, below (SIGUSR1: slate's faulthandler)", PA_BACK_MS / 1000);
			if (a->h.pid > 0) kill(a->h.pid, SIGUSR1), usleep(300000);
			a->back_at = 0;
			pa_stop(a, "Back unanswered");
			if (stack_has(a->screen)) cyberslate_close_app();
			continue;
		}
		if (!a->visible && a->hidden_at) {
			/* Closed apps exit on their own once idle (slate's App.busy). Only reap them here once cyberslate also
			 * has no active work on their behalf (recordings, jobs, or streaming LLM turns). */
			double gone = now_ms() - a->hidden_at;
			int working = pa_mic_is(a) || pa_ply_holds(a);
			for (int j = 0; j < PA_JOBS && !working; j++) working = pa_jobs[j] && pa_jobs[j]->a == a;
			if (!working) working = pa_turns_of(a);   /* streaming LLM turns count as active background work */
			if (working) a->worked_at = now_ms();
			double idle = now_ms() - (a->worked_at > a->hidden_at ? a->worked_at : a->hidden_at);
			if (gone > PA_BG_MAX_MS && !pa_ply_holds(a)) pa_stop(a, "closed and still working after 30 minutes");
			else if (!a->busy && !working && idle > PA_IDLE_MS && !a->exiting) pa_stop(a, "closed, and it didn't end by itself");
		}
	}
}


void pa_wait_end(PyApp *a, double ms) {   /* (its process gone, quit, or stopped after MS) */
	double end = now_ms() + ms;
	while (!quit && pa_alive(a) && now_ms() < end) {
		struct pollfd p = {a->h.rfd, POLLIN, 0};
		if (a->h.rfd >= 0 && poll(&p, 1, 100) > 0) pa_poll(a);
		else if (a->h.rfd < 0) break;
	}
	if (pa_alive(a)) pa_stop(a, "its sleep run went on too long");
}

void pa_crash_record(PyApp *a, const char *err, const char *where, const char *tb, const char *ev) {
	snprintf(a->err, sizeof(a->err), "%s", err ? err : "");
	snprintf(a->where, sizeof(a->where), "%s", where ? where : "");
	snprintf(crash_app, sizeof(crash_app), "%s", a->id);
	snprintf(crash_tb, sizeof(crash_tb), "%s", tb ? tb : "");
	snprintf(crash_ev, sizeof(crash_ev), "%s", ev ? ev : "");
	a->crashed = 1;
	pa_log(a, "crashed: %s (%s)", a->err, a->where);
}
