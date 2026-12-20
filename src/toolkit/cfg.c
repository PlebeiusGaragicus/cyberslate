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

static char *slurp(const char *path) {   /* the whole file, NUL-terminated (malloc'd); NULL: none */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);   /* (O_NONBLOCK + S_ISREG: a FIFO can't freeze root) */
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); return NULL; }
	size_t cap = 1024, n = 0;
	char *b = malloc(cap);
	ssize_t r;
	while (b && (r = read(fd, b + n, cap - 1 - n)) > 0) {
		n += (size_t)r;
		if (n + 1 >= cap) {
			if (cap >= (4u << 20)) break;
			char *nb = realloc(b, cap *= 2);
			if (!nb) free(b);
			b = nb;
		}
	}
	close(fd);
	if (b) b[n] = 0;
	return b;
}
static const char *value_of(const char *l, const char *key, size_t kl) {   /* L is KEY's line: its value; else NULL */
	while (*l == ' ' || *l == '\t') l++;
	if (!strncmp(l, "export ", 7)) l += 7;
	if (strncmp(l, key, kl)) return NULL;
	l += kl;
	while (*l == ' ' || *l == '\t') l++;
	return *l == '=' ? l + 1 : NULL;
}

void cfg_path(char *p, size_t n, const char *name) { snprintf(p, n, "%s/config/%s", cs_home, name); }

int cfg_get(const char *path, const char *key, char *out, size_t n) {
	if (n) out[0] = 0;
	char *b = slurp(path);
	if (!b) return 0;
	size_t kl = strlen(key);
	int found = 0;
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		const char *v = value_of(l, key, kl);
		if (v) {
			while (*v == ' ' || *v == '\t') v++;
			size_t vl = strlen(v);
			while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t' || v[vl - 1] == '\r')) vl--;
			if (vl >= 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]) v++, vl -= 2;
			if (n) snprintf(out, n, "%.*s", (int)vl, v), found = out[0] != 0;
			break;
		}
		l = e ? e + 1 : NULL;
	}
	free(b);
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
	return r;
}

int cfg_seti(const char *path, const char *key, long v) {
	char b[32];
	snprintf(b, sizeof(b), "%ld", v);
	return cfg_set(path, key, b);
}

int cfg_has_keys(const char *path) {
	char *b = slurp(path);
	if (!b) return 0;
	int yes = 0;
	for (char *l = b; l && *l && !yes;) {
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		while (*l == ' ' || *l == '\t') l++;
		if (*l != '#') {
			size_t w = strspn(l, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_");
			yes = w && l[w] == '=';
		}
		l = e ? e + 1 : NULL;
	}
	free(b);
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
int abv_studio_key(char *out, size_t n) {
	char u[300];
	if (n) out[0] = 0;
	if (secret_get("voice.env", "API_KEY", out, n)) return 1;
	if ((secret_get("llm.env", "LLM_URL", u, sizeof(u)) || secret_get("llm.env", "URL", u, sizeof(u))) &&
	    strstr(u, "://api.abvstudio.net/"))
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
