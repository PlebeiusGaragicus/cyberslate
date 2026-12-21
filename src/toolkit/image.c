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

int image_is_color(const char *path) {
	int w = 0, h = 0, n = 0;
	if (!path || !stbi_info(path, &w, &h, &n) || n < 3 || w < 1 || h < 1 || (long long)w * h > 30000000LL) return 0;
	/* stbi_write_jpg writes 3-component YCbCr JPEGs even for 1-channel greyscale inputs; verify actual chromatic pixels. */
	unsigned char *px = stbi_load(path, &w, &h, &n, 3);
	if (!px) return 0;
	size_t np = (size_t)w * (size_t)h;
	int color = 0;
	for (size_t i = 0; i < np; i++) {
		int r = px[i * 3u], g = px[i * 3u + 1u], b = px[i * 3u + 2u];
		if (abs(r - g) > 4 || abs(g - b) > 4 || abs(r - b) > 4) { color = 1; break; }
	}
	stbi_image_free(px);
	return color;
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

static void scale_box_rgb(const unsigned char *src, int sw, int sh, unsigned char *drgb, unsigned char *dgray, int dw, int dh) {
	for (int y = 0; y < dh; y++) {
		int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
		if (y1 <= y0) y1 = y0 + 1;
		for (int x = 0; x < dw; x++) {
			int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
			if (x1 <= x0) x1 = x0 + 1;
			unsigned sr = 0, sg = 0, sb = 0, n = 0;
			for (int j = y0; j < y1 && j < sh; j++) {
				const unsigned char *row = src + (size_t)j * (size_t)sw * 3u;
				for (int i = x0; i < x1 && i < sw; i++) {
					sr += row[(size_t)i * 3u];
					sg += row[(size_t)i * 3u + 1u];
					sb += row[(size_t)i * 3u + 2u];
					n++;
				}
			}
			unsigned r = n ? sr / n : 255u, g = n ? sg / n : 255u, b = n ? sb / n : 255u;
			size_t o = (size_t)y * (size_t)dw + (size_t)x;
			drgb[o * 3u] = (unsigned char)r;
			drgb[o * 3u + 1u] = (unsigned char)g;
			drgb[o * 3u + 2u] = (unsigned char)b;
			dgray[o] = (unsigned char)((77u * r + 150u * g + 29u * b + 128u) >> 8);
		}
	}
}

static Gray fit_decoded(const unsigned char *src, int w, int h, int maxw, int maxh, int shrink_only) {
	Gray g = {0, 0, NULL, NULL};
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

static Gray fit_decoded_rgb(const unsigned char *src, int w, int h, int maxw, int maxh, int shrink_only) {
	Gray g = {0, 0, NULL, NULL};
	if (w < 1 || h < 1 || !clamp_box(&maxw, &maxh)) return g;
	if (shrink_only && w <= maxw && h <= maxh) maxw = w, maxh = h;
	int dw = maxw, dh = (int)((long long)h * maxw / w);
	if (dh > maxh) dh = maxh, dw = (int)((long long)w * maxh / h);
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	if (dw > IMG_MAX_DIM) dw = IMG_MAX_DIM;
	if (dh > IMG_MAX_DIM) dh = IMG_MAX_DIM;
	g.px = malloc((size_t)dw * (size_t)dh);
	g.rgb = malloc((size_t)dw * (size_t)dh * 3u);
	if (g.px && g.rgb) {
		g.w = dw, g.h = dh;
		scale_box_rgb(src, w, h, g.rgb, g.px, dw, dh);
	} else {
		free(g.px), free(g.rgb);
		g.px = g.rgb = NULL;
	}
	return g;
}

static Gray load_fp(FILE *f, int maxw, int maxh, int shrink_only, int want_color) {
	Gray g = {0, 0, NULL, NULL};
	int w, h, n;
	if (!f || !clamp_box(&maxw, &maxh)) return g;
	fseek(f, 0, SEEK_SET);
	if (!stbi_info_from_file(f, &w, &h, &n) || w < 1 || h < 1 || (long long)w * h > 30000000LL) return g;   /* no 300 MB bitmaps */
	fseek(f, 0, SEEK_SET);
	if (want_color && fb_color && n >= 3) {
		int alpha = (n == 4);
		unsigned char *src = stbi_load_from_file(f, &w, &h, &n, alpha ? 4 : 3);
		if (!src) return g;
		if (alpha) {
			for (size_t i = 0, k = (size_t)w * (size_t)h; i < k; i++) {
				unsigned al = src[4 * i + 3], ia = 255u - al;
				src[3 * i] = (unsigned char)((src[4 * i] * al + 255u * ia) / 255u);
				src[3 * i + 1] = (unsigned char)((src[4 * i + 1] * al + 255u * ia) / 255u);
				src[3 * i + 2] = (unsigned char)((src[4 * i + 2] * al + 255u * ia) / 255u);
			}
		}
		g = fit_decoded_rgb(src, w, h, maxw, maxh, shrink_only);
		stbi_image_free(src);
		return g;
	}
	unsigned char *src = stbi_load_from_file(f, &w, &h, &n, 1);
	if (!src) return g;
	g = fit_decoded(src, w, h, maxw, maxh, shrink_only);
	stbi_image_free(src);
	return g;
}

static Gray load(const char *path, int maxw, int maxh, int shrink_only, int want_color) {
	Gray g = {0, 0, NULL, NULL};
	FILE *f = fopen(path, "rb");
	if (!f) return g;
	g = load_fp(f, maxw, maxh, shrink_only, want_color);
	fclose(f);
	return g;
}
Gray image_load(const char *path, int maxw, int maxh) { return load(path, maxw, maxh, 0, 1); }
Gray image_load_mono(const char *path, int maxw, int maxh) { return load(path, maxw, maxh, 0, 0); }
Gray image_load_fd(int fd, int maxw, int maxh) {
	Gray g = {0, 0, NULL, NULL};
	int dupfd = dup(fd);
	if (dupfd < 0) return g;
	FILE *f = fdopen(dupfd, "rb");
	if (!f) { close(dupfd); return g; }
	g = load_fp(f, maxw, maxh, 0, 1);
	fclose(f);
	return g;
}
Gray image_load_shrunk(const char *path, int maxw, int maxh) { return load(path, maxw, maxh, 1, 1); }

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
	Gray o = {0, 0, NULL, NULL};
	if (!g || !g->px || g->w < 1 || g->h < 1) return o;
	if (g->rgb) return fit_decoded_rgb(g->rgb, g->w, g->h, maxw, maxh, 0);
	return fit_decoded(g->px, g->w, g->h, maxw, maxh, 0);
}

/* EXIF orientation o applied: the picture as it should be seen */
static Gray orient(Gray g, int o) {
	if (o <= 1 || o > 8 || !g.px) return g;
	int w = g.w, h = g.h, swap = o >= 5, ow = swap ? h : w, oh = swap ? w : h;
	unsigned char *d = malloc((size_t)w * h);
	unsigned char *dr = g.rgb ? malloc((size_t)w * (size_t)h * 3u) : NULL;
	if (!d || (g.rgb && !dr)) { free(d), free(dr); return g; }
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
			size_t di = (size_t)y * (size_t)ow + (size_t)x, si = (size_t)sy * (size_t)w + (size_t)sx;
			d[di] = g.px[si];
			if (dr) {
				dr[di * 3u] = g.rgb[si * 3u];
				dr[di * 3u + 1u] = g.rgb[si * 3u + 1u];
				dr[di * 3u + 2u] = g.rgb[si * 3u + 2u];
			}
		}
	free(g.px), free(g.rgb);
	g.px = d, g.rgb = dr, g.w = ow, g.h = oh;
	return g;
}

Gray gray_turn(Gray g, int degrees) {   /* G turned 90, 180 or 270 degrees clockwise (G's pixels are freed or reused) */
	return orient(g, degrees == 90 ? 6 : degrees == 180 ? 3 : degrees == 270 ? 8 : 1);
}

/* a photo upright and fitted to maxw x maxh (enlarged if smaller); refuses
 * pictures over max_px pixels (stb_image needs ~2.5 bytes a pixel for a JPEG) */
Gray image_load_photo(const char *path, int maxw, int maxh, long max_px) {
	Gray g = {0, 0, NULL, NULL};
	int w, h, n;
	if (!stbi_info(path, &w, &h, &n) || (long long)w * h > max_px) return g;
	int o = image_orientation(path);
	g = o >= 5 ? load(path, maxh, maxw, 0, 1) : load(path, maxw, maxh, 0, 1);
	return orient(g, o);
}

Gray image_from_memory_color(const unsigned char *b, size_t n, int maxw, int maxh, long max_px, int *sw, int *sh, int want_color) {
	Gray g = {0, 0, NULL, NULL};
	int w, h, c;
	if (n > 0x7fffffff || !stbi_info_from_memory(b, (int)n, &w, &h, &c) || w < 1 || h < 1 || (long long)w * h > max_px) return g;
	int alpha = c == 2 || c == 4;
	if (want_color && c >= 3) {
		unsigned char *src = stbi_load_from_memory(b, (int)n, &w, &h, &c, alpha ? 4 : 3);
		if (!src) return g;
		if (alpha) {
			for (size_t i = 0, k = (size_t)w * (size_t)h; i < k; i++) {
				unsigned al = src[4 * i + 3], ia = 255u - al;
				src[3 * i] = (unsigned char)((src[4 * i] * al + 255u * ia) / 255u);
				src[3 * i + 1] = (unsigned char)((src[4 * i + 1] * al + 255u * ia) / 255u);
				src[3 * i + 2] = (unsigned char)((src[4 * i + 2] * al + 255u * ia) / 255u);
			}
		}
		if (sw) *sw = w;
		if (sh) *sh = h;
		g = fit_decoded_rgb(src, w, h, maxw, maxh, 1);
		stbi_image_free(src);
		return g;
	}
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
Gray image_from_memory(const unsigned char *b, size_t n, int maxw, int maxh, long max_px, int *sw, int *sh) {
	return image_from_memory_color(b, n, maxw, maxh, max_px, sw, sh, 0);
}
static void file_put(void *ctx, void *data, int size) { fwrite(data, 1, (size_t)size, ctx); }
int image_write_jpg(const Gray *g, FILE *f, int quality) {   /* JPEG into an open file: 0 = written */
	int comp = g->rgb ? 3 : 1;
	const unsigned char *buf = g->rgb ? g->rgb : g->px;
	return stbi_write_jpg_to_func(file_put, f, g->w, g->h, comp, buf, quality) && !ferror(f) ? 0 : -1;
}

int image_save_jpg(const Gray *g, const char *path, int quality) {
	int comp = g->rgb ? 3 : 1;
	const unsigned char *buf = g->rgb ? g->rgb : g->px;
	return stbi_write_jpg(path, g->w, g->h, comp, buf, quality) ? 0 : -1;
}

void gray_free(Gray *g) {
	free(g->px);
	free(g->rgb);
	g->px = NULL;
	g->rgb = NULL;
	g->w = g->h = 0;
}
