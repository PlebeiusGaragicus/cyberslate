/*
 * pyapp_net.c — Python app network/LLM jobs, WebSockets, secrets/grants, and privileged subcommands
 * (llm-once, https-once, image-fit, ws-relay).
 */
#include "pyapp_internal.h"

/* {"c":"llm","id":N,"req":PATH,"stream":PATH}: `rossini llm-once REQ STREAM` (the paths in its data folder only) */
PaJob *pa_jobs[PA_JOBS];   /* (the AI questions running: a cancel finds its child) */void pa_llm_done(int status, const char *out, void *ctx) {	PaJob *j = ctx;
	PyApp *a = j->a;
	for (int i = 0; i < PA_JOBS; i++)
		if (pa_jobs[i] == j) pa_jobs[i] = NULL;
	if (j->gen == a->jobs_gen && pa_alive(a)) {
		char *o = NULL, num[80];
		size_t ol = 0, oc = 0;
		snprintf(num, sizeof(num), "{\"ev\":\"job\",\"id\":%ld,\"status\":%d,\"out\":", j->id, status);
		json_put(&o, &ol, &oc, num, strlen(num));
		json_quote(&o, &ol, &oc, out, strlen(out));
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o);
		free(o);
	}
	free(j);
}
int pa_in_data(const PyApp *a, const char *p) {   /* P is in the app's data folder (no ..): the first look; the							* programs open it beneath that folder, no symlink followed (jail.h) */
	char d[700];
	snprintf(d, sizeof(d), "%s/%s/", cs_home, a->id);
	return !strncmp(p, d, strlen(d)) && !strstr(p, "/../");
}
void pa_start_llm(PyApp *a, const char *l, const jtok *t) {	int id = json_get(l, t, 0, "id"), rq = json_get(l, t, 0, "req"), st = json_get(l, t, 0, "stream");
	char req[700] = "", strm[700] = "", qs[1100], qr[1500], qt[1500], cmd[6000];
	if (id < 0 || rq < 0) return;
	json_str(l, t, rq, req, sizeof(req));
	if (st >= 0) json_str(l, t, st, strm, sizeof(strm));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (!pa_in_data(a, req) || (strm[0] && !pa_in_data(a, strm))) {
		pa_log(a, "llm %ld refused: its files must be in %s/%s/", j->id, cs_home, a->id);
		pa_llm_done(1, "refused: the request's files must be in the app's data folder", j);
		return;
	}
	char dd[700], qd[1500];
	pa_data(a->id, dd, sizeof(dd));
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(qr, sizeof(qr), req), sh_quote(qt, sizeof(qt), strm), sh_quote(qd, sizeof(qd), dd);
	snprintf(cmd, sizeof(cmd), "exec %s llm-once %s %s %s 2>>%s/logs/pyapp-%s.txt", qs, qr, qt, qd, cs_home, a->id);
	pa_log(a, "llm %ld: started", j->id);
	j->pid = spawn(cmd, pa_llm_done, j);
	if (j->pid <= 0) { pa_log(a, "llm %ld: couldn't start", j->id); return; }   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
/* {"c":"app_check","id":N,"app":ID}: a builder's (the Vibe code app's) ask: `rossini app-check ID`, a child: the
 * vibe-coded app ID started once with no screen; its answer is that program's line of JSON ({"ev":"job"}) */
int pa_id_ok(const char *s);void pa_start_check(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), ap = json_get(l, t, 0, "app");
	char app[40] = "", qs[1100], cmd[4200];
	if (id < 0 || ap < 0) return;
	json_str(l, t, ap, app, sizeof(app));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (a->vibe || !pa_builder(a->id) || !pa_id_ok(app)) {
		pa_log(a, "app_check refused: only the app that writes apps asks it");
		pa_llm_done(1, "refused", j);
		return;
	}
	/* its pictures into the asker's own data folder (.checks/: first.png, sleep.png, tap-N.png, half size); "taps":
	 * [[x, y], …] (design units, eight at most), tapped in turn after its first frame */
	char pd[700], qp[1500], taps[200] = "";
	int tp = json_get(l, t, 0, "taps"), tn = 0;
	for (int i = 0; tp >= 0 && t[tp].type == J_ARR && i < t[tp].size && i < 8; i++) {
		int e = json_at(t, tp, i), ex = e >= 0 && t[e].type == J_ARR ? json_at(t, e, 0) : -1, ey = ex >= 0 ? json_at(t, e, 1) : -1;
		if (ey < 0) continue;
		double x = strtod(l + t[ex].start, NULL), y = strtod(l + t[ey].start, NULL);
		if (!(x >= 0 && x <= DW && y >= 0 && y <= DH)) continue;
		tn += snprintf(taps + tn, sizeof(taps) - (size_t)tn, " %.0f,%.0f", x, y);
	}
	snprintf(pd, sizeof(pd), "%s/%s/.checks", cs_home, a->id);
	sh_quote(qp, sizeof(qp), pd);
	sh_quote(qs, sizeof(qs), self_exe);
	snprintf(cmd, sizeof(cmd), "exec %s app-check %s --png %s%s 2>>%s/logs/pyapp-%s.txt", qs, app, qp, taps, cs_home, a->id);
	pa_log(a, "check of %s: started%s%s", app, tn ? ", taps at" : "", taps);
	j->pid = spawn(cmd, pa_llm_done, j);
	if (j->pid <= 0) return;   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
/* {"c":"image_shrink","id":N,"src":P,"dst":P,"w":W,"h":H,"quality":Q} (not "q": that is a question's key): `rossini image-fit` (a child, as nobody, shut in the
 * app's data folder): the picture SRC (a download: whatever a server sent) decoded there, made grey, shrunk to fit W x H
 * pixels and written as DST (a JPEG of quality Q; "….pgm": its bare pixels). Both paths in the app's data folder. Its
 * answer is that program's line ({"w","h","from_w","from_h","bytes"}), or why not */
void pa_start_shrink(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), sp = json_get(l, t, 0, "src"), dp = json_get(l, t, 0, "dst"), k;
	char src[700] = "", dst[700] = "", qs[1100], q1[1500], q2[1500], qd[1500], dd[700], cmd[6600];
	if (id < 0 || sp < 0 || dp < 0) return;
	json_str(l, t, sp, src, sizeof(src)), json_str(l, t, dp, dst, sizeof(dst));
	int w = (k = json_get(l, t, 0, "w")) >= 0 ? (int)json_int(l, t, k) : 0, h = (k = json_get(l, t, 0, "h")) >= 0 ? (int)json_int(l, t, k) : 0;
	int q = (k = json_get(l, t, 0, "quality")) >= 0 ? (int)json_int(l, t, k) : 80;
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (!pa_in_data(a, src) || !pa_in_data(a, dst) || w < 1 || h < 1 || w > 4096 || h > 4096) {
		pa_llm_done(1, "refused: both files must be in the app's data folder, and the box 1 to 4096 pixels a side", j);
		return;
	}
	pa_data(a->id, dd, sizeof(dd));
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(q1, sizeof(q1), src), sh_quote(q2, sizeof(q2), dst), sh_quote(qd, sizeof(qd), dd);
	snprintf(cmd, sizeof(cmd), "exec %s image-fit %s %s %s %d %d %d 2>>%s/logs/pyapp-%s.txt", qs, qd, q1, q2, w, h, q < 30 ? 30 : q > 95 ? 95 : q,
		 cs_home, a->id);
	j->pid = spawn(cmd, pa_llm_done, j);
	if (j->pid <= 0) return;   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
void pa_cancel_llm(PyApp *a, long id) {	for (int i = 0; i < PA_JOBS; i++)
		if (pa_jobs[i] && pa_jobs[i]->a == a && pa_jobs[i]->id == id && pa_jobs[i]->pid > 0) {
			pa_log(a, "llm %ld: cancelled", id);
			kill_tree(pa_jobs[i]->pid, SIGTERM);   /* (llm_done comes, with its status) */
		}
}

int pa_secret_name_ok(const char *s);void pa_secret_file(const char *id, const char *name, const char *ext, char *p, size_t n);static void file_ident(const char *p, char *o, size_t n);
static void keys_ident(const char *keys, char *o, size_t n);
/* System web-search key (SECRETS/search.env "TAVILY_API_KEY=tvly-…"). Any app may request app.https(auth="search")
 * (used by web.py): rossini attaches the key as Bearer only to search_host(), never exposing it to apps. Without this
 * file, search falls back to keyless sources in web.py. */
#define SEARCH_KEYS "search.env:TAVILY_API_KEY"
static const char *search_host(void) {
#ifndef __linux__
	if (getenv("CYBERSLATE_SEARCH_HOST")) return getenv("CYBERSLATE_SEARCH_HOST");   /* (the Mac's tests: a stand-in on this machine) */
#endif
	return "api.tavily.com";
}
static int key_auth(const char *auth) { return !strcmp(auth, "keys") || !strcmp(auth, "search"); }
/* a web request that carried a login ended: a 401 remembered (that login not sent again until it's set anew), a 2xx
 * forgets it */
static void https_done(int status, const char *out, void *ctx) {
	PaJob *j = ctx;
	if (j->auth[0] && status == 0 && out && pa_secret_name_ok(j->auth)) {
		const char *k = strstr(out, "\"status\":");
		int code = k ? atoi(k + 9) : 0;
		char sec[800], guard[800], ident[900];
		pa_secret_file(j->a->id, j->auth, "netrc", sec, sizeof(sec));
		pa_secret_file(j->a->id, j->auth, "401", guard, sizeof(guard));
		if ((code == 401 || (code == 403 && key_auth(j->auth))) && !strstr(out, "\"refused\"")) {
			if (!strcmp(j->auth, "search")) keys_ident(SEARCH_KEYS, ident, sizeof(ident));
			else if (!strcmp(j->auth, "keys")) pa_grant(j->a), keys_ident(j->a->keys, ident, sizeof(ident));
			else file_ident(sec, ident, sizeof(ident));
			strcat(ident, "\n");
			char d[800];
			snprintf(d, sizeof(d), "%s/pyapps", secrets_dir()), mkdir(secrets_dir(), 0700), mkdir(d, 0700);
			snprintf(d, sizeof(d), "%s/pyapps/%s", secrets_dir(), j->a->id), mkdir(d, 0700);
			if (write_file(guard, ident)) pa_log(j->a, "can't write %s", guard);
			pa_log(j->a, "its login %s was refused (401): not sent again until it's set anew", j->auth);
		} else if (code >= 200 && code < 300) unlink(guard);
	}
	pa_llm_done(status, out, ctx);
}
int pyapp_net_busy(void) {   /* (cyberslate.h; wifi_need.c, the tick) a web request or an AI answer runs: YouTube's download goes on
			     * after its app closes (slate's busy()), so Wi-Fi and the Kindle stay up for it (a job: awake.c's cap) */
	for (int i = 0; i < PA_JOBS; i++)
		if (pa_jobs[i]) return 1;
	return 0;
}
/* {"c":"https","id":N,"req":PATH}: `rossini https-once REQ` (its request and its answer's file in the data folder) */
void pa_start_https(PyApp *a, const char *l, const jtok *t) {	int id = json_get(l, t, 0, "id"), rq = json_get(l, t, 0, "req");
	char req[700] = "", qs[1100], qr[1500], cmd[5000];
	if (id < 0 || rq < 0) return;
	json_str(l, t, rq, req, sizeof(req));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (!pa_in_data(a, req)) {
		pa_log(a, "https %ld refused: its request must be in %s/%s/", j->id, cs_home, a->id);
		pa_llm_done(1, "refused: the request must be in the app's data folder", j);
		return;
	}
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(qr, sizeof(qr), req);
	char qk[400] = "''", qh[200] = "''";
	if (pa_grant(a)) sh_quote(qk, sizeof(qk), a->keys), sh_quote(qh, sizeof(qh), a->key_host);
	static char rq_s[256 * 1024];   /* (its "auth": for https_done, and whether the child needs to be root at all) */
	static jtok rt[512];
	char dd[700], qd[1500];
	pa_data(a->id, dd, sizeof(dd)), sh_quote(qd, sizeof(qd), dd);
	int rn = (int)read_beneath(dd, req, rq_s, sizeof(rq_s)), ka;
	int needs_root = 0;   /* (a login, a key, or an address that is a secret: https-once reads it before it drops root) */
	if (rn > 0 && json_parse(rq_s, (size_t)rn, rt, 512) > 0) {
		if ((ka = json_get(rq_s, rt, 0, "auth")) >= 0) json_str(rq_s, rt, ka, j->auth, sizeof(j->auth));
		needs_root = j->auth[0] || json_get(rq_s, rt, 0, "secret_url") >= 0;
	}
	/* "search": the system's web search key (SEARCH_KEYS), which every app may have rossini send, to that service alone */
	if (!strcmp(j->auth, "search")) sh_quote(qk, sizeof(qk), SEARCH_KEYS), sh_quote(qh, sizeof(qh), search_host());
	/* (its id: its secrets, for an "auth"; its key grant; its data folder: all the program opens is beneath it) */
	snprintf(cmd, sizeof(cmd), "exec %s https-once %s %s %s %s %s %s 2>>%s/logs/pyapp-%s.txt", qs, qr, a->id, qk, qh,
		 needs_root ? "auth" : "plain", qd, cs_home, a->id);
	j->pid = spawn(cmd, https_done, j);
	if (j->pid <= 0) { pa_log(a, "https %ld: couldn't start", j->id); return; }   /* (https_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}


/* ---- WebSockets (nostr relays or any ws:// / wss:// service): each connection is a `rossini ws-relay URL` child
 * running as nobody, exchanging one JSON line per message: app text in, {"open"} / {"msg"} / {"closed","why"} out,
 * forwarded as {"ev":"ws","id":N,…}. Commands: {"c":"ws_open","id":N,"url"}, {"c":"ws_send","id":N,"text"},
 * {"c":"ws_close","id":N}. All connections close when the app exits. */
#define WS_MAX 6
typedef struct { PyApp *a; long id; unsigned gen; Helper h; int watched; } WsConn;
static WsConn wsc[WS_MAX];
static WsConn *ws_cur;
static void ws_line(char *l) {
	WsConn *c = ws_cur;
	if (!c || !c->a || c->gen != c->a->jobs_gen || l[0] != '{') return;
	char *o = NULL, b[80];
	size_t ol = 0, oc = 0;
	int k = snprintf(b, sizeof(b), "{\"ev\":\"ws\",\"id\":%ld,", c->id);
	json_put(&o, &ol, &oc, b, (size_t)k), json_put(&o, &ol, &oc, l + 1, strlen(l + 1));
	if (o) pa_send_json(c->a, o);
	free(o);
}
static void ws_poll_all(void) {
	for (int i = 0; i < WS_MAX; i++) {
		WsConn *c = &wsc[i];
		if (!c->a || !c->h.pid) continue;
		ws_cur = c;
		if (helper_poll(&c->h, ws_line) < 0) {   /* (it ended: said, if the app still runs) */
			char b[120];
			snprintf(b, sizeof(b), "{\"ev\":\"ws\",\"id\":%ld,\"closed\":1,\"why\":\"ended\"}", c->id);
			if (c->gen == c->a->jobs_gen && pa_alive(c->a)) pa_send_json(c->a, b);
			c->a = NULL;
		}
		ws_cur = NULL;
	}
}
static WsConn *ws_find(PyApp *a, long id) {
	for (int i = 0; i < WS_MAX; i++)
		if (wsc[i].a == a && wsc[i].id == id) return &wsc[i];
	return NULL;
}
void pa_ws_open(PyApp *a, const char *l, const jtok *t) {	int ki = json_get(l, t, 0, "id"), ku = json_get(l, t, 0, "url");
	char url[2048] = "", b[200];
	if (ki < 0 || ku < 0) return;
	long id = (long)json_int(l, t, ki);
	json_str(l, t, ku, url, sizeof(url));
	WsConn *c = NULL;
	for (int i = 0; i < WS_MAX && !c; i++)
		if (!wsc[i].a) c = &wsc[i];
	if (!c || (strncmp(url, "wss://", 6) && strncmp(url, "ws://", 5))) {
		snprintf(b, sizeof(b), "{\"ev\":\"ws\",\"id\":%ld,\"closed\":1,\"why\":\"%s\"}", id, c ? "not a ws:// or wss:// URL" : "too many open");
		pa_send_json(a, b);
		return;
	}
	c->a = a, c->id = id, c->gen = a->jobs_gen;
	c->h.line_max = PA_LINE_MAX;
	char *argv[] = {self_exe, "ws-relay", url, NULL};
	pa_log(a, "ws %ld: %s", id, url);
	if (!helper_start(&c->h, argv, NULL)) {
		c->a = NULL;
		snprintf(b, sizeof(b), "{\"ev\":\"ws\",\"id\":%ld,\"closed\":1,\"why\":\"couldn't start\"}", id);
		pa_send_json(a, b);
		return;
	}
	if (!c->watched) c->watched = 1, helper_watch(&c->h, ws_poll_all);
}
void pa_ws_cmd(PyApp *a, const char *l, const jtok *t, int close) {   /* ws_send (its text), ws_close */	int ki = json_get(l, t, 0, "id"), kt = json_get(l, t, 0, "text");
	WsConn *w = ki >= 0 ? ws_find(a, (long)json_int(l, t, ki)) : NULL;
	if (!w) return;
	if (close) { helper_stop(&w->h), w->a = NULL; return; }
	if (kt < 0 || t[kt].type != J_STR) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, l + t[kt].start - 1, (size_t)(t[kt].end - t[kt].start + 2));   /* (its JSON string as it came) */
	json_put(&o, &ol, &oc, "\n", 1);
	if (o) helper_send(&w->h, o, ol);
	free(o);
}
void pa_ws_close_all(PyApp *a) {   /* (the app ended, or one asked) */	for (int i = 0; i < WS_MAX; i++)
		if (wsc[i].a == a) helper_stop(&wsc[i].h), wsc[i].a = NULL;
}

/* ---- streamed LLM turns: each is a `rossini llm-stream REQ ROOT` child (llm_stream.c holds the API keys), forwarding
 * events as {"ev":"turn","id":N,"e":WHAT,"v":…} (text, think, status, tool, usage, message, then done or err).
 * Commands: {"c":"llm_turn","id":N,"req":PATH} (PATH beneath the app's data folder) and {"c":"llm_turn_stop","id":N}
 * (emits "stopped"). Turns continue after the screen closes while the app stays busy (slate's busy()), keep the
 * Kindle awake (pyapp_tick), and terminate if the app exits. */
#define TURN_MAX 4
typedef struct { PyApp *a; long id; unsigned gen; Helper h; int watched, over; } Turn;
static Turn turns[TURN_MAX];
static Turn *turn_cur;
static void turn_say(Turn *c, const char *e, const char *v) {   /* a line of ours: {"e":E,"v":"V"} */
	char *o = NULL, b[120];
	size_t ol = 0, oc = 0;
	if (!c->a || c->gen != c->a->jobs_gen || !pa_alive(c->a)) return;
	int k = snprintf(b, sizeof(b), "{\"ev\":\"turn\",\"id\":%ld,\"e\":\"%s\",\"v\":", c->id, e);
	json_put(&o, &ol, &oc, b, (size_t)k), json_quote(&o, &ol, &oc, v, strlen(v)), json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(c->a, o);
	free(o);
}
static void turn_line(char *l) {
	Turn *c = turn_cur;
	if (!c || !c->a || c->gen != c->a->jobs_gen || strncmp(l, "{\"e\":\"", 6)) return;
	if (!strncmp(l + 6, "done\"", 5) || !strncmp(l + 6, "err\"", 4)) c->over = 1;
	char *o = NULL, b[80];
	size_t ol = 0, oc = 0;
	int k = snprintf(b, sizeof(b), "{\"ev\":\"turn\",\"id\":%ld,", c->id);
	json_put(&o, &ol, &oc, b, (size_t)k), json_put(&o, &ol, &oc, l + 1, strlen(l + 1));
	if (o) pa_send_json(c->a, o);
	free(o);
}
static void turn_poll_all(void) {
	for (int i = 0; i < TURN_MAX; i++) {
		Turn *c = &turns[i];
		if (!c->a || !c->h.pid) continue;
		turn_cur = c;
		if (helper_poll(&c->h, turn_line) < 0) {   /* (it ended; without a last word: said here) */
			if (!c->over) turn_say(c, "err", "The answer stopped before its end");
			pa_log(c->a, "turn %ld: ended", c->id);
			c->a = NULL;
		}
		turn_cur = NULL;
	}
}
void pa_turn_start(PyApp *a, const char *l, const jtok *t) {	int ki = json_get(l, t, 0, "id"), kr = json_get(l, t, 0, "req");
	char req[700] = "", dd[700];
	if (ki < 0 || kr < 0) return;
	json_str(l, t, kr, req, sizeof(req));
	Turn *c = NULL, one = {.a = a, .id = (long)json_int(l, t, ki), .gen = a->jobs_gen};
	for (int i = 0; i < TURN_MAX && !c; i++)
		if (!turns[i].a) c = &turns[i];
	if (!c || !pa_in_data(a, req)) {
		pa_log(a, "turn %ld refused: %s", one.id, c ? "its request must be in the app's data folder" : "too many at once");
		turn_say(&one, "err", c ? "Refused: the request must be in the app's data folder" : "Too many answers at once");
		return;
	}
	pa_data(a->id, dd, sizeof(dd));
	/* Enforce SECRETS/grants/ID "local=1" (never send private app requests to third-party APIs like Claude): refused
	 * here on a first look at the request, so the app's log says why, and by llm-stream itself (`local`) once it has
	 * parsed the request it will send: the file is the app's, and may say anything. */
	int local = 0;
	{
		char gp[800], lv[16] = "";
		snprintf(gp, sizeof(gp), "%s/grants/%s", secrets_dir(), a->id);
		if (cfg_get(gp, "local", lv, sizeof(lv)) && !strcmp(lv, "1")) {
			local = 1;
			char head[4096];
			int hn = (int)read_beneath(dd, req, head, sizeof(head) - 1);
			if (hn > 0) {
				head[hn] = 0;
				const char *mp = strstr(head, "\"model\"");
				if (mp) {
					const char *q = strchr(mp + 7, '"');
					char mid[96] = "";
					if (q) {
						size_t ml = strcspn(q + 1, "\"");
						if (ml < sizeof(mid)) memcpy(mid, q + 1, ml), mid[ml] = 0;
					}
					if (mid[0] && llm_is_claude(mid)) {
						pa_log(a, "turn %ld refused: local-only app requested third-party model %s", one.id, mid);
						turn_say(&one, "err", "This app runs on your local Studio only");
						return;
					}
				}
			}
		}
	}
	c->a = a, c->id = one.id, c->gen = one.gen, c->over = 0;
	c->h.line_max = PA_LINE_MAX;
	/* (CYBERSLATE_LLM_STREAM_CMD, never as root: a program run in llm-stream's place, with its arguments and its lines:
	 * the tests' model, and the Mac build asking the Kindle's own models, tools/llm-via-kindle.sh) */
	const char *via = getuid() ? getenv("CYBERSLATE_LLM_STREAM_CMD") : NULL;
	char *argv[] = {self_exe, "llm-stream", req, dd, local ? "local" : NULL, NULL}, *argv_via[] = {(char *)via, req, dd, NULL};
	pa_log(a, "turn %ld: started", c->id);
	if (!helper_start(&c->h, via ? argv_via : argv, NULL)) {
		turn_say(c, "err", "The request couldn't be started");
		c->a = NULL;
		return;
	}
	if (!c->watched) c->watched = 1, helper_watch(&c->h, turn_poll_all);
}
void pa_turn_stop(PyApp *a, long id) {	for (int i = 0; i < TURN_MAX; i++) {
		Turn *c = &turns[i];
		if (c->a != a || c->id != id) continue;
		pa_log(a, "turn %ld: stopped", id);
		helper_stop(&c->h);
		if (!c->over) turn_say(c, "stopped", "");
		c->a = NULL;
	}
}
void pa_turn_close_all(PyApp *a) {   /* (the app's process ended) */	for (int i = 0; i < TURN_MAX; i++)
		if (turns[i].a == a) helper_stop(&turns[i].h), turns[i].a = NULL;
}
int pa_turns_of(const PyApp *a) {	int n = 0;
	for (int i = 0; i < TURN_MAX; i++) n += turns[i].a == a;
	return n;
}
int pa_turns_running(void) {	int n = 0;
	for (int i = 0; i < TURN_MAX; i++) n += turns[i].a != NULL;
	return n;
}
/* {"c":"models","id":N}: the models an app may ask (cache/models.txt: Claude's when claude.env has a key, the
 * endpoint's), as {"ev":"models","id":N,"models":[{"id","name","context","efforts":[…]|null,"default_effort","provider"}]};
 * the list asked for again from the server, at most once in ten minutes (its answer is the next ask's) */
void pa_models_say(PyApp *a, const char *l, const jtok *t) {	int ki = json_get(l, t, 0, "id");
	static char all[64 << 10];
	char p[700], b[160];
	char *o = NULL;
	size_t ol = 0, oc = 0;
	int n = 0;
	char def[200] = "", cur[200] = "";   /* (the Agent's own: "agent":true on it, for an app that answers as the Agent does) */
	agent_models_refresh();
	if (llm_models(def, sizeof(def), cur, sizeof(cur)) != 0) cur[0] = 0;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (read_file(p, all, sizeof(all)) <= 0) all[0] = 0;
	int k = snprintf(b, sizeof(b), "{\"ev\":\"models\",\"id\":%ld,\"models\":[", ki >= 0 ? (long)json_int(l, t, ki) : 0L);
	json_put(&o, &ol, &oc, b, (size_t)k);
	for (char *ln = all; *ln;) {   /* ID \t NAME \t CONTEXT \t EFFORTS \t DEFAULT */
		char *e = ln + strcspn(ln, "\n"), *nx = *e ? e + 1 : e;
		*e = 0;
		char *f[5] = {ln, "", "", "", ""};
		for (int i = 1; i < 5; i++) {
			char *tb = strchr(f[i - 1], '\t');
			if (!tb) break;
			*tb = 0, f[i] = tb + 1;
		}
		if (f[0][0]) {
			if (n++) json_put(&o, &ol, &oc, ",", 1);
			json_put(&o, &ol, &oc, "{\"id\":", 6), json_quote(&o, &ol, &oc, f[0], strlen(f[0]));
			json_put(&o, &ol, &oc, ",\"name\":", 8), json_quote(&o, &ol, &oc, f[1][0] ? f[1] : f[0], strlen(f[1][0] ? f[1] : f[0]));
			k = snprintf(b, sizeof(b), ",\"context\":%ld,\"efforts\":", atol(f[2]));
			json_put(&o, &ol, &oc, b, (size_t)k);
			if (!f[3][0]) json_put(&o, &ol, &oc, "null", 4);   /* (not said: unknown) */
			else {
				json_put(&o, &ol, &oc, "[", 1);
				int m = 0;
				for (char *w = strtok(strcmp(f[3], "-") ? f[3] : "", ","); w; w = strtok(NULL, ","))
					json_put(&o, &ol, &oc, ",", m++ ? 1 : 0), json_quote(&o, &ol, &oc, w, strlen(w));
				json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, ",\"default_effort\":", 18), json_quote(&o, &ol, &oc, f[4], strlen(f[4]));
			k = snprintf(b, sizeof(b), ",\"provider\":\"%s\"%s}", llm_is_claude(f[0]) ? "claude" : "endpoint",
				     cur[0] && !strcmp(f[0], cur) ? ",\"agent\":true" : "");
			json_put(&o, &ol, &oc, b, (size_t)k);
		}
		ln = nx;
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
}


/* ---- per-app secrets: credentials that rossini applies on the app's behalf and never returns to it. Stored as
 * SECRETS/pyapps/ID/NAME.netrc (root-owned 0600 in 0700 directories), one line `machine HOST login "…" password "…"`.
 * The app writes credentials via app.secret_set, queries metadata without the password via secret_info, and attaches
 * them via app.https(auth=NAME) (https-once reads them as root, restricts them to HOST, then drops to nobody). A 401
 * response records NAME.401 (file stat identity) so rejected credentials aren't resent until replaced, preventing lockouts. */
int pa_secret_name_ok(const char *s) {	if (!*s || strlen(s) > 40) return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
	return 1;
}
void pa_secret_file(const char *id, const char *name, const char *ext, char *p, size_t n) {	snprintf(p, n, "%s/pyapps/%s/%s.%s", secrets_dir(), id, name, ext);
}
/* a netrc token, as curl reads them: a word, or "a quoted string" with \" \\ \n \r \t */
static char *netrc_tok(char *s, char *o, size_t n) {   /* the token at S into O; past it, or NULL at the end */
	size_t k = 0;
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
	if (!*s) return NULL;
	if (*s == '"') {
		for (s++; *s && *s != '"'; s++) {
			char c = *s;
			if (c == '\\' && s[1]) c = *++s, c = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
			if (k + 1 < n) o[k++] = c;
		}
		if (*s) s++;
	} else
		for (; *s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n'; s++)
			if (k + 1 < n) o[k++] = *s;
	o[k] = 0;
	return s;
}
static void netrc_quote(char *o, size_t n, const char *s) {   /* "S", escaped for netrc_tok and curl */
	size_t k = 0;
	if (n < 3) { if (n) o[0] = 0; return; }
	o[k++] = '"';
	for (; *s && k + 3 < n; s++) {
		char c = *s;
		if (c == '"' || c == '\\') o[k++] = '\\', o[k++] = c;
		else if (c == '\n' || c == '\r' || c == '\t') o[k++] = '\\', o[k++] = c == '\n' ? 'n' : c == '\r' ? 'r' : 't';
		else o[k++] = c;
	}
	o[k++] = '"', o[k] = 0;
}
/* the netrc's entry: its machine, login and password ("" when none); 1 = read */
static int netrc_read(const char *p, char *mach, size_t mn, char *user, size_t un, char *pass, size_t pn) {
	char b[4096] = "", w[600], v[600];
	mach[0] = user[0] = pass[0] = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	for (char *s = netrc_tok(b, w, sizeof(w)); s && (s = netrc_tok(s, v, sizeof(v))); s = netrc_tok(s, w, sizeof(w))) {
		if (!strcmp(w, "machine")) snprintf(mach, mn, "%s", v);
		else if (!strcmp(w, "login")) snprintf(user, un, "%s", v);
		else if (!strcmp(w, "password")) snprintf(pass, pn, "%s", v);
	}
	memset(b, 0, sizeof(b)), memset(v, 0, sizeof(v));
	return 1;
}
static void file_ident(const char *p, char *o, size_t n) {   /* device, inode, size, times: nothing of what's in it */
	struct stat st;
	if (stat(p, &st)) { snprintf(o, n, "none"); return; }
	snprintf(o, n, "%llu %llu %lld %lld %lld", (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, (long long)st.st_size,
		 (long long)st.st_mtime, (long long)st.st_ctime);
}
/* ---- system keys an app's row grants it (PyApp.keys): KEY=value files in the secrets folder (llm.env, photos.env…) */
int pa_env_value(const char *file, const char *name, char *o, size_t n) {   /* NAME's value in FILE: 1 = there */	char p[800];
	static char b[16384];
	o[0] = 0;
	if (strchr(file, '/') || file[0] == '.') return 0;
	secret_path(p, sizeof(p), file);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	size_t nl = strlen(name);
	for (char *l = b; *l; ) {
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		while (*l == ' ' || *l == '\t') l++;
		if (!strncmp(l, "export ", 7)) l += 7;
		if (!strncmp(l, name, nl) && l[nl] == '=') {
			char *v = l + nl + 1;
			size_t k = strcspn(v, "\r");
			while (k && (v[k - 1] == ' ' || v[k - 1] == '\t')) k--;
			if (k >= 2 && (v[0] == '"' || v[0] == '\'') && v[k - 1] == v[0]) v++, k -= 2;
			snprintf(o, n, "%.*s", (int)k, v);
			memset(b, 0, sizeof(b));
			return o[0] != 0;
		}
		if (!e) break;
		l = e + 1;
	}
	memset(b, 0, sizeof(b));
	return 0;
}
int pa_keys_lists(const char *keys, const char *file) {   /* FILE is one of the grant's */	size_t fl = strlen(file);
	for (const char *k = keys; k && *k; ) {
		while (*k == ' ') k++;
		if (!strncmp(k, file, fl) && k[fl] == ':') return 1;
		k = strchr(k, ' ');
	}
	return 0;
}
static void keys_ident(const char *keys, char *o, size_t n) {   /* the grant's files' identities (a 401's guard) */
	o[0] = 0;
	for (const char *k = keys; k && *k; ) {
		while (*k == ' ') k++;
		char f[64], p[800], id[200];
		size_t fl = strcspn(k, ":");
		snprintf(f, sizeof(f), "%.*s", (int)fl, k);
		secret_path(p, sizeof(p), f);
		file_ident(p, id, sizeof(id));
		if (strlen(o) + strlen(id) + 2 < n) strcat(o, id), strcat(o, ";");
		k = strchr(k, ' ');
	}
}

/* {"c":"secret_set","name","machine","login","password"}: written whole (a temp file renamed); no machine: removed;
 * no password: the one there kept */
void pa_secret_set(PyApp *a, const char *l, const jtok *t) {	char name[64] = "", mach[300] = "", user[300] = "", pass[600] = "", om[300], ou[300], op[600], p[800], dir[700], tmp[820];
	int kn = json_get(l, t, 0, "name"), km = json_get(l, t, 0, "machine"), ku = json_get(l, t, 0, "login"),
	    kp = json_get(l, t, 0, "password");
	if (kn >= 0) json_str(l, t, kn, name, sizeof(name));
	if (!pa_secret_name_ok(name)) { pa_log(a, "secret_set refused: a name of letters, digits, - and _ only"); return; }
	if (km >= 0) json_str(l, t, km, mach, sizeof(mach));
	if (ku >= 0) json_str(l, t, ku, user, sizeof(user));
	pa_secret_file(a->id, name, "netrc", p, sizeof(p));
	netrc_read(p, om, sizeof(om), ou, sizeof(ou), op, sizeof(op));
	if (kp >= 0 && t[kp].type == J_STR) json_str(l, t, kp, pass, sizeof(pass));
	else snprintf(pass, sizeof(pass), "%s", op);
	memset(op, 0, sizeof(op));
	if (!mach[0]) {
		unlink(p);
		pa_log(a, "its secret %s removed", name);
		return;
	}
	snprintf(dir, sizeof(dir), "%s/pyapps", secrets_dir());
	mkdir(secrets_dir(), 0700), mkdir(dir, 0700), chmod(dir, 0700);
	snprintf(dir, sizeof(dir), "%s/pyapps/%s", secrets_dir(), a->id);
	mkdir(dir, 0700), chmod(dir, 0700);
	char qm[620], qu[620], qp[1220], b[2600];
	netrc_quote(qm, sizeof(qm), mach), netrc_quote(qu, sizeof(qu), user), netrc_quote(qp, sizeof(qp), pass);
	int n = snprintf(b, sizeof(b), "machine %s login %s password %s\n", qm, qu, qp);
	memset(pass, 0, sizeof(pass)), memset(qp, 0, sizeof(qp));
	snprintf(tmp, sizeof(tmp), "%s.%d", p, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600), ok = fd >= 0;
	if (ok) fchmod(fd, 0600), ok = write(fd, b, (size_t)n) == n, ok = fsync(fd) == 0 && ok, ok = close(fd) == 0 && ok;
	memset(b, 0, sizeof(b));
	if (!ok || rename(tmp, p)) { unlink(tmp); pa_log(a, "can't write its secret %s", name); return; }
	pa_log(a, "its secret %s set (for %s, login %s)", name, mach, user);
}
void pa_secret_info(PyApp *a, const char *name, char **o, size_t *ol, size_t *oc) {	char p[800], mach[300] = "", user[300] = "", pass[600] = "";
	if (pa_secret_name_ok(name)) pa_secret_file(a->id, name, "netrc", p, sizeof(p)), netrc_read(p, mach, sizeof(mach), user, sizeof(user), pass, sizeof(pass));
	json_put(o, ol, oc, "{\"machine\":", 11), json_quote(o, ol, oc, mach, strlen(mach));
	json_put(o, ol, oc, ",\"login\":", 9), json_quote(o, ol, oc, user, strlen(user));
	json_put(o, ol, oc, pass[0] ? ",\"password\":1" : ",\"password\":0", 13);
	memset(pass, 0, sizeof(pass));
	char u[2048] = "", h[300] = "";   /* (a secret URL: only its host is the app's to see) */
	if (pa_secret_name_ok(name)) pa_secret_file(a->id, name, "url", p, sizeof(p));
	if (pa_secret_name_ok(name) && read_file(p, u, sizeof(u)) > 0) u[strcspn(u, "\r\n")] = 0, net_url_host(u, h, sizeof(h));
	memset(u, 0, sizeof(u));
	json_put(o, ol, oc, ",\"url_host\":", 12), json_quote(o, ol, oc, h, strlen(h));
	json_put(o, ol, oc, "}", 1);
}
/* {"c":"secret_url_set","name","url"}: an address that is itself the secret (a calendar's private iCal link), kept as
 * SECRETS/pyapps/ID/NAME.url; "" removes it. A request names it ("secret_url": NAME) and https-once reads it as root:
 * the app that set it never reads it back, and the answer doesn't say where it came from */
void pa_secret_url_set(PyApp *a, const char *l, const jtok *t) {	char name[64] = "", url[2048] = "", p[800], dir[700], tmp[820];
	int kn = json_get(l, t, 0, "name"), ku = json_get(l, t, 0, "url");
	if (kn >= 0) json_str(l, t, kn, name, sizeof(name));
	if (ku >= 0) json_str(l, t, ku, url, sizeof(url));
	if (!pa_secret_name_ok(name)) { pa_log(a, "secret_url_set refused: a name of letters, digits, - and _ only"); return; }
	pa_secret_file(a->id, name, "url", p, sizeof(p));
	if (!url[0]) { unlink(p); pa_log(a, "its secret address %s removed", name); return; }
	if ((strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) || strpbrk(url, " \t\r\n")) {
		pa_log(a, "secret_url_set refused: %s isn't an http(s) address", name);
		return;
	}
	snprintf(dir, sizeof(dir), "%s/pyapps", secrets_dir());
	mkdir(secrets_dir(), 0700), mkdir(dir, 0700), chmod(dir, 0700);
	snprintf(dir, sizeof(dir), "%s/pyapps/%s", secrets_dir(), a->id);
	mkdir(dir, 0700), chmod(dir, 0700);
	snprintf(tmp, sizeof(tmp), "%s.%d", p, (int)getpid());
	size_t n = strlen(url);
	url[n++] = '\n';
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600), ok = fd >= 0;
	if (ok) fchmod(fd, 0600), ok = write(fd, url, n) == (ssize_t)n, ok = close(fd) == 0 && ok;
	char h[300] = "";
	url[n - 1] = 0, net_url_host(url, h, sizeof(h));
	memset(url, 0, sizeof(url));
	if (!ok || rename(tmp, p)) { unlink(tmp); pa_log(a, "can't write its secret address %s", name); return; }
	pa_log(a, "its secret address %s set (on %s)", name, h);
}


/* ---- `rossini llm-once REQ.json [STREAM [ROOT]]`: an app's question to the AI (a child; llm.env's key, never the app's) */
int llm_once_main(int argc, char **argv) {
	if (argc < 3) { fprintf(stderr, "usage: cyberslate llm-once REQ.json [STREAM [ROOT]]\n"); return 2; }
	/* ROOT (an app's data folder, from rossini): REQ and STREAM are the app's words, and this runs as root (the key):
	 * both opened beneath ROOT, no symlink followed, so neither is ever another file */
	const char *root = argc > 4 && argv[4][0] ? argv[4] : NULL;
	cs_dir = env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate");
	cs_home = env_or("CYBERSLATE_HOME", cs_dir);
	setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
	tzset();
	static char req[256 * 1024];
	int n = root ? (int)read_beneath(root, argv[2], req, sizeof(req)) : read_file(argv[2], req, sizeof(req));
	if (n <= 0) { printf("No request (%s)\n", argv[2]); return 1; }
	static jtok t[64];
	if (json_parse(req, (size_t)n, t, 64) < 1 || t[0].type != J_OBJ) { printf("The request isn't JSON\n"); return 1; }
	int si = json_get(req, t, 0, "system"), ui = json_get(req, t, 0, "user");
	char *sys_ = si >= 0 ? json_strdup(req, t, si) : NULL, *user = ui >= 0 ? json_strdup(req, t, ui) : NULL;
	if (!user) { printf("The request has no user text\n"); free(sys_); return 1; }
	int fd = !(argc > 3 && argv[3][0]) ? -1 : root ? open_beneath(root, argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644)
		 : open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	char *reply = NULL, err[600];
	int cut = 0, rc = llm_complete(sys_ ? sys_ : "", user, fd, &reply, &cut, err, sizeof(err));
	if (fd >= 0) close(fd);
	free(sys_), free(user);
	if (rc) { printf("%s\n", err); return 1; }
	fputs(reply ? reply : "", stdout);
	if (cut) fprintf(stderr, "llm-once: the answer was cut off\n");
	free(reply);
	return 0;
}

/* ---- `rossini https-once REQ.json [APP]`: an app's web request (a child; as nobody: TLS is all it adds to what the
 * app's own Python can do). REQ: {"method", "url", "headers": [[name, value], …], "body": text, "body_file": path, "out":
 * path, "max": bytes, "timeout": ms, "auth": NAME}. The answer's body goes into OUT (whole or not at all); stdout:
 * {"status", "type", "bytes", "url"} (redirects followed, 5 at most), or what went wrong (exit 1). AUTH: APP's secret
 * NAME (its login, read here as root before nobody) as Basic auth, to its machine only; refused before: not sent,
 * {"status":401,"refused":1} */
#define HO_MAX_DEF (16 << 20)
#define HO_MAX_CAP (64 << 20)
static void ho_alarm(int sig) { (void)sig; net_abort = 1; }
static int ho_token(const char *s) {   /* a method's or a header's name: letters, digits, - _ only */
	if (!*s) return 0;
	for (; *s; s++)
		if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
	return 1;
}
static void ho_json_str(const char *s) {
	putchar('"');
	for (; *s; s++) {
		unsigned char ch = (unsigned char)*s;
		if (ch == '"' || ch == '\\') printf("\\%c", ch);
		else if (ch < 0x20) printf("\\u%04x", ch);
		else putchar(ch);
	}
	putchar('"');
}
static void b64(const unsigned char *s, size_t n, char *o, size_t on) {
	static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t k = 0;
	for (size_t i = 0; i < n && k + 5 < on; i += 3) {
		unsigned v = (unsigned)s[i] << 16 | (i + 1 < n ? (unsigned)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
		o[k++] = A[v >> 18 & 63], o[k++] = A[v >> 12 & 63];
		o[k++] = i + 1 < n ? A[v >> 6 & 63] : '=', o[k++] = i + 2 < n ? A[v & 63] : '=';
	}
	o[k] = 0;
}
static int http_header_kept(const char *hk, const char *name, char *o, size_t n) {   /* (NAME\tVALUE\n lines) */
	size_t nl = strlen(name);
	for (const char *l = hk; *l; l = strchr(l, '\n') + 1) {
		if (!strncasecmp(l, name, nl) && l[nl] == '\t') {
			const char *v = l + nl + 1;
			snprintf(o, n, "%.*s", (int)strcspn(v, "\n"), v);
			return 1;
		}
		if (!strchr(l, '\n')) break;
	}
	return 0;
}
static void url_host(const char *url, char *o, size_t n) {   /* "https://dav.example.org:5232/x/" → "dav.example.org" */
	if (net_url_host(url, o, n) != 0 && n) o[0] = 0;   /* (net.c's own split: the host checked is the host connected to) */
}
static int host_listed(const char *list, const char *host) {   /* HOST is one of LIST's ("a.example b.example") */
	size_t hl = strlen(host);
	for (const char *k = list; hl && k && *k;) {
		while (*k == ' ') k++;
		size_t l = strcspn(k, " ");
		if (l == hl && !strncasecmp(k, host, l)) return 1;
		k += l;
	}
	return 0;
}
static int ho_dropped;
static int ho_drop_ca(const char *root, int ca) {   /* 0: nobody now, in a namespace that holds ROOT alone (the Kindle);
							      * CA: the CAs loaded first (what fetches nothing needn't) */
	if (ho_dropped) return 0;
	if (ca) net_ca_load();   /* (before nobody: the bundle stays readable; none on the Mac without CYBERSLATE_CA_FILE) */
	JailPath jp = {root, 1};
	if (geteuid() == 0 && root && jail_enter_with(&jp, 1, JAIL_DNS)) { printf("Can't shut itself in (%s): not sent\n", strerror(errno)); return 1; }
	if (getuid() == 0 && priv_drop() != 0) { printf("Can't stop being root: not sent\n"); return 1; }
	ho_dropped = 1;
	return 0;
}
static int ho_drop(const char *root) { return ho_drop_ca(root, 1); }
static FILE *ho_fopen(const char *root, const char *p, int write) {   /* a file the app named: beneath ROOT if there is one */
	if (!root) return fopen(p, write ? "wb" : "rb");
	int fd = open_beneath(root, p, write ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY, 0644);
	FILE *f = fd >= 0 ? fdopen(fd, write ? "wb" : "rb") : NULL;
	if (!f && fd >= 0) close(fd);
	return f;
}
/* ---- `rossini image-fit ROOT SRC DST W H Q`: a downloaded picture made ours (a child, as nobody, in a namespace that
 * holds ROOT alone): whatever a server sent is decoded here, where a decoder's fault reaches nothing, and what is kept
 * is a grey JPEG of our own writing (or "….pgm", its pixels), shrunk to fit W x H. stdout: {"w","h","from_w",
 * "from_h","bytes"}, or why not (exit 1) */
#define FIT_MAX_FILE (48L << 20)
#define FIT_MAX_PX 25000000L   /* (a decode needs ~4 bytes a pixel) */
int image_fit_main(int argc, char **argv) {
	if (argc < 8) { fprintf(stderr, "usage: cyberslate image-fit ROOT SRC DST W H QUALITY\n"); return 2; }
	const char *root = argv[2][0] ? argv[2] : NULL, *src = argv[3], *dst = argv[4];
	int w = atoi(argv[5]), h = atoi(argv[6]), q = atoi(argv[7]);
	if (ho_drop_ca(root, 0)) return 1;   /* (a picture: no network, no CAs: ~0.25 s of CPU saved on the Basic) */
	FILE *f = ho_fopen(root, src, 0);
	if (!f) { printf("No such file\n"); return 1; }
	unsigned char *b = malloc(FIT_MAX_FILE + 1);
	size_t n = b ? fread(b, 1, FIT_MAX_FILE + 1, f) : 0;
	fclose(f);
	if (!b || n > FIT_MAX_FILE) { printf("The file is too big (48 MB at most)\n"); return 1; }
	int sw = 0, sh = 0, hl = 0;
	Gray g = {0, 0, NULL};
	if (n > 12 && b[0] == 'P' && b[1] == '5' && sscanf((char *)b, "P5 %d %d 255%n", &sw, &sh, &hl) == 2 && hl > 0 && sw > 0 && sh > 0 &&
	    (long long)sw * sh <= FIT_MAX_PX && (size_t)hl + 1 + (size_t)sw * sh <= n) {   /* (bare pixels: a sheet an app put together from ours) */
		Gray whole = {sw, sh, b + hl + 1};
		g = gray_fit(&whole, sw <= w && sh <= h ? sw : w, sw <= w && sh <= h ? sh : h);
	} else g = image_from_memory(b, n, w, h, FIT_MAX_PX, &sw, &sh);
	free(b);
	if (!g.px) { printf(sw ? "Not enough memory for it\n" : "Not a picture this can read (JPEG, PNG, GIF), or over 25 million pixels\n"); return 1; }
	char tmp[820];
	snprintf(tmp, sizeof(tmp), "%s.part", dst);
	f = ho_fopen(root, tmp, 1);
	if (!f) { printf("Can't write %s\n", dst); return 1; }
	size_t dl = strlen(dst);
	int bad;
	if (dl > 4 && !strcmp(dst + dl - 4, ".pgm")) {
		fprintf(f, "P5\n%d %d\n255\n", g.w, g.h);
		bad = fwrite(g.px, 1, (size_t)g.w * g.h, f) != (size_t)g.w * g.h;
	} else bad = image_write_jpg(&g, f, q) != 0;
	long bytes = ftell(f);
	if (fclose(f) || bad || rename(tmp, dst)) { unlink(tmp); printf("Can't write %s\n", dst); return 1; }
	printf("{\"w\":%d,\"h\":%d,\"from_w\":%d,\"from_h\":%d,\"bytes\":%ld}\n", g.w, g.h, sw, sh, bytes);
	return 0;
}
int https_once_main(int argc, char **argv) {
	if (argc < 3) { fprintf(stderr, "usage: cyberslate https-once REQ.json [APP [KEYS HOSTS [plain|auth [ROOT]]]]\n"); return 2; }
	/* ROOT (the app's data folder, from rossini): the request, its body file and its answer's file are the app's words:
	 * each opened beneath ROOT, no symlink followed. And once nothing of root's is left to read, this process is in a
	 * namespace that holds ROOT alone and is nobody: what a server sends is parsed where it can reach nothing else */
	const char *root = argc > 7 && argv[7][0] ? argv[7] : NULL;
	/* "plain": request needs no login or key (per pa_start_https); drop privileges immediately so any secret request fails */
	if (argc > 6 && !strcmp(argv[6], "plain") && ho_drop(root)) return 1;
	static char req[256 * 1024];
	int n = root ? (int)read_beneath(root, argv[2], req, sizeof(req)) : read_file(argv[2], req, sizeof(req));
	if (n <= 0) { printf("No request (%s)\n", argv[2]); return 1; }
	static jtok t[512];
	if (json_parse(req, (size_t)n, t, 512) < 1 || t[0].type != J_OBJ) { printf("The request isn't JSON\n"); return 1; }
	char method[12] = "GET", url[4096] = "", out[800] = "", bfile[800] = "";
	int k;
	if ((k = json_get(req, t, 0, "method")) >= 0) json_str(req, t, k, method, sizeof(method));
	if ((k = json_get(req, t, 0, "url")) >= 0) json_str(req, t, k, url, sizeof(url));
	int hide_url = 0;   /* (the address is the app's secret NAME: read here as root, never said in the answer) */
	if ((k = json_get(req, t, 0, "secret_url")) >= 0) {
		char sn[64] = "", sp[800];
		json_str(req, t, k, sn, sizeof(sn));
		url[0] = 0;
		if (argc > 3 && pa_secret_name_ok(sn) && pa_secret_name_ok(argv[3])) {
			pa_secret_file(argv[3], sn, "url", sp, sizeof(sp));
			if (read_file(sp, url, sizeof(url)) > 0) url[strcspn(url, "\r\n")] = 0;
			else url[0] = 0;
		}
		if (!url[0]) { printf("No address set (%s)\n", sn); return 1; }
		hide_url = 1;
	}
	if ((k = json_get(req, t, 0, "out")) >= 0) json_str(req, t, k, out, sizeof(out));
	if ((k = json_get(req, t, 0, "body_file")) >= 0) json_str(req, t, k, bfile, sizeof(bfile));
	long max = (k = json_get(req, t, 0, "max")) >= 0 ? (long)json_int(req, t, k) : HO_MAX_DEF;
	long tmo = (k = json_get(req, t, 0, "timeout")) >= 0 ? (long)json_int(req, t, k) : 30000;
	/* "public": 1: an address a model chose (a page's text may have chosen it for the model). Only the public internet
	 * is reached, at every hop: not this Kindle, not the home network's machines (net.h) */
	if ((k = json_get(req, t, 0, "public")) >= 0 && json_int(req, t, k)) {
		net_public_only = 1;
#ifndef __linux__
		if (getenv("CYBERSLATE_NET_LOCAL")) net_public_only = 0;   /* (the Mac's tests: their servers are on this machine) */
#endif
		if (strncmp(url, "https://", 8) && net_public_only) { printf("Only https:// addresses are fetched\n"); return 1; }
	}
	if (max <= 0 || max > HO_MAX_CAP) max = HO_MAX_CAP;
	if (tmo < 1000) tmo = 1000;
	if (tmo > 300000) tmo = 300000;
	for (char *c = method; *c; c++)
		if (*c >= 'a' && *c <= 'z') *c -= 32;
	if (!ho_token(method)) { printf("Not a method: %s\n", method); return 1; }
	if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) { printf("Not an http(s) URL\n"); return 1; }
	if (!out[0]) { printf("No file to put the answer in\n"); return 1; }
	static char hdr[8192];
	size_t hl = 0;
	int ha = json_get(req, t, 0, "headers");
	for (int i = 0; ha >= 0 && t[ha].type == J_ARR && i < t[ha].size; i++) {
		int e = json_at(t, ha, i);
		char hn[128] = "", hv[4096] = "";
		if (e < 0 || t[e].type != J_ARR || t[e].size != 2) continue;
		json_str(req, t, json_at(t, e, 0), hn, sizeof(hn));
		json_str(req, t, json_at(t, e, 1), hv, sizeof(hv));
		if (!ho_token(hn) || strpbrk(hv, "\r\n")) { printf("A bad header: %s\n", hn); return 1; }
		int w = snprintf(hdr + hl, sizeof(hdr) - hl, "%s: %s\r\n", hn, hv);
		if (w < 0 || (size_t)w >= sizeof(hdr) - hl) { printf("The headers are too long\n"); return 1; }
		hl += (size_t)w;
	}
	char *body = NULL;
	size_t bl = 0;
	int inline_body = (k = json_get(req, t, 0, "body")) >= 0 && t[k].type == J_STR;
	if (inline_body) body = json_strdup(req, t, k), bl = body ? strlen(body) : 0;
	const char *refused = NULL;   /* (a login or key the server refused before: said once we're nobody, below) */
	int key_body = 0;             /* (the key is in the body: the body goes to the grant's hosts only) */
	char key_hosts[200] = "";
	char auth[64] = "", ahdr[1200] = "", ahost[300] = "", sec[800] = "", guard[800] = "";
	if ((k = json_get(req, t, 0, "auth")) >= 0) json_str(req, t, k, auth, sizeof(auth));
	if (key_auth(auth)) {   /* (its row's grant, or the search key: the first key set, Bearer, to those hosts only) */
		const char *keys = argc > 4 ? argv[4] : "", *khost = argc > 5 ? argv[5] : "";
		if (argc < 4 || !pa_secret_name_ok(argv[3])) { printf("No such app\n"); free(body); return 1; }
		cs_dir = env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate"), cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		char key[700] = "", ok_host = 0, ident[900], was[900] = "";
		url_host(url, ahost, sizeof(ahost));
		ok_host = host_listed(khost, ahost);   /* only the grant's explicit hosts are allowed (URLs in key files don't authorize hosts) */
		for (const char *k = keys; *k; ) {   /* FILE:NAME … */
			while (*k == ' ') k++;
			char f[64], nm[64];
			size_t fl = strcspn(k, ":"), tl = strcspn(k, " ");
			if (fl >= tl) break;
			snprintf(f, sizeof(f), "%.*s", (int)fl, k), snprintf(nm, sizeof(nm), "%.*s", (int)(tl - fl - 1), k + fl + 1);
			if (!key[0]) pa_env_value(f, nm, key, sizeof(key));
			k += tl;
		}
		if (!key[0]) { printf("No key set\n"); free(body); return 1; }
		if (!ok_host) { memset(key, 0, sizeof(key)); printf("The keys aren't for %s: not sent\n", ahost); free(body); return 1; }
		pa_secret_file(argv[3], auth, "401", guard, sizeof(guard));
		keys_ident(keys, ident, sizeof(ident));
		if (read_file(guard, was, sizeof(was)) > 0) was[strcspn(was, "\n")] = 0;
		int kb = json_get(req, t, 0, "key_in");
		if (!strcmp(was, ident)) refused = "the server refused this key before; change it to try again";
		else if (kb >= 0 && json_eq(req, t, kb, "body")) {   /* (a service that takes its key in the body: where the app
									* wrote {{KEY}}, as a JSON string's inside; no header) */
			char *at = body ? strstr(body, "{{KEY}}") : NULL, *nb = NULL;
			size_t nl = 0, nc = 0;
			if (!at) { memset(key, 0, sizeof(key)); printf("No {{KEY}} in the body\n"); free(body); return 1; }
			json_put(&nb, &nl, &nc, body, (size_t)(at - body));
			char *q = NULL;
			size_t ql = 0, qc = 0;
			json_quote(&q, &ql, &qc, key, strlen(key));
			if (q && ql >= 2) json_put(&nb, &nl, &nc, q + 1, ql - 2);   /* (without its quotes: the app wrote them) */
			if (q) memset(q, 0, ql);
			free(q);
			json_put(&nb, &nl, &nc, at + 7, strlen(at + 7));
			json_put(&nb, &nl, &nc, "", 1);
			free(body);
			body = nb, bl = nb ? strlen(nb) : 0;
			key_body = 1;
			snprintf(key_hosts, sizeof(key_hosts), "%s", khost);
		} else snprintf(ahdr, sizeof(ahdr), "Authorization: Bearer %s\r\n", key);
		memset(key, 0, sizeof(key));
	} else if (auth[0]) {   /* (the app's login, as root: it never sees it) */
		char mach[300], user[300], pass[600], up[920], ident[200], was[200] = "";
		if (argc < 4 || !pa_secret_name_ok(auth) || !pa_secret_name_ok(argv[3])) { printf("No such secret: %s\n", auth); free(body); return 1; }
		pa_secret_file(argv[3], auth, "netrc", sec, sizeof(sec));
		pa_secret_file(argv[3], auth, "401", guard, sizeof(guard));
		if (!netrc_read(sec, mach, sizeof(mach), user, sizeof(user), pass, sizeof(pass)) || !mach[0]) {
			printf("No login set (%s)\n", auth);
			free(body);
			return 1;
		}
		url_host(url, ahost, sizeof(ahost));
		if (strcasecmp(mach, ahost)) { printf("The login %s is for %s, not %s: not sent\n", auth, mach, ahost); free(body); return 1; }
		file_ident(sec, ident, sizeof(ident));
		if (read_file(guard, was, sizeof(was)) > 0) was[strcspn(was, "\n")] = 0;
		if (!strcmp(was, ident)) refused = "the server refused this login before (401); set it again to try";   /* (not one more try with it) */
		else {
			snprintf(up, sizeof(up), "%s:%s", user, pass);
			char enc[1300];
			b64((const unsigned char *)up, strlen(up), enc, sizeof(enc));
			snprintf(ahdr, sizeof(ahdr), "Authorization: Basic %s\r\n", enc);
			memset(enc, 0, sizeof(enc));
		}
		memset(up, 0, sizeof(up)), memset(pass, 0, sizeof(pass));
	}
	if (ho_drop(root)) { free(body); return 1; }
	/* Unprivileged from here on: app-supplied body_file and out paths must only be opened after dropping root and
	 * entering the data-folder jail so an app cannot read or truncate root-owned files. */
	if (refused) {
		free(body);
		FILE *f = ho_fopen(root, out, 1);
		if (f) fclose(f);
		fprintf(stderr, "https-once: not sent: %s\n", refused);
		printf("{\"status\":401,\"type\":\"\",\"bytes\":0,\"refused\":1,\"url\":");
		ho_json_str(url);
		printf("}\n");
		return 0;
	}
	if (!inline_body && bfile[0]) {
		FILE *f = ho_fopen(root, bfile, 0);
		if (!f) { printf("No body file (%s)\n", bfile); return 1; }
		body = malloc(HO_MAX_DEF);
		bl = body ? fread(body, 1, HO_MAX_DEF, f) : 0;
		int more = body && fgetc(f) != EOF;
		fclose(f);
		if (!body || more) { printf("The body file is too big (16 MB at most)\n"); free(body); return 1; }
	}
	struct sigaction sa = {0};
	sa.sa_handler = ho_alarm;   /* (no SA_RESTART: the read it interrupts fails) */
	sigaction(SIGALRM, &sa, NULL);
	struct itimerval it = {{0, 0}, {tmo / 1000, (tmo % 1000) * 1000}};   /* (the whole request, redirects and all) */
	setitimer(ITIMER_REAL, &it, NULL);
	double t0 = now_ms();
	char err[300] = "", tmp[820], type[200] = "";
	int status = 0, authed = 0;
	Http *h = NULL;
	static char hdr2[9400];
	for (int hop = 0;; hop++) {
		char hh[300];
		url_host(url, hh, sizeof(hh));
		authed = ahdr[0] && !strcasecmp(hh, ahost);   /* (never to another host a redirect names) */
		if (key_body && body && !host_listed(key_hosts, hh)) {   /* (nor a body with the key in it) */
			printf("A redirect to %s would carry the key: not followed\n", hh);
			free(body);
			return 1;
		}
		snprintf(hdr2, sizeof(hdr2), "%s%s", hdr, authed ? ahdr : "");
		h = http_open(method, url, hdr2[0] ? hdr2 : NULL, body, bl, (int)tmo, &status, err, sizeof(err));
		if (!h) {
			printf("%s\n", net_abort || now_ms() - t0 >= tmo - 50 ? "Timed out" : err[0] ? err : "Can't connect");
			free(body);
			return 1;
		}
		char loc[4096];
		if (!(status == 301 || status == 302 || status == 303 || status == 307 || status == 308) ||
		    !http_header(h, "Location", loc, sizeof(loc)))
			break;
		http_close(h);
		if (hop == 5) { printf("Too many redirects\n"); free(body); return 1; }
		if (!strncmp(loc, "https://", 8) || !strncmp(loc, "http://", 7)) snprintf(url, sizeof(url), "%s", loc);
		else if (loc[0] == '/') {   /* (on the same host) */
			char *p = strchr(url + (url[4] == 's' ? 8 : 7), '/');
			if (p) *p = 0;
			size_t ul = strlen(url);
			snprintf(url + ul, sizeof(url) - ul, "%s", loc);
		} else { printf("A redirect I can't follow: %.200s\n", loc); free(body); return 1; }
		if (status == 303 || ((status == 301 || status == 302) && strcmp(method, "GET") && strcmp(method, "HEAD")))
			snprintf(method, sizeof(method), "GET"), free(body), body = NULL, bl = 0;
	}
	free(body);
	memset(ahdr, 0, sizeof(ahdr)), memset(hdr2, 0, sizeof(hdr2));
	(void)guard;   /* (a 401 is remembered by rossini, root, as the job ends: https_done) */
	http_header(h, "Content-Type", type, sizeof(type));
	static char hk[4096];   /* (the headers asked for, read after the body: http_close frees them) */
	hk[0] = 0;
	int wa = json_get(req, t, 0, "want");
	for (int i = 0; wa >= 0 && t[wa].type == J_ARR && i < t[wa].size && i < 16; i++) {
		char hn[64], hv[1024];
		json_str(req, t, json_at(t, wa, i), hn, sizeof(hn));
		if (ho_token(hn) && http_header(h, hn, hv, sizeof(hv)) && strlen(hk) + strlen(hn) + strlen(hv) + 4 < sizeof(hk))
			snprintf(hk + strlen(hk), sizeof(hk) - strlen(hk), "%s\t%s\n", hn, hv);
	}
	snprintf(tmp, sizeof(tmp), "%s.part", out);
	FILE *f = ho_fopen(root, tmp, 1);
	if (!f) { printf("Can't write %s\n", out); http_close(h); return 1; }
	static char buf[65536];
	long got = 0;
	int r;
	while ((r = http_read(h, buf, sizeof(buf))) > 0) {
		if (got + r > max) { r = -2; break; }
		if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) { r = -3; break; }
		got += r;
	}
	int timed = http_timed_out(h) || net_abort || now_ms() - t0 >= tmo - 50;
	http_close(h);
	if (fclose(f) || r < 0) {
		unlink(tmp);
		printf("%s\n", r == -2 ? "The answer is too big" : r == -3 ? "Can't write the answer (the disk full?)"
			       : timed ? "Timed out" : "The connection broke");
		return 1;
	}
	if (rename(tmp, out)) { unlink(tmp); printf("Can't write %s\n", out); return 1; }
	printf("{\"status\":%d,\"type\":", status);
	ho_json_str(type);
	printf(",\"bytes\":%ld,\"url\":", got);
	ho_json_str(hide_url ? "" : url);
	printf(",\"headers\":{");   /* (the response's headers it asked for: "want") */
	for (int i = 0, n = 0; wa >= 0 && t[wa].type == J_ARR && i < t[wa].size && i < 16; i++) {
		char hn[64], hv[1024];
		json_str(req, t, json_at(t, wa, i), hn, sizeof(hn));
		if (!ho_token(hn) || !http_header_kept(hk, hn, hv, sizeof(hv))) continue;
		for (char *c = hn; *c; c++)
			if (*c >= 'A' && *c <= 'Z') *c += 32;
		printf("%s\"%s\":", n++ ? "," : "", hn);
		ho_json_str(hv);
	}
	printf("}}\n");
	return 0;
}

/* ---- `rossini ws-relay URL`: one WebSocket for a Python app (a child, as nobody): its stdin's lines (JSON strings)
 * sent as text messages; what comes, on stdout: {"open":1}, {"msg":"…"} a line each, {"closed":1,"why":"…"} at the end */
int ws_relay_main(int argc, char **argv) {
	if (argc < 3) { fprintf(stderr, "usage: cyberslate ws-relay URL\n"); return 2; }
	net_ca_load();
	/* (nobody, in a namespace with no file of ours in it: what a server sends is parsed where it can reach nothing) */
	if ((geteuid() == 0 && jail_enter_with(NULL, 0, JAIL_DNS)) || (getuid() == 0 && priv_drop() != 0)) {
		printf("{\"closed\":1,\"why\":\"can't stop being root\"}\n");
		return 1;
	}
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	signal(SIGPIPE, SIG_IGN);
	char err[300] = "";
	Ws *w = ws_open(argv[2], 20000, err, sizeof(err));
	if (!w) { printf("{\"closed\":1,\"why\":"), ho_json_str(err[0] ? err : "can't connect"), printf("}\n"); return 1; }
	printf("{\"open\":1}\n");
	fflush(stdout);
	static char in[1 << 20];
	size_t have = 0;
	const char *why = "closed by the server";
	for (;;) {
		int r = ws_ready(w, 0);
		if (r < 0) { why = "the connection broke"; break; }
		if (!r) {   /* (nothing to read: wait for either side) */
			struct pollfd p[2] = {{0, POLLIN, 0}, {ws_fd(w), POLLIN, 0}};
			if (poll(p, 2, 60000) < 0 && errno != EINTR) { why = "poll failed"; break; }
			if (p[0].revents) {
				ssize_t n = read(0, in + have, sizeof(in) - 1 - have);
				if (n <= 0) { why = "closed by the app"; break; }
				have += (size_t)n;
				char *nl;
				while ((nl = memchr(in, '\n', have))) {   /* (each line a JSON string: decoded, sent) */
					*nl = 0;
					jtok t[4];
					size_t ll = (size_t)(nl - in);
					if (json_parse(in, ll, t, 4) >= 1 && t[0].type == J_STR) {
						char *s = json_strdup(in, t, 0);
						if (s && ws_send_text(w, s, strlen(s)) < 0) { free(s); why = "can't send"; goto out; }
						free(s);
					}
					memmove(in, nl + 1, have - ll - 1), have -= ll + 1;
				}
				if (have >= sizeof(in) - 1) have = 0;   /* (a line too long: dropped) */
			}
			continue;
		}
		char *msg;
		size_t len;
		int k = ws_recv_once(w, &msg, &len, 30000);
		if (k == 2) continue;
		if (k != 0) { why = k == 1 ? "timed out" : "closed by the server"; break; }
		printf("{\"msg\":"), ho_json_str(msg), printf("}\n");
		fflush(stdout);
	}
out:
	printf("{\"closed\":1,\"why\":"), ho_json_str(why), printf("}\n");
	fflush(stdout);
	ws_close(w);
	return 0;
}
