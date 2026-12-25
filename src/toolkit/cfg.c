/* cfg.c — see cfg.h */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfg.h"
#include "ui.h"

/* cs_home declared in ui.h */

/* ---- mtime-keyed file cache (skips secrets_dir() so keys never linger on the heap) ------------------------------- */
#define CFG_CACHE 16
typedef struct {
	char path[700];
	dev_t dev;
	ino_t ino;
	off_t size;
	time_t mtime;
	long mtime_ns;
	unsigned stamp;
	char *data;
} CfgEnt;
static CfgEnt cfg_cache[CFG_CACHE];
static unsigned cfg_stamp;

static long stat_mtime_ns(const struct stat *st) {
#if defined(__APPLE__)
	return st->st_mtimespec.tv_nsec;
#elif defined(__linux__)
	return st->st_mtim.tv_nsec;
#else
	(void)st;
	return 0;
#endif
}
static int is_secret_path(const char *path) {
	const char *sd = secrets_dir();
	size_t n = strlen(sd);
	return n > 0 && !strncmp(path, sd, n) && (path[n] == '/' || path[n] == 0);
}
static void cfg_cache_drop(const char *path) {
	for (int i = 0; i < CFG_CACHE; i++)
		if (cfg_cache[i].data && !strcmp(cfg_cache[i].path, path)) {
			free(cfg_cache[i].data);
			cfg_cache[i].data = NULL;
			cfg_cache[i].path[0] = 0;
		}
}

static char *slurp(const char *path) { return slurp_file(path, 4u << 20, NULL); }
/* Return cached read-only file contents (sets *owned=0), or freshly slurped buffer (*owned=1) for secrets/long paths. */
static const char *cfg_read_buf(const char *path, int *owned) {
	*owned = 0;
	if (is_secret_path(path) || strlen(path) >= sizeof(cfg_cache[0].path)) {
		char *b = slurp(path);
		*owned = b != NULL;
		return b;
	}
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) { cfg_cache_drop(path); return NULL; }
	long ns = stat_mtime_ns(&st);
	int slot = -1, lru = 0;
	for (int i = 0; i < CFG_CACHE; i++) {
		if (cfg_cache[i].data && !strcmp(cfg_cache[i].path, path)) {
			if (cfg_cache[i].dev == st.st_dev && cfg_cache[i].ino == st.st_ino &&
			    cfg_cache[i].size == st.st_size && cfg_cache[i].mtime == st.st_mtime &&
			    cfg_cache[i].mtime_ns == ns) {
				cfg_cache[i].stamp = ++cfg_stamp;
				return cfg_cache[i].data;
			}
			slot = i;
			break;
		}
		if (!cfg_cache[i].data && slot < 0) slot = i;
		if (cfg_cache[i].data && (!cfg_cache[lru].data || cfg_cache[i].stamp < cfg_cache[lru].stamp)) lru = i;
	}
	char *b = slurp(path);
	if (!b) return NULL;
	if (slot < 0) slot = lru;
	free(cfg_cache[slot].data);
	snprintf(cfg_cache[slot].path, sizeof(cfg_cache[slot].path), "%s", path);
	cfg_cache[slot].dev = st.st_dev, cfg_cache[slot].ino = st.st_ino, cfg_cache[slot].size = st.st_size;
	cfg_cache[slot].mtime = st.st_mtime, cfg_cache[slot].mtime_ns = ns;
	cfg_cache[slot].stamp = ++cfg_stamp;
	cfg_cache[slot].data = b;
	return b;
}
static const char *value_of_len(const char *l, size_t ll, const char *key, size_t kl, size_t *vlen) {
	const char *end = l + ll;
	while (l < end && (*l == ' ' || *l == '\t')) l++;
	if ((size_t)(end - l) >= 7 && !strncmp(l, "export ", 7)) l += 7;
	if ((size_t)(end - l) < kl || strncmp(l, key, kl)) return NULL;
	l += kl;
	while (l < end && (*l == ' ' || *l == '\t')) l++;
	if (l >= end || *l != '=') return NULL;
	l++;
	if (vlen) *vlen = (size_t)(end - l);
	return l;
}
static const char *value_of(const char *l, const char *key, size_t kl) {   /* L is KEY's line: its value; else NULL */
	return value_of_len(l, strlen(l), key, kl, NULL);
}

void cfg_path(char *p, size_t n, const char *name) { snprintf(p, n, "%s/config/%s", cs_home, name); }

int cfg_get(const char *path, const char *key, char *out, size_t n) {
	if (n) out[0] = 0;
	int owned = 0;
	const char *b = cfg_read_buf(path, &owned);
	if (!b) return 0;
	size_t kl = strlen(key);
	int found = 0;
	for (const char *l = b; l && *l;) {
		const char *e = strchr(l, '\n');
		size_t ll = e ? (size_t)(e - l) : strlen(l), vl = 0;
		const char *v = value_of_len(l, ll, key, kl, &vl);
		if (v) {
			while (vl && (*v == ' ' || *v == '\t')) v++, vl--;
			while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t' || v[vl - 1] == '\r')) vl--;
			if (vl >= 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]) v++, vl -= 2;
			if (n) snprintf(out, n, "%.*s", (int)vl, v), found = out[0] != 0;
			break;
		}
		l = e ? e + 1 : NULL;
	}
	if (owned) {
		memset((char *)b, 0, strlen(b));
		free((char *)b);
	}
	return found;
}

long cfg_int(const char *path, const char *key, long def) {
	char b[32], *end;
	if (!cfg_get(path, key, b, sizeof(b))) return def;
	long v = strtol(b, &end, 10);
	return end == b ? def : v;
}

int cfg_set(const char *path, const char *key, const char *value) {
	if (strpbrk(value, "\r\n") || strpbrk(key, "=\r\n")) return -1;
	char *b = slurp(path);
	size_t kl = strlen(key), vl = strlen(value), k = 0, cap = (b ? strlen(b) : 0) + kl + vl + 8;
	char *o = malloc(cap);
	if (!o) { free(b); return -1; }
	int done = 0;
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		size_t ll = e ? (size_t)(e - l) : strlen(l);
		char c = l[ll];
		l[ll] = 0;
		int mine = value_of(l, key, kl) != NULL;
		l[ll] = c;
		if (!mine) memcpy(o + k, l, ll), k += ll, o[k++] = '\n';
		else if (!done) k += (size_t)snprintf(o + k, cap - k, "%s=%s\n", key, value), done = 1;   /* (a second KEY line goes) */
		l = e ? e + 1 : NULL;
	}
	if (!done) k += (size_t)snprintf(o + k, cap - k, "%s=%s\n", key, value);
	o[k] = 0;
	free(b);
	char dir[1200];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash && slash != dir) *slash = 0, mkdir(dir, 0755);
	int r = write_file(path, o);
	free(o);
	cfg_cache_drop(path);
	return r;
}

int cfg_seti(const char *path, const char *key, long v) {
	char b[32];
	snprintf(b, sizeof(b), "%ld", v);
	return cfg_set(path, key, b);
}

int cfg_has_keys(const char *path) {
	int owned = 0;
	const char *b = cfg_read_buf(path, &owned);
	if (!b) return 0;
	int yes = 0;
	for (const char *l = b; l && *l && !yes;) {
		const char *e = strchr(l, '\n');
		const char *end = e ? e : l + strlen(l);
		while (l < end && (*l == ' ' || *l == '\t')) l++;
		if (l < end && *l != '#') {
			const char *p = l;
			while (p < end && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) p++;
			yes = p > l && p < end && *p == '=';
		}
		l = e ? e + 1 : NULL;
	}
	if (owned) {
		memset((char *)b, 0, strlen(b));
		free((char *)b);
	}
	return yes;
}

/* ---- secrets ------------------------------------------------------------------------------------------------- */
const char *secrets_dir(void) { return env_or("CYBERSLATE_SECRETS", SECRETS_DEFAULT); }
static int move_secret(const char *from, const char *to) {   /* 0: TO holds FROM's bytes (checked) and FROM is gone */
	char *b = slurp(from), tmp[1300];
	if (!b) return -1;
	size_t n = strlen(b);
	snprintf(tmp, sizeof(tmp), "%s.%d", to, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600), ok = fd >= 0;
	if (ok) fchmod(fd, 0600), ok = write(fd, b, n) == (ssize_t)n, ok = fsync(fd) == 0 && ok, ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, to) != 0) {
		unlink(tmp), memset(b, 0, n), free(b);
		logm("secrets: can't move %s to %s: read where it is", from, to);
		return -1;
	}
	char *back = slurp(to);
	int same = back && !strcmp(back, b);
	if (same && unlink(from) == 0) logm("secrets: moved %s to %s (0600: SSH only, not USB)", from, to);
	else if (!same) logm("secrets: %s doesn't read back the same: %s stays", to, from);
	if (back) memset(back, 0, strlen(back)), free(back);
	memset(b, 0, n), free(b);
	return same ? 0 : -1;
}
void secret_path(char *p, size_t n, const char *name) {
	char old[1200];
	const char *d = secrets_dir();
	snprintf(old, sizeof(old), "%s/config/%s", cs_home, name);
	snprintf(p, n, "%s/%s", d, name);
	mkdir(d, 0700), chmod(d, 0700);   /* (root's alone: /var/local's folders inherit javauser's group and setgid) */
	if (!exists(old)) return;
	/* A first secret in config/ is migrated on initial setup; it never overwrites one already in secrets_dir()
	 * (config/ is app-writable, so an app must not be able to swap a trusted URL or key). Change secrets over SSH. */
	if (exists(p)) {
		static char said[400];
		if (!strstr(said, name) && strlen(said) + strlen(name) + 2 < sizeof(said)) {
			strcat(said, name), strcat(said, " ");
			logm("secrets: config/%s is not taken: %s is set (change it there, over SSH)", name, p);
		}
		return;
	}
	if (move_secret(old, p) != 0) snprintf(p, n, "%s", old);
}
int secret_get(const char *file, const char *key, char *out, size_t n) {
	char p[1400];
	secret_path(p, sizeof(p), file);
	return cfg_get(p, key, out, n);
}
static int is_studio_url(const char *u) {
	const char *p = strstr(u, "://");
	if (!p) return 0;
	p += 3;
	size_t hl = strcspn(p, ":/?");
	if (hl == 17 && !strncasecmp(p, "api.abvstudio.net", 17)) return 1;
	if (hl > 7 && !strncasecmp(p + hl - 7, ".ts.net", 7)) return 1;
	return 0;
}
static int extract_origin(const char *u, char *out, size_t n) {
	const char *p = strstr(u, "://");
	if (!p) return 0;
	const char *end = p + 3 + strcspn(p + 3, "/?#");
	size_t l = (size_t)(end - u);
	if (!l || l >= n) return 0;
	memcpy(out, u, l);
	out[l] = 0;
	return 1;
}
int abv_studio_origin(char *out, size_t n) {
	char u[320];
	if (secret_get("llm.env", "STUDIO_URL", u, sizeof(u)) && extract_origin(u, out, n)) return 1;
	if (secret_get("voice.env", "STUDIO_URL", u, sizeof(u)) && extract_origin(u, out, n)) return 1;
	if ((secret_get("llm.env", "LLM_URL", u, sizeof(u)) || secret_get("llm.env", "URL", u, sizeof(u))) &&
	    is_studio_url(u) && extract_origin(u, out, n))
		return 1;
	if (secret_get("voice.env", "VOICE_URL", u, sizeof(u)) && is_studio_url(u) && extract_origin(u, out, n))
		return 1;
	snprintf(out, n, "https://api.abvstudio.net");
	return 0;
}
int abv_studio_key(char *out, size_t n) {
	char u[300];
	if (n) out[0] = 0;
	if (secret_get("voice.env", "API_KEY", out, n)) return 1;
	if (secret_get("llm.env", "STUDIO_URL", u, sizeof(u)) ||
	    ((secret_get("llm.env", "LLM_URL", u, sizeof(u)) || secret_get("llm.env", "URL", u, sizeof(u))) && is_studio_url(u)))
		return secret_get("llm.env", "API_KEY", out, n) || secret_get("llm.env", "KEY", out, n);
	return 0;
}
void secrets_move_all(void) {
	char names[400], p[1300], old[1200];
	snprintf(names, sizeof(names), "%s", SECRET_FILES);
	for (char *sv, *n = strtok_r(names, " ", &sv); n; n = strtok_r(NULL, " ", &sv)) {
		snprintf(old, sizeof(old), "%s/config/%s", cs_home, n);
		if (exists(old)) secret_path(p, sizeof(p), n);
	}
}
