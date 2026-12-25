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

static int secret_is_studio_url(const char *u)
{
	const char *p = strstr(u, "://");
	if (!p)
		return 0;
	p += 3;
	size_t hl = strcspn(p, ":/?");
	if (hl == 17 && !strncasecmp(p, "api.abvstudio.net", 17))
		return 1;
	if (hl > 7 && !strncasecmp(p + hl - 7, ".ts.net", 7))
		return 1;
	return 0;
}

static int secret_extract_origin(const char *u, char *out, size_t n)
{
	const char *p = strstr(u, "://");
	if (!p)
		return 0;
	const char *end = p + 3 + strcspn(p + 3, "/?#");
	size_t l = (size_t)(end - u);
	if (!l || l >= n)
		return 0;
	memcpy(out, u, l);
	out[l] = 0;
	return 1;
}

static int secret_abv_origin(char *out, size_t n)
{
	char u[320];
	if (secret_env_get("llm.env", "STUDIO_URL", u, sizeof u) && secret_extract_origin(u, out, n))
		return 1;
	if (secret_env_get("voice.env", "STUDIO_URL", u, sizeof u) && secret_extract_origin(u, out, n))
		return 1;
	if ((secret_env_get("llm.env", "LLM_URL", u, sizeof u) || secret_env_get("llm.env", "URL", u, sizeof u)) &&
	    secret_is_studio_url(u) && secret_extract_origin(u, out, n))
		return 1;
	if (secret_env_get("voice.env", "VOICE_URL", u, sizeof u) && secret_is_studio_url(u) && secret_extract_origin(u, out, n))
		return 1;
	snprintf(out, n, "https://api.abvstudio.net");
	return 0;
}

static int secret_abv_key(char *out, size_t n)
{
	char u[300];
	if (n)
		out[0] = 0;
	if (secret_env_get("voice.env", "API_KEY", out, n))
		return 1;
	if (secret_env_get("llm.env", "STUDIO_URL", u, sizeof u) ||
	    ((secret_env_get("llm.env", "LLM_URL", u, sizeof u) || secret_env_get("llm.env", "URL", u, sizeof u)) &&
	     secret_is_studio_url(u)))
		return secret_env_get("llm.env", "API_KEY", out, n) || secret_env_get("llm.env", "KEY", out, n);
	return 0;
}
#endif
