/*
 * svg.c — rasterise an app's SVG icon glyph. app.json `"icon": "icon.svg"` names a file in the app's folder;
 * Apps draws it in place of a built-in glyph. Uses nanosvg (Mikko Mononen, zlib licence: unmodified nanosvg.h and
 * nanosvgrast.h beside this file).
 *
 * A glyph is one ink on the tile, so the picture's colours are read as ink: black is all ink, white none (a white
 * shape over a black one cuts it out), a grey between, and where nothing is drawn the tile shows. The ink is then the
 * glyph's colour G on its tile (white on Apps' black tiles, black on the outline ones), as the other glyphs are.
 * nanosvg draws paths, the basic shapes, strokes, fills and gradients; not <text>, not CSS in a <style>, not images.
 * A file over SVG_MAX, or one with nothing nanosvg can draw, is not drawn (0: the caller draws the app's initial).
 */
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

#include "ui.h"

#define SVG_MAX (64 * 1024)
#define SVG_KEPT 24   /* (the glyphs kept drawn: a page of Apps is 20 tiles) */
static struct { char path[700]; long long mtime, size; int n, g; Gray pic; unsigned used; } kept[SVG_KEPT];
static unsigned tick;

static Gray svg_make_fd(int fd, int n, int g, int want_color) {   /* open regular SVG fd drawn N px square as ink G; px NULL: can't */
	Gray out = {0, 0, NULL, NULL};
	static char b[SVG_MAX + 1];
	size_t len = 0;
	ssize_t r;
	while (len < SVG_MAX && (r = read(fd, b + len, SVG_MAX - len)) > 0) len += (size_t)r;
	if (len == 0 || len >= SVG_MAX) return out;
	b[len] = 0;
	if (!strstr(b, "<svg")) return out;
	NSVGimage *im = nsvgParse(b, "px", 96.0f);   /* (it writes into B) */
	if (!im) return out;
	if (im->width > 0 && im->height > 0 && im->shapes) {
		NSVGrasterizer *r = nsvgCreateRasterizer();
		unsigned char *rgba = calloc((size_t)n * (size_t)n, 4);
		out.px = malloc((size_t)n * (size_t)n);
		if (r && rgba && out.px) {
			float sc = (float)n / (im->width > im->height ? im->width : im->height);
			nsvgRasterize(r, im, ((float)n - im->width * sc) / 2, ((float)n - im->height * sc) / 2, sc, rgba, n, n, n * 4);
			int bg = g == WHITE ? BLACK : WHITE;
			int has_chroma = 0;
			if (want_color) {
				for (int i = 0; i < n * n; i++) {
					const unsigned char *p = rgba + 4 * (size_t)i;
					if (p[3] < 8) continue;
					int hi = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
					int lo = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
					if (hi - lo > 24) { has_chroma = 1; break; }
				}
				if (has_chroma) out.rgb = malloc((size_t)n * (size_t)n * 3u);
			}
			for (int i = 0; i < n * n; i++) {
				const unsigned char *p = rgba + 4 * (size_t)i;
				double al = p[3] / 255.0;
				if (out.rgb) {
					int hi = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
					int lo = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
					int sr, sg_, sb;
					if (hi - lo > 24) {   /* chromatic stroke/fill: keep its RGB color over bg */
						sr = p[0], sg_ = p[1], sb = p[2];
					} else {   /* neutral ink: black becomes glyph ink G, white cuts out toward bg */
						double ink = 1.0 - (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0;
						sr = sg_ = sb = (int)lround(bg + (g - bg) * ink);
					}
					int cr = (int)lround(bg + (sr - bg) * al);
					int cg = (int)lround(bg + (sg_ - bg) * al);
					int cb = (int)lround(bg + (sb - bg) * al);
					out.rgb[3 * (size_t)i] = (unsigned char)(cr < 0 ? 0 : cr > 255 ? 255 : cr);
					out.rgb[3 * (size_t)i + 1] = (unsigned char)(cg < 0 ? 0 : cg > 255 ? 255 : cg);
					out.rgb[3 * (size_t)i + 2] = (unsigned char)(cb < 0 ? 0 : cb > 255 ? 255 : cb);
					int lum = (77 * cr + 150 * cg + 29 * cb + 128) >> 8;
					out.px[i] = (unsigned char)((lum + 8) / 17 * 17);
				} else {
					double ink = al * (1 - (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0);
					int v = (int)lround(bg + (g - bg) * ink);
					out.px[i] = (unsigned char)((v + 8) / 17 * 17);   /* (one of the panel's 16 greys: image_draw leaves it be) */
				}
			}
			out.w = out.h = n;
		} else free(out.px), out.px = NULL;
		free(rgba);
		if (r) nsvgDeleteRasterizer(r);
	}
	nsvgDelete(im);
	return out;
}
int svg_icon(const char *path, double cx, double cy, double s, int g) {   /* (ui.h) */
	struct stat st;
	int n = px(s), k = -1, old = 0;
	if (!path || !path[0] || n < 8 || n > 1024) return 0;
	char col_path[720];
	const char *use = path;
	int want_color = 0;
	size_t pl = strlen(path);
	int is_col = pl > 10 && !strcmp(path + pl - 10, "-color.svg");
	if (is_col) {
		if (!fb_color) return 0;   /* color-only icon: fall back to monochrome ops/glyph */
		want_color = 1;
	} else if (fb_color) {   /* optional sibling <stem>-color.svg on color panels (monochrome untouched) */
		if (pl > 4 && pl + 6 < sizeof(col_path) && !strcmp(path + pl - 4, ".svg")) {
			snprintf(col_path, sizeof(col_path), "%.*s-color.svg", (int)(pl - 4), path);
			if (access(col_path, R_OK) == 0) use = col_path, want_color = 1;
		}
	}
	int fd = open(use, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) { if (fd >= 0) close(fd); return 0; }
	for (int i = 0; i < SVG_KEPT; i++) {
		if (!strcmp(kept[i].path, use) && kept[i].mtime == (long long)st.st_mtime && kept[i].size == (long long)st.st_size &&
		    kept[i].n == n && kept[i].g == g) { k = i; break; }
		if (kept[i].used < kept[old].used) old = i;
	}
	if (k < 0) {   /* (drawn once; one that can't be drawn is kept too, as that) */
		k = old;
		gray_free(&kept[k].pic);
		snprintf(kept[k].path, sizeof(kept[k].path), "%s", use);
		kept[k].mtime = (long long)st.st_mtime, kept[k].size = (long long)st.st_size, kept[k].n = n, kept[k].g = g;
		kept[k].pic = svg_make_fd(fd, n, g, want_color);
	}
	close(fd);
	kept[k].used = ++tick;
	if (!kept[k].pic.px) return 0;
	image_draw(&kept[k].pic, (int)lround(X(cx) - n / 2.0), (int)lround(Y(cy) - n / 2.0));
	return 1;
}
