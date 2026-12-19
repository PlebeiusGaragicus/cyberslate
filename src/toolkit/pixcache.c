/*
 * pixcache.c — see pixcache.h. A decoded picture is kept as its bare grey pixels, a file a picture and size, named by
 * a hash of the key (the path, the file's size, time and inode, the box, the turn) with the key itself inside (a
 * collision is a miss). The newest PIXCACHE_MB are kept (a hit touches its file), and nothing is written once the
 * partition has less than PIXCACHE_FREE_MB left: it is the Kindle's own /var/local.
 * On the Kindle Basic 2024, decoding a 600-wide grey JPEG thumbnail takes ~50 ms (and Images' Home draws ~26).
 */
#include "pixcache.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#define st_mtim st_mtimespec
#endif

#define PIXCACHE_MB 128
#define PIXCACHE_FREE_MB 120
#define PIX_MAX (2400L * 2400L)

const char *priv_dir(void) {
	static int checked;
	static const char *dir;
	if (checked) return dir;
	checked = 1;
	const char *e = getenv("CYBERSLATE_PRIV_DIR");
	if (e) {
		if (*e && (mkdir(e, 0700) == 0 || errno == EEXIST)) dir = e;
		return dir;
	}
#ifdef __linux__
	if (geteuid() != 0) return NULL;
	static const char d[] = "/var/local/cyberslate-cache";   /* (not the secrets' folder, /var/local/cyberslate: nothing secret here) */
	struct stat st;
	if (mkdir(d, 0700) != 0 && errno != EEXIST) return NULL;
	/* (root's alone: what is read back from here is trusted, trust anchors among it) */
	if (lstat(d, &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 077)) return NULL;
	dir = d;
#endif
	return dir;
}

static const char *pics_dir(void) {
	static char p[300];
	static int made;
	const char *d = priv_dir();
	if (!d) return NULL;
	if (!made) {
		snprintf(p, sizeof(p), "%s/pics", d);
		if (mkdir(p, 0700) != 0 && errno != EEXIST) return NULL;
		made = 1;
	}
	return p;
}

/* the key and its file's name from a verified regular-file stat; 0: unusable */
static int key_of_stat(const char *path, const struct stat *st, int w, int h, int turn, char *key, size_t kn, char *fn, size_t fnn) {
	const char *d = pics_dir();
	if (!d || !st || !S_ISREG(st->st_mode)) return 0;
	int n = snprintf(key, kn, "%s|%lld|%lld.%09ld|%llu|%dx%d|%d%s", path, (long long)st->st_size, (long long)st->st_mtim.tv_sec,
			 (long)st->st_mtim.tv_nsec, (unsigned long long)st->st_ino, w, h, turn, fb_color ? "|rgb" : "");
	if (n < 0 || (size_t)n >= kn) return 0;
	uint64_t x = 1469598103934665603ULL;   /* (FNV-1a) */
	for (const unsigned char *c = (const unsigned char *)key; *c; c++) x = (x ^ *c) * 1099511628211ULL;
	snprintf(fn, fnn, "%s/%016llx.px", d, (unsigned long long)x);
	return 1;
}

static int read_all(int fd, void *b, size_t n) {
	for (size_t got = 0; got < n;) {
		ssize_t r = read(fd, (char *)b + got, n - got);
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	return 0;
}

int pixcache_get_stat(const char *path, const struct stat *src_st, int w, int h, int turn, Gray *g) {
	char key[1400], fn[400], k2[1400];
	if (!key_of_stat(path, src_st, w, h, turn, key, sizeof(key), fn, sizeof(fn))) return 0;
	int fd = open(fn, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return 0;
	struct stat st;
	uint32_t hd[2], wh[2];
	unsigned char *px = NULL, *rgb = NULL;
	size_t kl = strlen(key);
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || read_all(fd, hd, sizeof(hd)) || hd[1] != kl ||
	    read_all(fd, k2, kl) || memcmp(k2, key, kl) || read_all(fd, wh, sizeof(wh)) || !wh[0] || !wh[1] ||
	    (long)wh[0] * wh[1] > PIX_MAX) {
		close(fd);
		return 0;
	}
	int has_rgb = !memcmp(hd, "RPX2", 4);
	if (!has_rgb && memcmp(hd, "RPX1", 4)) { close(fd); return 0; }
	size_t npx = (size_t)wh[0] * (size_t)wh[1];
	off_t expect = (off_t)(sizeof(hd) + kl + sizeof(wh) + npx * (has_rgb ? 4u : 1u));
	if (st.st_size != expect || !(px = malloc(npx)) || read_all(fd, px, npx) ||
	    (has_rgb && (!(rgb = malloc(npx * 3u)) || read_all(fd, rgb, npx * 3u)))) {
		free(px), free(rgb);
		close(fd);
		return 0;
	}
	futimens(fd, NULL);   /* (used: the last to go) */
	close(fd);
	g->w = (int)wh[0], g->h = (int)wh[1], g->px = px, g->rgb = rgb;
	return 1;
}
int pixcache_get(const char *path, int w, int h, int turn, Gray *g) {
	struct stat st;
	return !stat(path, &st) && pixcache_get_stat(path, &st, w, h, turn, g);
}

typedef struct { time_t t; off_t size; char name[40]; } Ent;
static int ent_cmp(const void *a, const void *b) {
	time_t x = ((const Ent *)a)->t, y = ((const Ent *)b)->t;
	return x < y ? -1 : x > y;
}
static void trim(const char *d) {   /* the oldest let go until 3/4 of PIXCACHE_MB is left; half-written ones too */
	DIR *dp = opendir(d);
	if (!dp) return;
	Ent *e = NULL;
	size_t n = 0, cap = 0;
	long long total = 0;
	struct dirent *de;
	char p[400];
	while ((de = readdir(dp))) {
		size_t l = strlen(de->d_name);
		if (de->d_name[0] == '.' || l >= sizeof(e->name)) continue;
		struct stat st;
		snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
		if (lstat(p, &st) || !S_ISREG(st.st_mode)) continue;
		if (strstr(de->d_name, ".tmp")) {   /* (a process that died mid-write) */
			if (st.st_mtime < time(NULL) - 3600) unlink(p);
			continue;
		}
		if (n == cap && !(e = realloc(e, (cap = cap ? cap * 2 : 256) * sizeof(*e)))) { closedir(dp); return; }
		e[n].t = st.st_mtime, e[n].size = st.st_size;
		memcpy(e[n].name, de->d_name, l + 1);
		total += st.st_size, n++;
	}
	closedir(dp);
	if (total > (long long)PIXCACHE_MB << 20) {
		qsort(e, n, sizeof(*e), ent_cmp);
		for (size_t i = 0; i < n && total > (long long)PIXCACHE_MB * 3 / 4 << 20; i++) {
			snprintf(p, sizeof(p), "%s/%s", d, e[i].name);
			if (!unlink(p)) total -= e[i].size;
		}
	}
	free(e);
}

void pixcache_put_stat(const char *path, const struct stat *src_st, int w, int h, int turn, const Gray *g) {
	static long long written = -1;   /* (since this process last trimmed; -1: not yet) */
	char key[1400], fn[400], tmp[420];
	if (!g || !g->px || g->w < 1 || g->h < 1 || (long)g->w * g->h > PIX_MAX) return;
	if (!key_of_stat(path, src_st, w, h, turn, key, sizeof(key), fn, sizeof(fn))) return;
	const char *d = pics_dir();
	struct statvfs vs;
	if (!d || statvfs(d, &vs) || (long long)vs.f_bavail * (long long)vs.f_frsize < (long long)PIXCACHE_FREE_MB << 20) return;
	if (written < 0 || written > (long long)PIXCACHE_MB / 8 << 20) trim(d), written = 0;
	snprintf(tmp, sizeof(tmp), "%s.tmp%d", fn, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return;
	uint32_t hd[2] = {0, (uint32_t)strlen(key)}, wh[2] = {(uint32_t)g->w, (uint32_t)g->h};
	int has_rgb = g->rgb != NULL;
	memcpy(hd, has_rgb ? "RPX2" : "RPX1", 4);
	size_t px = (size_t)g->w * g->h;
	int ok = write(fd, hd, sizeof(hd)) == (ssize_t)sizeof(hd) && write(fd, key, hd[1]) == (ssize_t)hd[1] &&
		 write(fd, wh, sizeof(wh)) == (ssize_t)sizeof(wh) && write(fd, g->px, px) == (ssize_t)px &&
		 (!has_rgb || write(fd, g->rgb, px * 3u) == (ssize_t)(px * 3u));
	if (close(fd) || !ok || rename(tmp, fn)) { unlink(tmp); return; }
	written += (long long)(sizeof(hd) + hd[1] + sizeof(wh) + px * (has_rgb ? 4u : 1u));
}
void pixcache_put(const char *path, int w, int h, int turn, const Gray *g) {
	struct stat st;
	if (!stat(path, &st)) pixcache_put_stat(path, &st, w, h, turn, g);
}
