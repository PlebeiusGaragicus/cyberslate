/*
 * pyapp.c — Python app runtime core: registry, lifecycle, rendering, zygote, sleep faces, sync, settings, inbox.
 */
#include "pyapp_internal.h"
#include "pixcache.h"
#include "vault.h"

static PyApp **PA;
static int NPA, PA_CAP, pa_scanned, pa_scans;
static char pa_dir[600];      /* (the CYBERSLATE_DIR the folders were looked for in) */
static void pa_scan(void);
/* (CYBERSLATE_DIR as main set it at its start: an app is asked for by name (prog_start_parse) before ui_init sets cs_dir) */
static const char *pa_root(void) { return env_or("CYBERSLATE_DIR", cs_dir); }
static int npa(void) {        /* the slots in use (the folders looked for at the first ask, and if CYBERSLATE_DIR was set since) */
	if (!pa_scanned || strcmp(pa_dir, pa_root())) pa_scan();
	return NPA;
}
int pyapp_count(void) {
	int n = 0;
	for (int i = 0; i < npa(); i++)
		if (!PA[i]->gone) n++;
	return n;
}
int pyapp_scans(void) { return npa(), pa_scans; }   /* (cyberslate.h) how often the folders were read: Apps' table is as old */
static PyApp *cur;   /* (the app whose line is being read) */
const char *pyapp_id(int i) {   /* (cyberslate.h) the installed apps' ids, I from 0; NULL past the last */
	int k = 0;
	for (int j = 0; j < npa(); j++)
		if (!PA[j]->gone && k++ == i) return PA[j]->id;
	return NULL;
}
static Gray *pic_get(const PyApp *a, const char *path, int w, int h);
static Gray *pic_get_turned(const PyApp *a, const char *path, int w, int h, int turn);
static int pa_open_app_file(const PyApp *a, const char *path, struct stat *st);

static PyApp *pa_by_screen(const Screen *s) {
	for (int i = 0; s && i < npa(); i++)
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

/* ---- the folders, the fingerprint -------------------------------------------------------------------------------- */
#define PA_ROOT(vibe) ((vibe) ? "vibe" : "pyapps")   /* the two folders of apps: vibe-coded (changeable) and core */
void pa_cur_dir(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/%s/%s", cs_dir, PA_ROOT(a->vibe), a->id); }
static void pa_good_dir(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.good", cs_home, a->id); }
static void pa_bad_file(const PyApp *a, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.bad", cs_home, a->id); }
static void fp_walk(const char *dir, const char *rel, unsigned long long *h, int depth) {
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
		if (S_ISDIR(st.st_mode)) { fp_walk(p, r, h, depth + 1); continue; }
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
	fp_walk(dir, "", &h, 0);
	return h ? h : 1;
}
static unsigned long long bad_ver(const PyApp *a) {
	char p[700], b[40];
	pa_bad_file(a, p, sizeof(p));
	return read_file(p, b, sizeof(b)) > 0 ? strtoull(b, NULL, 16) : 0;
}

/* ---- an app's data folder: CYBERSLATE_HOME/ID/, the one place its process can write (app.data). The system makes it and
 * marks it (.pyapp in it). A folder of that name with no mark is something else's (config/, bin/, another program's
 * files): never given to an app, which then doesn't start. On the Kindle CYBERSLATE_HOME is /mnt/us/cyberslate */
int pa_checking;   /* (`rossini app-check`: the newest version run once to see that it starts; nothing marked or kept) */static char crash_app[40], crash_tb[3200], crash_ev[320];   /* (the last crash an app told: crash_ticket) */
int pa_check_closed;  /* (app-check: app requested close; reported in check output without closing anything) */
/* App-check runs against an empty sandboxed data folder (CYBERSLATE_HOME/.check/ID), never the app's real data, because
 * check output and screenshots are sent to a model and simulated taps press its buttons. */
int pa_sandboxed(void) {   /* (the check itself, and the processes it starts: `pyapp-exec` makes the app's namespace,				   * and must bind the check's folder there, not the real one; CYBERSLATE_APP_CHECK says so) */
	static int env = -1;
	if (env < 0) env = getenv("CYBERSLATE_APP_CHECK") != NULL;
	return pa_checking || env;
}
/* System-owned folder names under CYBERSLATE_HOME / CYBERSLATE_DIR that no app may claim as its data folder. */
static int pa_reserved(const char *id) {
	static const char *const RES[] = {
		"audiobooks", "bin", "books", "cache", "chats", "config", "dict", "documents", "examples", "fonts",
		"icons", "inbox", "library", "localsend", "logs", "memos", "migrations", "notes", "pages", "papers",
		"pictures", "podcasts", "py", "pyapps", "spoken", "ssh", "storytime", "tickets", "touchlog", "vault",
		"vibe", "vibecode", "voice", "whitenoise",
	};
	for (size_t i = 0; i < sizeof(RES) / sizeof(RES[0]); i++)
		if (!strcmp(id, RES[i])) return 1;
	return 0;
}
static int pa_uid_taken(const char *id) {
	uid_t u = jail_uid(id);
	for (int i = 0; i < npa(); i++)
		if (!PA[i]->gone && strcmp(PA[i]->id, id) != 0 && jail_uid(PA[i]->id) == u) return 1;
	return 0;
}
static const char *pa_uid_conflict(const PyApp *a) {
	uid_t u = jail_uid(a->id);
	for (int i = 0; i < npa(); i++) {
		PyApp *o = PA[i];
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
/* ---- what an app's process can reach (jail.h; the Kindle: a mount namespace of its own, as rossini is root there):
 * the Python and the SDK read-only, its folder DIR read-only but for its __pycache__, its data folder; and by its
 * grant (SECRETS/grants/ID "reads=ID2 …": the user's word, root's file) other apps' data folders, read-only. Nothing
 * else of /mnt/us exists for it: not the Journal, not another app's files, not what root runs */
const char *pa_py_find(void) {	const char *py = getenv("CYBERSLATE_PYTHON");
	/* Prefer /mnt/base-us (underlying ext4 beneath /mnt/us FUSE): bypassing FUSE cuts Python startup from ~0.28 s to ~0.12 s */
	static const char *const TRY[] = {"/mnt/base-us/python3/bin/python3.14", "/mnt/us/python3/bin/python3.14",
					  "/opt/python3/bin/python3.14", "/opt/homebrew/bin/python3.14", "/usr/local/bin/python3.14"};
	for (size_t i = 0; !py && i < sizeof(TRY) / sizeof(TRY[0]); i++)
		if (!access(TRY[i], X_OK)) py = TRY[i];
	return py ? py : "python3";
}
static int mf_flag(const char *b, const jtok *t, const char *key, int def);
/* Core-only manifest check for app builders ("builder": 1 in pyapps/ID/app.json, e.g. Vibe code): grants writable
 * access to CYBERSLATE_DIR/vibe in its mount namespace. Never read from vibe/ so a vibe-coded app cannot grant itself this. */
/* core-only manifest check for Cashu vault access ("vault": 1 in pyapps/ID/app.json — never vibe/) */
static int pa_vault(const char *id) {
	char p[800];
	static char b[64 * 1024];
	static jtok t[1024];
	snprintf(p, sizeof(p), "%s/pyapps/%s/app.json", env_or("CYBERSLATE_DIR", cs_dir), id);
	int n = read_file(p, b, sizeof(b));
	return n > 0 && json_parse(b, (size_t)n, t, 1024) > 0 && t[0].type == J_OBJ && mf_flag(b, t, "vault", 0);
}
typedef struct { PyApp *a; long id; const char *ev; } PaVaultCtx;
static void pa_vault_cb(int ok, const char *raw, void *ctx) {
	PaVaultCtx *vc = ctx;
	PyApp *a = vc->a;
	long id = vc->id;
	const char *ev = vc->ev;
	free(vc);
	if (!pa_alive(a)) return;
	char *o = NULL, head[96];
	size_t ol = 0, oc = 0;
	snprintf(head, sizeof(head), "{\"ev\":\"%s\",\"id\":%ld,\"ok\":%s,\"data\":", ev, id, ok ? "true" : "false");
	json_put(&o, &ol, &oc, head, strlen(head));
	if (raw && raw[0] == '{') json_put(&o, &ol, &oc, raw, strlen(raw));
	else json_put(&o, &ol, &oc, "{}", 2);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}
static void pa_vault_cmd(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), cm = json_get(l, t, 0, "cmd"), ar = json_get(l, t, 0, "args");
	if (id < 0 || cm < 0) return;
	PaVaultCtx *vc = malloc(sizeof(PaVaultCtx));
	if (!vc) return;
	*vc = (PaVaultCtx){a, (long)json_int(l, t, id), "vault"};
	if (a->vibe || !pa_vault(a->id)) { pa_vault_cb(0, "{\"error\":\"vault access denied\"}", vc); return; }
	char cmd[64] = "";
	json_str(l, t, cm, cmd, sizeof(cmd));
	char *aj = ar >= 0 ? strndup(l + t[ar].start, (size_t)(t[ar].end - t[ar].start)) : strdup("{}");
	vault_req("app", cmd, aj ? aj : "{}", pa_vault_cb, vc);
	free(aj);
}
static void pa_secure_cmd(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), ac = json_get(l, t, 0, "action"), ar = json_get(l, t, 0, "args");
	if (id < 0 || ac < 0) return;
	PaVaultCtx *vc = malloc(sizeof(PaVaultCtx));
	if (!vc) return;
	*vc = (PaVaultCtx){a, (long)json_int(l, t, id), "secure"};
	if (a->vibe || !pa_vault(a->id) || !a->visible) { pa_vault_cb(0, "{\"error\":\"secure screen denied\"}", vc); return; }
	char act[48] = "";
	json_str(l, t, ac, act, sizeof(act));
	char *aj = ar >= 0 ? strndup(l + t[ar].start, (size_t)(t[ar].end - t[ar].start)) : strdup("{}");
	vault_ui_open(act, aj ? aj : "{}", pa_vault_cb, vc);
	free(aj);
}
static Helper crx_h = HELPER_INIT;
static PyApp *crx_owner;
static void crx_accept_cb(int ok, const char *raw, void *ctx) {
	(void)ok;
	unsigned want_gen = (unsigned)(uintptr_t)ctx;
	if (crx_h.gen != want_gen || !helper_running(&crx_h)) return;
	const char *reply = (raw && raw[0] == '{') ? raw : "{\"ok\":false,\"error\":\"vault error\"}";
	size_t n = strlen(reply);
	char *buf = malloc(n + 2);
	if (!buf) return;
	memcpy(buf, reply, n);
	buf[n] = '\n', buf[n + 1] = 0;
	helper_send(&crx_h, buf, n + 1);
	helper_flush(&crx_h, 200);
	free(buf);
}
static void crx_on_line(char *l) {
	if (!strncmp(l, "accept ", 7)) {
		if (!helper_running(&crx_h)) return;
		vault_req("receive", "accept", l + 7, crx_accept_cb, (void *)(uintptr_t)crx_h.gen);
		return;
	}
	if (!crx_owner || !pa_alive(crx_owner)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"cashu_rx\",\"line\":", 24);
	json_quote(&o, &ol, &oc, l, strlen(l));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(crx_owner, o), free(o);
}
static void crx_poll(void) {
	if (!crx_h.pid) return;
	if (helper_poll(&crx_h, crx_on_line) < 0) crx_owner = NULL;
}
static int crx_want_ap, crx_ap_sent, crx_joined;
static double crx_lease_at;
static void crx_leases_look(void) {
	const char *rdir = env_or("HOSTNET_RUN", "/var/run/hostnet");
	char p[400], pid[32];
	unsigned char b[8 + 36 * 16];
	snprintf(p, sizeof(p), "%s/udhcpd.leases", rdir);
	FILE *f = fopen(p, "rb");
	size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
	if (f) fclose(f);
	if (n >= 8 + 36 && (n - 8) % 36 == 0) {
		const unsigned char *r = b + n - 36;
		char who_ip[32], who_name[24];
		snprintf(who_ip, sizeof(who_ip), "%u.%u.%u.%u", r[4], r[5], r[6], r[7]);
		size_t k = 0;
		for (; k < 20 && r[14 + k] >= 32 && r[14 + k] < 127; k++) who_name[k] = (char)r[14 + k];
		who_name[k] = 0;
		crx_joined = 1;
		logm("cashu_rx: device joined (%s%s%s)", who_ip, who_name[0] ? ", " : "", who_name);
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"cashu_rx\",\"joined\":{\"ip\":", 32);
		json_quote(&o, &ol, &oc, who_ip, strlen(who_ip));
		json_put(&o, &ol, &oc, ",\"name\":", 8);
		json_quote(&o, &ol, &oc, who_name, strlen(who_name));
		json_put(&o, &ol, &oc, "}}", 2);
		if (o) pa_send_json(crx_owner, o), free(o);
		return;
	}
	snprintf(p, sizeof(p), "%s/udhcpd.pid", rdir);
	if (read_file(p, pid, sizeof(pid)) > 0 && atoi(pid) > 1) kill(atoi(pid), SIGUSR1);
}
static void crx_check_ap(void) {
	if (!crx_owner || !pa_alive(crx_owner)) return;
	keep_awake();
	if (!crx_want_ap) return;
	const AbNet *n = ownnet_state();
	if (!crx_ap_sent) {
		if (n && n->state == 2) {
			char j[256];
			snprintf(j, sizeof(j), "{\"ev\":\"cashu_rx\",\"ap\":{\"ssid\":\"%s\",\"psk\":\"%s\",\"ip\":\"%s\"}}", n->ssid, n->psk, n->ip);
			pa_send_json(crx_owner, j);
			crx_ap_sent = 1;
			crx_lease_at = 0;
		} else if (n && n->state < 0) {
			char *o = NULL;
			size_t ol = 0, oc = 0;
			json_put(&o, &ol, &oc, "{\"ev\":\"cashu_rx\",\"error\":", 25);
			json_quote(&o, &ol, &oc, n->why, strlen(n->why));
			json_put(&o, &ol, &oc, "}", 1);
			if (o) pa_send_json(crx_owner, o), free(o);
			crx_ap_sent = 1, crx_want_ap = 0;
		}
		return;
	}
	/* After AP startup: keep monitoring for guard/sleep teardown and poll udhcpd.leases for phone join */
	if (n && n->state < 0) {
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"cashu_rx\",\"error\":", 25);
		json_quote(&o, &ol, &oc, n->why, strlen(n->why));
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(crx_owner, o), free(o);
		crx_want_ap = 0;
		return;
	}
	if (!crx_joined && !getenv("CYBERSLATE_PREVIEW") && now_ms() - crx_lease_at >= 2000) {
		crx_lease_at = now_ms();
		crx_leases_look();
	}
}
static void pa_cashu_rx_stop(PyApp *a) {
	if (crx_owner != a && a) return;
	helper_stop(&crx_h);
	if (crx_want_ap) ownnet_onoff_for(0, "cashu");
	crx_want_ap = 0, crx_ap_sent = 0, crx_joined = 0, crx_lease_at = 0;
	crx_owner = NULL;
}
static void pa_cashu_rx_start(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || !pa_vault(a->id)) return;
	pa_cashu_rx_stop(NULL);
	char mint[256] = "", pub[128] = "", creq[1024] = "", amt_s[32] = "0", port_s[16] = "80";
	int k;
	if ((k = json_get(l, t, 0, "mint")) >= 0) json_str(l, t, k, mint, sizeof(mint));
	if ((k = json_get(l, t, 0, "pubkey")) >= 0) json_str(l, t, k, pub, sizeof(pub));
	if ((k = json_get(l, t, 0, "creq")) >= 0) json_str(l, t, k, creq, sizeof(creq));
	if ((k = json_get(l, t, 0, "amount")) >= 0) snprintf(amt_s, sizeof(amt_s), "%lld", json_int(l, t, k));
	if ((k = json_get(l, t, 0, "port")) >= 0) snprintf(port_s, sizeof(port_s), "%lld", json_int(l, t, k));
	crx_want_ap = (k = json_get(l, t, 0, "ap")) >= 0 && json_int(l, t, k);
	crx_ap_sent = 0, crx_joined = 0, crx_lease_at = 0;
	if (crx_want_ap) ownnet_onoff_for(1, "cashu");
	crx_owner = a;
	if (getenv("CYBERSLATE_PREVIEW")) {
		pa_send_json(a, "{\"ev\":\"cashu_rx\",\"line\":\"ready 80\"}");
		crx_check_ap();
		return;
	}
	char *argv[8] = {(char *)self_exe, "cashu-receive-serve", port_s, mint, amt_s, pub, creq[0] ? creq : NULL, NULL};
	const char *env[3] = {"CYBERSLATE_CASHU_RX_PIPE", "1", NULL};
	if (!helper_start(&crx_h, argv, env)) {
		crx_owner = NULL;
		if (crx_want_ap) ownnet_onoff_for(0, "cashu"), crx_want_ap = 0;
		pa_send_json(a, "{\"ev\":\"cashu_rx\",\"error\":\"Could not start receive server\"}");
		return;
	}
	crx_h.line_max = 512 * 1024;
	helper_watch(&crx_h, crx_poll);
	crx_check_ap();
}
static Helper sw_h = HELPER_INIT;
static PyApp *sw_owner;
static int sw_port;
static char sw_ip[64], sw_tok[40];
static void sw_watch_cb(int ok, const char *raw, void *ctx) {
	(void)ok;
	unsigned want_gen = (unsigned)(uintptr_t)ctx;
	if (sw_h.gen != want_gen || !helper_running(&sw_h)) return;
	const char *reply = (raw && raw[0] == '{') ? raw : "{\"ok\":false,\"error\":\"vault error\"}";
	size_t n = strlen(reply);
	char *buf = malloc(n + 2);
	if (!buf) return;
	memcpy(buf, reply, n);
	buf[n] = '\n', buf[n + 1] = 0;
	helper_send(&sw_h, buf, n + 1);
	helper_flush(&sw_h, 200);
	free(buf);
}
static void sw_on_line(char *l) {
	if (!strncmp(l, "watch ", 6)) {
		if (!helper_running(&sw_h)) return;
		vault_req("app", "seeds_watch_add", l + 6, sw_watch_cb, (void *)(uintptr_t)sw_h.gen);
		return;
	}
	if (!sw_owner || !pa_alive(sw_owner)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	if (!strncmp(l, "ready ", 6)) {
		int p = atoi(l + 6);
		if (p > 0) sw_port = p;
		char url[256];
		snprintf(url, sizeof(url), "http://%s:%d/%s/", sw_ip, sw_port, sw_tok);
		json_put(&o, &ol, &oc, "{\"ev\":\"seeds_watch\",\"url\":", 26);
		json_quote(&o, &ol, &oc, url, strlen(url));
		json_put(&o, &ol, &oc, "}", 1);
	} else if (!strncmp(l, "watched ", 8)) {
		json_put(&o, &ol, &oc, "{\"ev\":\"seeds_watch\",\"watched\":", 30);
		json_quote(&o, &ol, &oc, l + 8, strlen(l + 8));
		json_put(&o, &ol, &oc, "}", 1);
	} else if (!strncmp(l, "refused ", 8)) {
		json_put(&o, &ol, &oc, "{\"ev\":\"seeds_watch\",\"refused\":", 30);
		json_quote(&o, &ol, &oc, l + 8, strlen(l + 8));
		json_put(&o, &ol, &oc, "}", 1);
	}
	if (o) pa_send_json(sw_owner, o), free(o);
}
static void sw_poll(void) {
	if (!sw_h.pid) return;
	if (helper_poll(&sw_h, sw_on_line) < 0) sw_owner = NULL;
}
static void pa_seeds_watch_stop(PyApp *a) {
	if (sw_owner != a && a) return;
	helper_stop(&sw_h);
	sw_owner = NULL;
	sw_ip[0] = 0, sw_tok[0] = 0, sw_port = 0;
}
static void pa_seeds_watch_start(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || !pa_vault(a->id)) return;
	pa_seeds_watch_stop(NULL);
	sw_port = 8081;
	int k = json_get(l, t, 0, "port");
	if (k >= 0 && json_int(l, t, k) > 0) sw_port = (int)json_int(l, t, k);
	if (getenv("CYBERSLATE_PREVIEW")) {
		snprintf(sw_ip, sizeof(sw_ip), "192.168.1.42");
		snprintf(sw_tok, sizeof(sw_tok), "0123456789abcdef0123456789abcdef");
		sw_owner = a;
		char j[256];
		snprintf(j, sizeof(j), "{\"ev\":\"seeds_watch\",\"url\":\"http://%s:%d/%s/\"}", sw_ip, sw_port, sw_tok);
		pa_send_json(a, j);
		return;
	}
	if (!wifi_ip(sw_ip, sizeof(sw_ip))) {
		pa_send_json(a, "{\"ev\":\"seeds_watch\",\"error\":\"Connect to Wi-Fi first, or enter manually.\"}");
		return;
	}
	if (!random_token(sw_tok)) {
		pa_send_json(a, "{\"ev\":\"seeds_watch\",\"error\":\"Could not generate random session token.\"}");
		return;
	}
	char port_s[16];
	snprintf(port_s, sizeof(port_s), "%d", sw_port);
	char *argv[5] = {(char *)self_exe, "seeds-serve", port_s, sw_tok, NULL};
	const char *env[3] = {"CYBERSLATE_SEEDS_SERVE_PIPE", "1", NULL};
	sw_owner = a;
	if (!helper_start(&sw_h, argv, env)) {
		sw_owner = NULL;
		pa_send_json(a, "{\"ev\":\"seeds_watch\",\"error\":\"Could not start watch-xpub page.\"}");
		return;
	}
	helper_watch(&sw_h, sw_poll);
}
int pa_builder(const char *id) {
	char p[800];
	static char b[64 * 1024];
	static jtok t[1024];
	snprintf(p, sizeof(p), "%s/pyapps/%s/app.json", env_or("CYBERSLATE_DIR", cs_dir), id);
	int n = read_file(p, b, sizeof(b));
	return n > 0 && json_parse(b, (size_t)n, t, 1024) > 0 && t[0].type == J_OBJ && mf_flag(b, t, "builder", 0);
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
void pa_log(const PyApp *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));void pa_log(const PyApp *a, const char *fmt, ...) {	char m[900], p[700];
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
static void lines_free(char **v, int n) {
	for (int i = 0; i < n; i++) free(v[i]);
	free(v);
}
static void frame_clear(PyApp *a) {
	lines_free(a->frame, a->nframe), a->frame = NULL, a->nframe = 0;
	lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0, a->building = 0;
}

int pa_alive(PyApp *a) { return a->warm ? a->h.rfd >= 0 : helper_running(&a->h); }
static void pa_halt(PyApp *a);
void pa_send_json(PyApp *a, const char *s) {   /* (whole: helper_sendf cuts at 8 KB, and an AI's answer can be longer) */	if (!pa_alive(a)) return;
	size_t n = strlen(s);
	char *b = malloc(n + 1);
	if (!b) return;
	memcpy(b, s, n), b[n] = '\n';
	helper_send(&a->h, b, n + 1);
	free(b);
	if (a->h.nout) helper_flush(&a->h, 2000);   /* (a line longer than its pipe takes at once: the app is reading it) */
}
static void send_ev(PyApp *a, const Ev *e, const char *type);

static void settings_keep(PyApp *a, const char *l, const jtok *t);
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
/* ---- Markdown layout cache for Python apps (slate's d.rich, app.rich_cuts): caches rich.c layouts by text hash,
 * width, font size, and style so repeated draws reuse the same layout. */
#define RC_N 32
static struct { uint64_t h; double w, pt; int style; Rich *r; unsigned used; } rc[RC_N];
static unsigned rc_tick;
/* STYLE bitmask (slate's RICH_*): 1 serif, 2 justified, 4 tight lines, 8 loose; bits 4..6 carry text_bold (0–4),
 * applied only at draw time since advance widths are unchanged. */
static const double RC_SPACING[] = {1.18, 1.05, 1.4, 1.18};
static Rich *pa_rich(const char *md, double w, double pt, int style) {
	uint64_t h = 1469598103934665603ULL;
	for (const char *p = md; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ULL;
	int old = 0;
	style &= 15;
	for (int i = 0; i < RC_N; i++) {
		if (rc[i].r && rc[i].h == h && rc[i].w == w && rc[i].pt == pt && rc[i].style == style) return rc[i].used = ++rc_tick, rc[i].r;
		if (rc[i].used < rc[old].used) old = i;
	}
	rich_free(rc[old].r);
	RichOpts o = {.markdown = 1, .pt = pt, .x = 0, .w = w, .first_top = 0, .top = 0, .bottom = 1e7,   /* (one page) */
		      .serif = style & 1, .justify = (style >> 1) & 1, .spacing = RC_SPACING[(style >> 2) & 3]};
	rc[old].r = rich_layout(md, &o), rc[old].h = h, rc[old].w = w, rc[old].pt = pt, rc[old].style = style, rc[old].used = ++rc_tick;
	return rc[old].r;
}
/* app.add_audiobook: move an audio file created by an app into Audiobooks (which sits outside every app's mount
 * namespace). FILE must be a plain filename at the top of the app's data folder with a supported audio extension;
 * NAME is sanitized into the book folder name. Renamed when on the same filesystem, otherwise copied via open_beneath
 * without following symlinks, then triggers a library rescan. */
static void book_name(const char *in, char *o, size_t n) {
	size_t k = 0;
	for (const unsigned char *c = (const unsigned char *)in; *c && k + 1 < n; c++) {
		char ch = (*c < 32 || strchr("/\\:*?\"<>|", *c)) ? ' ' : (char)*c;
		if (ch != ' ' || (k && o[k - 1] != ' ')) o[k++] = ch;   /* ("Watts: On" → "Watts On", not two spaces) */
	}
	o[k] = 0;
	while (k && o[k - 1] == ' ') o[--k] = 0;
	char *s = o;
	while (*s == ' ' || *s == '.') s++;
	memmove(o, s, strlen(s) + 1);
	if (!o[0]) snprintf(o, n, "Audio");
}
static int add_audiobook(PyApp *a, const char *file, const char *name, char *dst, size_t dn) {
	char dd[700], src[1000], folder[120], dir[1200], bn[120];
	const char *ext = strrchr(file, '.');
	dst[0] = 0;
	if (!file[0] || file[0] == '.' || strchr(file, '/') || !ext || !abook_ext_ok(file)) {
		pa_log(a, "add_audiobook: %s isn't an audio file at the top of its folder", file);
		return 0;
	}
	pa_data(a->id, dd, sizeof(dd));
	snprintf(src, sizeof(src), "%s/%s", dd, file);
	struct stat st;
	if (lstat(src, &st) || !S_ISREG(st.st_mode)) { pa_log(a, "add_audiobook: %s isn't a file", file); return 0; }
	book_name(a->name[0] ? a->name : a->id, folder, sizeof(folder));
	book_name(name, bn, sizeof(bn));
	snprintf(dir, sizeof(dir), "%s/%s", abook_root(), folder);
	mkdir(abook_root(), 0755), mkdir(dir, 0755);
	for (int k = 1; k < 100; k++) {   /* (the same name again: "Name (2)") */
		if (k == 1) snprintf(dir, sizeof(dir), "%s/%s/%s", abook_root(), folder, bn);
		else snprintf(dir, sizeof(dir), "%s/%s/%s (%d)", abook_root(), folder, bn, k);
		if (!mkdir(dir, 0755)) break;
		if (k == 99) { pa_log(a, "add_audiobook: no folder for %s", bn); return 0; }
	}
	snprintf(dst, dn, "%s/%s%s", dir, bn, ext);
	int ok = !rename(src, dst);
	if (!ok && errno == EXDEV) {   /* (another filesystem: the Mac's tests) */
		int in = open_beneath(dd, file, O_RDONLY | O_NONBLOCK, 0), out = in >= 0 ? open(dst, O_WRONLY | O_CREAT | O_EXCL, 0644) : -1;
		char buf[1 << 16];
		ssize_t r = 0;
		ok = out >= 0;
		while (ok && (r = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, (size_t)r) == r;
		if (r < 0) ok = 0;
		if (out >= 0 && close(out)) ok = 0;
		if (in >= 0) close(in);
		if (ok) unlink(src);
		else unlink(dst);
	}
	if (ok && (lstat(dst, &st) || !S_ISREG(st.st_mode))) unlink(dst), ok = 0;   /* (a link swapped in: not kept) */
	if (!ok) {
		pa_log(a, "add_audiobook: %s not moved: %s", file, strerror(errno));
		rmdir(dir), dst[0] = 0;
		return 0;
	}
	pa_log(a, "add_audiobook: %s → %s (%.1f MB)", file, dst, st.st_size / 1e6);
	logm("pyapp: %s added an audiobook: %s", a->id, dst);
	audiobooks_added();
	return 1;
}
/* ---- device_books / import_book: core apps (e.g. the Academy) can list DRM-free books (.epub/.txt/.md) in
 * CyberSlate's books folder and Amazon's documents folder (/mnt/us/books, /mnt/us/documents; or CYBERSLATE_BOOKS /
 * CYBERSLATE_HOME/{books,documents} on Mac) and copy a user-chosen book into app.data/imports/ without exposing those
 * folders to the mount jail. New books saved via LocalSend go into our own books folder, never Amazon's documents/.
 * Sandboxed checks and vibe apps get nothing. */
static const char *book_ext_ok(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) return NULL;
	return (!strcasecmp(dot, ".epub") || !strcasecmp(dot, ".txt") || !strcasecmp(dot, ".md")) ? dot : NULL;
}
static int book_scan_roots(char roots[][700], int max) {
	int nr = 0;
	const char *env = getenv("CYBERSLATE_BOOKS");
	struct stat st;
	if ((env && env[0]) || (!stat("/mnt/us/documents", &st) && S_ISDIR(st.st_mode))) {
		char buf[1024];
		snprintf(buf, sizeof(buf), "%s", reader_books_dirs());
		for (char *sv, *d = strtok_r(buf, " \t", &sv); d && nr < max; d = strtok_r(NULL, " \t", &sv))
			snprintf(roots[nr++], 700, "%s", d);
	} else {
		if (nr < max) snprintf(roots[nr++], 700, "%s/books", cs_home);
		if (nr < max) snprintf(roots[nr++], 700, "%s/documents", cs_home);
	}
	return nr;
}
static void book_write_dir(char *out, size_t n) {
	const char *env = getenv("CYBERSLATE_BOOKS");
	struct stat st;
	if ((env && env[0]) || (!stat("/mnt/us/documents", &st) && S_ISDIR(st.st_mode))) reader_books_write_dir(out, n);
	else snprintf(out, n, "%s/books", cs_home);
}
typedef struct { char rel[360]; long long size; int root_i; } DevBook;
static int dev_book_cmp(const void *a, const void *b) {
	return strcasecmp(((const DevBook *)a)->rel, ((const DevBook *)b)->rel);
}
static void scan_books_dir(const char *root, int root_i, const char *sub, DevBook *out, int *n, int cap, int depth) {
	char dir[700];
	if (sub[0]) snprintf(dir, sizeof(dir), "%s/%s", root, sub);
	else snprintf(dir, sizeof(dir), "%s", root);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while (*n < cap && (de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char rel[360], full[1080];
		if (sub[0]) snprintf(rel, sizeof(rel), "%s/%s", sub, de->d_name);
		else snprintf(rel, sizeof(rel), "%s", de->d_name);
		snprintf(full, sizeof(full), "%s/%s", root, rel);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode) && depth < 1) scan_books_dir(root, root_i, rel, out, n, cap, depth + 1);
		else if (S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (50LL << 20) && book_ext_ok(de->d_name)) {
			int dup = 0;
			for (int j = 0; j < *n; j++)
				if (!strcasecmp(out[j].rel, rel)) { dup = 1; break; }
			if (dup) continue;
			snprintf(out[*n].rel, sizeof(out[*n].rel), "%s", rel);
			out[*n].size = (long long)st.st_size;
			out[*n].root_i = root_i;
			(*n)++;
		}
	}
	closedir(d);
}
static int import_device_book(PyApp *a, const char *rel, char *out_rel, size_t on) {
	out_rel[0] = 0;
	if (a->vibe || pa_sandboxed() || !rel[0] || rel[0] == '/' || strstr(rel, "..") || !book_ext_ok(rel)) return 0;
	char roots[4][700], src[1100] = "", dd[700], idir[760], base[220], tmp[1024], dst[1024];
	int nr = book_scan_roots(roots, 4);
	struct stat st;
	for (int r = 0; r < nr; r++) {
		char cand[1100];
		snprintf(cand, sizeof(cand), "%s/%s", roots[r], rel);
		if (!lstat(cand, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (50LL << 20)) {
			snprintf(src, sizeof(src), "%s", cand);
			break;
		}
	}
	if (!src[0]) return 0;
	const char *bn = strrchr(rel, '/');
	bn = bn ? bn + 1 : rel;
	size_t bl = 0;
	for (const char *p = bn; *p && bl + 1 < sizeof(base); p++)
		base[bl++] = (*p == '/' || *p == '\\' || (unsigned char)*p < 0x20) ? '_' : *p;
	base[bl] = 0;
	if (!base[0] || base[0] == '.') return 0;
	pa_data(a->id, dd, sizeof(dd));
	snprintf(idir, sizeof(idir), "%s/imports", dd);
	mkdir(idir, 0755);
	pa_own(a->id, idir);
	snprintf(dst, sizeof(dst), "%s/%s", idir, base);
	snprintf(tmp, sizeof(tmp), "%s/.%s.tmp", idir, base);
	int in = open(src, O_RDONLY | O_NOFOLLOW);
	int out = in >= 0 ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
	int ok = out >= 0;
	char buf[1 << 16];
	ssize_t r = 0;
	while (ok && (r = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, (size_t)r) == r;
	if (r < 0) ok = 0;
	if (out >= 0 && close(out)) ok = 0;
	if (in >= 0) close(in);
	if (ok && rename(tmp, dst)) ok = 0;
	if (!ok) { unlink(tmp); pa_log(a, "import_book: %s failed", rel); return 0; }
	pa_own(a->id, dst);
	snprintf(out_rel, on, "imports/%s", base);
	pa_log(a, "import_book: %s -> %s (%.1f MB)", rel, out_rel, st.st_size / 1e6);
	return 1;
}
static const char *reader_ext_ok(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) return NULL;
	return (!strcasecmp(dot, ".epub") || !strcasecmp(dot, ".azw3") || !strcasecmp(dot, ".mobi") || !strcasecmp(dot, ".kfx")) ? dot : NULL;
}
static void book_norm_key(const char *s, char *out, size_t n) {
	size_t k = 0;
	for (; s && *s && k + 1 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = (char)c;
		else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c + 32);
	}
	out[k] = 0;
}
static char ob_app_id[40];
static void pa_book_failed(const char *why) {
	PyApp *a = pa_by_id(ob_app_id);
	if (!a || a->state != PA_RUNNING || !pa_alive(a)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"book_err\",\"msg\":", 23);
	json_quote(&o, &ol, &oc, why ? why : "Couldn't open book", strlen(why ? why : "Couldn't open book"));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}
static void pa_open_book(PyApp *a, const char *l, const jtok *t) {
	char file[320] = "", title[240] = "", quote[200] = "", ch[200] = "";
	int k;
	if ((k = json_get(l, t, 0, "file")) >= 0) json_str(l, t, k, file, sizeof(file));
	if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
	if ((k = json_get(l, t, 0, "quote")) >= 0) json_str(l, t, k, quote, sizeof(quote));
	if ((k = json_get(l, t, 0, "chapter")) >= 0) json_str(l, t, k, ch, sizeof(ch));
	if (a->vibe || pa_sandboxed() || !a->visible || top_base() != a->screen) return;
	const char *bn = strrchr(file, '/');
	bn = bn ? bn + 1 : file;
	char roots[4][700], found[1200] = "";
	int nr = book_scan_roots(roots, 4);
	DevBook *bs = malloc(sizeof(DevBook) * 200);
	int nb = 0;
	if (bs) {
		for (int r = 0; r < nr; r++) scan_books_dir(roots[r], r, "", bs, &nb, 200, 0);
		char want_fn[220], want_ti[220], cand_k[220];
		book_norm_key(bn, want_fn, sizeof(want_fn));
		book_norm_key(title, want_ti, sizeof(want_ti));
		for (int i = 0; i < nb && !found[0]; i++) {
			if (!reader_ext_ok(bs[i].rel)) continue;
			const char *cb = strrchr(bs[i].rel, '/');
			cb = cb ? cb + 1 : bs[i].rel;
			if (bn[0] && !strcasecmp(cb, bn)) snprintf(found, sizeof(found), "%s/%s", roots[bs[i].root_i], bs[i].rel);
		}
		for (int i = 0; i < nb && !found[0]; i++) {
			if (!reader_ext_ok(bs[i].rel)) continue;
			book_norm_key(bs[i].rel, cand_k, sizeof(cand_k));
			if ((strlen(want_ti) >= 6 && strstr(cand_k, want_ti)) || (strlen(want_fn) >= 8 && strstr(cand_k, want_fn)))
				snprintf(found, sizeof(found), "%s/%s", roots[bs[i].root_i], bs[i].rel);
		}
		free(bs);
	}
	if (!found[0] && bn[0] && reader_ext_ok(bn) && !strstr(bn, "..")) {
		char dd[700], imp[1200];
		pa_data(a->id, dd, sizeof(dd));
		snprintf(imp, sizeof(imp), "%s/imports/%s", dd, bn);
		struct stat st;
		if (!lstat(imp, &st) && S_ISREG(st.st_mode)) snprintf(found, sizeof(found), "%s", imp);
	}
	snprintf(ob_app_id, sizeof(ob_app_id), "%s", a->id);
	if (!found[0]) {
		pa_log(a, "open_book: not found (%s / %s)", file, title);
		pa_book_failed("Copy the EPUB to your Kindle library to open it in Read Along");
		return;
	}
	pa_log(a, "open_book: %s (q=%.40s ch=%.40s)", found, quote, ch);
	reader_open_find(found, title[0] ? title : bn, quote, ch, pa_book_failed);
}
/* root grant SECRETS/grants/ID "tickets=1": read all tickets and create new ones (never edit or delete) */
static int pa_tickets_allowed(const PyApp *a) {
	char g[800], v[16] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), a->id);
	return cfg_get(g, "tickets", v, sizeof(v)) && !strcmp(v, "1");
}
/* the answers: {"r":ID,"v":[…]} */
static void answer(PyApp *a, const char *l, const jtok *t) {
	int q = json_get(l, t, 0, "q"), fn = json_get(l, t, 0, "fn"), args = json_get(l, t, 0, "a");
	if (q < 0 || fn < 0 || args < 0 || t[args].type != J_ARR) return;
	char f[24];
	json_str(l, t, fn, f, sizeof(f));
	char *o = NULL, num[64];
	size_t ol = 0, oc = 0;
	snprintf(num, sizeof(num), "{\"r\":%lld,\"v\":[", json_int(l, t, q));
	json_put(&o, &ol, &oc, num, strlen(num));
	for (int i = 0; i < t[args].size; i++) {
		int it = json_at(t, args, i);
		if (i) json_put(&o, &ol, &oc, ",", 1);
		if (it < 0 || t[it].type != J_ARR) { json_put(&o, &ol, &oc, "null", 4); continue; }
		int x0 = json_at(t, it, 0), x1 = json_at(t, it, 1), x2 = json_at(t, it, 2), x3 = json_at(t, it, 3), x4 = json_at(t, it, 4),
		    x5 = json_at(t, it, 5);
#define NUM(k) ((k) >= 0 ? strtod(l + t[k].start, NULL) : 0)
		if (!strcmp(f, "lines") && x3 >= 0) {
			char *s = json_strdup(l, t, x3);
			snprintf(num, sizeof(num), "%d", s ? text_lines((int)NUM(x0), NUM(x1), NUM(x2), s) : 0);
			free(s);
		} else if (!strcmp(f, "line_h")) snprintf(num, sizeof(num), "%.17g", line_h((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "text_w") && x2 >= 0) {
			char *s = json_strdup(l, t, x2);
			snprintf(num, sizeof(num), "%.17g", s ? text_w((int)NUM(x0), NUM(x1), s) : 0);
			free(s);
		} else if (!strcmp(f, "rich_h") && x3 >= 0) {   /* [w, pt, step, md, style]: [its height, then the tops of lines at least
								  * STEP apart: where a tall one can be cut into rows] */
			char *s = json_strdup(l, t, x3);
			double b = 0;
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x4)) : NULL;
			double *ys = r ? malloc(sizeof(double) * ((size_t)rich_pieces(r) + 1)) : NULL;   /* sized to rich_pieces + 1
												 * (at most one break per word) so long articles never truncate */
			int n = ys ? rich_breaks(r, NUM(x2), ys, rich_pieces(r) + 1) : 0;
			rich_extent(r, NULL, &b);
			free(s);
			snprintf(num, sizeof(num), "[%.2f", b), json_put(&o, &ol, &oc, num, strlen(num));
			for (int k = 0; k < n; k++) snprintf(num, sizeof(num), ",%.2f", ys[k]), json_put(&o, &ol, &oc, num, strlen(num));
			json_put(&o, &ol, &oc, "]", 1);
			free(ys);
			continue;
		} else if (!strcmp(f, "rich_text") && x3 >= 0 && t[x3].type == J_ARR) {   /* [w, pt, md, [y0, y1, …], style]: the
								  * words from each y to the next, as plain text: [s0, s1, …] */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x4)) : NULL;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k + 1 < t[x3].size; k++) {
				int a0 = json_at(t, x3, k), a1 = json_at(t, x3, k + 1);
				char *txt = r ? rich_text_between(r, NUM(a0), NUM(a1)) : NULL;
				if (k) json_put(&o, &ol, &oc, ",", 1);
				json_quote(&o, &ol, &oc, txt ? txt : "", txt ? strlen(txt) : 0);
				free(txt);
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "rich_words") && x4 >= 0) {   /* [w, pt, md, y0, y1, style]: words in [y0, y1] for
								     * read-aloud underlining: [[x, y, w, h, sep, text], …] */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x5)) : NULL;
			int cap = r ? rich_pieces(r) + 1 : 0;
			RWordBox *wb = cap ? malloc(sizeof(RWordBox) * (size_t)cap) : NULL;
			int n = wb ? rich_words_between(r, NUM(x3), NUM(x4), wb, cap) : 0;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < n; k++) {
				const char *w = rich_word_text(r, wb[k].i);
				char sep[2] = {wb[k].sep, 0};
				snprintf(num, sizeof(num), "%s[%.2f,%.2f,%.2f,%.2f,", k ? "," : "", wb[k].x, wb[k].y, wb[k].w, wb[k].h);
				json_put(&o, &ol, &oc, num, strlen(num)), json_quote(&o, &ol, &oc, sep, strlen(sep)), json_put(&o, &ol, &oc, ",", 1);
				json_quote(&o, &ol, &oc, w, strlen(w)), json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			free(wb);
			continue;
		} else if (!strcmp(f, "about") && x0 >= 0) {   /* [[name…], voice, whole]: what a model is told about things in the Reader's cache */
			pa_about_json(a, l, t, x0, x1 >= 0 && NUM(x1) != 0, x2 >= 0 && NUM(x2) != 0, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "chat_seeded") && x0 >= 0) {   /* [key]: how many chats begun with this app's KEY are kept */
			char key[160] = "", tag[220];
			json_str(l, t, x0, key, sizeof(key));
			int n = 0;
			if (!pa_sandboxed() && key[0]) {
				snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
				n = chat_list(tag, NULL, 0);
			}
			snprintf(num, sizeof(num), "%d", n);
			json_put(&o, &ol, &oc, num, strlen(num));
			continue;
		} else if (!strcmp(f, "chat_seeded_list") && x0 >= 0) {   /* [key]: [[id, when, title, 0, turns], …], newest first */
			char key[160] = "", tag[220];
			json_str(l, t, x0, key, sizeof(key));
			json_put(&o, &ol, &oc, "[", 1);
			if (!pa_sandboxed() && key[0]) {
				ChatRef refs[32];
				snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
				int n = chat_list(tag, refs, 32);
				for (int k = 0; k < n && k < 32; k++) {
					if (k) json_put(&o, &ol, &oc, ",", 1);
					json_put(&o, &ol, &oc, "[", 1);
					json_quote(&o, &ol, &oc, refs[k].id, strlen(refs[k].id));
					snprintf(num, sizeof(num), ",%ld,", refs[k].when);
					json_put(&o, &ol, &oc, num, strlen(num));
					json_quote(&o, &ol, &oc, refs[k].title, strlen(refs[k].title));
					snprintf(num, sizeof(num), ",0,%d]", refs[k].turns);
					json_put(&o, &ol, &oc, num, strlen(num));
				}
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "voice")) {   /* []: the read-aloud voice (the Agent's): [id, its name, speed step, [speeds…]] */
			const char *id = readaloud_voice(), *nm = voice_label(id);
			json_put(&o, &ol, &oc, "[", 1), json_quote(&o, &ol, &oc, id, strlen(id)), json_put(&o, &ol, &oc, ",", 1);
			json_quote(&o, &ol, &oc, nm, strlen(nm));
			snprintf(num, sizeof(num), ",%d,[", readaloud_rate()), json_put(&o, &ol, &oc, num, strlen(num));
			for (int k = 0; k < readaloud_nrates(); k++) snprintf(num, sizeof(num), "%s%g", k ? "," : "", readaloud_rate_x(k)), json_put(&o, &ol, &oc, num, strlen(num));
			json_put(&o, &ol, &oc, "]]", 2);
			continue;
		} else if (!strcmp(f, "rich_links") && x2 >= 0) {   /* [w, pt, md, style]: [[x, y, w, h, address], …], a box per line
								     * of a link's words (page 0's coordinates), in reading order */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x3)) : NULL;
			int cap = rich_pieces(r);
			RLinkRect *lr = cap ? malloc(sizeof(RLinkRect) * (size_t)cap) : NULL;
			int n = lr ? rich_link_rects(r, lr, cap) : 0;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < n; k++) {
				const char *u = rich_link_url(r, lr[k].link);
				snprintf(num, sizeof(num), "%s[%.2f,%.2f,%.2f,%.2f,", k ? "," : "", lr[k].x, lr[k].y, lr[k].w, lr[k].h);
				json_put(&o, &ol, &oc, num, strlen(num)), json_quote(&o, &ol, &oc, u, strlen(u)), json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			free(lr);
			continue;
		} else if ((!strcmp(f, "fit") && x3 >= 0) || (!strcmp(f, "date_label") && x0 >= 0)) {
			char s[2000] = "";
			if (!strcmp(f, "fit")) json_str(l, t, x3, s, sizeof(s)), fit_text(s, sizeof(s), (int)NUM(x0), NUM(x1), NUM(x2));
			else {
				char ymd[16];
				json_str(l, t, x0, ymd, sizeof(ymd));
				date_label(ymd, s, sizeof(s));
			}
			json_quote(&o, &ol, &oc, s, strlen(s));
			continue;
		} else if (!strcmp(f, "secret_env") && x1 >= 0) {   /* [file, NAME_URL]: a URL from a key file its row grants (never a key) */
			char file[64], nm[64], v[700] = "";
			json_str(l, t, x0, file, sizeof(file)), json_str(l, t, x1, nm, sizeof(nm));
			size_t nl = strlen(nm);
			if (pa_grant(a) && pa_keys_lists(a->keys, file) && (!strcmp(nm, "URL") || (nl > 4 && !strcmp(nm + nl - 4, "_URL"))))
				pa_env_value(file, nm, v, sizeof(v));
			json_quote(&o, &ol, &oc, v, strlen(v));
			continue;
		} else if (!strcmp(f, "secret_info") && x0 >= 0) {   /* [name]: {"machine","login","password": 0|1}, never the password */
			char nm[64];
			json_str(l, t, x0, nm, sizeof(nm));
			pa_secret_info(a, nm, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "ical") && x1 >= 0) {   /* [from, to, path…]: the events of those iCalendar files (in its data
								* folder, or in a folder granted via SECRETS/grants/ID reads=) that overlap
								* [from, to), repeats expanded, sorted: [[start, end, allday, the file's
								* index, title, location, notes, uid], …] (ical.c) */
			IcList evs = {0};
			char dd[700], gp[800], reads[300] = "";
			int64_t from = (int64_t)NUM(x0), to = (int64_t)NUM(x1);
			pa_data(a->id, dd, sizeof(dd));
			snprintf(gp, sizeof(gp), "%s/grants/%s", secrets_dir(), a->id);
			cfg_get(gp, "reads", reads, sizeof(reads));
			for (int k = 2; k < t[it].size; k++) {
				char ip[700];
				json_str(l, t, json_at(t, it, k), ip, sizeof(ip));
				char *b = pa_slurp_beneath(dd, ip, 16 << 20);
				if (!b && reads[0]) {
					char rc[300], rd[700], *sv = NULL;
					snprintf(rc, sizeof(rc), "%s", reads);
					for (char *r = strtok_r(rc, " ,", &sv); !b && r; r = strtok_r(NULL, " ,", &sv)) {
						if (strchr(r, '/') || r[0] == '.') continue;
						pa_data(r, rd, sizeof(rd));
						b = pa_slurp_beneath(rd, ip, 16 << 20);
					}
				}
				if (b && ical_parse(b, k - 2, from, to, &evs) < 0) pa_log(a, "ical: %s isn't an iCalendar file", ip);
				free(b);
			}
			ical_sort(&evs);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < evs.n; k++) {
				const IcEvent *e = &evs.v[k];
				char hd[96];
				int hl = snprintf(hd, sizeof(hd), "%s[%lld,%lld,%d,%d,", k ? "," : "", (long long)e->start, (long long)e->end, e->allday, e->cal);
				json_put(&o, &ol, &oc, hd, (size_t)hl);
				const char *sv[4] = {e->title, e->loc, e->desc, e->uid};
				for (int m = 0; m < 4; m++) {
					if (m) json_put(&o, &ol, &oc, ",", 1);
					json_quote(&o, &ol, &oc, sv[m] ? sv[m] : "", sv[m] ? strlen(sv[m]) : 0);
				}
				json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			ical_free(&evs);
			continue;
		} else if (!strcmp(f, "battery")) {   /* [percent, charging (1 charging, 2 full)], or null: no gauge */
			int cap = 0, chg = 0;
			if (battery_now(&cap, &chg)) snprintf(num, sizeof(num), "[%d,%d]", cap, chg);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "mic")) {   /* the headset's microphone: 0 none to be had (no recorder here, our Bluetooth stack
						    * off), 1 no headset connected for calls yet, 2 ready */
			snprintf(num, sizeof(num), "%d", !voice_mic_cmd && !getenv("CYBERSLATE_HEADSET") ? 0 : !headset_stack() ? 0 : headset_calls() ? 2 : 1);
		} else if (!strcmp(f, "headsets")) {   /* connected Bluetooth headsets: [{"slot","addr","name","connected","a2dp","hfp","vol","batt","charging","mic"}, …] */
			json_put(&o, &ol, &oc, "[", 1);
			int emitted = 0;
			BtdSlot sl[2];
			int route = 3, sco = 0;
			if (btd_active() && btd_read_slots(sl, &route, &sco) == 0) {
				for (int si = 0; si < 2; si++) {
					if (!sl[si].connected) continue;
					if (emitted++) json_put(&o, &ol, &oc, ",", 1);
					int vpct = sl[si].vol >= 0 ? (sl[si].vol * 100 + 63) / 127 : -1;
					char hd[160];
					int hl = snprintf(hd, sizeof(hd), "{\"slot\":%d,\"addr\":", si + 1);
					json_put(&o, &ol, &oc, hd, (size_t)hl);
					json_quote(&o, &ol, &oc, sl[si].addr, strlen(sl[si].addr));
					json_put(&o, &ol, &oc, ",\"name\":", 8);
					json_quote(&o, &ol, &oc, sl[si].name[0] ? sl[si].name : "Headset", strlen(sl[si].name[0] ? sl[si].name : "Headset"));
					hl = snprintf(hd, sizeof(hd), ",\"connected\":true,\"a2dp\":%s,\"hfp\":%s,\"vol\":%d,\"batt\":%d,\"charging\":%s,\"mic\":%s}",
						      sl[si].a2dp ? "true" : "false", sl[si].hfp ? "true" : "false", vpct, sl[si].batt,
						      sl[si].chg ? "true" : "false", sco == si + 1 ? "true" : "false");
					json_put(&o, &ol, &oc, hd, (size_t)hl);
				}
			} else if (bt_state() == 2 || headset_calls()) {
				const char *nm = bt_name();
				char hd[160];
				json_put(&o, &ol, &oc, "{\"slot\":1,\"addr\":\"\",\"name\":", 29);
				json_quote(&o, &ol, &oc, nm && nm[0] ? nm : "Headset", strlen(nm && nm[0] ? nm : "Headset"));
				int hl = snprintf(hd, sizeof(hd), ",\"connected\":true,\"a2dp\":%s,\"hfp\":%s,\"vol\":%d,\"batt\":%d,\"charging\":%s,\"mic\":false}",
						  bt_state() == 2 ? "true" : "false", headset_calls() ? "true" : "false",
						  headset_volume(), headset_battery(), headset_battery_charging() ? "true" : "false");
				json_put(&o, &ol, &oc, hd, (size_t)hl);
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "ascent")) snprintf(num, sizeof(num), "%.17g", ascent((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "cap_h")) snprintf(num, sizeof(num), "%.17g", cap_h((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "image_size") && x0 >= 0) {
			char ip[700];
			int w = 0, h = 0;
			struct stat st;
			json_str(l, t, x0, ip, sizeof(ip));
			int fd = pa_open_app_file(a, ip, &st);
			int ok_sz = fd >= 0 && !image_size_fd(fd, &w, &h) && w > 0 && h > 0;
			if (fd >= 0) close(fd);
			if (ok_sz) snprintf(num, sizeof(num), "[%d,%d]", w, h);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "search_key")) {   /* 1: the system has a web search key (search.env); never the key */
			char key[700];
			snprintf(num, sizeof(num), "%d", pa_env_value("search.env", "TAVILY_API_KEY", key, sizeof(key)));
			memset(key, 0, sizeof(key));
		} else if (!strcmp(f, "image_fit") && x2 >= 0) {   /* [path, w, h]: the picture as it's drawn in that box: [w, h] units */
			char ip[700];
			json_str(l, t, x0, ip, sizeof(ip));
			Gray *g = pic_get(a, ip, px(NUM(x1)), px(NUM(x2)));
			if (g && g->px) snprintf(num, sizeof(num), "[%.17g,%.17g]", g->w / U, g->h / U);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "wifi")) {   /* [state (0 off, 1 on, 2 connected, 3 no internet), online, held by ("": none)] */
			const char *held = wifi_mode_held();
			snprintf(num, sizeof(num), "[%d,%d,", wifi_state(), wifi_online());
			json_put(&o, &ol, &oc, num, strlen(num));
			json_quote(&o, &ol, &oc, held ? held : "", held ? strlen(held) : 0);
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "piggyback")) {   /* 1: a phone's page is linked (Piggyback): a transcript can go through it */
			snprintf(num, sizeof(num), "%d", piggyback_linked());
		} else if (!strcmp(f, "app_free") && x0 >= 0) {   /* [id]: 1 if a new vibe-coded app may take this id: a word no app
			has (C or Python), not a system folder name, no existing folder, and no uid collision */
			char id[64], dp[700];
			json_str(l, t, x0, id, sizeof(id));
			pa_data(id, dp, sizeof(dp));
			snprintf(num, sizeof(num), "%d", pa_id_ok(id) && !pa_reserved(id) && !pa_by_id(id) && !rapp(id) && !exists(dp) && !pa_uid_taken(id));
		} else if (!strcmp(f, "wifi_off_say") || !strcmp(f, "screensaver_mode")) {
			char s[700] = "";
			if (!strcmp(f, "wifi_off_say")) {
				if (x0 >= 0) json_str(l, t, x0, s, sizeof(s));
				snprintf(s, sizeof(s), "%s", wifi_off_say(s));
			} else snprintf(s, sizeof(s), "%s", screensaver_mode());
			json_quote(&o, &ol, &oc, s, strlen(s));
			continue;
		} else if (!strcmp(f, "add_audiobook") && x1 >= 0) {   /* [file, name]: FILE (in its data folder's top) moved into the
			* audiobooks as a book of its own: AUDIOBOOKS/<the app's name>/NAME/NAME.ext; the new path, "" if not */
			char fn[200], nm[120], dst[1400] = "";
			json_str(l, t, x0, fn, sizeof(fn)), json_str(l, t, x1, nm, sizeof(nm));
			add_audiobook(a, fn, nm, dst, sizeof(dst));
			json_quote(&o, &ol, &oc, dst, strlen(dst));
			continue;
		} else if (!strcmp(f, "device_books")) {   /* []: [[rel_path, size], …] of .epub/.txt/.md in books/documents (core only) */
			json_put(&o, &ol, &oc, "[", 1);
			if (!a->vibe && !pa_sandboxed()) {
				char roots[4][700];
				int nr = book_scan_roots(roots, 4);
				DevBook *list = calloc(200, sizeof(DevBook));
				int nb = 0;
				if (list) {
					for (int r = 0; r < nr; r++) scan_books_dir(roots[r], r, "", list, &nb, 200, 0);
					if (nb > 1) qsort(list, (size_t)nb, sizeof(DevBook), dev_book_cmp);
					for (int k = 0; k < nb; k++) {
						if (k) json_put(&o, &ol, &oc, ",", 1);
						json_put(&o, &ol, &oc, "[", 1);
						json_quote(&o, &ol, &oc, list[k].rel, strlen(list[k].rel));
						snprintf(num, sizeof(num), ",%lld]", list[k].size);
						json_put(&o, &ol, &oc, num, strlen(num));
					}
					free(list);
				}
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "import_book") && x0 >= 0) {   /* [rel_path]: copies one chosen book into app.data/imports/ */
			char rel[400], dst[300] = "";
			json_str(l, t, x0, rel, sizeof(rel));
			import_device_book(a, rel, dst, sizeof(dst));
			json_quote(&o, &ol, &oc, dst, strlen(dst));
			continue;
		} else if (!strcmp(f, "tickets_read")) {   /* [status, limit]: read-only list of system tickets (requires grant tickets=1) */
			if (!pa_tickets_allowed(a)) {
				pa_log(a, "tickets_read refused (no tickets grant)");
				json_put(&o, &ol, &oc, "{\"error\":\"not permitted\"}", 25);
				continue;
			}
			char st[16] = "all";
			if (x0 >= 0) json_str(l, t, x0, st, sizeof(st));
			int lim = x1 >= 0 ? (int)NUM(x1) : 0;
			tickets_json(&o, &ol, &oc, st, lim);
			continue;
		} else if (!strcmp(f, "ticket_create") && x0 >= 0) {   /* [text]: create a new open ticket (never edits/deletes; grant tickets=1) */
			if (!pa_tickets_allowed(a)) {
				pa_log(a, "ticket_create refused (no tickets grant)");
				json_put(&o, &ol, &oc, "{\"error\":\"not permitted\"}", 25);
				continue;
			}
			char *txt = json_strdup(l, t, x0);
			char id[32] = "";
			int n = txt ? tickets_create_text(a->id, txt, id, sizeof(id)) : -1;
			free(txt);
			if (n > 0) {
				char hd[80];
				int hl = snprintf(hd, sizeof(hd), "{\"number\":%d,\"id\":", n);
				json_put(&o, &ol, &oc, hd, (size_t)hl);
				json_quote(&o, &ol, &oc, id, strlen(id));
				json_put(&o, &ol, &oc, "}", 1);
			} else {
				json_put(&o, &ol, &oc, "{\"error\":\"could not create ticket\"}", 35);
			}
			continue;
		} else snprintf(num, sizeof(num), "null");
#undef NUM
		json_put(&o, &ol, &oc, num, strlen(num));
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
}


/* ---- pictures: ["image", path, x, y, w, h, mode, missing] decoded here (image_load: fitted into the box, dithered at
 * the draw), kept by path and size and mtime (the decode is the slow part: ~30 ms a thumbnail), at most CACHE_MB.
 * mode 0: centred in the box (design units, as Photos' cells); 1: centred on the screen (its viewer). No picture (no
 * file, or it can't be read): a pale box with MISSING in it ("": none) */
#define CACHE_N 96
#define CACHE_MB 48
#ifdef __APPLE__
#define pa_mt_sec(st) ((long long)(st).st_mtimespec.tv_sec)
#define pa_mt_nsec(st) ((long)(st).st_mtimespec.tv_nsec)
#else
#define pa_mt_sec(st) ((long long)(st).st_mtim.tv_sec)
#define pa_mt_nsec(st) ((long)(st).st_mtim.tv_nsec)
#endif
typedef struct { char path[600]; int w, h, turn; dev_t dev; ino_t ino; off_t size; long long mt_sec; long mt_nsec; Gray g; double used; } Pic;
static Pic pics[CACHE_N];
#define PRELOAD_N 64   /* (a screen of thumbnails and the next: Images' Home ~26) */
static char preload_app[PRELOAD_N][32];
static char preload_q[PRELOAD_N][600];
static int preload_wh[PRELOAD_N][2], npreload;
/* Open an app-supplied path strictly beneath one of the app's allowed read roots (its data dir, its code dir, vibe/ +
 * examples/ for core builders, and reads= grants) without following symlinks or blocking on FIFOs. */
static int pa_open_app_file(const PyApp *a, const char *path, struct stat *st) {
	if (!a || !path || !path[0]) return -1;
	char roots[JP_MAX][700];
	int nr = 0;
	pa_data(a->id, roots[nr++], sizeof(roots[0]));
	if (a->dir[0] && nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s", a->dir);
	if (!a->vibe && pa_builder(a->id)) {
		if (nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s/vibe", pa_root());
		if (nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s/examples", pa_root());
	}
	char g[800], reads[300] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), a->id);
	cfg_get(g, "reads", reads, sizeof(reads));
	char *save = NULL;
	for (char *r = strtok_r(reads, " ,", &save); r && nr < JP_MAX; r = strtok_r(NULL, " ,", &save)) {
		char rd[700], m[720];
		struct stat mst;
		if (strchr(r, '/') || r[0] == '.') continue;
		pa_data(r, rd, sizeof(rd));
		snprintf(m, sizeof(m), "%s/.pyapp", rd);
		if (!lstat(m, &mst)) snprintf(roots[nr++], sizeof(roots[0]), "%s", rd);
	}
	for (int i = 0; i < nr; i++) {
		int fd = open_beneath(roots[i], path, O_RDONLY | O_NONBLOCK, 0);
		if (fd < 0) continue;
		if (fstat(fd, st) == 0 && S_ISREG(st->st_mode)) return fd;
		close(fd);
		return -1;
	}
	return -1;
}
static Gray *pic_get(const PyApp *a, const char *path, int w, int h) { return pic_get_turned(a, path, w, h, 0); }
static Gray *pic_get_turned(const PyApp *a, const char *path, int w, int h, int turn) {   /* TURN: 0, 90, 180, 270 degrees clockwise, as it is drawn */
	turn = ((turn % 360) + 360) % 360;
	if (turn % 90) turn = 0;
	if (w < 1 || h < 1) return NULL;
	struct stat st;
	int fd = pa_open_app_file(a, path, &st);
	if (fd < 0) return NULL;
	int free_i = -1, old = 0;
	size_t bytes = 0;
	for (int i = 0; i < CACHE_N; i++) {
		Pic *p = &pics[i];
		if (!p->g.px) { if (free_i < 0) free_i = i; continue; }
		bytes += (size_t)p->g.w * (size_t)p->g.h * (p->g.rgb ? 4u : 1u);
		if (p->w == w && p->h == h && p->turn == turn && p->dev == st.st_dev && p->ino == st.st_ino && p->size == st.st_size &&
		    p->mt_sec == pa_mt_sec(st) && p->mt_nsec == pa_mt_nsec(st) && !strcmp(p->path, path)) {
			close(fd);
			p->used = now_ms();
			return &p->g;
		}
		if (pics[old].g.px && p->used < pics[old].used) old = i;
	}
	while (bytes > (size_t)CACHE_MB << 20 || free_i < 0) {   /* (room: the least recently drawn let go) */
		int o = -1;
		for (int i = 0; i < CACHE_N; i++)
			if (pics[i].g.px && (o < 0 || pics[i].used < pics[o].used)) o = i;
		if (o < 0) break;
		bytes -= (size_t)pics[o].g.w * (size_t)pics[o].g.h * (pics[o].g.rgb ? 4u : 1u);
		gray_free(&pics[o].g);
		if (free_i < 0) free_i = o;
	}
	(void)old;
	Pic *p = &pics[free_i];
	if (!pixcache_get_stat(path, &st, w, h, turn, &p->g)) {   /* (decoded by an earlier process: kept, pixcache.c) */
		double t0 = now_ms();
		p->g = turn == 90 || turn == 270 ? image_load_fd(fd, h, w) : image_load_fd(fd, w, h);   /* (on its side: fitted the other way) */
		if (!p->g.px) { close(fd); return NULL; }
		if (turn) p->g = gray_turn(p->g, turn);
		if (now_ms() - t0 > 8) pixcache_put_stat(path, &st, w, h, turn, &p->g);   /* (only what was slow to make) */
	}
	close(fd);
	snprintf(p->path, sizeof(p->path), "%s", path);
	p->w = w, p->h = h, p->turn = turn, p->dev = st.st_dev, p->ino = st.st_ino, p->size = st.st_size;
	p->mt_sec = pa_mt_sec(st), p->mt_nsec = pa_mt_nsec(st), p->used = now_ms();
	return &p->g;
}
static void preload_add(const char *app_id, const char *path, int w, int h) {
	if (w < 1 || h < 1) return;
	for (int i = 0; i < npreload; i++)
		if (!strcmp(preload_app[i], app_id) && !strcmp(preload_q[i], path) && preload_wh[i][0] == w && preload_wh[i][1] == h) return;
	if (npreload == PRELOAD_N) return;
	snprintf(preload_app[npreload], sizeof(preload_app[0]), "%s", app_id);
	snprintf(preload_q[npreload], sizeof(preload_q[0]), "%s", path);
	preload_wh[npreload][0] = w, preload_wh[npreload][1] = h, npreload++;
}
static void preload_run(void) {   /* (the tick, when no redraw waits: the pictures asked for ahead) */
	double t0 = now_ms();
	int n = 0;
	for (int i = 0; i < npreload && !redraw_pending() && now_ms() - t0 < 600; i++, n++) {
		PyApp *a = pa_by_id(preload_app[i]);
		if (a) pic_get(a, preload_q[i], preload_wh[i][0], preload_wh[i][1]);
	}
	memmove(preload_app, preload_app + n, (size_t)(npreload - n) * sizeof(preload_app[0]));
	memmove(preload_q, preload_q + n, (size_t)(npreload - n) * sizeof(preload_q[0]));
	memmove(preload_wh, preload_wh + n, (size_t)(npreload - n) * sizeof(preload_wh[0]));
	npreload -= n;
}
static void draw_image(const PyApp *a, const char *path, double x, double y, double w, double h, int mode, const char *missing, int turn) {
	Gray *g = path[0] ? pic_get_turned(a, path, px(w), px(h), turn) : NULL;
	if (g && g->px) {
		if (mode == 1) image_draw(g, (int)((X(x + w) - X(x) - g->w) / 2 + X(x)), (int)((Y(y + h) - Y(y) - g->h) / 2 + Y(y)));
		else if (mode == 2) image_draw(g, (int)lround(X(x + (w - g->w / U) / 2)), (int)lround(Y(y)));   /* (top, centred across) */
		else {
			double iw = g->w / U, ih = g->h / U;
			image_draw(g, (int)(X(x + (w - iw) / 2) + 0.5), (int)(Y(y + (h - ih) / 2) + 0.5));
		}
	} else if (missing) {
		round_rect(x, y, w, h, 4, PALE);
		if (missing[0]) text_box(SANS, 8, x + 4, y, w - 8, h, CENTRE, GRAY, missing);
	}
}

void pa_stop(PyApp *a, const char *why);static void caps_save(PyApp *a, int face, int sync, int bg);
/* a picture of the app's as the sleep screen's (Screensaver's Photo mode: config/sleep-photo.jpg, which no app can
 * write): read beneath its data folder, a regular file of 32 MB at most, copied whole (a temp file renamed) */
static int sleep_picture(PyApp *a, const char *src) {
	char d[700], dst[700], tmp[720];
	static char b[65536];
	struct stat st;
	pa_data(a->id, d, sizeof(d));
	int in = open_beneath(d, src, O_RDONLY | O_NONBLOCK, 0);
	if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode) || st.st_size > (32 << 20)) {
		if (in >= 0) close(in);
		pa_log(a, "the sleep screen's picture not taken: %s isn't a file in its data folder", src);
		return 0;
	}
	screensaver_photo_path(dst, sizeof(dst));
	snprintf(tmp, sizeof(tmp), "%s.new", dst);
	int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644), ok = out >= 0;
	ssize_t r;
	while (ok && (r = read(in, b, sizeof(b))) > 0) ok = write(out, b, (size_t)r) == r;
	close(in);
	if (out >= 0 && close(out)) ok = 0;
	if (ok && rename(tmp, dst)) ok = 0;
	if (!ok) unlink(tmp), pa_log(a, "the sleep screen's picture couldn't be written (%s)", dst);
	return ok;
}

static void frame_editor(PyApp *a);
static void layer_update(PyApp *a, long cs, int nowait);
static PyApp *sc_app;   /* (the app whose scroll view is the one: pa_sc's) */
static void sc_take(PyApp *a, const char *l);
static int kb_quiet;   /* (our own ed_set_kb, frame_editor's and the app's {"c":"kb"}: no kb event back to the app) */
static void pa_localsend(PyApp *a, const char *l, const jtok *t);
static void on_line(char *l) {
	PyApp *a = cur;
	if (!a) { logm("pyapp: a line with no app to read it (dropped): %.80s", l); return; }
	if (l[0] == '[') {   /* an op of the frame being sent */
		if (!a->building || a->nbuild >= 32768) return;
		if (a->nbuild == a->capbuild) {
			int c = a->capbuild ? a->capbuild * 2 : 64;
			char **n = realloc(a->build, (size_t)c * sizeof(char *));
			if (!n) return;
			a->build = n, a->capbuild = c;
		}
		if ((a->build[a->nbuild] = strdup(l))) a->nbuild++;
		return;
	}
	static jtok t[512];
	int nt = json_parse(l, strlen(l), t, 512);
	if (nt < 1 || t[0].type != J_OBJ) { pa_log(a, "a line it sent isn't JSON: %.120s", l); return; }
	if (json_get(l, t, 0, "q") >= 0) { answer(a, l, t); return; }
	int f = json_get(l, t, 0, "f"), c = json_get(l, t, 0, "c");
	if (f >= 0) {
		if (json_eq(l, t, f, "begin")) {
			lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0;
			a->building = 1;
		} else if (json_eq(l, t, f, "end") && a->building == 1) {
			lines_free(a->frame, a->nframe);
			a->frame = a->build, a->nframe = a->nbuild;
			a->build = NULL, a->nbuild = a->capbuild = a->building = 0;
			int d = json_get(l, t, 0, "depth"), rd = json_get(l, t, 0, "redraw"), sn = json_get(l, t, 0, "screen");
			a->depth = d >= 0 ? (int)json_int(l, t, d) : 1;
			if (sn >= 0 && t[sn].type == J_STR) json_str(l, t, sn, a->screen_name, sizeof(a->screen_name));
			else a->screen_name[0] = 0;
			a->back_at = 0;
			if (!a->frames++) {
				a->first_at = now_ms();
				pa_log(a, "first frame %.0f ms after the start", a->first_at - a->started);
			}
			a->sc_on = 0;
			for (int i = 0; i < a->nframe; i++)
				if (!strncmp(a->frame[i], "[\"scroll\",", 10)) { sc_take(a, a->frame[i]); break; }
			if (!a->sc_on && sc_app == a) sc_app = NULL;
			int mv = json_get(l, t, 0, "moves"), sy = json_get(l, t, 0, "sync"), fg = json_get(l, t, 0, "fingers");
			a->moves = mv >= 0 && json_int(l, t, mv);
			a->fingers = a->screen->fingers = fg >= 0 && json_int(l, t, fg);
			if (a->visible && top() == a->screen) set_fingers(a->fingers);
			a->sync_slot = sy >= 0 && json_int(l, t, sy);
			if (a->visible && top_base() == a->screen) frame_editor(a);
			a->screen->moves = a->moves || a->ed_on;
			if (a->visible && top() == a->screen) set_moves(a->screen->moves);
			int how = rd >= 0 ? (int)json_int(l, t, rd) : RD_FAST;
			if (a->visible && top_base() == a->screen) {
				if (how < 0) ui_draw_now();   /* (quiet: into the framebuffer only; the app's update refreshes it) */
				else redraw(how == RD_FULL || how == RD_FLASH ? how : RD_FAST);
			}
		}
		return;
	}
	int ly = json_get(l, t, 0, "l");
	if (ly >= 0) {   /* the frame's layer anew ({"l":"begin"}, its ops, {"l":"end","cs":…}): drawn over the saved scene */
		if (json_eq(l, t, ly, "begin")) {
			lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0;
			a->building = 2;
		} else if (json_eq(l, t, ly, "end") && a->building == 2) {
			int cs = json_get(l, t, 0, "cs"), nw = json_get(l, t, 0, "nowait");
			layer_update(a, cs >= 0 ? (long)json_int(l, t, cs) : 0, nw >= 0 && json_int(l, t, nw));
		}
		return;
	}
	if (c < 0) return;
	if (pa_checking && json_eq(l, t, c, "close")) { pa_check_closed = 1; return; }   /* (a check's tap closed it: said, not done) */
	if (pa_checking && !json_eq(l, t, c, "exit") && !json_eq(l, t, c, "caps") && !json_eq(l, t, c, "settings") && !json_eq(l, t, c, "log") &&
	    !json_eq(l, t, c, "crash") && !json_eq(l, t, c, "localsend"))   /* (localsend: its stock answer, pa_localsend) */
		return;   /* (a check: it draws and says what it offers; nothing else of it is done) */
	if (json_eq(l, t, c, "close")) {
		if (a->visible && a->over && top() == a->screen) a->over = 0, pop();   /* (a quick note: back to what was there) */
		else if (a->visible && stack_has(a->screen)) cyberslate_close_app();
	} else if (json_eq(l, t, c, "exit")) {
		int ok = json_get(l, t, 0, "ok");
		a->exiting = 1, a->sync_ok = ok < 0 || json_int(l, t, ok);
	} else if (json_eq(l, t, c, "caps")) {   /* {"c":"caps","sleep":0|1,"sync":0|1,"bg":0|1}: what it offers (a sleep face
						      * and its sync, for Screensaver; a background sync of its own) */
		int f = json_get(l, t, 0, "sleep"), y = json_get(l, t, 0, "sync"), g = json_get(l, t, 0, "bg");
		caps_save(a, f >= 0 && json_int(l, t, f), y >= 0 && json_int(l, t, y), g >= 0 && json_int(l, t, g));
	}
	else if (json_eq(l, t, c, "app_check")) pa_start_check(a, l, t);
	else if (json_eq(l, t, c, "open_providers")) {   /* core apps: open Settings > Providers to enter/LocalSend API keys */
		if (!a->vibe && a->visible && top_base() == a->screen) push(&providers_screen);
	} else if (json_eq(l, t, c, "open_app")) {   /* {"c":"open_app","app":ID}: a builder (the Vibe code app), in front, opens an
						   * app it wrote: the folders looked at again first (it may be minutes old) */
		int ap = json_get(l, t, 0, "app");
		char id[40] = "";
		if (ap >= 0) json_str(l, t, ap, id, sizeof(id));
		if (a->vibe || !pa_builder(a->id) || !pa_id_ok(id) || !a->visible || top_base() != a->screen) return;
		pyapp_rescan();
		if (pa_by_id(id)) cyberslate_open(id);
	}
	else if (json_eq(l, t, c, "settings")) settings_keep(a, l, t);
	else if (json_eq(l, t, c, "llm_turn")) pa_turn_start(a, l, t);
	else if (json_eq(l, t, c, "llm_turn_stop")) {
		int id = json_get(l, t, 0, "id");
		if (id >= 0) pa_turn_stop(a, (long)json_int(l, t, id));
	} else if (json_eq(l, t, c, "models")) pa_models_say(a, l, t);
	else if (json_eq(l, t, c, "https")) pa_start_https(a, l, t);
	else if (json_eq(l, t, c, "image_shrink")) pa_start_shrink(a, l, t);
	else if (json_eq(l, t, c, "cancel")) {
		int id = json_get(l, t, 0, "id");
		if (id >= 0) pa_cancel_llm(a, (long)json_int(l, t, id));
	} else if (json_eq(l, t, c, "update")) {   /* {"c":"update","rect":[x,y,w,h],"wf":"GC16","flash":0}: refresh that */
		int r = json_get(l, t, 0, "rect"), w = json_get(l, t, 0, "wf"), fl = json_get(l, t, 0, "flash");
		char wf[8] = "GL16";
		if (w >= 0) json_str(l, t, w, wf, sizeof(wf));
		if (r < 0 || t[r].type != J_ARR || t[r].size != 4 || !a->visible || top() != a->screen) return;
		double v[4] = {0};
		for (int i = 0; i < 4; i++) {
			int e = json_at(t, r, i);
			if (e >= 0) v[i] = strtod(l + t[e].start, NULL);
		}
		int mode = !strcmp(wf, "A2") ? WF_A2 : !strcmp(wf, "DU") ? WF_DU : !strcmp(wf, "GC16") ? WF_GC16 : WF_GL16;
		wait_ink();
		update(rect_clamp(drect(v[0], v[1], v[2], v[3])), mode, fl >= 0 && json_int(l, t, fl));
	} else if (json_eq(l, t, c, "ink")) {   /* {"c":"ink","pts":[x0,y0,…],"t":5,"g":0,"clip":[x,y,w,h]}: fast A2 live ink */
		int pk = json_get(l, t, 0, "pts"), tk = json_get(l, t, 0, "t"), gk = json_get(l, t, 0, "g"), ck = json_get(l, t, 0, "clip");
		if (pk < 0 || t[pk].type != J_ARR || t[pk].size < 2 || !a->visible || top() != a->screen) return;
		double th = tk >= 0 ? strtod(l + t[tk].start, NULL) : 5.0;
		if (th < 1.0) th = 1.0;
		if (th > 64.0) th = 64.0;
		int col = gk >= 0 ? (int)json_int(l, t, gk) : BLACK;
		if (col < 0) col = 0;
		if (col > 255) col = 255;
		Rect cl = {0, 0, W, H};
		int has_clip = ck >= 0 && t[ck].type == J_ARR && t[ck].size == 4;
		if (has_clip) {
			double cv[4] = {0};
			for (int i = 0; i < 4; i++) {
				int e = json_at(t, ck, i);
				if (e >= 0) cv[i] = strtod(l + t[e].start, NULL);
			}
			cl = rect_clamp(drect(cv[0], cv[1], cv[2], cv[3]));
			set_clip(cl);
		}
		int np = t[pk].size / 2;
		double x0 = 0, y0 = 0, xmin = 1e9, ymin = 1e9, xmax = -1e9, ymax = -1e9;
		for (int i = 0; i < np; i++) {
			int ex = json_at(t, pk, 2 * i), ey = json_at(t, pk, 2 * i + 1);
			if (ex < 0 || ey < 0) break;
			double x = strtod(l + t[ex].start, NULL);
			double y = strtod(l + t[ey].start, NULL);
			if (x < xmin) xmin = x;
			if (x > xmax) xmax = x;
			if (y < ymin) ymin = y;
			if (y > ymax) ymax = y;
			if (i == 0 && np == 1) disc(x, y, th / 2.0, col);
			else if (i > 0) line(x0, y0, x, y, th, col);
			x0 = x, y0 = y;
		}
		if (has_clip) clear_clip();
		ui_track_ink();
		Rect r = drect(xmin, ymin, xmax - xmin, ymax - ymin);
		int p = px(th / 2.0) + 3;
		r.x -= p, r.y -= p, r.w += 2 * p + 1, r.h += 2 * p + 1;
		int rx0 = r.x > cl.x ? r.x : cl.x, ry0 = r.y > cl.y ? r.y : cl.y;
		int rx1 = (r.x + r.w) < (cl.x + cl.w) ? (r.x + r.w) : (cl.x + cl.w);
		int ry1 = (r.y + r.h) < (cl.y + cl.h) ? (r.y + r.h) : (cl.y + cl.h);
		if (rx1 > rx0 && ry1 > ry0) update_free((Rect){rx0, ry0, rx1 - rx0, ry1 - ry0}, WF_A2);
	} else if (json_eq(l, t, c, "kb")) {
		int on = json_get(l, t, 0, "on");
		if (a->ed_on && on >= 0) kb_quiet = 1, ed_set_kb((int)json_int(l, t, on)), kb_quiet = 0;
	}
	else if (json_eq(l, t, c, "status_open")) status_open();
	else if (json_eq(l, t, c, "record")) pa_snd_record(a, l, t);
	else if (json_eq(l, t, c, "record_stop")) {
		int ds = json_get(l, t, 0, "discard"), sn = json_get(l, t, 0, "sent");
		if (ds >= 0 && json_int(l, t, ds)) pa_snd_record_abort(a);
		else pa_snd_record_stop(a, sn >= 0 && json_int(l, t, sn));
	}
	else if (json_eq(l, t, c, "record_pause")) pa_snd_record_pause(a);
	else if (json_eq(l, t, c, "record_resume")) pa_snd_record_resume(a);
	else if (json_eq(l, t, c, "record_onrecord")) pa_snd_record_onrecord(a);
	else if (json_eq(l, t, c, "record_play")) pa_snd_record_play(a, l, t);
	else if (json_eq(l, t, c, "record_play_stop")) pa_snd_record_play_stop(a);
	else if (json_eq(l, t, c, "capturing")) { int k = json_get(l, t, 0, "on"); a->capturing = k >= 0 && json_int(l, t, k) != 0; }
	else if (json_eq(l, t, c, "play")) pa_snd_play(a, l, t);
	else if (json_eq(l, t, c, "play_stop")) pa_snd_play_stop(a);
	else if (json_eq(l, t, c, "play_ctl")) pa_snd_play_ctl(a, l, t);
	else if (json_eq(l, t, c, "tone")) pa_snd_tone_cmd(a, l, t);
	else if (json_eq(l, t, c, "speak")) pa_snd_speak(a, l, t);
	else if (json_eq(l, t, c, "speak_stop")) pa_snd_speak_stop(a);
	else if (json_eq(l, t, c, "speak_buttons")) { int k = json_get(l, t, 0, "on"); if (pa_spk_owner == a) pa_spk_btn = k >= 0 && json_int(l, t, k); }
	else if (json_eq(l, t, c, "backdrop")) { free(a->backdrop), a->backdrop = blur_take(); }   /* (the screen as it shows now) */
	else if (json_eq(l, t, c, "hand")) pa_hand(a, l, t);
	else if (json_eq(l, t, c, "chat_about")) pa_chat_about(a, l, t);
	else if (json_eq(l, t, c, "about_tool")) pa_about_tool(a, l, t);
	else if (json_eq(l, t, c, "about_open")) pa_about_open(a, l, t);
	else if (json_eq(l, t, c, "about_pick")) {   /* the picker of books, papers, articles, recordings (chatpick.c) over the app */
		if (a->visible && !pa_sandboxed() && pa_books_ok(a)) push(&chat_picker_screen);
		else pa_log(a, "about_pick: refused");
	}
	else if (json_eq(l, t, c, "open_book")) pa_open_book(a, l, t);
	else if (json_eq(l, t, c, "chat_seed")) pa_chat_seed(a, l, t);
	else if (json_eq(l, t, c, "chat_resume")) pa_chat_resume(a, l, t);
	else if (json_eq(l, t, c, "voice_rate")) {   /* {"i": STEP}: the read-aloud speed (the Agent's: readaloud_rate_set) */
		int k = json_get(l, t, 0, "i");
		if (k >= 0) readaloud_rate_set((int)json_int(l, t, k)), pa_log(a, "voice: speed %g×", readaloud_rate_x(readaloud_rate()));
	} else if (json_eq(l, t, c, "voice_pick")) {   /* Read Along's voice picker over the app; {"ev":"sound","kind":"voice"} once chosen */
		if (a->visible && !pa_sandboxed()) pa_voice_pick(a);
	}
	else if (json_eq(l, t, c, "call")) pa_py_call(a, l, t);
	else if (json_eq(l, t, c, "call_say")) pa_py_call_ctl(a, l, t, "call_say");
	else if (json_eq(l, t, c, "call_speed")) pa_py_call_ctl(a, l, t, "call_speed");
	else if (json_eq(l, t, c, "call_voice")) pa_py_call_ctl(a, l, t, "call_voice");
	else if (json_eq(l, t, c, "call_result")) pa_py_call_ctl(a, l, t, "call_result");
	else if (json_eq(l, t, c, "call_end")) pa_py_call_ctl(a, l, t, "call_end");
	else if (json_eq(l, t, c, "call_mute")) pa_py_call_ctl(a, l, t, "call_mute");
	else if (json_eq(l, t, c, "call_talk")) pa_py_call_ctl(a, l, t, "call_talk");
	else if (json_eq(l, t, c, "call_cut")) pa_py_call_ctl(a, l, t, "call_cut");
	else if (json_eq(l, t, c, "call_pause")) pa_py_call_ctl(a, l, t, "call_pause");
	else if (json_eq(l, t, c, "call_send")) pa_py_call_ctl(a, l, t, "call_send");
	else if (json_eq(l, t, c, "call_retry")) pa_py_call_ctl(a, l, t, "call_retry");
	else if (json_eq(l, t, c, "call_play_wav")) pa_py_call_ctl(a, l, t, "call_play_wav");
	else if (json_eq(l, t, c, "call_play_wav_stop")) pa_py_call_ctl(a, l, t, "call_play_wav_stop");
	else if (json_eq(l, t, c, "call_context")) pa_py_call_ctl(a, l, t, "call_context");
	else if (json_eq(l, t, c, "call_reset")) pa_py_call_ctl(a, l, t, "call_reset");
	else if (json_eq(l, t, c, "call_continuous")) pa_py_call_ctl(a, l, t, "call_continuous");
	else if (json_eq(l, t, c, "call_ptt")) pa_py_call_ctl(a, l, t, "call_ptt");
	else if (json_eq(l, t, c, "transcribe")) pa_snd_transcribe(a, l, t);
	else if (json_eq(l, t, c, "secret_set")) pa_secret_set(a, l, t);
	else if (json_eq(l, t, c, "ws_open")) pa_ws_open(a, l, t);
	else if (json_eq(l, t, c, "ws_send") || json_eq(l, t, c, "ws_close")) pa_ws_cmd(a, l, t, json_eq(l, t, c, "ws_close"));
	else if (json_eq(l, t, c, "vault")) pa_vault_cmd(a, l, t);
	else if (json_eq(l, t, c, "secure")) pa_secure_cmd(a, l, t);
	else if (json_eq(l, t, c, "cashu_rx_start")) pa_cashu_rx_start(a, l, t);
	else if (json_eq(l, t, c, "cashu_rx_stop")) pa_cashu_rx_stop(a);
	else if (json_eq(l, t, c, "seeds_watch_start")) pa_seeds_watch_start(a, l, t);
	else if (json_eq(l, t, c, "seeds_watch_stop")) pa_seeds_watch_stop(a);
	else if (json_eq(l, t, c, "keep_awake")) {
		if (a->visible) keep_awake();
	}
	else if (json_eq(l, t, c, "sync_state")) {   /* {"c":"sync_state","busy":0|1,"result":1|0|-1|2}: its own sync, as it goes */
		int b = json_get(l, t, 0, "busy"), r = json_get(l, t, 0, "result");
		if (b >= 0) a->sync_busy = (int)json_int(l, t, b);
		if (r >= 0) a->sync_res = (int)json_int(l, t, r) + 2;
	}
	else if (json_eq(l, t, c, "toast")) {
		int m = json_get(l, t, 0, "m"), su = json_get(l, t, 0, "s");
		char s[200] = "", sub[200] = "";
		if (m >= 0) json_str(l, t, m, s, sizeof(s));
		if (su >= 0) json_str(l, t, su, sub, sizeof(sub));
		if (s[0] && (a->visible || now_ms() - a->hidden_at < 2000)) toast_note(s, sub);   /* (said as it closes, too) */
	}
	else if (json_eq(l, t, c, "datepick")) {   /* {"c":"datepick","ymd":"…","none":0|1}: the month over the screen (none: with
						   * No date); the date at the resume ("": none) */
		int y = json_get(l, t, 0, "ymd"), no = json_get(l, t, 0, "none"), yr = json_get(l, t, 0, "years");
		a->pick[0] = 0;
		if (y >= 0) json_str(l, t, y, a->pick, sizeof(a->pick));
		if (a->visible && top() == a->screen) {
			a->picking = 1;
			if (yr >= 0 && json_int(l, t, yr)) date_pick_years(a->pick, no >= 0 && json_int(l, t, no));   /* ("years": 1: « » too) */
			else date_pick(a->pick, no >= 0 && json_int(l, t, no));
		}
	} else if (json_eq(l, t, c, "timepick")) {   /* {"c":"timepick","min":N,"title":"Starts","id":"start"}: a time over the
						   * screen; {"ev":"time","id","min"} at the resume if Done was tapped */
		int m = json_get(l, t, 0, "min"), ti = json_get(l, t, 0, "title"), ii = json_get(l, t, 0, "id");
		static char title[32];
		title[0] = a->tpick_id[0] = 0;
		if (ti >= 0) json_str(l, t, ti, title, sizeof(title));
		if (ii >= 0) json_str(l, t, ii, a->tpick_id, sizeof(a->tpick_id));
		if (a->visible && top() == a->screen) a->tpicking = 1, a->tpick = -1, time_pick(&a->tpick, m >= 0 ? (int)json_int(l, t, m) : 0, title);
	} else if (json_eq(l, t, c, "localsend")) pa_localsend(a, l, t);
	else if (json_eq(l, t, c, "secret_url_set")) pa_secret_url_set(a, l, t);
	else if (json_eq(l, t, c, "wifi")) {   /* {"c":"wifi","do":"auto_on"|"note_online"|"check_soon"} */
		int d = json_get(l, t, 0, "do");
		if (d >= 0 && json_eq(l, t, d, "auto_on")) wifi_auto_on();
		else if (d >= 0 && json_eq(l, t, d, "note_online")) wifi_note_online();
		else if (d >= 0 && json_eq(l, t, d, "check_soon")) wifi_check_soon();
	} else if (json_eq(l, t, c, "screensaver")) {   /* {"c":"screensaver","mode":"photo","picture":PATH}: the sleep screen's
							 * mode; PICTURE (a file in its data folder) copied as the Photo mode's first */
		int m = json_get(l, t, 0, "mode"), pi = json_get(l, t, 0, "picture");
		char md[24] = "", pp[700] = "";
		if (m >= 0) json_str(l, t, m, md, sizeof(md));
		if (pi >= 0) json_str(l, t, pi, pp, sizeof(pp));
		if (pp[0] && !sleep_picture(a, pp)) return;
		if (md[0]) screensaver_set(md), pa_log(a, "the sleep screen: %s", md);
	} else if (json_eq(l, t, c, "preload")) {   /* {"c":"preload","items":[[path,x,y,w,h,mode],…]}: decoded at the next tick */
		int it = json_get(l, t, 0, "items");
		for (int i = 0; it >= 0 && t[it].type == J_ARR && i < t[it].size; i++) {
			int e = json_at(t, it, i);
			if (e < 0 || t[e].type != J_ARR || t[e].size < 5) continue;
			char ip[700];
			json_str(l, t, json_at(t, e, 0), ip, sizeof(ip));
			double v[4] = {0};
			int ok_v = 1;
			for (int k = 0; k < 4; k++) {
				int ek = json_at(t, e, k + 1);
				if (ek < 0) { ok_v = 0; break; }
				v[k] = strtod(l + t[ek].start, NULL);
			}
			if (ok_v) preload_add(a->id, ip, px(v[2]), px(v[3]));
		}
	} else if (json_eq(l, t, c, "log")) {
		int m = json_get(l, t, 0, "m");
		char s[600] = "";
		if (m >= 0) json_str(l, t, m, s, sizeof(s));
		pa_log(a, "%s", s);
	} else if (json_eq(l, t, c, "crash")) {
		int e = json_get(l, t, 0, "error"), w = json_get(l, t, 0, "where"), tb = json_get(l, t, 0, "tb"), ev = json_get(l, t, 0, "ev");
		a->err[0] = a->where[0] = 0;
		if (e >= 0) json_str(l, t, e, a->err, sizeof(a->err));
		if (w >= 0) json_str(l, t, w, a->where, sizeof(a->where));
		crash_tb[0] = crash_ev[0] = 0;
		snprintf(crash_app, sizeof(crash_app), "%s", a->id);
		if (tb >= 0) json_str(l, t, tb, crash_tb, sizeof(crash_tb));
		if (ev >= 0) json_str(l, t, ev, crash_ev, sizeof(crash_ev));
		a->crashed = 1;
		pa_log(a, "crashed: %s (%s)", a->err, a->where);
	}
}

/* ---- warm Python zygote: `rossini pyapp-zygote` (with memory cap, logging to logs/pyapp-zygote.txt) runs py/zygote.py,
 * pre-imports the SDK and standard library, and waits on a Unix datagram socket. Launching an app sends its id, dir,
 * and fds (stdin/stdout pipes, log, and mount-namespace fd on device) over SCM_RIGHTS; the forked child starts in
 * ~10 ms instead of a cold Python startup. Restarts automatically if it exits or if py/ changes; skipped in `rossini shot`
 * (CYBERSLATE_SHOT), and any failure falls back to a cold `pyapp-exec` start. */
static int zfd = -1, zready;
static pid_t zpid;
static unsigned long long zver;
static double zstarted, zfailed_at = -1e12;
static unsigned long long py_fingerprint(void) {
	char d[700];
	snprintf(d, sizeof(d), "%s/py", cs_dir);
	unsigned long long h = 1469598103934665603ULL;
	fp_walk(d, "", &h, 0);
	return h;
}
static void zygote_stop(const char *why) {
	if (zfd >= 0) close(zfd);
	zfd = -1, zready = 0;
	if (zpid > 0) stop_child(zpid, 500), logm("pyapp: the warm Python stopped: %s", why);
	zpid = 0;
}
static void zygote_start(void) {
	if (getenv("CYBERSLATE_SHOT") || now_ms() - zfailed_at < 60000) return;
	if (geteuid() == 0 && !jail_has_setns()) return;   /* (kernel lacks setns/CONFIG_NAMESPACES: cold pyapp-exec uses unshare) */
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv)) return;
	pid_t p = fork();
	if (p == 0) {
		int nul = open("/dev/null", O_RDWR);
		dup2(sv[1], 0);
		if (nul >= 0) dup2(nul, 1);
		if (sv[0] > 2) close(sv[0]);
		if (sv[1] > 2) close(sv[1]);
		execl(self_exe, self_exe, "pyapp-zygote", (char *)NULL);
		_exit(127);
	}
	close(sv[1]);
	if (p < 0) { close(sv[0]); return; }
	zfd = sv[0], zpid = p, zready = 0, zver = py_fingerprint(), zstarted = now_ms();
	fcntl(zfd, F_SETFD, FD_CLOEXEC), fcntl(zfd, F_SETFL, O_NONBLOCK);
}
static void zygote_tick(void) {   /* (pyapp_tick: each second) started, its "ready" heard, its end noticed */
	if (zpid > 0) {
		int st;
		if (waitpid(zpid, &st, WNOHANG) != 0) {
			zpid = 0, zfailed_at = now_ms();
			zygote_stop("it ended");
		}
	}
	if (zfd < 0) { zygote_start(); return; }
	if (!zready) {
		char b[64];
		ssize_t n = recv(zfd, b, sizeof(b) - 1, 0);
		if (n > 0 && !strncmp(b, "ready", 5)) zready = 1, logm("pyapp: the warm Python ready (%.0f ms)", now_ms() - zstarted);
		else if (now_ms() - zstarted > 20000) zfailed_at = now_ms(), zygote_stop("not ready in 20 s");
	}
}
static double zjail_ms = -1;   /* (the last warm start's namespace: how long it took to make; -1: none, not root) */
static int zygote_fork(PyApp *a) {   /* 1: A's process forked by the warm Python, its pipes in A->h */
	if (zfd < 0 || !zready) return 0;
	if (py_fingerprint() != zver) { zygote_stop("the SDK changed"); return 0; }
	int in[2], out[2];
	if (pipe(in)) return 0;
	if (pipe(out)) { close(in[0]), close(in[1]); return 0; }
	char lp[700], lq[720];
	struct stat st;
	snprintf(lp, sizeof(lp), "%s/logs/pyapp-%s.txt", cs_home, a->id);
	if (!stat(lp, &st) && st.st_size > 512 * 1024) snprintf(lq, sizeof(lq), "%s.1", lp), rename(lp, lq);
	int lf = open(lp, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (lf >= 0) {
		time_t t = time(NULL);
		char ts[32], hd[900];
		strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&t));
		int k = snprintf(hd, sizeof(hd), "=== %s %s: the warm Python %s\n", ts, a->id, a->dir);
		if (write(lf, hd, (size_t)k) < 0) {}
	}
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"id\":", 6), json_quote(&o, &ol, &oc, a->id, strlen(a->id));
	json_put(&o, &ol, &oc, ",\"dir\":", 7), json_quote(&o, &ol, &oc, a->dir, strlen(a->dir));
	/* (root, the Kindle: the app's namespace made here; the fork joins it and becomes the app's uid, or doesn't run) */
	int ns = -1, nfd = 3;
	if (geteuid() == 0) {
		/* (kept for the app's next start while its paths are the same folders: making one forks rossini, ~60 ms on the
		 * Kindle, six times the rest of a warm start. The key: each path, its inode, how it is given) */
		JailPath jp[JP_MAX];
		char u[64], key[1600] = "";
		double t0 = now_ms();
		int n = pa_jail_paths(a->id, a->dir, jp);
		for (int i = 0; i < n; i++) {
			struct stat st = {0};
			stat(jp[i].path, &st);
			size_t kl = strlen(key);
			snprintf(key + kl, sizeof(key) - kl, "%s|%llu|%llu|%d;", jp[i].path, (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, jp[i].rw);
		}
		if (a->ns_fd > 0 && (!a->ns_key || strcmp(a->ns_key, key))) close(a->ns_fd), a->ns_fd = 0;
		if (a->ns_fd <= 0) {
			int f = jail_fd(jp, n);
			if (f >= 0) { a->ns_fd = f; free(a->ns_key); a->ns_key = strdup(key); }
		}
		ns = a->ns_fd > 0 ? dup(a->ns_fd) : -1;
		if (ns >= 0) fcntl(ns, F_SETFD, FD_CLOEXEC);
		if (ns < 0) {
			logm("pyapp %s: its namespace couldn't be made (%s): a cold start", a->id, strerror(errno));
			free(o), close(in[0]), close(in[1]), close(out[0]), close(out[1]);
			if (lf >= 0) close(lf);
			return 0;
		}
		zjail_ms = now_ms() - t0;
		snprintf(u, sizeof(u), ",\"uid\":%u", (unsigned)jail_uid(a->id));
		json_put(&o, &ol, &oc, u, strlen(u));
		nfd = 4;
	}
	json_put(&o, &ol, &oc, "}", 1);
	int fds[4] = {in[0], out[1], lf >= 0 ? lf : out[1], ns};
	char cbuf[CMSG_SPACE(sizeof(fds))];
	memset(cbuf, 0, sizeof(cbuf));
	struct iovec iov = {o, ol};
	struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfd)};
	struct cmsghdr *c = CMSG_FIRSTHDR(&m);
	c->cmsg_level = SOL_SOCKET, c->cmsg_type = SCM_RIGHTS, c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfd);
	memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)nfd);
	ssize_t sent = o ? sendmsg(zfd, &m, 0) : -1;
	free(o);
	close(in[0]), close(out[1]);
	if (lf >= 0) close(lf);
	if (ns >= 0) close(ns);
	pid_t pid = 0;
	double until = now_ms() + 1500;
	while (sent > 0 && !pid && now_ms() < until) {   /* its answer: "pid N" */
		struct pollfd pf = {zfd, POLLIN, 0};
		if (poll(&pf, 1, 100) <= 0) continue;
		char b[64];
		ssize_t n = recv(zfd, b, sizeof(b) - 1, 0);
		if (n > 4 && !strncmp(b, "pid ", 4)) b[n] = 0, pid = (pid_t)atol(b + 4);
	}
	if (pid <= 0) {
		close(in[1]), close(out[0]);
		zfailed_at = now_ms(), zygote_stop(sent > 0 ? "no answer to a start" : "a start couldn't be sent");
		return 0;
	}
	a->h.pid = pid, a->h.wfd = in[1], a->h.rfd = out[0], a->h.gen++;
	fcntl(a->h.rfd, F_SETFL, O_NONBLOCK), fcntl(a->h.wfd, F_SETFL, O_NONBLOCK);
	fcntl(a->h.wfd, F_SETFD, FD_CLOEXEC), fcntl(a->h.rfd, F_SETFD, FD_CLOEXEC);
	return 1;
}
#define LATE_KILL_MAX 32
static pid_t late_kill[LATE_KILL_MAX];
static double late_at[LATE_KILL_MAX];
static unsigned long long late_start[LATE_KILL_MAX];
static unsigned long long proc_starttime(pid_t p) {   /* Linux /proc/PID/stat field 22 (0 on non-Linux or gone) */
#ifdef __linux__
	char path[64], buf[1024];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)p);
	int n = read_file(path, buf, sizeof(buf));
	if (n <= 0) return 0;
	char *rp = strrchr(buf, ')');
	if (!rp) return 0;
	char *s = rp + 1;
	for (int f = 3; f <= 21; f++) {
		while (*s == ' ') s++;
		while (*s && *s != ' ') s++;
	}
	return *s ? strtoull(s, NULL, 10) : 0;
#else
	(void)p;
	return 1;
#endif
}
static void pa_halt(PyApp *a) {   /* its process stopped: ours waited for; a warm one's (the zygote reaps it) signalled */
	if (!a->warm) { helper_stop(&a->h); return; }
	pid_t p = a->h.pid;
	helper_release(&a->h);
	a->warm = 0;
	if (p <= 0) return;
	unsigned long long st = proc_starttime(p);
	kill(p, SIGTERM);
	if (!st) return;
	for (int i = 0; i < LATE_KILL_MAX; i++)
		if (!late_kill[i]) { late_kill[i] = p, late_at[i] = now_ms() + HELPER_STOP_MS, late_start[i] = st; break; }
}
static void late_kills(void) {   /* (a warm one that didn't go on SIGTERM: SIGKILL, verified against PID reuse) */
	for (int i = 0; i < LATE_KILL_MAX; i++) {
		if (!late_kill[i]) continue;
		if (kill(late_kill[i], 0) != 0) { late_kill[i] = 0; continue; }
		if (now_ms() > late_at[i]) {
			unsigned long long st = proc_starttime(late_kill[i]);
			if (st && st == late_start[i]) {
				kill(late_kill[i], SIGKILL);
				logm("pyapp: pid %d killed", (int)late_kill[i]);
			}
			late_kill[i] = 0;
		}
	}
}

/* ---- starting, ending, falling back ------------------------------------------------------------------------------ */
static void pa_poll_all(void);
int pa_start(PyApp *a, const char *goto_names);void pa_ws_close_all(PyApp *a);void pa_turn_close_all(PyApp *a);int pa_turns_running(void);int pa_turns_of(const PyApp *a);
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
		if (clean) { frame_clear(a); return; }
	}
	if (clean) {
		if (a->frames && !a->fallback && !a->proven) a->proven = 2;   /* (a clean close counts: copied at the next tick) */
		if (a->mode != PA_SLEEP) frame_clear(a);   /* (a sleep face's frame is what it ended for) */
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
	frame_clear(a);
	if (a->visible && top_base() == a->screen) redraw(RD_FAST);
}
static void pa_poll(PyApp *a) {   /* save/restore `cur` across nested polls and guard against re-entering the same
				   * app's pipe, which would corrupt helper.c's line buffer or drop trailing lines */
	if (!a->h.pid || a->in_poll) return;
	PyApp *was = cur;
	cur = a, a->in_poll = 1;
	int r = helper_poll(&a->h, on_line);
	cur = was, a->in_poll = 0;
	if (r < 0) pa_ended(a);
}
static void pa_poll_all(void) {
	for (int i = 0; i < npa(); i++) pa_poll(PA[i]);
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
static void send_show(PyApp *a, const char *goto_names) {
	char *o = NULL, b[64];
	size_t ol = 0, oc = 0;
	snprintf(b, sizeof(b), "{\"ev\":\"show\",\"over\":%d", a->over);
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
	snprintf(b, sizeof(b), ",\"preview\":%d,\"touchlog\":%d,\"kb_top\":%.3f,\"kb_keys\":%.3f,\"fb_w\":%d,\"fb_h\":%d,\"color\":%d,\"version\":\"%llx\",\"fallback\":%d,\"over\":%d",
		 getenv("CYBERSLATE_PREVIEW") || pa_sandboxed() ? 1 : 0, tlog_on ? 1 : 0, (double)KB_TOP, (double)KB_Y, W, H, fb_color ? 1 : 0, a->ver, a->fallback, a->over);   /* (a check is a
		  * preview too: nothing of it is done, so a call's screen shows its `preview` lines, not "Calling…" for ever) */
	json_put(&o, &ol, &oc, b, strlen(b));
	append_goto(&o, &ol, &oc, goto_names);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
int pa_start(PyApp *a, const char *goto_names) {   /* 1 = running (its first frame here, or coming) */	if (pa_alive(a)) pa_halt(a);
	frame_clear(a);
	a->jobs_gen++;
	a->state = PA_OFF, a->frames = 0, a->first_at = 0, a->exiting = a->crashed = 0, a->busy = 0, a->back_at = 0;
	a->depth = 1, a->ed_on = 0, a->err[0] = a->where[0] = 0, a->proven = 0;
	char c[700], g[700];
	pa_cur_dir(a, c, sizeof(c));
	pa_good_dir(a, g, sizeof(g));
	unsigned long long cv = pa_fingerprint(c), gv = pa_fingerprint(g), bv = bad_ver(a);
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
	a->warm = zygote_fork(a);   /* (a warm Python forked: ~10 ms; else a cold start, ~0.4 s on the Kindle) */
	if (!a->warm && !helper_start(&a->h, argv, NULL)) {
		snprintf(a->err, sizeof(a->err), "it couldn't be started");
		a->state = PA_FAILED;
		return 0;
	}
	helper_watch(&a->h, pa_poll_all);
	a->state = PA_RUNNING;
	char jm[64] = "";
	if (a->warm && zjail_ms >= 0) snprintf(jm, sizeof(jm), " (its namespace: %.0f ms)", zjail_ms);
	pa_log(a, "started %s (version %llx%s), pid %d%s%s", a->dir, a->ver, a->fallback ? ", the last good one" : "", (int)a->h.pid,
	       a->warm ? ", from the warm Python" : "", jm);
	hello(a, goto_names);
	if (a->mode != PA_SLEEP_SYNC && a->mode != PA_BG_SYNC) pa_wait(a, 0, PA_FIRST_MS);   /* (a sync draws nothing) */
	return a->state == PA_RUNNING || (a->mode == PA_SLEEP && a->nframe);
}
void pa_stop(PyApp *a, const char *why) {	if (!pa_alive(a)) return;
	pa_log(a, "stopping it: %s", why);
	a->exiting = 1;   /* (stopped by us: not its crash) */
	pa_halt(a);
	a->state = PA_OFF;
	a->capturing = 0, a->screen_name[0] = 0;
	frame_clear(a);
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
	crx_check_ap();
	if (sw_owner && pa_alive(sw_owner)) keep_awake();
	zygote_tick();
	if (pa_turns_running() || pyapp_net_busy()) keep_awake();   /* (an answer streaming, a download: powerd would sleep, and Wi-Fi with it) */
	late_kills();
	if (npreload && !redraw_pending()) preload_run();
	for (int i = 0; i < npa(); i++) {
		PyApp *a = PA[i];
		if (a->h.nout) helper_flush(&a->h, 0);   /* (what a busy app hadn't read yet) */
		if (!a->fallback && a->proven != 1 && a->first_at &&
		    (a->proven == 2 || (a->state == PA_RUNNING && now_ms() - a->first_at > PA_PROVEN_MS))) {
			promote(a);
			a->proven = 1;
		}
		if (a->state != PA_RUNNING) continue;
		if ((a->mode == PA_BG_SYNC || a->mode == PA_SLEEP_SYNC) && now_ms() - a->sync_started > PA_BG_SYNC_MS &&
		    (now_ms() - a->sync_started > PA_BG_SYNC_PLUGGED_MS || !batt_charging())) {
			pa_stop(a, a->mode == PA_SLEEP_SYNC ? "its sleep sync went on too long" : "its background sync went on too long");
			a->sync_busy = 0, a->sync_res = 0 + 2, a->mode = PA_APP;
			continue;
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
			/* Closed apps exit on their own once idle (slate's App.busy). Only reap them here once rossini also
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

/* ---- the Screen ---------------------------------------------------------------------------------------------------- */
static void kb_changed(int on) {
	PyApp *a = pa_by_screen(top_base());
	if (!a || kb_quiet) return;
	char b[64];
	snprintf(b, sizeof(b), "{\"ev\":\"kb\",\"kb\":%d}", on);
	unsigned f0 = a->frames;
	pa_send_json(a, b);
	pa_wait(a, f0, PA_SYNC_MS);
	redraw(RD_FAST);
}
#define N(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
#define S(k, buf) (json_at(t, 0, k) >= 0 && t[json_at(t, 0, k)].type == J_STR ? (json_str(l, t, json_at(t, 0, k), buf, sizeof(buf)), buf) : NULL)
static void draw_op_in(PyApp *a, const char *l, jtok *t, int cap, int depth);
static Rect clips[8];   /* (["clip", x, y, w, h] … ["unclip"]: slate's `with d.clip()`) */
static int nclips;
static void pa_draw_op_d(PyApp *a, const char *l, int depth) {
	if (depth > 8) return;
	size_t len = strlen(l);
	int cap = 300;
	if (len > 4000) {
		int c = 16;
		for (const char *q = l; *q; q++) c += *q == ',';
		if (c > cap) cap = c;
	}
	jtok st[300], *t = cap > 300 ? malloc(sizeof(jtok) * (size_t)cap) : st;
	if (!t) return;
	draw_op_in(a, l, t, cap, depth);
	if (t != st) free(t);
}
void pa_draw_op(PyApp *a, const char *l) { pa_draw_op_d(a, l, 0); }
static void draw_op_in(PyApp *a, const char *l, jtok *t, int cap, int depth) {
	int nt = json_parse(l, strlen(l), t, cap);
	if (nt < 2 || t[0].type != J_ARR) return;
	char op[24], s2[256];
	static char s1[ED_CAP + 1];   /* sized to ED_CAP so long text_wrap ops (e.g. full transcripts) don't truncate */
	if (!S(0, op)) return;
	switch (op[0]) {
	case 'i':   /* ["if", "empty"|"text"|"kb_on"|"kb_off", [op…]]: drawn only while it holds (slate's d.when) */
		if (!strcmp(op, "image")) {
			char ip[700], miss[200];
			if (!S(1, ip)) break;
			int k = json_at(t, 0, 7);   /* (missing: its 8th; turn, degrees clockwise: its 9th) */
			draw_image(a, ip, N(2), N(3), N(4), N(5), (int)N(6), k >= 0 && t[k].type == J_STR ? (json_str(l, t, k, miss, sizeof(miss)), miss) : NULL,
				   json_at(t, 0, 8) >= 0 ? (int)N(8) : 0);
		} else if (!strcmp(op, "if") && depth < 8) {
			char c[16];
			int k = json_at(t, 0, 2);
			if (!S(1, c) || k < 0 || t[k].type != J_ARR) break;
			int n, on = a->ed_on && ed_kb_on();
			int empty = !a->ed_on || (ed_text(&n), n == 0);
			if (!strcmp(c, "text") || !strcmp(c, "empty") || !strcmp(c, "empty_kb_off")) a->ed_texted = !empty;
			int ok = !strcmp(c, "empty") ? empty : !strcmp(c, "text") ? !empty : !strcmp(c, "kb_on") ? on : !strcmp(c, "kb_off") ? !on
			       : !strcmp(c, "empty_kb_off") ? empty && !on : 0;
			if (!ok) break;
			char *sub = strndup(l + t[k].start, (size_t)(t[k].end - t[k].start));
			if (sub) pa_draw_op_d(a, sub, depth + 1), free(sub);
		}
		break;
	case 'a':
		if (!strcmp(op, "arc")) arc(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		else if (!strcmp(op, "app_head")) apps_page_head(a->id, (int)N(1));   /* (the top row of its page in Apps: a page it draws itself) */
		break;
	case 'b':
		if (!strcmp(op, "button")) button((int)N(1), N(2), N(3), N(4), N(5), S(6, s1) ? s1 : "", (int)N(7));
		else if (!strcmp(op, "bubble")) dotted_bubble(N(1), N(2), N(3), N(4), N(5));   /* (the chats' own-words bubble, its tail under it) */
		else if (!strcmp(op, "backdrop")) {   /* ["backdrop"]: the blurred screen it came over, or white */
			if (a->backdrop) blur_put(a->backdrop);
			else clear_screen(WHITE);
		}
		break;
	case 'c':
		if (!strcmp(op, "clear")) clear_screen((int)N(1));
		else if (!strcmp(op, "clip") && nclips < 8) clips[nclips++] = current_clip(), set_clip(drect(N(1), N(2), N(3), N(4)));
		break;
	case 'u':
		if (!strcmp(op, "unclip") && nclips > 0) set_clip(clips[--nclips]);
		else if (!strcmp(op, "untint")) draw_tint_end();
		break;
	case 'd':
		if (!strcmp(op, "disc")) disc(N(1), N(2), N(3), (int)N(4));
		else if (!strcmp(op, "dashed_line")) dashed_line(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		break;
	case 'e':
		if (!strcmp(op, "editor") && a->ed_on) ed_draw();   /* (opened by frame_editor) */
		else if (!strcmp(op, "end_pill")) end_pill((int)N(1), N(2), N(3), N(4), S(5, s1) ? s1 : "");   /* (‹ Stop: what listens ends) */
		break;
	case 'f':
		if (!strcmp(op, "fill_rect")) fill_rect(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "footer_note")) footer_note(S(1, s1) ? s1 : "");
		break;
	case 'g':   /* ["glyph", name, cx, cy, s, g]: draw a built-in system icon glyph */
		if (!strcmp(op, "glyph") && S(1, s1)) {
			static const struct { const char *n; void (*fn)(double, double, double, int); } G[] = {
				{"speaking_head", icon_speaking_head}, {"agent", icon_agent}, {"bot_head", icon_bot_head}, {"paper", icon_paper},
				{"kindle", icon_kindle}, {"chat", icon_chat}, {"bubble", icon_bubble},
			};
			for (size_t k = 0; k < sizeof(G) / sizeof(G[0]); k++)
				if (!strcmp(G[k].n, s1)) G[k].fn(N(2), N(3), N(4), (int)N(5));
		}
		break;
	case 'v':   /* ["vglyph", x, y, rows, cols]: the call's glyph (its frames from the call's `wave` lines, here) */
		if (!strcmp(op, "vglyph")) {
			int rows = (int)N(3), cols = (int)N(4);
			if (rows < 1) rows = 3;
			if (rows > 24) rows = 24;
			if (cols < 0) cols = 0;
			if (cols > VG_COLS) cols = VG_COLS;
			pa_vg.x = N(1), pa_vg.y = N(2), pa_vg.rows = rows, pa_vg.cols = cols;
			vglyph_draw(&pa_vg);
			pa_vg_app = a, pa_vg_on = 1;
		}
		break;
	case 'h':
		if (!strcmp(op, "hot")) hot((int)N(1), N(2), N(3), N(4), N(5), N(6));
		else if (!strcmp(op, "hline")) hline(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "header")) header(S(1, s1) ? s1 : "", S(2, s2), (int)N(3));
		else if (!strcmp(op, "header_end")) header_end(S(1, s1) ? s1 : "End");   /* (the next header's ‹ as ‹ LABEL in a bold pill) */
		else if (!strcmp(op, "header_n")) {
			int b = json_at(t, 0, 2);
			HeaderBtn hb[4];
			char lab[4][32];
			int n = 0;
			for (int i = 0; b >= 0 && t[b].type == J_ARR && i < t[b].size && n < 4; i++) {
				int e = json_at(t, b, i), e0 = e >= 0 ? json_at(t, e, 0) : -1, e1 = e >= 0 ? json_at(t, e, 1) : -1;
				if (e0 < 0 || e1 < 0) continue;
				json_str(l, t, e0, lab[n], sizeof(lab[n]));
				hb[n] = (HeaderBtn){lab[n], (int)strtol(l + t[e1].start, NULL, 10)};
				n++;
			}
			header_n(S(1, s1) ? s1 : "", hb, n);
		} else if (!strcmp(op, "hot_plain")) hot_plain((int)N(1), N(2), N(3), N(4), N(5));
		else if (!strcmp(op, "hot_shape")) hot_shape((int)N(1), N(2), N(3), N(4), N(5), N(6), N(7), N(8), N(9), N(10));
		break;
	case 'l': if (!strcmp(op, "line")) line(N(1), N(2), N(3), N(4), N(5), (int)N(6)); break;
	case 'p':
		if (!strcmp(op, "pager")) pager(N(1), (int)N(2), (int)N(3));
		else if (!strcmp(op, "ptransport")) {   /* the players' ⏮ 15 ⏯ 15 ⏭ (player_ui.c): cy, playing, next's grey, the five hots, the skips' s */
			PlayerHots h = {(int)N(4), (int)N(5), (int)N(6), (int)N(7), (int)N(8), (int)N(9), (int)N(10)};
			player_transport(N(1), (int)N(2), (int)N(3), &h);
		} else if (!strcmp(op, "ptransport_small")) {   /* 15 ⏯ 15 in x0…x1 (player_ui.c): x0, x1, cy, playing, the three hots, the skips' s */
			PlayerHots h = {0, (int)N(5), (int)N(6), (int)N(7), 0, (int)N(8), (int)N(9)};
			player_transport_small(N(1), N(2), N(3), (int)N(4), &h);
		} else if (!strcmp(op, "pspeed")) {   /* the players' − 1.2× + : x, the row's centre y, the rate's index, the two hots */
			int r = (int)N(3);
			player_speed(N(1), N(2), r < 0 ? 0 : r >= PLAYER_NRATES ? PLAYER_NRATES - 1 : r, (int)N(4), (int)N(5));
		}
		else if (!strcmp(op, "progress_bar")) progress_bar(N(1), N(2), N(3), N(4), N(5));
		else if (!strcmp(op, "polygon")) {
			int v = json_at(t, 0, 2);
			if (v < 0 || t[v].type != J_ARR || t[v].size < 6) break;
			int n = t[v].size / 2;
			double *xy = malloc((size_t)n * 2 * sizeof(double));
			if (!xy) break;
			int ok_p = 1;
			for (int i = 0; i < n * 2; i++) {
				int e = json_at(t, v, i);
				if (e < 0) { ok_p = 0; break; }
				xy[i] = strtod(l + t[e].start, NULL);
			}
			if (ok_p) polygon(xy, n, (int)N(1));
			free(xy);
		}
		break;
	case 'q':
		if (!strcmp(op, "qr") && S(4, s1)) draw_qr_box(N(1), N(2), N(3), s1, json_at(t, 0, 5) >= 0 && (int)N(5));
		break;
	case 'r':
		if (!strcmp(op, "round_rect")) round_rect(N(1), N(2), N(3), N(4), N(5), (int)N(6));
		else if (!strcmp(op, "round_frame")) round_frame(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		else if (!strcmp(op, "ring")) ring(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "rich")) {   /* ["rich", x, y, w, pt, y0, y1, md, style]: render Markdown slice [y0, y1]
						   * at y. Buffer is PA_LINE_MAX (not s1's ED_CAP) so long articles don't truncate. */
			static char md[PA_LINE_MAX];
			int st = json_at(t, 0, 8) >= 0 ? (int)N(8) : 0, tb = text_bold;
			text_bold = (st >> 4) & 7;
			if (text_bold > 4) text_bold = 4;
			if (S(7, md)) rich_draw_slice(pa_rich(md, N(3), N(4), st), N(1), N(2) - N(5), N(5), N(6));
			text_bold = tb;
		}
		break;
	case 's':
		if (!strcmp(op, "segmented_pill")) {
			int v = json_at(t, 0, 6);
			const char *lab[8];
			char lb[8][64];
			int n = 0;
			for (int i = 0; v >= 0 && t[v].type == J_ARR && i < t[v].size && n < 8; i++)
				json_str(l, t, json_at(t, v, i), lb[n], sizeof(lb[n])), lab[n] = lb[n], n++;
			segmented_pill((int)N(1), N(2), N(3), N(4), N(5), lab, NULL, n, (int)N(7));
		} else if (!strcmp(op, "small_button")) small_button((int)N(1), N(2), N(3), N(4), N(5), S(6, s1) ? s1 : "", (int)N(7));
		else if (!strcmp(op, "switch_pill")) switch_pill(N(1), N(2), (int)N(3), (int)N(4));
		else if (!strcmp(op, "status_slot")) {
			double sx = N(1), sy = N(2), sw = N(3), sh = N(4);
			status_slot(sx, sy, sw, sh);   /* (the header's: Wi-Fi, BT, battery, light) */
			header_extra_mark(sx - 6, 0, DW - sx + 6, sy + sh + 10);
		}
		break;
	case 'T':
		if (!strcmp(op, "T_tabs")) {   /* ["T_tabs", hot0, [labels], sel] (text_tabs) */
			int v = json_at(t, 0, 2);
			const char *lab[8];
			char lb[8][64];
			int n = 0;
			for (int i = 0; v >= 0 && t[v].type == J_ARR && i < t[v].size && n < 8; i++)
				json_str(l, t, json_at(t, v, i), lb[n], sizeof(lb[n])), lab[n] = lb[n], n++;
			text_tabs((int)N(1), lab, n, (int)N(3));
		}
		break;
	case 't':
		if (!strcmp(op, "text")) text((int)N(1), N(2), N(3), N(4), (int)N(5), S(6, s1) ? s1 : "");
		else if (!strcmp(op, "text_box")) text_box((int)N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7), (int)N(8), S(9, s1) ? s1 : "");
		else if (!strcmp(op, "text_wrap"))
			text_wrap((int)N(1), N(2), N(3), N(4), N(5), (int)N(6), N(7), (int)N(8), (int)N(9), S(10, s1) ? s1 : "");
		else if (!strcmp(op, "tint")) draw_tint_begin((int)N(1), (int)N(2), (int)N(3));
		break;
	}
}
#undef N
#undef S
/* a frame's editor op (id x w pt y bottom bottom_kb kb text fx fw page_keys plain single suggest numpad): a new id opens one (with its text,
 * the keyboard up if kb); a frame without one closes it. At a frame's end, never inside a draw */
static void frame_editor(PyApp *a) {
	const char *l = NULL;
	for (int i = 0; i < a->nframe && !l; i++)
		if (!strncmp(a->frame[i], "[\"editor\"", 9)) l = a->frame[i];
	if (!l) {
		if (a->ed_on) ed_close(), a->ed_on = 0;
		return;
	}
	static jtok t[64];
	if (json_parse(l, strlen(l), t, 64) < 14 || t[0].type != J_ARR || t[0].size < 14) return;
	char id[64];
	static char s1[ED_CAP + 1];   /* sized to ED_CAP so opening a long entry doesn't truncate its text on save */
#define N(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
	int ki = json_at(t, 0, 1), kt = json_at(t, 0, 9);
	if (ki < 0 || kt < 0) return;
	json_str(l, t, ki, id, sizeof(id));
	if (a->ed_on && !strcmp(id, a->ed_id)) return;
	static EdOpts o;
	o = (EdOpts){.screen = a->screen, .x = N(2), .w = N(3), .pt = N(4), .y = N(5), .bottom = N(6), .bottom_kb = N(7), .fx = N(10),
		     .fw = N(11), .page_keys = (int)N(12), .plain = (int)N(13), .kb_changed = kb_changed};
	if (json_at(t, 0, 16) >= 0) o.nostrip = (int)N(15) == 0, o.numpad = (int)N(16);   /* optional suggest & numpad flags */
	if (a->ed_on) ed_close();
	json_str(l, t, kt, s1, sizeof(s1));
	ed_open(&o, s1, (int)strlen(s1), 0);
	a->ed_on = 1;
	a->ed_single = json_at(t, 0, 14) >= 0 && (int)N(14);
	a->ed_texted = -1;   /* (no empty-dependent d.when op drawn yet) */
	snprintf(a->ed_id, sizeof(a->ed_id), "%s", id);
	kb_quiet = 1;
	if (N(8)) ed_set_kb(1);
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_TYPE")) ed_type(getenv("CYBERSLATE_TYPE"));
	kb_quiet = 0;
#undef N
}
/* ---- incremental layer: ops redrawn independently during motion (slate's `with d.layer()`).
 * ["L", op] lines are drawn last over a saved snapshot of the base frame (`scene`). A layer update restores the union
 * of the old and new layer bounds from `scene`, draws the new layer ops, refreshes with A2, waits for ink, and replies
 * with {"ev":"layer"} timing.
 * {"l":"end","nowait":1} skips waiting for ink (for continuous animations like recording meters that must not block
 * the loop ~160 ms per frame) and drops frames that would collide with wet ink, LAYER_PACE, or a pending redraw,
 * replying with "drawn":0. */
#define LAYER_PACE 170.0
static double layer_next;   /* no unwaited frame before this */
static unsigned char *scene, *scene_tag, *scene_luma, *scene_rgb;
static size_t scene_size, scene_npix;
static int scene_has_rgb;
int pa_is_layer(const char *l) { return !strncmp(l, "[\"L\",", 5); }
static Rect op_box(const char *l) {   /* the device rect an op of the layer draws in (empty: unknown) */
	jtok t[64];
	if (json_parse(l, strlen(l), t, 64) < 3 || t[0].type != J_ARR) return (Rect){0, 0, 0, 0};
	int o = json_at(t, 0, 1);
	if (o < 0 || t[o].type != J_ARR) return (Rect){0, 0, 0, 0};
	char op[24];
	json_str(l, t, json_at(t, o, 0), op, sizeof(op));
#define V(k) (json_at(t, o, k) >= 0 ? strtod(l + t[json_at(t, o, k)].start, NULL) : 0)
	double x0, y0, x1, y1, pad;
	if (!strcmp(op, "line") || !strcmp(op, "dashed_line"))
		x0 = fmin(V(1), V(3)), y0 = fmin(V(2), V(4)), x1 = fmax(V(1), V(3)), y1 = fmax(V(2), V(4)), pad = V(5);
	else if (!strcmp(op, "fill_rect") || !strcmp(op, "round_rect") || !strcmp(op, "round_frame"))
		x0 = V(1), y0 = V(2), x1 = V(1) + V(3), y1 = V(2) + V(4), pad = 1;
	else if (!strcmp(op, "bubble")) x0 = V(1), y0 = V(2), x1 = V(1) + V(3), y1 = V(2) + V(4) + 20, pad = 4;
	else if (!strcmp(op, "disc") || !strcmp(op, "ring") || !strcmp(op, "arc"))
		x0 = V(1) - V(3), y0 = V(2) - V(3), x1 = V(1) + V(3), y1 = V(2) + V(3), pad = !strcmp(op, "disc") ? 1 : V(4);
	else if (!strcmp(op, "hline")) x0 = V(1), x1 = V(2), y0 = y1 = V(3), pad = V(4);
	else if (!strcmp(op, "text") || !strcmp(op, "text_box") || !strcmp(op, "text_wrap"))
		x0 = 0, y0 = HEADER_H, x1 = DW, y1 = DH, pad = 0;   /* (text in a layer: the whole page, cheap enough to be safe) */
	else return (Rect){0, 0, 0, 0};
#undef V
	Rect r = drect(x0, y0, x1 - x0, y1 - y0);
	int p = px(pad) + 3;
	r.x -= p, r.y -= p, r.w += 2 * p + 1, r.h += 2 * p + 1;
	return r;
}
static Rect layer_box(char **v, int n) {
	Rect r = {0, 0, 0, 0};
	for (int i = 0; i < n; i++) {
		if (!pa_is_layer(v[i])) continue;
		Rect b = op_box(v[i]);
		if (!rect_empty(b)) r = rect_empty(r) ? b : rect_union(r, b);
	}
	return r;
}
void pa_draw_op(PyApp *a, const char *l);static void draw_layer_ops(PyApp *a, char **v, int n) {
	for (int i = 0; i < n; i++) {
		if (!pa_is_layer(v[i])) continue;
		const char *in = v[i] + 5;   /* (the op inside: ["L",[op…]]) */
		size_t k = strlen(in);
		while (k && in[k - 1] != ']') k--;
		char *sub = k ? strndup(in, k - 1) : NULL;
		if (sub) pa_draw_op(a, sub), free(sub);
	}
}
static void layer_update(PyApp *a, long cs, int nowait) {
	char **nl = a->build;
	int nn = a->nbuild;
	a->build = NULL, a->nbuild = a->capbuild = a->building = 0;
	int ok = a->visible && top() == a->screen && scene && scene_size == (size_t)stride * H && a->state == PA_RUNNING;
	Rect r = layer_box(a->frame, a->nframe), rn = layer_box(nl, nn);
	r = rect_empty(r) ? rn : rect_empty(rn) ? r : rect_union(r, rn);
	r = rect_clamp(r);
	if (nowait && ok && !rect_empty(r) && (redraw_pending() || now_ms() < layer_next || ink_busy(r))) {
		lines_free(nl, nn);   /* (not this one: the frame keeps the layer the panel shows) */
		pa_send_json(a, "{\"ev\":\"layer\",\"drawn\":0}");
		return;
	}
	/* the frame keeps the new layer (a later redraw draws it where it is now) */
	int k = 0;
	for (int i = 0; i < a->nframe; i++)
		if (pa_is_layer(a->frame[i])) free(a->frame[i]);
		else a->frame[k++] = a->frame[i];
	char **f = realloc(a->frame, (size_t)(k + nn + 1) * sizeof(char *));
	if (f) {
		a->frame = f;
		for (int i = 0; i < nn; i++) a->frame[k + i] = nl[i];
		a->nframe = k + nn;
		free(nl);
	} else a->nframe = k, lines_free(nl, nn);
	if (!ok || rect_empty(r)) return;
	double t0 = now_ms();
	for (int y = r.y; y < r.y + r.h; y++) memcpy(fb + (size_t)y * stride + r.x, scene + (size_t)y * stride + r.x, (size_t)r.w);
	if (scene_has_rgb && scene_tag && scene_luma && scene_rgb && fb_rgb_tag && fb_rgb_luma && fb_rgb && scene_npix == (size_t)W * H) {
		for (int y = r.y; y < r.y + r.h; y++) {
			size_t off = (size_t)y * (size_t)W + (size_t)r.x;
			memcpy(fb_rgb_tag + off, scene_tag + off, (size_t)r.w);
			memcpy(fb_rgb_luma + off, scene_luma + off, (size_t)r.w);
			memcpy(fb_rgb + off * 3u, scene_rgb + off * 3u, (size_t)r.w * 3u);
		}
		fb_rgb_on = 1;
	} else if (fb_rgb_on && fb_rgb_tag) {
		draw_rgb_clear_rect(r);
	}
	set_clip(r);
	draw_layer_ops(a, a->frame, a->nframe);
	clear_clip();
	double t1 = now_ms();
	update(r, WF_A2, 0);
	if (nowait) layer_next = now_ms() + LAYER_PACE;
	else wait_ink();
	double t2 = now_ms(), lag = cs ? (boot_cs() - cs) * 10.0 : 0;
	if (lag < 0 || lag > 60000) lag = 0;   /* (a touch not stamped by the kernel's clock: tools/drive.py's) */
	char b[160];
	snprintf(b, sizeof(b), "{\"ev\":\"layer\",\"drawn\":1,\"draw\":%.1f,\"ink\":%.1f,\"lag\":%.0f}", t1 - t0, t2 - t1, lag);
	pa_send_json(a, b);
}

static void failed_draw(PyApp *a) {   /* it isn't running: what failed, where, and the way on */
	clear_screen(WHITE);
	header(a->name, NULL, 0);
	double y = HEADER_H + 40;
	char s[700];
	snprintf(s, sizeof(s), "%s stopped", a->name);
	text(SEMI, 16, MARGIN, y, BLACK, s);
	y += 70;
	y = text_wrap(SANS, 12, MARGIN, y, DW - 2 * MARGIN, 6, 0, LEFT, BLACK, a->err[0] ? a->err : "It isn't running.") + 20;
	if (a->where[0]) y = text_wrap(MONO, 9, MARGIN, y, DW - 2 * MARGIN, 4, 0, LEFT, DARK, a->where) + 20;
	snprintf(s, sizeof(s), "The details are in logs/pyapp-%s.txt.", a->id);
	text_wrap(SANS, 11, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, GRAY, s);
	button(HOT_RETRY, MARGIN, DH - 30 - 84, DW - 2 * MARGIN, 84, "Open it again", 1);
}
/* ---- the scroll view: ["scroll", y, h, content_h, max_off, off, rule, [stops…]] and its rows ["R", y, h, op] (content
 * coordinates). Drawn here at its offset, clipped to its band; under the finger it scrolls by itself in pops (ui.h's
 * Scroller, as the C lists do), and the app hears the offset where it came to rest ({"ev":"scroll"}) and draws again
 * (the hotspots where the rows are now). Rows outside the band aren't drawn; a hot_plain in a row is cut to the band */
static Scroller pa_sc;
int pa_is_row(const char *l) { return !strncmp(l, "[\"R\",", 5); }
static double sc_stop(double o, int dir) {   /* (a row's top at the band's top: the nearest, or the next either way) */
	PyApp *a = sc_app;
	double m = a->sc_max, best = 0;
	for (int i = 0; i < a->sc_nstops && a->sc_stops[i] <= m + 0.5; i++) {
		double y = a->sc_stops[i];
		if (dir > 0 && y >= o - 0.5) return y;
		if (dir < 0 && y > o + 0.5) break;
		if (dir || fabs(y - o) < fabs(best - o)) best = y;
	}
	return dir > 0 ? m : best;
}
static void sc_rows(PyApp *a, int with_hots) {   /* the band at its offset */
	Rect old = current_clip();
	set_clip(drect(0, a->sc_y, DW, a->sc_h));
	fill_rect(0, a->sc_y, DW, a->sc_h, WHITE);
	double shift = a->sc_y - a->sc_off, oy = OY;
	for (int i = 0; i < a->nframe; i++) {
		const char *l = a->frame[i];
		if (!pa_is_row(l)) continue;
		double ry = strtod(l + 5, NULL);
		const char *p = strchr(l + 5, ',');
		double rh = p ? strtod(p + 1, NULL) : 0;
		const char *in = p ? strchr(p + 1, ',') : NULL;
		if (!in || !isfinite(ry) || !isfinite(rh) || ry + rh + shift <= a->sc_y || ry + shift >= a->sc_y + a->sc_h) continue;
		in++;
		size_t k = strlen(in);
		while (k && in[k - 1] != ']') k--;
		char *sub = k ? strndup(in, k - 1) : NULL;
		if (!sub) continue;
		if (!strncmp(sub, "[\"hot", 5)) {   /* (a row's hotspot: in the band only, 20 units of it at least) */
			if (with_hots && !strncmp(sub, "[\"hot_plain\",", 13)) {
				double v[5] = {0};
				const char *q = sub + 13;
				int got = 0;
				for (int j = 0; j < 5 && q && *q; j++) {
					char *end = NULL;
					v[j] = strtod(q, &end);
					if (end == q || !isfinite(v[j])) break;
					got++;
					q = strchr(end, ',');
					q = q ? q + 1 : NULL;
				}
				if (got == 5) {
					double y0 = v[2] + shift, y1 = y0 + v[4];
					if (y0 < a->sc_y) y0 = a->sc_y;
					if (y1 > a->sc_y + a->sc_h) y1 = a->sc_y + a->sc_h;
					if (y1 - y0 >= 20) hot_plain((int)v[0], v[1], y0, v[3], y1 - y0);
				}
			}
			free(sub);
			continue;
		}
		OY = oy + shift * U;
		pa_draw_op(a, sub);
		OY = oy;
		free(sub);
	}
	if (a->sc_rule && a->sc_off > 0) hline(0, DW, a->sc_y, 1.5, LIGHT);   /* (scrolled: the rows go on above) */
	pa_sc.y = a->sc_y, pa_sc.h = a->sc_h;
	scroller_bar(&pa_sc, a->sc_content, a->sc_max);
	set_clip(old);
}
static void sc_draw_cb(int with_hots) { if (sc_app) sc_rows(sc_app, with_hots); }
static void sc_take(PyApp *a, const char *l) {   /* the frame's scroll op: the band, the stops, the offset */
	jtok t[2100];
	int nt = json_parse(l, strlen(l), t, 2100);
	if (nt < 9 || t[0].type != J_ARR || t[0].size < 7) return;
#define V(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
	double sy = V(1), sh = V(2), sc = V(3), sm = V(4), so = V(5);
	int sr = (int)V(6);
#undef V
	if (!isfinite(sy) || !isfinite(sh) || !isfinite(sc) || !isfinite(sm) || !isfinite(so)) return;
	a->sc_y = sy, a->sc_h = sh, a->sc_content = sc, a->sc_max = sm, a->sc_off = so, a->sc_rule = sr;
	int st = json_at(t, 0, 7);
	free(a->sc_stops), a->sc_stops = NULL, a->sc_nstops = 0;
	if (st >= 0 && t[st].type == J_ARR && t[st].size > 0 && (a->sc_stops = malloc((size_t)t[st].size * sizeof(double)))) {
		for (int i = 0; i < t[st].size; i++) {
			int e = json_at(t, st, i);
			if (e < 0) break;
			double y = strtod(l + t[e].start, NULL);
			if (isfinite(y)) a->sc_stops[a->sc_nstops++] = y;
		}
	}
	a->sc_on = 1;
	sc_app = a;
	if (!pa_sc.scrolling) pa_sc.want = a->sc_off;
	pa_sc.screen = a->screen, pa_sc.off = &a->sc_off, pa_sc.stop = sc_stop, pa_sc.draw = sc_draw_cb;
}
static void sc_tell(PyApp *a) {   /* (the app: where it came to rest) */
	char b[80];
	snprintf(b, sizeof(b), "{\"ev\":\"scroll\",\"off\":%.3f}", a->sc_off);
	unsigned f0 = a->frames;
	pa_send_json(a, b);
	pa_wait(a, f0, PA_SYNC_MS);
}

void pa_draw(PyApp *a) {	if (a->state != PA_RUNNING) { failed_draw(a); return; }
	if (!a->nframe) {   /* (its first frame not here yet) */
		clear_screen(WHITE);
		header(a->name, NULL, 0);
		text_box(SANS, 12, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, GRAY, "Opening…");
		return;
	}
	int layered = 0;
	if (pa_vg_app == a) pa_vg_on = 0;   /* (on again if this frame draws the glyph) */
	for (int i = 0; i < a->nframe; i++)
		if (pa_is_layer(a->frame[i])) layered = 1;
		else if (pa_is_row(a->frame[i])) continue;
		else if (!strncmp(a->frame[i], "[\"scroll\",", 10)) { if (a->sc_on) sc_rows(a, 1); }
		else pa_draw_op(a, a->frame[i]);
	while (nclips > 0) set_clip(clips[--nclips]);   /* (a clip left open: none past the frame) */
	if (!layered) return;
	if (scene_size != (size_t)stride * H) {
		free(scene), free(scene_tag), free(scene_luma), free(scene_rgb);
		scene = scene_tag = scene_luma = scene_rgb = NULL;
		scene_size = scene_npix = 0;
	}
	if (!scene && (scene = malloc((size_t)stride * H))) scene_size = (size_t)stride * H;
	if (scene) memcpy(scene, fb, scene_size);
	scene_has_rgb = 0;
	if (fb_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma) {
		size_t np = (size_t)W * (size_t)H;
		if (scene_npix != np) {
			free(scene_tag), free(scene_luma), free(scene_rgb);
			scene_tag = malloc(np), scene_luma = malloc(np), scene_rgb = malloc(np * 3u);
			scene_npix = (scene_tag && scene_luma && scene_rgb) ? np : 0;
		}
		if (scene_npix == np) {
			memcpy(scene_tag, fb_rgb_tag, np);
			memcpy(scene_luma, fb_rgb_luma, np);
			memcpy(scene_rgb, fb_rgb, np * 3u);
			scene_has_rgb = 1;
		}
	}
	draw_layer_ops(a, a->frame, a->nframe);
}
static void send_ev(PyApp *a, const Ev *e, const char *type) {
	char *o = NULL, b[300];
	size_t ol = 0, oc = 0;
	snprintf(b, sizeof(b), "{\"ev\":\"%s\",\"hot\":%d,\"x\":%.2f,\"y\":%.2f,\"x0\":%.1f,\"y0\":%.1f,\"cs\":%ld,\"dir\":\"%c\",\"kb\":%d,\"finger\":%d,\"key\":",
		 type, e->hot, e->x, e->y, e->x0, e->y0, e->cs, e->dir ? e->dir : ' ', a->ed_on ? ed_kb_on() : 0, e->finger);
	json_put(&o, &ol, &oc, b, strlen(b));
	json_quote(&o, &ol, &oc, e->key, strlen(e->key));
	if (a->ed_on) {
		int n;
		const char *s = ed_text(&n);
		json_put(&o, &ol, &oc, ",\"text\":", 8), json_quote(&o, &ol, &oc, s, (size_t)n);
	}
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
void pa_event(PyApp *a, const Ev *e) {	if (a->state != PA_RUNNING) {
		if (e->type != EV_TAP) return;
		if (e->hot == HOT_BACK) cyberslate_close_app();
		else if (e->hot == HOT_RETRY) {   /* (the newest version again, whatever failed before) */
			char p[700];
			pa_bad_file(a, p, sizeof(p));
			unlink(p);
			pa_log(a, "Open it again tapped");
			pa_start(a, NULL);
			redraw(RD_FAST);
		}
		return;
	}
	if (a->ed_on && ed_event(e)) {
		int n;
		const char *s = ed_text(&n);
		if (a->ed_single && memchr(s, '\n', (size_t)n)) {   /* (Enter in a one-line field: the app decides) */
			char *o = NULL;
			size_t ol = 0, oc = 0;
			json_put(&o, &ol, &oc, "{\"ev\":\"enter\",\"text\":", 21), json_quote(&o, &ol, &oc, s, (size_t)n), json_put(&o, &ol, &oc, "}", 1);
			unsigned f0 = a->frames;
			if (o) pa_send_json(a, o);
			free(o);
			pa_wait(a, f0, PA_SYNC_MS);
			return;
		}
		if (e->type == EV_TAP) pa_send_json(a, "{\"ev\":\"editor_tap\"}");   /* (a tap in the text: an armed Delete disarms) */
		if (a->ed_texted >= 0 && a->ed_texted != (n > 0)) redraw(RD_FAST);   /* (an empty/text d.when op comes or goes) */
		return;
	}
	if (e->type == EV_FDOWN || e->type == EV_FMOVE || e->type == EV_FUP) {   /* (each finger: no wait, as a drag's) */
		if (a->fingers) send_ev(a, e, e->type == EV_FDOWN ? "finger_down" : e->type == EV_FMOVE ? "finger_move" : "finger_up");
		return;
	}
	if (a->sc_on) {   /* the scroll view first, as a C list's scroller_event */
		if (a->moves && (e->type == EV_DOWN || e->type == EV_UP)) send_ev(a, e, e->type == EV_DOWN ? "down" : "up");
		double was = a->sc_off;
		int scrolled_before = pa_sc.scrolled, up = e->type == EV_UP;
		if (scroller_event(&pa_sc, e, a->sc_nstops > 0)) {
			if ((up && scrolled_before) || (e->type == EV_KEY && a->sc_off != was)) sc_tell(a);
			return;
		}
	}
	const char *type = e->type == EV_TAP ? "tap" : e->type == EV_SWIPE ? "swipe" : e->type == EV_HOLD ? "hold" : e->type == EV_KEY ? "key"
			 : e->type == EV_TYPE ? "type" : !a->moves ? NULL : e->type == EV_DOWN ? "down" : e->type == EV_MOVE ? "move"
			 : e->type == EV_UP ? "up" : NULL;
	if (!type) return;
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP) { send_ev(a, e, type); return; }   /* (no wait: a drag
		goes at the finger's pace; the app draws its layer when it has caught up) */
	if (a->capturing && (e->type == EV_HOLD || e->type == EV_SWIPE || (e->type == EV_TAP && e->hot < 0))) {
		/* While actively capturing touch/voice (e.g. PTT hold), never stall the touch loop for PA_SYNC_MS on
		 * swallowed gestures: a 400 ms wait would delay an EV_DOWN after a capacitive touch dropout past debounce. */
		send_ev(a, e, type);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_BACK && !a->back_at) a->back_at = now_ms();
	unsigned f0 = a->frames;
	send_ev(a, e, type);
	pa_wait(a, f0, PA_SYNC_MS);
}

/* the trampolines: one set a Python app (PYAPP_SCREEN) */
static void pa_enter(PyApp *a) {
	a->visible = 1, a->hidden_at = 0;
	if (a->color_ref) warmth_ref(1, a->name);
	/* If pushed over another screen rather than Apps (e.g. Screensaver opening Photos), mark `over` so closing pops
	 * back to the caller instead of returning to Apps. */
	Screen *under = screen_under(a->screen);
	if (under && !prog_is_apps(under)) a->over = 1;
	const char *g = a->goto_first[0] ? a->goto_first : NULL;
	if (a->mode != PA_APP && pa_alive(a)) pa_stop(a, "opened: its background run stopped (the app syncs as it opens)");
	a->mode = PA_APP;
	if (a->state == PA_RUNNING && pa_alive(a)) {   /* (still up: closed while it worked) */
		pa_log(a, "opened again (it was still running%s%s)", g ? ", goto " : "", g ? g : "");
		unsigned f0 = a->frames;
		send_show(a, g);
		pa_wait(a, f0, PA_SYNC_MS * 2);
		if (a->state != PA_RUNNING || !pa_alive(a)) pa_start(a, g);   /* (it exited on its own just as it was reopened) */
	} else pa_start(a, g);
	a->goto_first[0] = 0;
}
static void pa_leave(PyApp *a) {
	if (a->state == PA_RUNNING) {   /* (with the editor's text as it is: what was typed last, kept by the app's close) */
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"close\"", 13);
		if (a->ed_on) {
			int n;
			const char *t = ed_text(&n);
			json_put(&o, &ol, &oc, ",\"text\":", 8), json_quote(&o, &ol, &oc, t, (size_t)n);
		}
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o);
		free(o);
	}
	if (a->ed_on) ed_close(), a->ed_on = 0;
	a->screen->moves = 0, a->over = 0, a->sc_on = 0;
	a->screen->fingers = a->fingers = 0;
	a->capturing = 0;
	pa_media_leave(a);
	if (a->color_ref) warmth_ref(0, a->name);
	free(a->backdrop), a->backdrop = NULL;
	a->visible = 0, a->hidden_at = now_ms(), a->back_at = 0;
	if (a->state != PA_RUNNING) a->state = PA_OFF;
}
static void pa_resume(PyApp *a) {
	if (a->state != PA_RUNNING) return;
	unsigned f0 = a->frames;
	if (a->tpicking) {   /* (the time's card closed: sent if Done was tapped) */
		char b[96];
		a->tpicking = 0;
		if (a->tpick >= 0) {
			snprintf(b, sizeof(b), "{\"ev\":\"time\",\"id\":\"%.20s\",\"min\":%d}", a->tpick_id, a->tpick);
			pa_send_json(a, b);
		}
	}
	if (a->picking) {   /* (the month closed: the date, as it is now) */
		char b[64];
		a->picking = 0;
		snprintf(b, sizeof(b), "{\"ev\":\"date\",\"ymd\":\"%.10s\"}", a->pick);
		pa_send_json(a, b);
	}
	pa_send_json(a, "{\"ev\":\"show\"}");
	pa_wait(a, f0, PA_SYNC_MS);
}
static void pa_tick_screen(PyApp *a) {
	if (a->ed_on) ed_tick();
	if (a->sc_on && sc_app == a) scroller_tick(&pa_sc);
}
static void pa_flush(PyApp *a) {
	if (a->ed_on) ed_flush();
	if (a->sc_on && sc_app == a) scroller_tick(&pa_sc);
}
/* ---- Screen callbacks shared by every PyApp instance (dispatched via ui_active_screen()->ctx) ---- */
static PyApp *pa_cur_screen(void) {
	Screen *s = ui_active_screen();
	return s ? (PyApp *)s->ctx : NULL;
}
static void pa_s_enter(void) { PyApp *a = pa_cur_screen(); if (a) pa_enter(a); }
static void pa_s_draw(void) { PyApp *a = pa_cur_screen(); if (a) pa_draw(a); }
static void pa_s_event(const Ev *e) { PyApp *a = pa_cur_screen(); if (a) pa_event(a, e); }
static void pa_s_leave(void) { PyApp *a = pa_cur_screen(); if (a) pa_leave(a); }
static void pa_s_resume(void) { PyApp *a = pa_cur_screen(); if (a) pa_resume(a); }
static void pa_s_tick(void) { PyApp *a = pa_cur_screen(); if (a) pa_tick_screen(a); }
static void pa_s_flush(void) { PyApp *a = pa_cur_screen(); if (a) pa_flush(a); }

/* ---- the apps found: CYBERSLATE_DIR/pyapps/ID/ with a main.py is an app; its app.json (optional) says the rest ----------- */
int pa_id_ok(const char *s) {   /* a folder's name that is an app's id: a letter, then letters, digits, - _ (31 at most) */	size_t n = 0;
	if (!(*s >= 'a' && *s <= 'z')) return 0;
	for (; *s; s++, n++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
	return n < 32;   /* (so not ID.good, ID.caps, ID.face: on the Kindle they are in the same folder) */
}
static int mf_flag(const char *b, const jtok *t, const char *key, int def) {   /* 1, true: 1; 0, false: 0; not there: DEF */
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
	free(a->icon_ops), a->icon_ops = NULL;
	a->net = a->notile = a->online = a->sleep_face = a->sleep_sync = a->color_ref = a->nsw = a->last = a->util = 0;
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
		a->net = mf_flag(b, t, "net", 0), a->notile = !mf_flag(b, t, "tile", 1), a->online = mf_flag(b, t, "online", 0);
		a->sleep_face = mf_flag(b, t, "sleep", 0), a->sleep_sync = mf_flag(b, t, "sleep_sync", 0);
		a->color_ref = mf_flag(b, t, "color_ref", !strcmp(a->id, "photos") ? 1 : 0);
		a->last = !a->vibe && mf_flag(b, t, "last", 0), a->util = !a->vibe && mf_flag(b, t, "util", 0);
		if (a->util) {   /* "util": 2 places the tile in the Experiments folder */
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
			a->screen_obj = (Screen){.name = a->id, .enter = pa_s_enter, .draw = pa_s_draw, .event = pa_s_event,
						 .leave = pa_s_leave, .resume = pa_s_resume, .tick = pa_s_tick, .flush = pa_s_flush, .ctx = a};
			a->screen = &a->screen_obj;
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
	for (int i = 0; i < npa() && n < max; i++) {
		PyApp *a = PA[i];
		if (a->gone) continue;
		out[n++] = (PyRow){a->id, a->name, a->what, a->settings[0] ? a->settings : NULL, a->after, a->icon, a->icon_ops, a->net,
				   !a->notile, a->screen, a->vibe, a->last, a->icon_svg[0] ? a->icon_svg : NULL, a->making, a->unmade, a->util};
	}
	return n;
}
PyApp *pa_by_id(const char *id);Screen *pyapp_screen(const char *id) {   /* (cyberslate.h) app ID's Screen; NULL: not installed */
	PyApp *a = pa_by_id(id);
	return a ? a->screen : NULL;
}
int pa_grant(PyApp *a) {   /* its grant as it is now (SECRETS/grants/ID, the system's): 1 = it has one */	char p[800];
	snprintf(p, sizeof(p), "%s/grants/%s", secrets_dir(), a->id);
	a->keys[0] = a->key_host[0] = 0;
	cfg_get(p, "keys", a->keys, sizeof(a->keys));
	cfg_get(p, "host", a->key_host, sizeof(a->key_host));
	return a->keys[0] != 0;
}

/* `rossini shot quizme+qdeck`: a name past a Python app's is its own screen's (sent to it; slate's goto_NAME) */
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
	if (stack_has(s)) {   /* (open already: its screens go on in it) */
		if (top_base() == s) pyapp_open_at(s, names);
		else logm("pyapp %s: open under another screen: %s not opened", a->id, names);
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
int pyapp_power_stop(void) {
	PyApp *a = pa_by_screen(top());
	if (!a || a->state != PA_RUNNING || !pa_alive(a) || !a->capturing) return 0;
	pa_send_json(a, "{\"ev\":\"stop_capture\"}");
	return 1;
}
int pyapp_screen_is(const char *app_id, const char *screen_name) {
	PyApp *a = pa_by_screen(top());
	return a && a->state == PA_RUNNING && pa_alive(a) && !strcmp(a->id, app_id) && !strcmp(a->screen_name, screen_name);
}
int pyapp_headset_press(const char *app_id) {
	PyApp *a = pa_by_screen(top());
	if (!a || a->state != PA_RUNNING || !pa_alive(a) || strcmp(a->id, app_id) != 0) return 0;
	pa_send_json(a, "{\"ev\":\"headset_press\"}");
	return 1;
}

/* ---- sleep faces: an app using `slate.App(…, sleep=Face, sleep_sync=fn)` declares its capabilities at start
 * ({"c":"caps"} → CYBERSLATE_HOME/pyapps/ID.caps) and appears in Screensaver. On sleep, `rossini sleepscreen ID` launches
 * the app with {"mode":"sleep"} to render one frame and exit, saving its ops to pyapps/ID.face as a fallback if a
 * future render crashes or times out (if no saved face exists, the caller falls back to Today). On scheduled sleep
 * wakes, `rossini sleep-sync` runs {"mode":"sleep_sync"} first with Wi-Fi up so the face has fresh data. */
PyApp *pa_by_id(const char *id) {	for (int i = 0; id && i < npa(); i++)
		if (!PA[i]->gone && !strcmp(PA[i]->id, id)) return PA[i];
	return NULL;
}
static void caps_path(const char *id, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.caps", cs_home, id); }
static void caps_save(PyApp *a, int face, int sync, int bg) {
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
int pyapp_sleep_caps(const char *id) {   /* (cyberslate.h) 1: ID has a sleep face, |2 and its sleep sync; |4 a sync of its own */
	PyApp *a = pa_by_id(id);
	if (!a) { pyapp_rescan(); a = pa_by_id(id); }
	if (!a) return 0;
	char p[700], b[64] = "";
	caps_path(id, p, sizeof(p));
	if (read_file(p, b, sizeof(b)) > 0) {
		int face = strstr(b, "face=1") != NULL;
		return face | (face && strstr(b, "sync=1") ? 2 : 0) | (strstr(b, "bg=1") ? 4 : 0);
	}
	/* Cold-start fallback before the app has ever run: read declarative flags from app.json. */
	return (a->sleep_face ? 1 : 0) | ((a->sleep_face && a->sleep_sync) ? 2 : 0);
}
const char *pyapp_name(const char *id) { PyApp *a = pa_by_id(id); return a ? a->name : NULL; }
void pyapp_sleep_faces(const char **ids, int *n, int max) {   /* (cyberslate.h) the apps that offer a sleep face, PA[]'s order */
	*n = 0;
	for (int i = 0; i < npa() && *n < max; i++)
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
	frame_clear(a);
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
void pa_wait_end(PyApp *a, double ms) {   /* (its process gone, quit, or stopped after MS) */
	double end = now_ms() + ms;
	while (!quit && pa_alive(a) && now_ms() < end) {
		struct pollfd p = {a->h.rfd, POLLIN, 0};
		if (a->h.rfd >= 0 && poll(&p, 1, 100) > 0) pa_poll(a);
		else if (a->h.rfd < 0) break;
	}
	if (pa_alive(a)) pa_stop(a, "its sleep run went on too long");
}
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
		if (ok || !was || bad_ver(a) != was) break;   /* (marked bad just now: once more, which runs the good copy) */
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
 * The app may run sync while open; the system also triggers it on sleep wakes (`rossini sleep-sync` → pyapp_sync_wait)
 * and from C screens showing the app's data (pyapp_sync_now). While syncing, the app reports {"c":"sync_state"} so
 * header sync indicators animate. */
static int bg_maybe(const char *id) {   /* true if the app declares bg=1 or its caps file is missing / lacks a "bg="
					* entry (started once to report caps, exiting immediately if it has no sync) */
	char p[700], b[64] = "";
	caps_path(id, p, sizeof(p));
	return read_file(p, b, sizeof(b)) <= 0 || !strstr(b, "bg=") || strstr(b, "bg=1");
}
void pyapp_sync_ids(const char **ids, int *n, int max) {   /* (cyberslate.h) the apps with a sync of their own */
	*n = 0;
	for (int i = 0; i < npa() && *n < max; i++)
		if (!PA[i]->gone && bg_maybe(PA[i]->id)) ids[(*n)++] = PA[i]->id;
}
int pyapp_sync_wait(const char *id, double ms) {   /* (cyberslate.h) at a sleep's wake, no screen: 0 done, 1 failed, -1 none */
	PyApp *a = pa_by_id(id);
	if (!a || !bg_maybe(id)) return -1;
	int r = run_headless(a, PA_BG_SYNC, ms, "its sync (a sleep's wake)");
	return pyapp_sleep_caps(id) & 4 ? r : -1;   /* (it said it has none) */
}
void pyapp_sync_now(const char *id) {   /* (cyberslate.h) now: the running app is asked; else it runs with no screen, not waited for */
	PyApp *a = pa_by_id(id);
	if (!a || a->sync_busy) return;
	if (a->state == PA_RUNNING && pa_alive(a) && a->mode == PA_APP) { pa_send_json(a, "{\"ev\":\"sync\"}"); return; }
	if (!(pyapp_sleep_caps(id) & 4) || pa_alive(a)) return;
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
static void settings_keep(PyApp *a, const char *l, const jtok *t) {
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
				 * Read Along's picker, plus the app's default if absent from the current list */
		const char *vid, *vnm;
		int mine, have_def = !def[0] || !strcmp(def, "none");
		for (int k = 0; !have_def && studio_voice_at(k, &vid, &vnm, &mine); k++) have_def = !strcmp(vid, def);
		snprintf(vals[0], sizeof(vals[0]), "none"), snprintf(o->names[0], sizeof(o->names[0]), "No voice"), o->n = 1;
		if (!have_def) {   /* (next, with the app's name for it: "names"[0], else its id) */
			int e = kn >= 0 && t[kn].type == J_ARR ? json_at(t, kn, 0) : -1;
			snprintf(vals[1], sizeof(vals[0]), "%s", def), snprintf(o->names[1], sizeof(o->names[0]), "%s", def);
			if (e >= 0 && t[e].type == J_STR) json_str(b, t, e, o->names[1], sizeof(o->names[0]));
			o->n = 2;
		}
		for (int k = 0; o->n < PYSET_MAX && studio_voice_at(k, &vid, &vnm, &mine); k++) {
			snprintf(vals[o->n], sizeof(vals[0]), "%s", vid);
			snprintf(o->names[o->n], sizeof(o->names[0]), "%s%s", vnm, mine ? " (yours)" : "");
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
	for (int i = 0; i < npa(); i++)
		if (!PA[i]->gone && PA[i]->online) pyapp_sync_now(PA[i]->id);
}
void pyapp_piggyback(void) {   /* (cyberslate.h; piggyback.c) a phone's page is linked: the same apps sync, through it */
	for (int i = 0; i < npa(); i++)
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
				/* Mirror received EPUBs into CyberSlate's own books folder so Read Along & every app sees them without mixing into Amazon's documents/ */
				char bdir[700], bdst[1200], btmp[1220];
				book_write_dir(bdir, sizeof(bdir));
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
static void pa_localsend(PyApp *a, const char *l, const jtok *t) {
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

