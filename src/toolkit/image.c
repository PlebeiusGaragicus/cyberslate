/*
 * image.c — JPEG/PNG/GIF (book covers, Nostr pictures) to fitted 8-bit grey, via
 * stb_image; grey JPEGs written with stb_image_write (the Nostr image cache).
 * Downscaling averages every source pixel under a destination pixel (box
 * filter), which keeps thin cover lettering readable.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "stb_image.h"
#include "stb_image_write.h"
#include "ui.h"

#define IMG_MAX_DIM 4096   /* bounds dw*dh to 16 MiB so 32-bit size_t can never wrap */

static int clamp_box(int *maxw, int *maxh) {
	if (*maxw < 1 || *maxh < 1) return 0;
	if (*maxw > IMG_MAX_DIM) *maxw = IMG_MAX_DIM;
	if (*maxh > IMG_MAX_DIM) *maxh = IMG_MAX_DIM;
	return 1;
}

int image_size(const char *path, int *w, int *h) {
	int n;
	return stbi_info(path, w, h, &n) ? 0 : -1;
}
int image_size_fd(int fd, int *w, int *h) {
	int dupfd = dup(fd);
	if (dupfd < 0) return -1;
	FILE *f = fdopen(dupfd, "rb");
	if (!f) { close(dupfd); return -1; }
	fseek(f, 0, SEEK_SET);
	int n, ok = stbi_info_from_file(f, w, h, &n);
	fclose(f);
	return ok ? 0 : -1;
}

static void scale_box(const unsigned char *src, int sw, int sh, unsigned char *dst, int dw, int dh) {
	for (int y = 0; y < dh; y++) {
		int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
		if (y1 <= y0) y1 = y0 + 1;
		for (int x = 0; x < dw; x++) {
			int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
			if (x1 <= x0) x1 = x0 + 1;
			unsigned sum = 0, n = 0;
			for (int j = y0; j < y1 && j < sh; j++)
				for (int i = x0; i < x1 && i < sw; i++) sum += src[(size_t)j * sw + i], n++;
			dst[(size_t)y * dw + x] = (unsigned char)(n ? sum / n : 255);
		}
	}
}

static Gray fit_decoded(const unsigned char *src, int w, int h, int maxw, int maxh, int shrink_only) {
	Gray g = {0, 0, NULL};
	if (w < 1 || h < 1 || !clamp_box(&maxw, &maxh)) return g;
	if (shrink_only && w <= maxw && h <= maxh) maxw = w, maxh = h;
	/* fit, keeping the aspect ratio */
	int dw = maxw, dh = (int)((long long)h * maxw / w);
	if (dh > maxh) dh = maxh, dw = (int)((long long)w * maxh / h);
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	if (dw > IMG_MAX_DIM) dw = IMG_MAX_DIM;
	if (dh > IMG_MAX_DIM) dh = IMG_MAX_DIM;
	g.px = malloc((size_t)dw * (size_t)dh);
	if (g.px) {
		g.w = dw, g.h = dh;
		scale_box(src, w, h, g.px, dw, dh);
	}
	return g;
}

static Gray load_fp(FILE *f, int maxw, int maxh, int shrink_only) {
	Gray g = {0, 0, NULL};
	int w, h, n;
	if (!f || !clamp_box(&maxw, &maxh)) return g;
	fseek(f, 0, SEEK_SET);
	if (!stbi_info_from_file(f, &w, &h, &n) || w < 1 || h < 1 || (long long)w * h > 30000000LL) return g;   /* no 300 MB bitmaps */
	fseek(f, 0, SEEK_SET);
	unsigned char *src = stbi_load_from_file(f, &w, &h, &n, 1);
	if (!src) return g;
	g = fit_decoded(src, w, h, maxw, maxh, shrink_only);
	stbi_image_free(src);
	return g;
}

static Gray load(const char *path, int maxw, int maxh, int shrink_only) {
	Gray g = {0, 0, NULL};
	FILE *f = fopen(path, "rb");
	if (!f) return g;
	g = load_fp(f, maxw, maxh, shrink_only);
	fclose(f);
	return g;
}
Gray image_load(const char *path, int maxw, int maxh) { return load(path, maxw, maxh, 0); }
Gray image_load_fd(int fd, int maxw, int maxh) {
	Gray g = {0, 0, NULL};
	int dupfd = dup(fd);
	if (dupfd < 0) return g;
	FILE *f = fdopen(dupfd, "rb");
	if (!f) { close(dupfd); return g; }
	g = load_fp(f, maxw, maxh, 0);
	fclose(f);
	return g;
}
Gray image_load_shrunk(const char *path, int maxw, int maxh) { return load(path, maxw, maxh, 1); }

/* ---- photos: EXIF orientation, a pixel budget, refitting ---------------------------------- */
static unsigned rd16(const unsigned char *p, int le) { return le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]; }
static unsigned rd32(const unsigned char *p, int le) {
	return le ? rd16(p, 1) | rd16(p + 2, 1) << 16 : rd16(p, 0) << 16 | rd16(p + 2, 0);
}
/* a JPEG's EXIF Orientation (1–8; 1 = upright or unknown) */
int image_orientation(const char *path) {
	static unsigned char b[128 * 1024];
	FILE *f = fopen(path, "rb");
	if (!f) return 1;
	size_t n = fread(b, 1, sizeof(b), f);
	fclose(f);
	if (n < 4 || b[0] != 0xFF || b[1] != 0xD8) return 1;
	size_t pos = 2;
	while (pos + 4 <= n && b[pos] == 0xFF) {
		int m = b[pos + 1];
		if (m == 0xFF) { pos++; continue; }   /* fill byte */
		if (m == 0xDA || m == 0xD9) break;     /* image data: no EXIF before it */
		size_t len = rd16(b + pos + 2, 0), end = pos + 2 + len;
		if (len < 2) break;
		if (m == 0xE1 && len >= 16 && pos + 10 <= n && !memcmp(b + pos + 4, "Exif\0\0", 6)) {
			size_t t = pos + 10;   /* the TIFF header */
			if (end > n) end = n;
			if (t + 8 > end) return 1;
			int le = b[t] == 'I';
			size_t ifd = t + rd32(b + t + 4, le);
			if (ifd + 2 > end) return 1;
			unsigned cnt = rd16(b + ifd, le);
			for (unsigned i = 0; i < cnt && ifd + 2 + 12 * (i + 1) <= end; i++) {
				const unsigned char *e = b + ifd + 2 + 12 * i;
				if (rd16(e, le) != 0x0112) continue;
				unsigned v = rd16(e + 8, le);
				return v >= 1 && v <= 8 ? (int)v : 1;
			}
			return 1;
		}
		pos = end;
	}
	return 1;
}

/* the same picture, refitted (a box filter: only for shrinking) */
Gray gray_fit(const Gray *g, int maxw, int maxh) {
	Gray o = {0, 0, NULL};
	if (!g || !g->px || g->w < 1 || g->h < 1) return o;
	return fit_decoded(g->px, g->w, g->h, maxw, maxh, 0);
}

/* EXIF orientation o applied: the picture as it should be seen */
static Gray orient(Gray g, int o) {
	if (o <= 1 || o > 8 || !g.px) return g;
	int w = g.w, h = g.h, swap = o >= 5, ow = swap ? h : w, oh = swap ? w : h;
	unsigned char *d = malloc((size_t)w * h);
	if (!d) return g;
	for (int y = 0; y < oh; y++)
		for (int x = 0; x < ow; x++) {
			int sx, sy;
			switch (o) {
			case 2: sx = w - 1 - x, sy = y; break;
			case 3: sx = w - 1 - x, sy = h - 1 - y; break;
			case 4: sx = x, sy = h - 1 - y; break;
			case 5: sx = y, sy = x; break;
			case 6: sx = y, sy = h - 1 - x; break;
			case 7: sx = w - 1 - y, sy = h - 1 - x; break;
			default: sx = w - 1 - y, sy = x; break;   /* 8 */
			}
			d[(size_t)y * ow + x] = g.px[(size_t)sy * w + sx];
		}
	free(g.px);
	g.px = d, g.w = ow, g.h = oh;
	return g;
}

Gray gray_turn(Gray g, int degrees) {   /* G turned 90, 180 or 270 degrees clockwise (G's pixels are freed or reused) */
	return orient(g, degrees == 90 ? 6 : degrees == 180 ? 3 : degrees == 270 ? 8 : 1);
}

/* a photo upright and fitted to maxw x maxh (enlarged if smaller); refuses
 * pictures over max_px pixels (stb_image needs ~2.5 bytes a pixel for a JPEG) */
Gray image_load_photo(const char *path, int maxw, int maxh, long max_px) {
	Gray g = {0, 0, NULL};
	int w, h, n;
	if (!stbi_info(path, &w, &h, &n) || (long long)w * h > max_px) return g;
	int o = image_orientation(path);
	g = o >= 5 ? load(path, maxh, maxw, 0) : load(path, maxw, maxh, 0);
	return orient(g, o);
}

/* a picture's bytes (a download: JPEG, PNG, GIF, PNM) as grey, shrunk to fit maxw x maxh (never enlarged); what is
 * see-through is put on white. *sw, *sh: its own size. Refuses one over max_px pixels. px NULL = not a picture */
Gray image_from_memory(const unsigned char *b, size_t n, int maxw, int maxh, long max_px, int *sw, int *sh) {
	Gray g = {0, 0, NULL};
	int w, h, c;
	if (n > 0x7fffffff || !stbi_info_from_memory(b, (int)n, &w, &h, &c) || w < 1 || h < 1 || (long long)w * h > max_px) return g;
	int alpha = c == 2 || c == 4;
	unsigned char *src = stbi_load_from_memory(b, (int)n, &w, &h, &c, alpha ? 2 : 1);
	if (!src) return g;
	if (alpha)   /* (grey, alpha) pairs → grey over white, in place */
		for (size_t i = 0, k = (size_t)w * h; i < k; i++) {
			unsigned v = src[2 * i], al = src[2 * i + 1];
			src[i] = (unsigned char)((v * al + 255 * (255 - al)) / 255);
		}
	if (sw) *sw = w;
	if (sh) *sh = h;
	g = fit_decoded(src, w, h, maxw, maxh, 1);
	stbi_image_free(src);
	return g;
}
static void file_put(void *ctx, void *data, int size) { fwrite(data, 1, (size_t)size, ctx); }
int image_write_jpg(const Gray *g, FILE *f, int quality) {   /* grey JPEG into an open file: 0 = written */
	return stbi_write_jpg_to_func(file_put, f, g->w, g->h, 1, g->px, quality) && !ferror(f) ? 0 : -1;
}

int image_save_jpg(const Gray *g, const char *path, int quality) {
	return stbi_write_jpg(path, g->w, g->h, 1, g->px, quality) ? 0 : -1;
}

void gray_free(Gray *g) {
	free(g->px);
	g->px = NULL;
	g->w = g->h = 0;
}
