/* blur.c — the screen blurred, for a backdrop: 8×8 blocks averaged, smoothed, scaled back up and washed toward white */
#include <stdlib.h>
#include <string.h>

#include "blur.h"
#include "ui.h"

#define BD 8
static const unsigned char bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
unsigned short *blur_blocks(const unsigned char *src, size_t sstride, int inv, int *bw, int *bh) {
	int w = (W + BD - 1) / BD, h = (H + BD - 1) / BD;
	unsigned short *small = malloc(sizeof(*small) * w * h);
	unsigned char *rows = malloc((size_t)W * 2);
	unsigned short *acc = malloc(sizeof(*acc) * w);
	if (!small || !rows || !acc) { free(small), free(rows), free(acc); return NULL; }
	for (int by = 0; by < h; by++) {
		int y0 = by * BD + 2 < H ? by * BD + 2 : H - 1, y1 = by * BD + 5 < H ? by * BD + 5 : y0;
		memcpy(rows, src + (size_t)y0 * sstride, (size_t)W), memcpy(rows + W, src + (size_t)y1 * sstride, (size_t)W);
		memset(acc, 0, sizeof(*acc) * w);
		for (int x = 0; x < W; x++) acc[x >> 3] += rows[x] + rows[W + x];
		for (int bx = 0; bx < w; bx++) {
			int n = 2 * (bx * BD + BD <= W ? BD : W - bx * BD), g = n == 2 * BD ? acc[bx] >> 4 : acc[bx] / n;
			small[by * w + bx] = (unsigned short)(inv ? 255 - g : g);
		}
	}
	free(rows), free(acc);
	*bw = w, *bh = h;
	return small;
}
static void smooth121(unsigned short *p, int n, int step) {
	int prev = p[0];
	for (int i = 0; i < n; i++) {
		int cur = p[i * step], next = p[(i + 1 < n ? i + 1 : i) * step];
		p[i * step] = (unsigned short)((prev + 2 * cur + next) >> 2);
		prev = cur;
	}
}
void blur_spread(unsigned short *small, int bw, int bh, int fade, unsigned char *out_all, int y_from) {
	for (int y = 0; y < bh; y++) smooth121(small + y * bw, bw, 1);
	for (int x = 0; x < bw; x++) smooth121(small + x, bh, bw);
	static unsigned char lut[16][256];
	static int lut_fade = -1, lut_inv = -1;
	if (lut_fade != fade || lut_inv != inv_gray) {
		for (int t = 0; t < 16; t++)
			for (int g0 = 0; g0 < 256; g0++) {
				int g = g0 + (255 - g0) * fade / 255, v = g * 15, q = v / 255, f = v % 255;
				if (q < 15 && f * 16 > (t * 2 + 1) * 255 / 2) q++;
				lut[t][g0] = (unsigned char)(inv_gray ? 255 - q * 17 : q * 17);
			}
		lut_fade = fade, lut_inv = inv_gray;
	}
	static short xs0[2048], xs1[2048];
	static unsigned char xw[2048];
	for (int x = 0; x < W && x < 2048; x++) {
		int fx = x * 2 - (BD - 1), x0 = fx < 0 ? 0 : fx >> 4;
		xs0[x] = (short)x0, xs1[x] = (short)(x0 + 1 < bw ? x0 + 1 : x0), xw[x] = (unsigned char)(fx < 0 ? 0 : fx & 15);
	}
	unsigned short col[512];
	for (int y = y_from < 0 ? 0 : y_from; y < H; y++) {
		int fy = y * 2 - (BD - 1), y0 = fy < 0 ? 0 : fy >> 4, wy = fy < 0 ? 0 : fy & 15, y1 = y0 + 1 < bh ? y0 + 1 : y0;
		const unsigned short *r0 = small + y0 * bw, *r1 = small + y1 * bw;
		for (int i = 0; i < bw && i < 512; i++) col[i] = (unsigned short)(r0[i] * (16 - wy) + r1[i] * wy);
		unsigned char *out = out_all + (size_t)y * W;
		const unsigned char *bay = bayer4 + (y & 3) * 4;
		for (int x = 0; x < W; x++) {
			int wx = xw[x];
			out[x] = lut[bay[x & 3]][(col[xs0[x]] * (16 - wx) + col[xs1[x]] * wx) >> 8];
		}
	}
}
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade) {
	int bw, bh;
	unsigned short *small = blur_blocks(src, sstride, src_inv, &bw, &bh);
	unsigned char *out = small ? malloc((size_t)W * H) : NULL;
	if (out) blur_spread(small, bw, bh, fade, out, 0);
	free(small);
	return out;
}
