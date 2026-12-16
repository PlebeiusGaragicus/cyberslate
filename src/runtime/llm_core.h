/*
 * llm_core.h — shared LLM provider detection, endpoint resolution, Anthropic API constants,
 * model-ID validation, and Claude -> OpenAI tool schema translation.
 *
 * Inline helpers are safe for standalone glibc helpers (no stdio globals).
 */
#ifndef CYBERSLATE_LLM_CORE_H
#define CYBERSLATE_LLM_CORE_H
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define LLM_CLAUDE_URL "https://api.anthropic.com/v1/messages"
#define LLM_ANTHROPIC_VERSION "2026-10-21"
#define LLM_ANTHROPIC_BETA "server-side-fallback-2026-07-01"

static inline int llm_is_claude(const char *model) {
	return model && strncmp(model, "claude-", 7) == 0;
}

static inline int llm_model_id_ok(const char *m) {
	if (!m || !*m || strlen(m) >= 64) return 0;
	for (; *m; m++)
		if (!((*m >= 'a' && *m <= 'z') || (*m >= 'A' && *m <= 'Z') || (*m >= '0' && *m <= '9') || strchr("_.:/-", *m)))
			return 0;
	return 1;
}

static inline void llm_oai_completions_url(const char *base, char *out, size_t n) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", base ? base : "");
	size_t l = strlen(tmp);
	while (l && tmp[l - 1] == '/') tmp[--l] = 0;
	if (strstr(tmp, "/chat/completions")) snprintf(out, n, "%s", tmp);
	else if (l >= 3 && !strcmp(tmp + l - 3, "/v1")) snprintf(out, n, "%s/chat/completions", tmp);
	else snprintf(out, n, "%s/v1/chat/completions", tmp);
}

#ifndef CYBERSLATE_HELPER_ONLY
typedef struct {
	int claude;
	char url[512], key[512], model[200];
	long context;
} LlmEndpoint;

/* Resolve provider URL, API key, model, and default context from claude.env or llm.env. 0 on success. */
int llm_resolve_endpoint(const char *model, LlmEndpoint *ep, char *err, size_t errn);

/* Convert a JSON array of Anthropic tools [{name, description, input_schema}] to OpenAI function tools. malloc'd. */
char *llm_tools_to_openai(const char *claude_json);
#endif
#endif
