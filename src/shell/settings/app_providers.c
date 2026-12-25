/*
 * app_providers.c — Settings › Providers: read-only view of the slate's AI endpoints and status. Addresses and keys
 * are configured in Web Config or over SSH.
 *
 *   YOUR AI SERVER   ABVStudio, self-hosted: its address (llm.env's LLM_URL, the host), its key (the last 4), whether
 *                    it answers (GET ORIGIN/health, no key sent: ABVStudio bans an address after five refused keys;
 *                    its answer says which model servers and audio services run), the default model (the Agent's
 *                    settings' choice, studio_default_model: a tap opens that choice), its models (a page of them)
 *   WHAT IT ANSWERS  the Agent and apps, transcription (voice.env's TRANSCRIBE_URL), voices (VOICE_URL), Storytime and
 *                    Photos: "this server" when on the same host, else that host
 *   OTHER PROVIDERS  Anthropic (claude.env): only a chat or build it is picked for, never a default; web search
 *                    (Tavily, search.env's key: sent by the system, read by no app)
 * Providers of other kinds (transcription, voices, images elsewhere) are not offered: a stub line says so.
 * In tools/shots.sh (SHOT_NOW set) every value is a fixed sample.
 */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "apps.h"
#include "call.h"
#include "cfg.h"
#include "llm_core.h"
#include "cyberslate.h"

#define DOT3 "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2"
enum { HOT_PV_DEFAULT = 10, HOT_PV_MODELS, HOT_PV_URL, HOT_PV_KEY, HOT_PV_CLAUDE, HOT_PV_SEARCH, HOT_PV_AHEAD };
enum { NROW = 14 };
static struct { const char *sec; char k[32], v[120]; int hot; } R[NROW];
static int nr;
static char host[200], origin[260], health[600];   /* health: /health's answer; "" not yet, "-" none */
static int checking;
static long gen;

static void add(const char *sec, const char *k, const char *v, int hot) {
	if (nr >= NROW) return;
	R[nr].sec = sec, R[nr].hot = hot;
	snprintf(R[nr].k, sizeof(R[nr].k), "%s", k);
	snprintf(R[nr].v, sizeof(R[nr].v), "%s", v && *v ? v : "\xe2\x80\x94");
	nr++;
}
static int env(const char *file, const char *key, char *v, size_t n) {
	char p[700];
	secret_path(p, sizeof(p), file);
	return cfg_get(p, key, v, n);
}
static void host_of(const char *url, char *o, size_t n) {   /* https://h:p/x → h:p */
	const char *s = strstr(url, "://");
	s = s ? s + 3 : url;
	snprintf(o, n, "%.*s", (int)strcspn(s, "/?#"), s);
}
static void key_label(const char *k, char *o, size_t n) {
	size_t l = strlen(k);
	if (!l) snprintf(o, n, "Not set");
	else snprintf(o, n, DOT3 "%s", k + (l > 4 ? l - 4 : 0));
}
/* a service's address: "this server" on the server's host, else its own host */
static void where(const char *url, const char *def, char *o, size_t n) {
	char h[200];
	host_of(url[0] ? url : def, h, sizeof(h));
	snprintf(o, n, "%s", !host[0] || !strcmp(h, host) ? "This server" : h);
}
static int said(const char *what) {   /* /health's "WHAT":true; -1: no answer to read */
	if (!health[0] || health[0] == '-') return -1;
	char k[64];
	snprintf(k, sizeof(k), "\"%s\":true", what);
	return strstr(health, k) != NULL;
}
static void with_health(char *v, size_t n, const char *what) {   /* "This server" + " · ready" / " · not running" */
	int s = said(what);
	if (s < 0) return;
	size_t l = strlen(v);
	snprintf(v + l, n - l, " \xc2\xb7 %s", s ? "ready" : "not running");
}
static void status(char *o, size_t n) {
	if (!origin[0]) { snprintf(o, n, "Not set up"); return; }
	if (checking) { snprintf(o, n, "Checking\xe2\x80\xa6"); return; }
	if (!health[0]) { snprintf(o, n, "%s", os_net_online() ? "Not checked" : "No Wi-Fi"); return; }
	if (health[0] == '-' || !strstr(health, "\"ok\":true")) { snprintf(o, n, "Doesn't answer"); return; }
	int up = 0, all = 0;   /* "llama_servers":{"qwen4":true,…}: the model servers it runs */
	const char *s = strstr(health, "\"llama_servers\":{");
	for (const char *e = s ? strchr(s, '}') : NULL, *q = s ? s + 17 : NULL; q && q < e; q++)
		if (*q == ':') all++, up += !strncmp(q + 1, "true", 4);
	if (all) snprintf(o, n, "Answers \xc2\xb7 %d of %d models up", up, all);
	else snprintf(o, n, "Answers");
}

/* the models list (cache/models.txt: ID \t NAME …): the Studio's alone, the alias "default" left out (its name says
 * which it is: "default: Qwen4 MoE") */
#define PM_MAX 48
static char pm_ids[PM_MAX][120], pm_names[PM_MAX][120], alias_of[120];
static int pm_n;
static void models_read(void) {
	char p[640];
	static char all[64 << 10];
	pm_n = 0, alias_of[0] = 0;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (read_file(p, all, sizeof(all)) <= 0) all[0] = 0;
	for (char *ln = all; *ln;) {
		char *e = ln + strcspn(ln, "\n"), *nx = *e ? e + 1 : e, *nm = "";
		*e = 0;
		char *tb = strchr(ln, '\t');
		if (tb) *tb = 0, nm = tb + 1, nm[strcspn(nm, "\t")] = 0;
		if (!strcmp(ln, "default")) snprintf(alias_of, sizeof(alias_of), "%s", !strncmp(nm, "default: ", 9) ? nm + 9 : "");
		else if (*ln && !llm_is_claude(ln) && pm_n < PM_MAX) {
			snprintf(pm_ids[pm_n], sizeof(pm_ids[0]), "%s", ln);
			snprintf(pm_names[pm_n++], sizeof(pm_names[0]), "%s", *nm ? nm : ln);
		}
		ln = nx;
	}
}
static int is_default(int i) {   /* the model new chats start on */
	char d[200];
	studio_default_model(d, sizeof(d));
	return strcmp(d, "default") ? !strcmp(pm_ids[i], d) : alias_of[0] && !strcmp(pm_names[i], alias_of);
}
static void default_label(char *o, size_t n) {
	char d[200];
	studio_default_model(d, sizeof(d));
	for (int i = 0; i < pm_n; i++)
		if (is_default(i)) { snprintf(o, n, "%s", pm_names[i]); return; }
	snprintf(o, n, "%s", strcmp(d, "default") ? d : "The server's own");
}

static void gather(void) {
	char u[600] = "", v[160], k[300] = "", w[200];
	nr = 0;
	models_read();
	if (getenv("SHOT_NOW")) {   /* (the screenshots' sample) */
		const char *S = "YOUR AI SERVER \xc2\xb7 ABVSTUDIO", *A = "WHAT IT ANSWERS", *O = "OTHER PROVIDERS";
		add(S, "Address", "studio.example.net", 0), add(S, "Key", DOT3 "7f3a", 0);
		add(S, "Status", "Answers \xc2\xb7 3 of 3 models up", 0), add(S, "Default model", "Qwen4 MoE", HOT_PV_DEFAULT);
		snprintf(v, sizeof(v), "%d", pm_n ? pm_n : 4);
		add(S, "Models", v, HOT_PV_MODELS), add(S, "Reads as you talk", "Off", HOT_PV_AHEAD);
		add(A, "Agent and apps", "This server", 0), add(A, "Transcription", "This server \xc2\xb7 ready", 0);
		add(A, "Voices", "This server \xc2\xb7 ready", 0), add(A, "Storytime, Photos", "This server", 0);
		add(O, "Anthropic", DOT3 "c41d \xc2\xb7 picked per chat", 0), add(O, "Web search", "Tavily \xc2\xb7 key set", 0);
		return;
	}
	const char *S = "YOUR AI SERVER \xc2\xb7 ABVSTUDIO", *A = "WHAT IT ANSWERS", *O = "OTHER PROVIDERS";
	if (!env("llm.env", "LLM_URL", u, sizeof(u))) env("llm.env", "URL", u, sizeof(u));
	if (!env("llm.env", "API_KEY", k, sizeof(k))) env("llm.env", "KEY", k, sizeof(k));
	host_of(u, host, sizeof(host));
	origin[0] = 0;
	if (u[0]) {
		const char *s = strstr(u, "://");
		snprintf(origin, sizeof(origin), "%.*s%s", s ? (int)(s - u) + 3 : 0, u, host);
	}
	add(S, "Address", host[0] ? host : "Not set up", HOT_PV_URL);
	key_label(k, v, sizeof(v)), add(S, "Key", v, HOT_PV_KEY);
	status(v, sizeof(v)), add(S, "Status", v, 0);
	default_label(v, sizeof(v)), add(S, "Default model", v, HOT_PV_DEFAULT);
	if (pm_n) snprintf(v, sizeof(v), "%d", pm_n);
	else snprintf(v, sizeof(v), "None listed yet");
	add(S, "Models", v, pm_n ? HOT_PV_MODELS : 0);
	add(S, "Reads as you talk", call_reads_ahead() ? "On" : "Off", HOT_PV_AHEAD);   /* (a spoken turn's words, as they are said: call.h) */
	add(A, "Agent and apps", host[0] ? "This server" : "", 0);
	w[0] = 0, env("voice.env", "TRANSCRIBE_URL", w, sizeof(w));
	where(w, "https://api.abvstudio.net/v1/audio/transcriptions", v, sizeof(v)), with_health(v, sizeof(v), "transcription");
	add(A, "Transcription", v, 0);
	w[0] = 0, env("voice.env", "VOICE_URL", w, sizeof(w));
	where(w, "https://api.abvstudio.net/v1/audio/speech", v, sizeof(v)), with_health(v, sizeof(v), "speech");
	add(A, "Voices", v, 0);
	w[0] = 0;
	if (!env("photos.env", "PHOTOS_URL", w, sizeof(w))) env("storytime.env", "STORY_URL", w, sizeof(w));
	where(w, "https://api.abvstudio.net/storytime", v, sizeof(v)), add(A, "Storytime, Photos", v, 0);
	k[0] = 0, env("claude.env", "ANTHROPIC_API_KEY", k, sizeof(k));
	if (k[0]) key_label(k, w, sizeof(w)), snprintf(v, sizeof(v), "%s \xc2\xb7 picked per chat", w);
	else snprintf(v, sizeof(v), "Not set up");
	add(O, "Anthropic", v, HOT_PV_CLAUDE);
	k[0] = 0, env("search.env", "TAVILY_API_KEY", k, sizeof(k));
	add(O, "Web search", k[0] ? "Tavily \xc2\xb7 key set" : "Not set up", HOT_PV_SEARCH);
}

static void health_done(int st, const char *out, void *ctx) {
	if ((long)(intptr_t)ctx != gen) return;
	checking = 0;
	snprintf(health, sizeof(health), "%s", st == 0 && out && strchr(out, '{') ? out : "-");
	logm("providers: %s/health: %s", origin, health[0] == '-' ? "no answer" : "answered");
	gather();
	if (top() == &providers_screen) redraw(RD_FAST);
}
static void health_check(void) {   /* GET ORIGIN/health, no key (never a request with the key just to look) */
	char q[300], cmd[560];
	gen++, checking = 0, health[0] = 0;
	if (getenv("SHOT_NOW") || !origin[0] || !os_net_online()) return;
	sh_quote(q, sizeof(q), origin);
	snprintf(cmd, sizeof(cmd), "(command -v curl >/dev/null 2>&1 && curl -s -m 8 %s/health || wget -qO- -T 8 %s/health) 2>/dev/null", q, q);
	checking = 1;
	spawn(cmd, health_done, (void *)(intptr_t)gen);
}

static int save_env(const char *file, const char *key, const char *val) {
	char p[700];
	secret_path(p, sizeof(p), file);
	if (cfg_set(p, key, val) != 0) return -1;
	chmod(p, 0600);
	return 0;
}
static int hex_val(char c) {
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
static int query_param(const char *q, const char *name, char *out, size_t n) {
	size_t nl = strlen(name);
	out[0] = 0;
	for (const char *p = q; p && *p;) {
		const char *amp = strchr(p, '&');
		size_t seg = amp ? (size_t)(amp - p) : strlen(p);
		if (seg > nl && !strncmp(p, name, nl) && p[nl] == '=') {
			size_t k = 0;
			for (size_t i = nl + 1; i < seg && k + 1 < n; i++) {
				if (p[i] == '%' && i + 2 < seg && hex_val(p[i + 1]) >= 0 && hex_val(p[i + 2]) >= 0) {
					out[k++] = (char)((hex_val(p[i + 1]) << 4) | hex_val(p[i + 2]));
					i += 2;
				} else if (p[i] == '+') out[k++] = ' ';
				else out[k++] = p[i];
			}
			out[k] = 0;
			return 1;
		}
		p = amp ? amp + 1 : NULL;
	}
	return 0;
}
static void normalize_llm_url(const char *in, char *out, size_t n) {
	if (!in || !*in) { out[0] = 0; return; }
	char tmp[520];
	if (!strstr(in, "://")) snprintf(tmp, sizeof(tmp), "https://%s", in);
	else snprintf(tmp, sizeof(tmp), "%s", in);
	size_t l = strlen(tmp);
	while (l > 1 && tmp[l - 1] == '/') tmp[--l] = 0;
	const char *after = strstr(tmp, "://");
	if (after && !strchr(after + 3, '/')) snprintf(out, n, "%s/v1/chat/completions", tmp);
	else snprintf(out, n, "%s", tmp);
}
static void grant_add_studio_host(const char *url) {
	char hp[200], h[200], gdir[700];
	if (!url || !*url) return;
	host_of(url, hp, sizeof(hp));
	snprintf(h, sizeof(h), "%.*s", (int)strcspn(hp, ":"), hp);
	if (!h[0] || !strcasecmp(h, "api.abvstudio.net") || strpbrk(h, " \t\r\n/")) return;
	snprintf(gdir, sizeof(gdir), "%s/grants", secrets_dir());
	DIR *d = opendir(gdir);
	if (!d) return;
	for (struct dirent *e; (e = readdir(d));) {
		if (e->d_name[0] == '.') continue;
		char gp[800], cur[400] = "", upd[520];
		snprintf(gp, sizeof(gp), "%s/%s", gdir, e->d_name);
		if (!cfg_get(gp, "host", cur, sizeof(cur)) || !strstr(cur, "api.abvstudio.net")) continue;
		int listed = 0;
		size_t hl = strlen(h);
		for (const char *k = cur; *k;) {
			while (*k == ' ') k++;
			size_t l = strcspn(k, " ");
			if (l == hl && !strncasecmp(k, h, l)) { listed = 1; break; }
			k += l;
		}
		if (!listed && strlen(cur) + 1 + hl + 1 < sizeof(upd)) {
			snprintf(upd, sizeof(upd), "%s %s", cur, h);
			cfg_set(gp, "host", upd);
		}
	}
	closedir(d);
}
static void save_abv_key(const char *v);
static void save_abv_url(const char *v) {
	if (!v || !*v) return;
	if (!strncmp(v, "abvpair1", 8) || strstr(v, "#join=")) { save_abv_key(v); return; }
	char u[600];
	if (!strcmp(v, "-")) u[0] = 0;
	else normalize_llm_url(v, u, sizeof(u));
	if (save_env("llm.env", "LLM_URL", u) == 0) {
		if (u[0]) grant_add_studio_host(u);
		gather();
		health_check();
		gather();
		toast(u[0] ? "Studio address saved" : "Studio address cleared");
	}
}
static void save_abv_key(const char *v) {
	if (!v || !*v) return;
	if (!strcmp(v, "-")) {
		if (save_env("llm.env", "API_KEY", "") == 0) gather(), toast("ABVStudio key cleared");
		return;
	}
	if (strstr(v, "#join=")) {
		toast("That's a web sign-in link. Open it on your phone/computer, create an API key in Settings, then LocalSend the key here.");
		return;
	}
	if (!strncmp(v, "abvpair1?", 9)) {
		char u[520], k[320], m[160], nu[600];
		int ok = 0;
		if (query_param(v + 9, "url", u, sizeof(u)) && u[0]) {
			normalize_llm_url(u, nu, sizeof(nu));
			if (save_env("llm.env", "LLM_URL", nu) == 0) { grant_add_studio_host(nu); ok = 1; }
		}
		if (query_param(v + 9, "key", k, sizeof(k)) && k[0]) {
			if (save_env("llm.env", "API_KEY", k) == 0) ok = 1;
		}
		if (query_param(v + 9, "model", m, sizeof(m)) && m[0]) save_env("llm.env", "MODEL", m);
		memset(k, 0, sizeof(k));
		gather();
		health_check();
		gather();
		toast(ok ? "ABVStudio paired" : "Couldn't read pairing link");
		return;
	}
	if (save_env("llm.env", "API_KEY", v) == 0) {
		char cur[200] = "";
		if (!env("llm.env", "LLM_URL", cur, sizeof(cur)) && !env("llm.env", "URL", cur, sizeof(cur)))
			save_env("llm.env", "LLM_URL", "https://api.abvstudio.net/v1/chat/completions");
		gather();
		health_check();
		gather();
		toast("ABVStudio key saved");
	}
}
static void save_claude_key(const char *v) {
	if (!v || !*v) return;
	const char *val = strcmp(v, "-") ? v : "";
	if (save_env("claude.env", "ANTHROPIC_API_KEY", val) == 0)
		gather(), toast(val[0] ? "Anthropic key saved" : "Anthropic key cleared");
}
static void save_search_key(const char *v) {
	if (!v || !*v) return;
	const char *val = strcmp(v, "-") ? v : "";
	if (save_env("search.env", "TAVILY_API_KEY", val) == 0)
		gather(), toast(val[0] ? "Tavily key saved" : "Tavily key cleared");
}

#define ROW_H 52.0
#define KEY_W 262.0
static void providers_draw(void) {
	clear_screen(WHITE);
	header("Providers", NULL, 0);
	int two = DW > 900;
	double y0 = HEADER_H + 6, w = two ? (DW - 2 * MARGIN - 36) / 2.0 : (DW - 2 * MARGIN);
	double kw = two ? 204.0 : KEY_W;
	double cy[2] = {y0, y0};
	const char *sec[2] = {NULL, NULL};
	for (int i = 0; i < nr; i++) {
		int col = (two && strncmp(R[i].sec, "YOUR AI SERVER", 14) != 0) ? 1 : 0;
		double x = col ? (DW - MARGIN - w) : MARGIN;
		if (!sec[col] || strcmp(sec[col], R[i].sec)) {
			sec[col] = R[i].sec;
			double pw = i == 0 ? text_w(SEMI, 8.2, "Self-hosted") + 24 : 0;
			char shdr[64];
			snprintf(shdr, sizeof(shdr), "%s", sec[col]);
			fit_text(shdr, sizeof(shdr), SEMI, 8.8, w - (pw > 0 ? pw + 10 : 0));
			text_box(SEMI, 8.8, x, cy[col] + 10, w - (pw > 0 ? pw + 10 : 0), 38, LEFT, DARK, shdr);
			if (i == 0) {
				round_frame(x + w - pw, cy[col] + 15, pw, 28, 14, 2, BLACK);
				text_box(SEMI, 8.2, x + w - pw, cy[col] + 15, pw, 28, CENTRE, BLACK, "Self-hosted");
			}
			hline(x, x + w, cy[col] + 50, 1.5, LIGHT);
			cy[col] += 52;
		}
		double rkw = two ? (text_w(SEMI, 9.8, R[i].k) + 14.0) : kw;
		text_box(SEMI, 9.8, x, cy[col], rkw, ROW_H, LEFT, BLACK, R[i].k);
		char vv[120];
		double vw = w - rkw - (R[i].hot ? 26 : 0);
		snprintf(vv, sizeof(vv), "%s", R[i].v);
		fit_text(vv, sizeof(vv), SANS, 9.6, vw);
		text_box(SANS, 9.6, x + rkw, cy[col], vw, ROW_H, RIGHT, DARK, vv);
		if (R[i].hot) {
			text_box(SEMI, 12.5, x, cy[col], w, ROW_H, RIGHT, BLACK, "\xe2\x80\xba");
			hot(R[i].hot, x - 8, cy[col] + 2, w + 16, ROW_H - 4, 12);
		}
		hline(x, x + w, cy[col] + ROW_H, 1.5, LIGHT);
		cy[col] += ROW_H + 2;
	}
	double fy = two ? (DH - 68) : ((cy[0] > cy[1] ? cy[0] : cy[1]) + 16);
	text_wrap(SANS, 9, MARGIN, fy, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  getenv("SHOT_NOW")
			  ? "Every AI feature uses your server. Another provider answers only a chat you pick it for. Providers of other "
			    "kinds (transcription, voices, images) aren't offered yet. Addresses and keys: Settings \xe2\x80\xba Web Config."
			  : "Tap Address, Key, Anthropic, or Web search to edit or paste via LocalSend. Every AI feature uses your server; "
			    "full settings are also in Settings \xe2\x80\xba Web Config.");
}
static void providers_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_PV_DEFAULT) agent_default_model_open();
	else if (e->hot == HOT_PV_MODELS) push(&providers_models_screen);
	else if (e->hot == HOT_PV_AHEAD) call_read_ahead(!call_reads_ahead()), gather(), redraw(RD_FAST);
	else if (e->hot == HOT_PV_URL) {
		char cur[520] = "";
		if (!env("llm.env", "LLM_URL", cur, sizeof(cur))) env("llm.env", "URL", cur, sizeof(cur));
		apps_field("ABVStudio URL", "Server URL (tap Paste via LocalSend to send from phone or computer; '-' clears).", cur, save_abv_url);
	} else if (e->hot == HOT_PV_KEY) {
		apps_field("ABVStudio key", "Type or tap Paste via LocalSend to send your API key (or pairing link). '-' clears.", "", save_abv_key);
	} else if (e->hot == HOT_PV_CLAUDE) {
		apps_field("Anthropic key", "Type or tap Paste via LocalSend to send your Anthropic key. '-' clears.", "", save_claude_key);
	} else if (e->hot == HOT_PV_SEARCH) {
		apps_field("Tavily key", "Type or tap Paste via LocalSend to send your web search key. '-' clears.", "", save_search_key);
	}
}
static void providers_enter(void) {
	gather();
	health_check();
	gather();   /* (Status: Checking…) */
}
static void providers_resume(void) { gather(); }   /* (back from the Default model: its choice) */
Screen providers_screen = {.name = "providers", .enter = providers_enter, .draw = providers_draw, .event = providers_event,
			   .resume = providers_resume};

/* ---- its models, a page at a time ------------------------------------------------------------------------------- */
#define PM_ROW 76.0
#define PM_Y (HEADER_H + 64)
#define PM_PAGER_Y (DH - 74)
#define PM_PER ((int)((PM_PAGER_Y - PM_Y) / PM_ROW))
static int pm_page;
static void pm_draw(void) {
	clear_screen(WHITE);
	header("Your server's models", NULL, 0);
	double w = DW - 2 * MARGIN;
	text_box(SANS, 9.5, MARGIN, HEADER_H + 6, w, 48, LEFT, DARK, "As it lists them. New chats start on the default.");
	for (int k = 0; k < PM_PER && pm_page * PM_PER + k < pm_n; k++) {
		int i = pm_page * PM_PER + k;
		double y = PM_Y + k * PM_ROW, tw = w;
		if (is_default(i)) {
			text_box(SANS, 9, MARGIN, y, w, PM_ROW / 2 + 6, RIGHT, GRAY, "default");
			tw -= text_w(SANS, 9, "default") + 16;
		}
		text_box(SEMI, 11, MARGIN, y + 2, tw, PM_ROW / 2, LEFT, BLACK, pm_names[i]);
		text_box(SANS, 8.5, MARGIN, y + PM_ROW / 2 - 2, w, PM_ROW / 2 - 4, LEFT, GRAY, pm_ids[i]);
		hline(MARGIN, DW - MARGIN, y + PM_ROW - 2, 1, LIGHT);
	}
	int np = pm_n ? (pm_n + PM_PER - 1) / PM_PER : 1;
	pager(PM_PAGER_Y, pm_page, np);
}
static void pm_event(const Ev *e) {
	int np = pm_n ? (pm_n + PM_PER - 1) / PM_PER : 1;
	if (pager_event(e, &pm_page, np, PG_WRAP | PG_POP)) return;
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
static void pm_enter(void) { pm_page = 0, models_read(); }
Screen providers_models_screen = {.name = "providers_models", .enter = pm_enter, .draw = pm_draw, .event = pm_event};

/* the tile: a server, two stacked units with their lights */
void icon_providers(double cx, double cy, double s, int g) {
	double w = s * 0.62, h = s * 0.24, t = s * 0.05;
	for (int k = 0; k < 2; k++) {
		double y = cy - h - s * 0.03 + k * (h + s * 0.06);
		round_frame(cx - w / 2, y, w, h, s * 0.05, t, g);
		disc(cx - w / 2 + s * 0.11, y + h / 2, s * 0.035, g);
		hline(cx + s * 0.02, cx + w / 2 - s * 0.09, y + h / 2, t, g);
	}
}
