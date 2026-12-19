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

static Gray svg_make_fd(int fd, int n, int g) {   /* open regular SVG fd drawn N px square as ink G; px NULL: can't */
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
			for (int i = 0; i < n * n; i++) {
				const unsigned char *p = rgba + 4 * (size_t)i;
				double ink = p[3] / 255.0 * (1 - (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0);
				int v = (int)lround(bg + (g - bg) * ink);
				out.px[i] = (unsigned char)((v + 8) / 17 * 17);   /* (one of the panel's 16 greys: image_draw leaves it be) */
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
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) { if (fd >= 0) close(fd); return 0; }
	for (int i = 0; i < SVG_KEPT; i++) {
		if (!strcmp(kept[i].path, path) && kept[i].mtime == (long long)st.st_mtime && kept[i].size == (long long)st.st_size &&
		    kept[i].n == n && kept[i].g == g) { k = i; break; }
		if (kept[i].used < kept[old].used) old = i;
	}
	if (k < 0) {   /* (drawn once; one that can't be drawn is kept too, as that) */
		k = old;
		gray_free(&kept[k].pic);
		snprintf(kept[k].path, sizeof(kept[k].path), "%s", path);
		kept[k].mtime = (long long)st.st_mtime, kept[k].size = (long long)st.st_size, kept[k].n = n, kept[k].g = g;
		kept[k].pic = svg_make_fd(fd, n, g);
	}
	close(fd);
	kept[k].used = ++tick;
	if (!kept[k].pic.px) return 0;
	image_draw(&kept[k].pic, (int)lround(X(cx) - n / 2.0), (int)lround(Y(cy) - n / 2.0));
	return 1;
}
