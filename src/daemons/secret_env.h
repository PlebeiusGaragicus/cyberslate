/*
 * secret_env.h — lightweight KEY=value reader for glibc helpers (no stdin/stdout/stderr imports).
 */
#ifndef CYBERSLATE_SECRET_ENV_H
#define CYBERSLATE_SECRET_ENV_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int secret_env_get(const char *file, const char *key, char *out, size_t n)
{
	const char *dir = getenv("CYBERSLATE_SECRETS");
	char p[600], l[1200];
	if (n)
		out[0] = 0;
	snprintf(p, sizeof p, "%s/%s", dir && *dir ? dir : "/var/local/cyberslate", file);
	FILE *f = fopen(p, "r");
	int found = 0;
	if (!f)
		return 0;
	while (!found && fgets(l, sizeof l, f)) {
		char *s = l;
		while (*s == ' ' || *s == '\t')
			s++;
		if (!strncmp(s, "export ", 7))
			s += 7;
		size_t kl = strlen(key);
		if (strncmp(s, key, kl) || (s[kl] != '=' && s[kl] != ' '))
			continue;
		s = strchr(s, '=');
		if (!s)
			continue;
		s++;
		while (*s == ' ' || *s == '"' || *s == '\'')
			s++;
		size_t e = strcspn(s, "\"'\r\n");
		while (e && s[e - 1] == ' ')
			e--;
		snprintf(out, n, "%.*s", (int)e, s);
		found = out[0] != 0;
	}
	fclose(f);
	return found;
}

static int secret_abv_key(char *out, size_t n)
{
	char u[300];
	if (n)
		out[0] = 0;
	if (secret_env_get("voice.env", "API_KEY", out, n))
		return 1;
	if ((secret_env_get("llm.env", "LLM_URL", u, sizeof u) || secret_env_get("llm.env", "URL", u, sizeof u)) &&
	    strstr(u, "://api.abvstudio.net/"))
		return secret_env_get("llm.env", "API_KEY", out, n) || secret_env_get("llm.env", "KEY", out, n);
	return 0;
}
#endif
