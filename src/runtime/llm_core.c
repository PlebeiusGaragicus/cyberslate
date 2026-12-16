/*
 * llm_core.c — shared LLM provider resolution and tool schema conversion.
 */
#include <stdlib.h>
#include <string.h>

#include "agent.h"
#include "cfg.h"
#include "json.h"
#include "llm_core.h"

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
