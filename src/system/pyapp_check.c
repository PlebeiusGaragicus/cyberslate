/*
 * pyapp_check.c — Python app process launch/jailing (pyapp-exec, pyapp-jail, pyapp-zygote)
 * and sandboxed app-check visual test runner.
 */
#include "pyapp_internal.h"

/* ---- `rossini pyapp-exec ID DIR`: the app's process, set up, then Python ------------------------------------------- */
int pyapp_exec_main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: rossini pyapp-exec ID DIR\n"); return 2; }
	const char *id = argv[2], *dir = argv[3];
	const char *kd = env_or("KAPPS_DIR", "/mnt/us/rossini"), *kh = env_or("KAPPS_HOME", kd);
	char p[800], q[820];
	snprintf(p, sizeof(p), "%s/logs/pyapp-%s.txt", kh, id);
	struct stat st;
	if (!stat(p, &st) && st.st_size > 512 * 1024) snprintf(q, sizeof(q), "%s.1", p), rename(p, q);   /* (one old one kept) */
	int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd >= 0) dup2(fd, 2), close(fd);
	struct rlimit rl = {(rlim_t)PA_MEM_MB << 20, (rlim_t)PA_MEM_MB << 20};
	setrlimit(RLIMIT_AS, &rl);
	setpgid(0, 0);
	signal(SIGPIPE, SIG_DFL);
	kapps_dir = kd, kapps_home = kh;
	const char *py = pa_py_find();
	int kindle = !access("/mnt/us", F_OK);   /* (asked before the namespace: in it /mnt/us is there anyway) */
	if (geteuid() == 0) {   /* (the Kindle) its own namespace: only its folder, its data, the SDK and the Python */
		JailPath jp[JP_MAX];
		if (jail_enter(jp, pa_jail_paths(id, dir, jp))) {
			fprintf(stderr, "pyapp-exec: its namespace couldn't be made (%s): not started\n", strerror(errno));
			return 1;
		}
	}
	if (chdir(dir)) { fprintf(stderr, "pyapp-exec: no folder %s\n", dir); return 1; }
	if (getuid() == 0 && priv_drop_to(jail_uid(id), (gid_t)jail_uid(id)) != 0) {
		fprintf(stderr, "pyapp-exec: can't stop being root: not started\n");
		return 1;
	}
	/* it ends with its rossini (after the drop, which clears it): an app stuck in a loop never reads the closed pipe
	 * (2026-11-29: a Photos left at 95% CPU for 40 min, its rossini long gone) */
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() == 1) return 1;
	setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
	char run[700];
	snprintf(run, sizeof(run), "%s/py/run.py", kd);
	time_t t = time(NULL);
	char ts[32];
	strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&t));
	fprintf(stderr, "=== %s %s: %s %s (pid %d, uid %d)\n", ts, id, py, dir, (int)getpid(), (int)getuid());
	/* (-B on the Mac: no __pycache__ in the repo's folder; the Kindle keeps its .pyc, a faster start) */
	/* (-S: no site, 70 ms less; nothing of it is used) */
	if (!kindle) execlp(py, py, "-I", "-S", "-B", "-X", "faulthandler", run, id, dir, (char *)NULL);
	else execlp(py, py, "-I", "-S", "-X", "faulthandler", run, id, dir, (char *)NULL);
	fprintf(stderr, "pyapp-exec: can't run %s: %s\n", py, strerror(errno));
	return 127;
}

/* ---- `rossini pyapp-jail ID CMD ARG…`: CMD run as app ID's process is (its namespace, its uid): what an app can reach,
 * looked at from inside (tools/jail-test.py). CMD's path as it is in there (the Python: /mnt/base-us/python3/bin/…) */
int pa_id_ok(const char *s);int pyapp_jail_main(int argc, char **argv) {
	if (argc < 4 || !pa_id_ok(argv[2])) { fprintf(stderr, "usage: rossini pyapp-jail ID CMD ARG…\n"); return 2; }
	const char *id = argv[2];
	kapps_dir = env_or("KAPPS_DIR", "/mnt/us/rossini"), kapps_home = env_or("KAPPS_HOME", kapps_dir);
	char dir[700];
	snprintf(dir, sizeof(dir), "%s/pyapps/%s", kapps_dir, id);
	if (!exists(dir)) snprintf(dir, sizeof(dir), "%s/vibe/%s", kapps_dir, id);   /* (a vibe-coded app's folder) */
	if (!pa_data_ok(id)) { fprintf(stderr, "pyapp-jail: %s/%s isn't an app's data folder\n", kapps_home, id); return 1; }
	char pc[720];
	snprintf(pc, sizeof(pc), "%s/__pycache__", dir), mkdir(pc, 0777);   /* (as a start makes it) */
	if (geteuid() == 0) {
		JailPath jp[JP_MAX];
		if (jail_enter(jp, pa_jail_paths(id, dir, jp))) { fprintf(stderr, "pyapp-jail: no namespace (%s)\n", strerror(errno)); return 1; }
	}
	if (chdir(dir)) { fprintf(stderr, "pyapp-jail: no folder %s\n", dir); return 1; }
	if (getuid() == 0 && priv_drop_to(jail_uid(id), (gid_t)jail_uid(id)) != 0) { fprintf(stderr, "pyapp-jail: still root\n"); return 1; }
	execv(argv[3], argv + 3);
	fprintf(stderr, "pyapp-jail: can't run %s: %s\n", argv[3], strerror(errno));
	return 127;
}

/* ---- `rossini app-check ID`: does app ID start? (2026-11-30: the Vibe code app's check of what its agent wrote, a child
 * of {"c":"app_check"}.) Its newest version is run once as it would be opened, with no screen (its own process, its
 * namespace, its uid), until its first frame: then, if it offers a sleep face, once more as that. Nothing it asks for
 * besides drawing is done (no Wi-Fi turned on, no request sent, no toast), and nothing is marked bad or kept as good.
 * One line of JSON on stdout:
 *   {"ok":1,"ms":N,"ops":N,"kinds":"text 3, line 40","texts":["…"],"cut":[…],"sleep":{"ok":1,"ops":N,"kinds":"…","texts":[…],"cut":[…]}}
 *   ("cut": lines of text that don't fit where they were put: a text_box wider than its box, a text past the screen's edge)
 *   {"ok":0,"error":"NameError: …","where":"File …, line 12, in draw","log":"…what its log gained: the traceback…"}
 * "sleep" only when it has a face (its own ok, error and where); "log" when either failed. */
static void check_frame(PyApp *a, char **o, size_t *ol, size_t *oc) {   /* ,"ops":N,"kinds":"…","texts":[…] of its frame */
	static jtok t[512];
	struct { char name[20]; int n; } kinds[24];
	int nk = 0, ntext = 0, chars = 0;
	char b[900], was[160] = "", *texts = NULL, *cut = NULL, *nopic = NULL;
	size_t tl = 0, tc = 0, cl = 0, cc = 0, pl = 0, pc = 0;
	int ncut = 0, nnopic = 0;
	for (int i = 0; i < a->nframe; i++) {
		const char *l = a->frame[i];
		int nt = json_parse(l, strlen(l), t, 512), op = 0;
		if (nt < 1 || t[0].type != J_ARR) continue;
		for (int deep = 0; deep < 3; deep++) {   /* (["R", y, h, [op…]], ["L", [op…]], ["if", cond, [op…]]: the op inside) */
			int last = json_at(t, op, t[op].size - 1);
			if (last >= 0 && t[last].type == J_ARR && json_at(t, last, 0) >= 0 && t[json_at(t, last, 0)].type == J_STR) op = last;
			else break;
		}
		char name[20] = "";
		int k0 = json_at(t, op, 0), k;
		if (k0 < 0 || t[k0].type != J_STR) continue;
		json_str(l, t, k0, name, sizeof(name));
		for (k = 0; k < nk && strcmp(kinds[k].name, name); k++) {}
		if (k == nk && nk < 24) snprintf(kinds[nk].name, sizeof(kinds[0].name), "%s", name), kinds[nk++].n = 0;
		if (k < 24) kinds[k].n++;
		if (!strcmp(name, "image") && nnopic < 6) {   /* a picture that isn't there, or can't be read: said ("nopic") */
			char ip[700] = "";
			int kp1 = json_at(t, op, 1), iw, ih;
			if (kp1 >= 0 && t[kp1].type == J_STR) json_str(l, t, kp1, ip, sizeof(ip));
			if (ip[0] && image_size(ip, &iw, &ih)) {
				if (nnopic++) json_put(&nopic, &pl, &pc, ",", 1);
				json_quote(&nopic, &pl, &pc, ip, strlen(ip));
			}
		}
		/* a line of text that doesn't fit where it was put: a text_box wider than its box (drawn cut, with "…"), a
		 * text that runs off the screen's right edge. Said apart ("cut"): a model can't see its screen */
		int isbox = !strcmp(name, "text_box"), kf = json_at(t, op, 1), kp = json_at(t, op, 2), ks = json_at(t, op, isbox ? 9 : 6);
		if ((isbox || !strcmp(name, "text")) && ncut < 6 && kf >= 0 && kp >= 0 && ks >= 0 && t[ks].type == J_STR) {
			char *str = json_strdup(l, t, ks);
			int f = (int)strtod(l + t[kf].start, NULL), kw = json_at(t, op, isbox ? 5 : 3);
			double pt = strtod(l + t[kp].start, NULL), v = kw >= 0 ? strtod(l + t[kw].start, NULL) : 0;
			if (str && f >= 0 && f < NFONTS && pt > 0 && pt < 400) {
				double w = text_w(f, pt, str);
				if (isbox ? w > v + 1 : v + w > DW + 1) {
					char m[260];
					int n = snprintf(m, sizeof(m), "%.120s%s (%.0f wide at size %.0f, %s %.0f)", str, strlen(str) > 120 ? "…" : "", w, pt,
							 isbox ? "in a box of" : "from x =", v);
					if (ncut++) json_put(&cut, &cl, &cc, ",", 1);
					json_quote(&cut, &cl, &cc, m, (size_t)n);
				}
			}
			free(str);
		}
		for (int j = 1; j < t[op].size && ntext < 24 && chars < 900; j++) {
			int e = json_at(t, op, j);
			if (e < 0 || t[e].type != J_STR || t[e].end - t[e].start < 1) continue;
			char s[160];
			json_str(l, t, e, s, sizeof(s));
			if (!s[0] || !strcmp(s, was)) continue;   /* (a text drawn twelve times for its outline: said once) */
			snprintf(was, sizeof(was), "%s", s);
			if (ntext++) json_put(&texts, &tl, &tc, ",", 1);
			json_quote(&texts, &tl, &tc, s, strlen(s)), chars += (int)strlen(s);
		}
	}
	int n = snprintf(b, sizeof(b), ",\"ops\":%d,\"kinds\":\"", a->nframe);
	for (int k = 0; k < nk && n < (int)sizeof(b) - 60; k++) n += snprintf(b + n, sizeof(b) - (size_t)n, "%s%s %d", k ? ", " : "", kinds[k].name, kinds[k].n);
	n += snprintf(b + n, sizeof(b) - (size_t)n, "\",\"texts\":[");
	json_put(o, ol, oc, b, (size_t)n);
	if (texts) json_put(o, ol, oc, texts, tl);
	json_put(o, ol, oc, "],\"cut\":[", 9);
	if (cut) json_put(o, ol, oc, cut, cl);
	json_put(o, ol, oc, "]", 1);
	if (nopic) json_put(o, ol, oc, ",\"nopic\":[", 10), json_put(o, ol, oc, nopic, pl), json_put(o, ol, oc, "]", 1);
	free(texts), free(cut), free(nopic);
}
/* ---- the check's eyes and fingers (2026-12-01). A model can't see what it made: the user's Abstract had one style of
 * six that drew a black screen (its bands in the wrong order) and the check said "OK". So each frame is drawn, into a
 * buffer of the check's own (`fb` points there for the length of the check: never the panel), and said two more ways:
 *   "tones": {"black": 97, "white": 3}   the share of the screen nearest each of the SDK's greys, in percent
 *   "png": "first.png"                   the frame as a picture, half size, in --png's folder (for a model with eyes)
 * and the app can be used: each tap of the command line (X,Y in design units) goes to it as a finger's would (the hot
 * area under it found as the toolkit finds it; on a screen with fingers on, finger_down before it and finger_up after,
 * finger 0: an instrument plays in a check as it does under a finger, unheard), and what follows is said in "taps": the new frame (as above), or
 * "same" (nothing drew), "closed" (it asked to be closed: the taps end), or its "error" and "where". */
static unsigned char *check_fb;
static const char *check_png_dir;
static PyApp *check_app;
static int check_raw;
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);
static void pycheck_draw(void) {
	PyApp *a = check_app;
	if (!a) return;
	clear_screen(WHITE);
	if (!check_raw && a->state == PA_RUNNING) { pa_draw(a); return; }
	for (int i = 0; i < a->nframe; i++)   /* (a face, or an app that has ended: its ops as they are) */
		if (!pa_is_layer(a->frame[i]) && !pa_is_row(a->frame[i]) && strncmp(a->frame[i], "[\"scroll\",", 10)) pa_draw_op(a, a->frame[i]);
}
static Screen pycheck_screen = {.name = "pycheck", .draw = pycheck_draw};
static void check_draw(PyApp *a, int raw) {   /* its frame drawn (its hot areas known after) */
	check_app = a, check_raw = raw;
	if (top() != &pycheck_screen) push(&pycheck_screen);
	ui_draw_now();
}
static void check_look(PyApp *a, int raw, const char *name, char **o, size_t *ol, size_t *oc) {   /* ,"tones":{…}[,"png":"NAME.png"] */
	static const struct { const char *n; int g; } T[] = {{"black", 0x00}, {"dark", 0x44}, {"gray", 0x88}, {"light", 0xC4}, {"pale", 0xE8}, {"white", 0xFF}};
	if (!check_fb) return;
	check_draw(a, raw);
	long cnt[6] = {0}, all = 0;
	for (int y = 0; y < H; y += 2) {
		const unsigned char *row = fb + (size_t)y * stride;
		for (int x = 0; x < W; x += 2) {
			int v = inv_gray ? 255 - row[x] : row[x], k = 0;
			for (int j = 1; j < 6; j++)
				if (abs(v - T[j].g) < abs(v - T[k].g)) k = j;
			cnt[k]++, all++;
		}
	}
	char b[400];
	int n = snprintf(b, sizeof(b), ",\"tones\":{"), any = 0;
	for (int k = 0; k < 6 && all; k++) {
		int pct = (int)((cnt[k] * 1000 / all + 5) / 10);
		if (pct > 0) n += snprintf(b + n, sizeof(b) - (size_t)n, "%s\"%s\":%d", any++ ? "," : "", T[k].n, pct);
	}
	n += snprintf(b + n, sizeof(b) - (size_t)n, "}");
	json_put(o, ol, oc, b, (size_t)n);
	/* ROSSINI_SHOT (agenttools.c: one of the Agent's views, drawn by the app viewshot): the part of the first frame the
	 * app's `shot` file names ("X W H", design units), whole size, as that PNG */
	const char *full = getenv("ROSSINI_SHOT");
	if (full && name && !strcmp(name, "first")) {
		char dd[700], hp[720], hb[80] = "";
		double sx = 0, sw = 0, sh = 0;
		pa_data(a->id, dd, sizeof(dd));
		snprintf(hp, sizeof(hp), "%s/shot", dd);
		if (read_file(hp, hb, sizeof(hb)) > 0 && sscanf(hb, "%lf %lf %lf", &sx, &sw, &sh) == 3 && sw > 0 && sh > 0) {
			int x0 = px(sx), cw = px(sw), ch = px(sh);
			if (x0 < 0) x0 = 0;
			if (x0 + cw > W) cw = W - x0;
			if (ch > H) ch = H;
			unsigned char *c = cw > 0 && ch > 0 ? malloc((size_t)cw * ch) : NULL;
			for (int y = 0; c && y < ch; y++)
				for (int x = 0; x < cw; x++) c[(size_t)y * cw + x] = (unsigned char)(inv_gray ? 255 - fb[(size_t)y * stride + x0 + x] : fb[(size_t)y * stride + x0 + x]);
			if (c) stbi_write_png(full, cw, ch, 1, c, cw);
			free(c);
		}
	}
	if (!check_png_dir || !name) return;
	Gray g = {W, H, malloc((size_t)W * H)};
	if (!g.px) return;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) g.px[(size_t)y * W + x] = (unsigned char)(inv_gray ? 255 - fb[(size_t)y * stride + x] : fb[(size_t)y * stride + x]);
	Gray h = gray_fit(&g, W / 2, H / 2);
	char p[900];
	snprintf(p, sizeof(p), "%s/%s.png", check_png_dir, name);
	if (h.px && stbi_write_png(p, h.w, h.h, 1, h.px, h.w)) {
		n = snprintf(b, sizeof(b), ",\"png\":\"%s.png\"", name);
		json_put(o, ol, oc, b, (size_t)n);
	}
	gray_free(&g), gray_free(&h);
}
static int check_taps(PyApp *a, int nt, const double *tx, const double *ty, char **o, size_t *ol, size_t *oc) {   /* ,"taps":[…]; 0: one failed */
	int ok = 1;
	json_put(o, ol, oc, ",\"taps\":[", 9);
	for (int i = 0; i < nt && ok; i++) {
		char b[1400], name[24];
		check_draw(a, 0);   /* (the frame it is tapped on: its hot areas) */
		Ev e;
		memset(&e, 0, sizeof(e));
		e.type = EV_TAP, e.x = e.x0 = tx[i], e.y = e.y0 = ty[i], e.hot = hot_at(tx[i], ty[i]);
		unsigned f0 = a->frames;
		double t0 = now_ms();
		pa_check_closed = 0, a->crashed = 0;
		int fingers = a->fingers;   /* (a screen of fingers: the tap is a finger's down, the tap, its up, as on the panel) */
		Ev fe = e;
		fe.type = EV_FDOWN, fe.hot = -1;
		if (fingers) pa_event(a, &fe);
		pa_event(a, &e);
		if (a->frames == f0 && pa_alive(a) && !pa_check_closed && !a->exiting && !a->crashed) pa_wait(a, f0, 1500);
		if (fingers && pa_alive(a) && !pa_check_closed && !a->exiting && !a->crashed) {
			unsigned f1 = a->frames;
			fe.type = EV_FUP;
			pa_event(a, &fe);
			pa_wait(a, f1, 400);
		}
		int n = snprintf(b, sizeof(b), "%s{\"x\":%.0f,\"y\":%.0f,\"hot\":%d", i ? "," : "", tx[i], ty[i], e.hot);
		json_put(o, ol, oc, b, (size_t)n);
		if (a->crashed || (!pa_alive(a) && !a->exiting && !pa_check_closed)) {
			if (!a->err[0]) snprintf(a->err, sizeof(a->err), "it stopped at this tap");
			json_put(o, ol, oc, ",\"error\":", 9), json_quote(o, ol, oc, a->err, strlen(a->err));
			json_put(o, ol, oc, ",\"where\":", 9), json_quote(o, ol, oc, a->where, strlen(a->where));
			ok = 0;
		} else if (pa_check_closed || a->exiting) {
			json_put(o, ol, oc, ",\"closed\":1}", 12);
			break;
		} else if (a->frames == f0) json_put(o, ol, oc, ",\"same\":1", 9);
		else {
			n = snprintf(b, sizeof(b), ",\"ms\":%.0f", now_ms() - t0);
			json_put(o, ol, oc, b, (size_t)n);
			check_frame(a, o, ol, oc);
			snprintf(name, sizeof(name), "tap-%d", i + 1);
			check_look(a, 0, name, o, ol, oc);
		}
		json_put(o, ol, oc, "}", 1);
	}
	json_put(o, ol, oc, "]", 1);
	return ok;
}
static int check_run(PyApp *a, int mode, int nt, const double *tx, const double *ty, char **o, size_t *ol, size_t *oc) {   /* one run: 1 it drew
		(its frame said) and every tap went well, 0: "error", "where" (its start's, or in a tap) */
	char b[1200];
	a->mode = mode, a->visible = 0;
	double t0 = now_ms();
	pa_start(a, NULL);
	int ok = a->frames > 0 && a->nframe > 0;
	if (ok) {
		int n = snprintf(b, sizeof(b), "\"ok\":1,\"ms\":%.0f", (a->first_at ? a->first_at : now_ms()) - t0);
		json_put(o, ol, oc, b, (size_t)n);
		check_frame(a, o, ol, oc);
		check_look(a, mode == PA_SLEEP, mode == PA_SLEEP ? "sleep" : "first", o, ol, oc);
		if (mode == PA_APP && nt > 0) ok = check_taps(a, nt, tx, ty, o, ol, oc);
	} else {
		if (pa_alive(a)) {   /* (nothing in PA_FIRST_MS: where it is, into its log; then stopped) */
			if (a->h.pid > 0) kill(a->h.pid, SIGUSR1), usleep(300000);
			snprintf(a->err, sizeof(a->err), "it drew nothing in %d seconds (a loop that doesn't end, or a draw() that never returns?)", PA_FIRST_MS / 1000);
			a->where[0] = 0;
		} else if (!a->err[0]) snprintf(a->err, sizeof(a->err), "it stopped before showing anything");
		json_put(o, ol, oc, "\"ok\":0,\"error\":", 15), json_quote(o, ol, oc, a->err, strlen(a->err));
		json_put(o, ol, oc, ",\"where\":", 9), json_quote(o, ol, oc, a->where, strlen(a->where));
	}
	if (mode == PA_SLEEP) pa_wait_end(a, 2000);
	else pa_stop(a, "checked");
	a->mode = PA_APP;
	return ok;
}
int pyapp_check_main(int argc, char **argv) {
	if (argc < 3 || !pa_id_ok(argv[2])) { fprintf(stderr, "usage: rossini app-check ID [--png DIR] [X,Y …]\n"); return 2; }
	PyApp *a = pa_by_id(argv[2]);
	char c[700], lp[700], *o = NULL;
	size_t ol = 0, oc = 0;
	double tx[8], ty[8];
	int nt = 0;
	for (int i = 3; i < argc; i++)
		if (!strcmp(argv[i], "--png") && i + 1 < argc) check_png_dir = argv[++i];
		else if (nt < 8 && sscanf(argv[i], "%lf,%lf", &tx[nt], &ty[nt]) == 2) nt++;
	if (a) pa_cur_dir(a, c, sizeof(c));
	if (!a || !pa_fingerprint(c)) { printf("{\"ok\":0,\"error\":\"there is no main.py in the app's folder\",\"where\":\"\",\"log\":\"\"}\n"); return 1; }
	snprintf(lp, sizeof(lp), "%s/logs/pyapp-%s.txt", kapps_home, a->id);
	struct stat st;
	long at = stat(lp, &st) ? 0 : (long)st.st_size;
	pa_checking = 1;
	setenv("ROSSINI_APP_CHECK", "1", 1);
	{   /* its data folder for this check: empty (pa_data) */
		char dd[700], par[700], q[1500], cmd[1600];
		snprintf(par, sizeof(par), "%s/.check", kapps_home);
		mkdir(par, 0777);
		pa_data(a->id, dd, sizeof(dd));
		sh_quote(q, sizeof(q), dd);
		snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
		if (system(cmd) != 0) pa_log(a, "check: its sandbox %s couldn't be emptied", dd);
	}
	if (check_png_dir) {   /* (the last check's pictures go: a name here is of this check) */
		char p[900];
		mkdir(check_png_dir, 0777);
		static const char *const N[] = {"first", "sleep", "tap-1", "tap-2", "tap-3", "tap-4", "tap-5", "tap-6", "tap-7", "tap-8"};
		for (size_t i = 0; i < sizeof(N) / sizeof(N[0]); i++) snprintf(p, sizeof(p), "%s/%s.png", check_png_dir, N[i]), unlink(p);
	}
	unsigned char *panel = fb;   /* every frame of the check is drawn into a buffer of its own */
	if ((check_fb = malloc((size_t)stride * H))) memset(check_fb, 0xff, (size_t)stride * H), fb = check_fb;
	json_put(&o, &ol, &oc, "{", 1);
	int ok = check_run(a, PA_APP, nt, tx, ty, &o, &ol, &oc), face = ok && (pyapp_sleep_caps(a->id) & 1);
	if (face) {
		json_put(&o, &ol, &oc, ",\"sleep\":{", 10);
		ok = check_run(a, PA_SLEEP, 0, NULL, NULL, &o, &ol, &oc);
		json_put(&o, &ol, &oc, "}", 1);
	}
	fb = panel;
	free(check_fb), check_fb = NULL;
	if (!ok) {   /* what its log gained: the traceback (its end, 6 KB at most) */
		static char lg[6 * 1024 + 1];
		FILE *f = fopen(lp, "r");
		size_t n = 0;
		if (f) {
			fseek(f, 0, SEEK_END);
			long end = ftell(f), from = end - at > (long)sizeof(lg) - 1 ? end - ((long)sizeof(lg) - 1) : at;
			fseek(f, from < 0 ? 0 : from, SEEK_SET);
			n = fread(lg, 1, sizeof(lg) - 1, f);
			fclose(f);
		}
		lg[n] = 0;
		json_put(&o, &ol, &oc, ",\"log\":", 7), json_quote(&o, &ol, &oc, lg, n);
	}
	json_put(&o, &ol, &oc, "}", 1);
	if (o) fwrite(o, 1, ol, stdout), fputc('\n', stdout);
	free(o);
	fflush(stdout);
	return ok ? 0 : 1;
}

/* ---- `rossini pyapp-zygote`: the warm Python's process (stdin: its socket), set up as an app's, then zygote.py ------ */
int pyapp_zygote_main(int argc, char **argv) {
	(void)argc, (void)argv;
	const char *kd = env_or("KAPPS_DIR", "/mnt/us/rossini"), *kh = env_or("KAPPS_HOME", kd);
	char p[800], q[820];
	snprintf(p, sizeof(p), "%s/logs/pyapp-zygote.txt", kh);
	struct stat st;
	if (!stat(p, &st) && st.st_size > 256 * 1024) snprintf(q, sizeof(q), "%s.1", p), rename(p, q);
	int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd >= 0) dup2(fd, 2), close(fd);
	struct rlimit rl = {(rlim_t)PA_MEM_MB << 20, (rlim_t)PA_MEM_MB << 20};
	setrlimit(RLIMIT_AS, &rl);
	setpgid(0, 0);
	signal(SIGPIPE, SIG_DFL);
	snprintf(q, sizeof(q), "%s/py", kd);
	if (chdir(q)) { fprintf(stderr, "pyapp-zygote: no folder %s\n", q); return 1; }
	/* On the Kindle it stays root, which is new (2026-11-29; it was nobody): each fork joins its app's namespace
	 * (setns) and then becomes the app's uid (zygote.py, before a line of the app runs), and both need root. It runs
	 * only the SDK (py/, which no app can write any more) and reads only rossini's requests. Of root it keeps the
	 * capabilities for that and no other, and nothing it or its forks exec gains any */
	if (geteuid() == 0 && caps_keep(JAIL_CAPS_ZYGOTE)) {
		fprintf(stderr, "pyapp-zygote: can't lay down root's capabilities (%s): not started\n", strerror(errno));
		return 1;
	}
#ifdef __linux__
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
#endif
	/* it ends with its rossini, and its apps with it (zygote.py's SIGHUP; rossini's SIGTERM ends only it): a datagram
	 * socket's recv never sees the other end close, so it would wait forever, one more for each rossini process */
	prctl(PR_SET_PDEATHSIG, SIGHUP);
	if (getppid() == 1) return 1;
	setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
	const char *py = pa_py_find();
	char z[700];
	snprintf(z, sizeof(z), "%s/py/zygote.py", kd);
	time_t t = time(NULL);
	char ts[32];
	strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&t));
	fprintf(stderr, "=== %s the warm Python: %s (pid %d, uid %d)\n", ts, py, (int)getpid(), (int)getuid());
	if (access("/mnt/us", F_OK)) execlp(py, py, "-I", "-S", "-B", "-X", "faulthandler", z, (char *)NULL);
	else execlp(py, py, "-I", "-S", "-X", "faulthandler", z, (char *)NULL);
	fprintf(stderr, "pyapp-zygote: can't run %s: %s\n", py, strerror(errno));
	return 127;
}

