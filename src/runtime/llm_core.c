/*
 * llm_core.c — shared LLM provider resolution, the models' list (cache/models.txt) and their thinking efforts, the
 * Studio's default model, and tool schema conversion. Nothing here is the Agent's: llm_stream.c and call.c use it too.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "agent.h"
#include "cfg.h"
#include "json.h"
#include "llm_core.h"
#include "ui.h"

int llm_resolve_endpoint(const char *model, LlmEndpoint *ep, char *err, size_t errn) {
	char p[600], v[1200];
	memset(ep, 0, sizeof(*ep));
	ep->context = 128000;
	if (llm_is_claude(model)) {
		ep->claude = 1, ep->context = 1000000;
		snprintf(ep->model, sizeof(ep->model), "%s", model);
		secret_path(p, sizeof(p), "claude.env");
		cfg_get(p, "ANTHROPIC_API_KEY", ep->key, sizeof(ep->key));
		if (!cfg_get(p, "ANTHROPIC_URL", ep->url, sizeof(ep->url)))
			snprintf(ep->url, sizeof(ep->url), "%s", LLM_CLAUDE_URL);
		if (!ep->key[0]) {
			if (err && errn) snprintf(err, errn, "Claude needs a key: ANTHROPIC_API_KEY in claude.env");
			return -1;
		}
		return 0;
	}
	secret_path(p, sizeof(p), "llm.env");
	static const char *URLS[] = {"URL", "LLM_URL"}, *KEYS[] = {"KEY", "API_KEY"};
	for (int i = 0; i < 2; i++) {
		if (cfg_get(p, URLS[i], v, sizeof(v))) snprintf(ep->url, sizeof(ep->url), "%s", v);
		if (cfg_get(p, KEYS[i], v, sizeof(v))) snprintf(ep->key, sizeof(ep->key), "%s", v);
	}
	if (cfg_get(p, "CONTEXT", v, sizeof(v)) && atol(v) > 0) ep->context = atol(v);
	if (!ep->url[0]) {
		if (err && errn) snprintf(err, errn, "No endpoint set up: llm.env needs LLM_URL");
		return -1;
	}
	if (model && model[0]) snprintf(ep->model, sizeof(ep->model), "%s", model);
	else studio_default_model(ep->model, sizeof(ep->model));
	char raw[512];
	snprintf(raw, sizeof(raw), "%s", ep->url);
	llm_oai_completions_url(raw, ep->url, sizeof(ep->url));
	return 0;
}

char *llm_tools_to_openai(const char *claude) {
	int max = 8192;
	jtok *t = malloc(sizeof(jtok) * (size_t)max);
	int nt = t ? json_parse(claude, strlen(claude), t, max) : -1;
	if (nt <= 0 || t[0].type != J_ARR) { free(t); return NULL; }
	size_t cap = strlen(claude) * 2 + 64, n = 0;
	char *o = malloc(cap);
	if (!o) { free(t); return NULL; }
	n += (size_t)snprintf(o, cap, "[");
	for (int i = 0; i < t[0].size; i++) {
		int e = json_at(t, 0, i), nm = e >= 0 ? json_get(claude, t, e, "name") : -1;
		int d = e >= 0 ? json_get(claude, t, e, "description") : -1, pa = e >= 0 ? json_get(claude, t, e, "input_schema") : -1;
		if (nm < 0 || pa < 0) continue;
		n += (size_t)snprintf(o + n, cap - n, "%s{\"type\":\"function\",\"function\":{\"name\":\"%.*s\"",
				      n > 1 ? "," : "", t[nm].end - t[nm].start, claude + t[nm].start);
		if (d >= 0) n += (size_t)snprintf(o + n, cap - n, ",\"description\":\"%.*s\"", t[d].end - t[d].start, claude + t[d].start);
		n += (size_t)snprintf(o + n, cap - n, ",\"parameters\":%.*s}}", t[pa].end - t[pa].start, claude + t[pa].start);
		if (n >= cap) { free(o), free(t); return NULL; }
	}
	snprintf(o + n, cap - n, "]");
	free(t);
	return o;
}

/* ---- thinking efforts (OpenAI's reasoning_effort values, lowest first) ---- */
const char *const LLM_EFFORT_NAMES[7] = {"none", "minimal", "low", "medium", "high", "xhigh", "max"};   /* (max: Claude's) */
#define EFFORT_NAMES LLM_EFFORT_NAMES
int llm_effort_rank(const char *e) {   /* -1: unknown ("off" accepted as legacy alias for "none") */
	if (!strcmp(e, "off")) return 0;
	for (int i = 0; i < 7; i++)
		if (!strcmp(e, EFFORT_NAMES[i])) return i;
	return -1;
}
/* CHOICE as model M takes it: one of its efforts, the nearest (thinking asked for stays on if it can); CHOICE itself
 * when the list doesn't say; "" for a model that doesn't think */
const char *llm_effort_for(const LlmModel *m, const char *choice) {
	static char out[16];
	int want = llm_effort_rank(choice);
	if (want < 0) want = 0;
	if (m->thinks == 0) return "";
	if (m->thinks < 0) return EFFORT_NAMES[want];
	int bd = 999;
	out[0] = 0;
	for (const char *p = m->efforts; *p;) {
		size_t l = strcspn(p, ",");
		char w[16];
		snprintf(w, sizeof(w), "%.*s", (int)l, p);
		int r = llm_effort_rank(w), d = r > want ? r - want : want - r;
		if (r >= 0) {
			if (want > 1 && r <= 1) d += 50;
			if (d < bd || (d == bd && r > want)) bd = d, snprintf(out, sizeof(out), "%s", w);
		}
		p += l + (p[l] == ',');
	}
	return out[0] ? out : EFFORT_NAMES[want];
}

/* look up ID in cache/models.txt (`rossini agent-models`: ID \t NAME \t CONTEXT \t EFFORTS \t DEFAULT; older caches
 * may hold ID alone); returns 0 if not listed */
int llm_model_meta(const char *id, LlmModel *m) {
	memset(m, 0, sizeof(*m));
	m->thinks = -1;
	char p[600];
	static char all[64 << 10];
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (read_file(p, all, sizeof(all)) <= 0) return 0;
	int found = 0;
	for (char *l = all; *l && !found;) {
		char *e = l + strcspn(l, "\n"), save = *e;
		*e = 0;
		char *f[5] = {l, "", "", "", ""};
		for (int i = 1; i < 5; i++) {
			char *t = strchr(f[i - 1], '\t');
			if (!t) break;
			*t = 0, f[i] = t + 1;
		}
		if (!strcmp(f[0], id)) {
			found = 1;
			snprintf(m->name, sizeof(m->name), "%s", f[1]);
			m->context = atol(f[2]);
			if (!strcmp(f[3], "-")) m->thinks = 0;
			else if (f[3][0]) m->thinks = 1, snprintf(m->efforts, sizeof(m->efforts), "%s", f[3]);
			snprintf(m->def, sizeof(m->def), "%s", f[4]);
		}
		*e = save;
		l = *e ? e + 1 : e;
	}
	return found;
}

/* (agent.h) Studio default model used by every new chat, call, and app request: config/default_model (Studio models
 * only, never Claude), else llm.env's MODEL (also non-Claude), else the server's "default" alias. */
static int studio_id_ok(const char *m) {
	if (!m || !*m || llm_is_claude(m) || strlen(m) >= 160) return 0;
	for (; *m; m++)
		if (!((*m >= 'a' && *m <= 'z') || (*m >= 'A' && *m <= 'Z') || (*m >= '0' && *m <= '9') || strchr("_.:/-", *m))) return 0;
	return 1;
}
static void default_path(char *p, size_t n) { snprintf(p, n, "%s/config/default_model", cs_home); }
void studio_chosen_default(char *o, size_t n) {   /* config/default_model's, "" when none (or not one of the Studio's) */
	char p[600], v[200] = "";
	default_path(p, sizeof(p));
	if (read_file(p, v, sizeof(v)) > 0) v[strcspn(v, "\r\n")] = 0;
	snprintf(o, n, "%s", studio_id_ok(v) ? v : "");
}
void studio_default_model(char *o, size_t n) {
	char p[600], v[200] = "";
	studio_chosen_default(v, sizeof(v));
	if (!v[0]) {
		secret_path(p, sizeof(p), "llm.env");
		if (!cfg_get(p, "MODEL", v, sizeof(v)) || !studio_id_ok(v)) v[0] = 0;
	}
	snprintf(o, n, "%s", v[0] ? v : "default");
}
int studio_set_default(const char *id) {   /* "" or "default": the server's own; Claude's: refused (-1) */
	char p[600];
	default_path(p, sizeof(p));
	if (!id || !*id || !strcmp(id, "default")) { unlink(p); return 0; }
	if (!studio_id_ok(id)) return -1;
	return write_file(p, id);
}

