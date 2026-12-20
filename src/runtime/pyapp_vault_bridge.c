/*
 * pyapp_vault_bridge.c — Cashu vault RPC, secure C screen bridge, offline receive AP, and Seeds watch server.
 */
#include "pyapp_internal.h"
#include "vault.h"

/* core-only manifest check for Cashu vault access ("vault": 1 in pyapps/ID/app.json — never vibe/) */
static int pa_vault(const char *id) {
	char p[800];
	static char b[64 * 1024];
	static jtok t[1024];
	snprintf(p, sizeof(p), "%s/pyapps/%s/app.json", env_or("CYBERSLATE_DIR", cs_dir), id);
	int n = read_file(p, b, sizeof(b));
	return n > 0 && json_parse(b, (size_t)n, t, 1024) > 0 && t[0].type == J_OBJ && pa_mf_flag(b, t, "vault", 0);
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
void pa_vault_cmd(PyApp *a, const char *l, const jtok *t) {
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
void pa_secure_cmd(PyApp *a, const char *l, const jtok *t) {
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
void pa_cashu_rx_stop(PyApp *a) {
	if (crx_owner != a && a) return;
	helper_stop(&crx_h);
	if (crx_want_ap) ownnet_onoff_for(0, "cashu");
	crx_want_ap = 0, crx_ap_sent = 0, crx_joined = 0, crx_lease_at = 0;
	crx_owner = NULL;
}
void pa_cashu_rx_start(PyApp *a, const char *l, const jtok *t) {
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
void pa_seeds_watch_stop(PyApp *a) {
	if (sw_owner != a && a) return;
	helper_stop(&sw_h);
	sw_owner = NULL;
	sw_ip[0] = 0, sw_tok[0] = 0, sw_port = 0;
}
void pa_seeds_watch_start(PyApp *a, const char *l, const jtok *t) {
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

void pa_vault_bridge_tick(void) {
	crx_check_ap();
	if (sw_owner && pa_alive(sw_owner)) keep_awake();
}
