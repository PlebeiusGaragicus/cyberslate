/*
 * models.c — the models the slate can ask: the list (`cyberslate agent-models`, kept in cache/models.txt), the
 * default every chat, call and app starts on, and the screen that chooses it (Settings › Providers, Apps › hold
 * Assistant).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "apps.h"
#include "cfg.h"
#include "cyberslate.h"
#include "helper.h"
#include "json.h"
#include "llm_core.h"
#include "net.h"
#include "ui.h"

static char cur_model[200], def_model[200];
static int configured(void) {
	char p[600];
	secret_path(p, sizeof(p), "llm.env");
	return exists(p);
}
static int online(void) { return wifi_online(); }
static char *slurp_max(const char *p, long max) {
	FILE *f = fopen(p, "rb");
	if (!f) return NULL;
	char *b = malloc((size_t)max + 1);
	size_t n = b ? fread(b, 1, (size_t)max, f) : 0;
	fclose(f);
	if (b) b[n] = 0;
	return b;
}
/* the default model (DEF; CUR the same: every chat starts on it); 0 = an endpoint is set up */
int llm_models(char *def, size_t dn, char *cur, size_t cn) {
	char p[600], url[512] = "";
	secret_path(p, sizeof(p), "llm.env");
	if (!cfg_get(p, "LLM_URL", url, sizeof(url))) cfg_get(p, "URL", url, sizeof(url));
	def[0] = 0;
	if (url[0]) studio_default_model(def, dn);
	snprintf(cur, cn, "%s", def);
	return url[0] && def[0] ? 0 : -1;
}
/* The list, as `cyberslate agent-models` gives it (shown at once from cache/models.txt), DEF_MODEL always in it. */
#define MD_ROW_H 84.0
#define MD_LIST_Y (HEADER_H + 60)
#define MD_PAGER_Y (DH - 74)
#define MD_PER ((int)((MD_PAGER_Y - MD_LIST_Y) / MD_ROW_H))
#define MD_MAX 64
enum { HOT_MD_ROW0 = 100 };
static char md_ids[MD_MAX][200], md_names[MD_MAX][160], md_msg[200];   /* (names: the list's, "" if it gives none) */
static int md_n, md_page, md_busy;
static long md_gen;
static void md_add(const char *id, const char *name) {
	if (!*id || md_n >= MD_MAX || llm_is_claude(id)) return;
	for (int i = 0; i < md_n; i++)
		if (!strcmp(md_ids[i], id)) {
			if (*name) snprintf(md_names[i], sizeof(md_names[0]), "%s", name);
			return;
		}
	snprintf(md_ids[md_n], sizeof(md_ids[0]), "%s", id);
	snprintf(md_names[md_n++], sizeof(md_names[0]), "%s", name);
}
static const char *md_label(int i) { return md_names[i][0] ? md_names[i] : md_ids[i]; }
/* `cyberslate agent-models`' lines: ID \t NAME \t CONTEXT \t EFFORTS \t DEFAULT (older caches: ID alone); def_model first */
static void md_load(const char *text) {
	md_n = 0;
	md_add(def_model, "");
	for (const char *p = text; p && *p;) {
		size_t l = strcspn(p, "\n"), il = strcspn(p, "\t\n");
		char id[200], name[160] = "";
		snprintf(id, sizeof(id), "%.*s", (int)(il < sizeof(id) - 1 ? il : sizeof(id) - 1), p);
		if (p[il] == '\t') {
			const char *n = p + il + 1;
			size_t nl = strcspn(n, "\t\n");
			snprintf(name, sizeof(name), "%.*s", (int)(nl < sizeof(name) - 1 ? nl : sizeof(name) - 1), n);
		}
		md_add(id, name);
		p += l + (p[l] == '\n');
	}
}
/* a list just came from the server, and the default chosen in the settings isn't in it (dropped or renamed there:
 * every answer would fail): the server's own default again */
static void default_checked(const char *list) {
	char cur[200];
	studio_chosen_default(cur, sizeof(cur));
	size_t n = strlen(cur);
	if (!n) return;
	for (const char *l = list; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, cur, n) && (l[n] == '\t' || l[n] == '\n' || !l[n])) return;
	studio_set_default("");
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	logm("models: the default model %s isn't on the server any more: the server's own default", cur);
}
static void md_listed(int st, const char *out, void *ctx) {
	if ((long)(intptr_t)ctx != md_gen) return;
	md_busy = 0;
	if (st == 0 && out && *out) {
		char p[640];
		snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
		write_file(p, out);
		default_checked(out);
		md_load(out), md_msg[0] = 0;
	} else if (st == 2) snprintf(md_msg, sizeof(md_msg), "Couldn't reach the server: its models as last listed.");   /* (the
		list kept as it is: agent-models' exit 2) */
	else snprintf(md_msg, sizeof(md_msg), "%.*s", (int)strcspn(out && *out ? out : "Couldn't get the list", "\n"),
			out && *out ? out : "Couldn't get the list");
	if (top() == &agent_models_screen) redraw(RD_FAST);
}
static void models_fetch(void) {   /* the cached list at once, the endpoint's in the background */
	md_msg[0] = 0;
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	char p[640], *cached;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	md_load(cached = slurp_max(p, 64 << 10));
	free(cached);
	md_gen++, md_busy = 0;
	if (!configured()) snprintf(md_msg, sizeof(md_msg), "No endpoint set up (llm.env, over SSH).");
	else if (!online()) snprintf(md_msg, sizeof(md_msg), "%s", wifi_off_say("No Wi-Fi: the list may be out of date."));
	else {
		char exe[700], cmd[800];
		sh_quote(exe, sizeof(exe), self_exe);
		snprintf(cmd, sizeof(cmd), "%s agent-models", exe);
		md_busy = 1;
		spawn(cmd, md_listed, (void *)(intptr_t)md_gen);
	}
}
/* (agent.h) Refresh cache/models.txt on demand when an app that needs models opens (Agent, Storytime), throttled to
 * at most once every 10 minutes instead of polling on a timer. Keeps model names, context sizes, and thinking efforts
 * current as the server's model list changes. */
void agent_models_refresh(void) {
	char p[640], exe[700], cmd[800];
	struct stat st;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (md_busy || !configured() || !online()) return;
	if (!stat(p, &st) && time(NULL) - st.st_mtime < 600) return;
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	sh_quote(exe, sizeof(exe), self_exe);
	snprintf(cmd, sizeof(cmd), "%s agent-models", exe);
	md_busy = 1;
	spawn(cmd, md_listed, (void *)(intptr_t)md_gen);
	logm("models: the models list asked for again");
}
static void models_enter(void) {
	md_page = 0;
	if (!md_busy) { models_fetch(); return; }
	char p[640], *cached;   /* (from the settings page: its fetch may still be on its way; the cached list as this screen lists it) */
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	md_load(cached = slurp_max(p, 64 << 10));
	free(cached);
}
static void models_draw(void) {
	clear_screen(WHITE);
	header("Default model", NULL, 0);
	text_box(SANS, 9.5, MARGIN, HEADER_H + 6, DW - 2 * MARGIN, 48, LEFT, DARK,
		 md_busy ? "Asking the server for its models…" : md_msg[0] ? md_msg
		 : "Your Studio's models: every chat, call and app starts on this one.");
	int first = md_page * MD_PER;
	for (int k = 0; k < MD_PER && first + k < md_n; k++) {
		const char *id = md_ids[first + k];
		double y = MD_LIST_Y + k * MD_ROW_H, cy = y + (MD_ROW_H - 6) / 2;
		int sel = !strcmp(id, def_model);
		ring(MARGIN + 22, cy, 16, 3, BLACK);
		if (sel) disc(MARGIN + 22, cy, 9, BLACK);
		double tx = MARGIN + 56, tw = DW - MARGIN - tx;
		text_box(sel ? SEMI : SANS, 11, tx, y, tw, MD_ROW_H - 6, LEFT, BLACK, md_label(first + k));
		hline(MARGIN, DW - MARGIN, y + MD_ROW_H - 3, 1, LIGHT);
		hot(HOT_MD_ROW0 + k, MARGIN - 10, y, DW - 2 * MARGIN + 20, MD_ROW_H - 6, 12);
	}
	int np = md_n ? (md_n + MD_PER - 1) / MD_PER : 1;
	if (np > 1) pager(MD_PAGER_Y, md_page, np);
}
static void models_event(const Ev *e) {
	int np = md_n ? (md_n + MD_PER - 1) / MD_PER : 1;
	if (pager_event(e, &md_page, np, PG_WRAP | PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	int i = md_page * MD_PER + e->hot - HOT_MD_ROW0;
	if (e->hot < HOT_MD_ROW0 || i >= md_n) return;
	studio_set_default(md_ids[i]);
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	logm("models: the default is %s", md_ids[i]);
	md_gen++, md_busy = 0;   /* (a late list is dropped) */
	pop();
}
void agent_default_model_open(void) { push(&agent_models_screen); }
Screen agent_models_screen = {.name = "models", .enter = models_enter, .draw = models_draw, .event = models_event};

/* `cyberslate agent-models`: Claude's (if it has a key) and the endpoint's models (GET …/v1/models), a line each */
int agent_models_main(int argc, char **argv) {
	(void)argc, (void)argv;
	char err[600] = "", url[600], hdr[700] = "Accept: application/json\r\n";
	/* Claude's models first, when claude.env has a key (ID NAME CONTEXT EFFORTS DEFAULT, as the endpoint's below) */
	char cp[600], ck[300];
	int nc = 0;
	secret_path(cp, sizeof(cp), "claude.env");
	if (cfg_get(cp, "ANTHROPIC_API_KEY", ck, sizeof(ck))) {
		static const char *CL[][3] = {{"claude-opus-5-5", "Claude Opus 5.5", "medium"}, {"claude-sonnet-5-5", "Claude Sonnet 5.5", "high"},
					      {"claude-haiku-5-5", "Claude Haiku 5.5", "medium"}, {"claude-fable-5-2", "Claude Fable 5.2", "high"}};
		for (int i = 0; i < 4; i++) printf("%s\t%s\t1000000\tlow,medium,high,xhigh,max\t%s\n", CL[i][0], CL[i][1], CL[i][2]), nc++;
		fflush(stdout);
	}
	char ep[512] = "", key[512] = "", lp[600];   /* (llm.env's endpoint: its models too, when there is one) */
	secret_path(lp, sizeof(lp), "llm.env");
	if (!cfg_get(lp, "LLM_URL", ep, sizeof(ep))) cfg_get(lp, "URL", ep, sizeof(ep));
	if (!cfg_get(lp, "API_KEY", key, sizeof(key))) cfg_get(lp, "KEY", key, sizeof(key));
	if (!ep[0]) {
		if (nc) return 0;
		printf("No endpoint set up: put LLM_URL, API_KEY and MODEL in llm.env (SSH: %s)\n", lp);
		return 1;
	}
	llm_oai_completions_url(ep, url, sizeof(url));
	char *cc = strstr(url, "/chat/completions");
	if (cc) snprintf(cc, sizeof(url) - (cc - url), "/models");
	if (key[0]) snprintf(hdr + strlen(hdr), sizeof(hdr) - strlen(hdr), "Authorization: Bearer %s\r\n", key);
	int status = 0, r;
	Http *h = http_get(url, hdr, 20000, &status, err, sizeof(err));
	/* (exit 2 when Claude is listed but Studio is unreachable, so callers keep their cached Studio model list) */
	if (!h) { if (nc) return 2; printf("Can't reach the endpoint: %s\n", err); return 1; }
	struct { char *s; size_t n, cap; } b = {0};
	static char buf[16384];
	while (b.n < (1 << 20) && (r = http_read(h, buf, sizeof(buf))) > 0) json_put(&b.s, &b.n, &b.cap, buf, (size_t)r);
	http_close(h);
	if (status != 200) { if (nc) return 2; printf("The endpoint answered %d\n", status); return 1; }
	int max = 16384;
	jtok *t = malloc(max * sizeof(jtok));
	int nt = b.s && t ? json_parse(b.s, b.n, t, max) : -1, d = nt > 0 ? json_get(b.s, t, 0, "data") : -1, n = 0;
	for (int i = 0; d >= 0 && t[d].type == J_ARR && i < t[d].size; i++) {   /* ID \t NAME \t CONTEXT \t EFFORTS \t DEFAULT */
		int e = json_at(t, d, i), id = e >= 0 && t[e].type == J_OBJ ? json_get(b.s, t, e, "id") : -1;
		char m[200], name[160] = "", efforts[120] = "", def[24] = "";
		if (id < 0 || t[id].type != J_STR || !json_str(b.s, t, id, m, sizeof(m))) continue;
		int k = json_get(b.s, t, e, "name");
		if (k >= 0 && t[k].type == J_STR) json_str(b.s, t, k, name, sizeof(name));
		k = json_get(b.s, t, e, "context");
		long ctx = k >= 0 && t[k].type == J_PRIM ? json_int(b.s, t, k) : 0;
		k = json_get(b.s, t, e, "thinking");   /* {"efforts": [...], "default": …}; null: it doesn't think; absent: unknown */
		if (k >= 0 && t[k].type == J_PRIM) snprintf(efforts, sizeof(efforts), "-");
		else if (k >= 0 && t[k].type == J_OBJ) {
			int ef = json_get(b.s, t, k, "efforts"), df = json_get(b.s, t, k, "default");
			for (int j = 0; ef >= 0 && t[ef].type == J_ARR && j < t[ef].size; j++) {
				int v = json_at(t, ef, j);
				char w[24];
				if (v < 0 || t[v].type != J_STR || !json_str(b.s, t, v, w, sizeof(w))) continue;
				if (strlen(efforts) + strlen(w) + 2 < sizeof(efforts))
					strcat(efforts, efforts[0] ? "," : ""), strcat(efforts, w);
			}
			if (df >= 0 && t[df].type == J_STR) json_str(b.s, t, df, def, sizeof(def));
		}
		k = json_get(b.s, t, e, "alias_of");   /* an alias ("default" → the model it stands for now): said in its name */
		if (k >= 0 && t[k].type == J_STR && name[0]) {
			char full[160];
			snprintf(full, sizeof(full), "%s: %s", m, name);
			snprintf(name, sizeof(name), "%s", full);
		}
		for (char *c = m; *c; c++)
			if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
		for (char *c = name; *c; c++)
			if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
		printf("%s\t%s\t%ld\t%s\t%s\n", m, name, ctx, efforts, def), n++;
	}
	free(t), free(b.s);
	if (!n && !nc) { printf("The endpoint listed no models\n"); return 1; }
	return n ? 0 : 2;
}

