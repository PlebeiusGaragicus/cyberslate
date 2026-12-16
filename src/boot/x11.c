/*
 * x11.c — see x11.h. Requests are built little-endian (we connect with byte order 'l').
 * A connection that fails is closed (fd -1) and every later call returns -1.
 */
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "x11.h"

static int put_all(XConn *c, const void *p, size_t n) {
	const uint8_t *b = p;
	while (n && c->fd >= 0) {
		ssize_t k = write(c->fd, b, n);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) { x_close(c); return -1; }
		b += k, n -= (size_t)k;
	}
	return c->fd >= 0 ? 0 : -1;
}
static int get_all(XConn *c, void *p, size_t n) {
	uint8_t *b = p;
	while (n && c->fd >= 0) {
		ssize_t k = read(c->fd, b, n);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) { x_close(c); return -1; }
		b += k, n -= (size_t)k;
	}
	return c->fd >= 0 ? 0 : -1;
}
static int skip(XConn *c, size_t n) {
	uint8_t junk[256];
	while (n) {
		size_t k = n < sizeof(junk) ? n : sizeof(junk);
		if (get_all(c, junk, k) < 0) return -1;
		n -= k;
	}
	return 0;
}

/* request building */
typedef struct { uint8_t b[64]; int n; } Req;
static void r8(Req *r, unsigned v) { r->b[r->n++] = (uint8_t)v; }
static void r16(Req *r, unsigned v) { r8(r, v & 255), r8(r, v >> 8 & 255); }
static void r32(Req *r, uint32_t v) { r16(r, v & 0xffff), r16(r, v >> 16); }
static int send_req(XConn *c, Req *r) {
	c->seq++;
	return put_all(c, r->b, (size_t)r->n);
}

int x_open(XConn *c) {
	memset(c, 0, sizeof(*c));
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	strcpy(sa.sun_path, "/tmp/.X11-unix/X0");
	if ((c->fd = socket(AF_UNIX, SOCK_STREAM, 0)) < 0) return -1;
	if (connect(c->fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) { x_close(c); return -1; }
	Req r = {.n = 0};
	r8(&r, 'l'), r8(&r, 0), r16(&r, 11), r16(&r, 0), r16(&r, 0), r16(&r, 0), r16(&r, 0);   /* no authorization */
	if (put_all(c, r.b, (size_t)r.n) < 0) return -1;
	uint8_t h[8];
	if (get_all(c, h, 8) < 0) return -1;
	size_t len = (size_t)x_g16(h + 6) * 4;
	uint8_t *d = malloc(len ? len : 1);
	if (!d || get_all(c, d, len) < 0 || h[0] != 1 || len < 40) { free(d); x_close(c); return -1; }
	c->idbase = x_g32(d + 4);
	c->maxreq = (unsigned)x_g16(d + 18) * 4;
	unsigned vlen = x_g16(d + 16), nfmt = d[21];
	const uint8_t *s = d + 32 + ((vlen + 3) & ~3u) + 8 * nfmt;   /* the first SCREEN */
	if (s + 40 > d + len) { free(d); x_close(c); return -1; }
	c->root = x_g32(s);
	c->width = x_g16(s + 20), c->height = x_g16(s + 22), c->depth = s[38];
	free(d);
	return 0;
}

void x_close(XConn *c) {
	if (c->fd >= 0) close(c->fd);
	c->fd = -1;
}

uint32_t x_new_id(XConn *c) { return c->idbase | ++c->nextid; }

int x_create_window(XConn *c, uint32_t win, int w, int h, uint32_t event_mask, int painted) {
	Req r = {.n = 0};   /* CreateWindow: background, backing-store, event-mask */
	r8(&r, 1), r8(&r, 0), r16(&r, 11), r32(&r, win), r32(&r, c->root), r16(&r, 0), r16(&r, 0);
	r16(&r, (unsigned)w), r16(&r, (unsigned)h), r16(&r, 0), r16(&r, 1), r32(&r, 0);
	if (painted) r32(&r, 0x2 | 0x40 | 0x800), r32(&r, 255), r32(&r, 2), r32(&r, event_mask);   /* white, Always */
	else r32(&r, 0x1 | 0x40 | 0x800), r32(&r, 0), r32(&r, 0), r32(&r, event_mask);   /* None, NotUseful */
	return send_req(c, &r);
}

int x_set_name(XConn *c, uint32_t win, const char *name) {
	size_t n = strlen(name), pad = (4 - n % 4) % 4;
	Req r = {.n = 0};   /* ChangeProperty Replace WM_NAME (39), type STRING (31), format 8 */
	r8(&r, 18), r8(&r, 0), r16(&r, (unsigned)(6 + (n + pad) / 4)), r32(&r, win), r32(&r, 39), r32(&r, 31);
	r8(&r, 8), r8(&r, 0), r16(&r, 0), r32(&r, (uint32_t)n);
	if (send_req(c, &r) < 0 || put_all(c, name, n) < 0) return -1;
	return put_all(c, "\0\0\0", pad);
}

int x_select_input(XConn *c, uint32_t win, uint32_t event_mask) {
	Req r = {.n = 0};   /* ChangeWindowAttributes: event-mask (each client selects its own events) */
	r8(&r, 2), r8(&r, 0), r16(&r, 4), r32(&r, win), r32(&r, 0x800), r32(&r, event_mask);
	return send_req(c, &r);
}

int x_map(XConn *c, uint32_t win) {
	Req r = {.n = 0};
	r8(&r, 8), r8(&r, 0), r16(&r, 2), r32(&r, win);
	return send_req(c, &r);
}

int x_unmap(XConn *c, uint32_t win) {
	Req r = {.n = 0};
	r8(&r, 10), r8(&r, 0), r16(&r, 2), r32(&r, win);
	return send_req(c, &r);
}

int x_create_gc(XConn *c, uint32_t gc, uint32_t win) {
	Req r = {.n = 0};   /* CreateGC, graphics-exposures off */
	r8(&r, 55), r8(&r, 0), r16(&r, 5), r32(&r, gc), r32(&r, win), r32(&r, 0x10000), r32(&r, 0);
	return send_req(c, &r);
}

int x_copy_area(XConn *c, uint32_t src, uint32_t dst, uint32_t gc, int sx, int sy, int dx, int dy, int w, int h) {
	Req r = {.n = 0};   /* CopyArea */
	r8(&r, 62), r8(&r, 0), r16(&r, 7), r32(&r, src), r32(&r, dst), r32(&r, gc);
	r16(&r, (unsigned)sx & 0xffff), r16(&r, (unsigned)sy & 0xffff), r16(&r, (unsigned)dx & 0xffff), r16(&r, (unsigned)dy & 0xffff);
	r16(&r, (unsigned)w), r16(&r, (unsigned)h);
	return send_req(c, &r);
}

int x_put_image(XConn *c, uint32_t win, uint32_t gc, const uint8_t *buf, int stride, int x, int y, int w, int h,
		int maxw, int maxh) {
	int x1 = x + w;
	x &= ~3, x1 = (x1 + 3) & ~3;
	if (x < 0) x = 0;
	if (x1 > maxw) x1 = maxw & ~3;
	if (y < 0) h += y, y = 0;
	if (y + h > maxh) h = maxh - y;
	w = x1 - x;
	if (w <= 0 || h <= 0) return 0;
	int rows = (int)((c->maxreq - 24) / (unsigned)w);
	static uint8_t *tmp;
	static size_t tmpn;
	size_t need = (size_t)w * (size_t)(rows < h ? rows : h);
	if (need > tmpn) {
		free(tmp);
		tmp = malloc(need);
		tmpn = tmp ? need : 0;
		if (!tmp) return -1;
	}
	for (int y0 = y; y0 < y + h; y0 += rows) {
		int hh = y + h - y0 < rows ? y + h - y0 : rows;
		for (int k = 0; k < hh; k++) memcpy(tmp + (size_t)k * w, buf + (size_t)(y0 + k) * stride + x, (size_t)w);
		Req r = {.n = 0};   /* PutImage ZPixmap, depth 8 */
		r8(&r, 72), r8(&r, 2), r16(&r, (unsigned)(6 + w * hh / 4)), r32(&r, win), r32(&r, gc);
		r16(&r, (unsigned)w), r16(&r, (unsigned)hh), r16(&r, (unsigned)x), r16(&r, (unsigned)y0);
		r8(&r, 0), r8(&r, 8), r16(&r, 0);
		if (send_req(c, &r) < 0 || put_all(c, tmp, (size_t)w * hh) < 0) return -1;
	}
	return 0;
}

/* read until the reply to request SEQ (32 bytes into REP, its extra bytes skipped); events and
 * other packets on the way are dropped. -1 on an error for SEQ or a lost connection */
static int wait_reply(XConn *c, uint16_t seq, uint8_t rep[32]) {
	for (;;) {
		if (get_all(c, rep, 32) < 0) return -1;
		int code = rep[0] & 0x7f;
		if (code == XE_REPLY) {
			if (skip(c, (size_t)x_g32(rep + 4) * 4) < 0) return -1;
			if (x_g16(rep + 2) == seq) return 0;
		} else if (code == XE_ERROR && x_g16(rep + 2) == seq) {
			return -1;
		}
	}
}

uint32_t x_intern(XConn *c, const char *name) {
	size_t n = strlen(name), pad = (4 - n % 4) % 4;
	Req r = {.n = 0};   /* InternAtom, create if missing */
	r8(&r, 16), r8(&r, 0), r16(&r, (unsigned)(2 + (n + pad) / 4)), r16(&r, (unsigned)n), r16(&r, 0);
	if (send_req(c, &r) < 0 || put_all(c, name, n) < 0 || put_all(c, "\0\0\0", pad) < 0) return 0;
	uint8_t rep[32];
	return wait_reply(c, c->seq, rep) < 0 ? 0 : x_g32(rep + 8);
}

int x_wm_message(XConn *c, uint32_t win, uint32_t type, const uint8_t data[20]) {
	Req r = {.n = 0};   /* SendEvent to the root, for the window manager (SubstructureRedirect|Notify) */
	r8(&r, 25), r8(&r, 0), r16(&r, 11), r32(&r, c->root), r32(&r, 0x100000 | 0x80000);
	r8(&r, 33), r8(&r, 8), r16(&r, 0), r32(&r, win), r32(&r, type);   /* ClientMessage, format 8 */
	for (int i = 0; i < 20; i++) r8(&r, data[i]);
	return send_req(c, &r);
}

int x_send_event(XConn *c, uint32_t dest, uint32_t mask, const uint8_t ev[32]) {
	Req r = {.n = 0};
	r8(&r, 25), r8(&r, 0), r16(&r, 11), r32(&r, dest), r32(&r, mask);
	for (int i = 0; i < 32; i++) r8(&r, ev[i]);
	return send_req(c, &r);
}

int x_sync(XConn *c) {
	Req r = {.n = 0};   /* GetInputFocus: any request with a reply will do */
	r8(&r, 43), r8(&r, 0), r16(&r, 1);
	if (send_req(c, &r) < 0) return -1;
	uint8_t rep[32];
	return wait_reply(c, c->seq, rep);
}

int x_next_event(XConn *c, uint8_t ev[32], int timeout_ms) {
	for (;;) {
		if (c->fd < 0) return -1;
		struct pollfd p = {c->fd, POLLIN, 0};
		int r = poll(&p, 1, timeout_ms);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return r < 0 ? -1 : 0;
		if (get_all(c, ev, 32) < 0) return -1;
		if ((ev[0] & 0x7f) != XE_REPLY) return 1;
		if (skip(c, (size_t)x_g32(ev + 4) * 4) < 0) return -1;
	}
}

void x_drain(XConn *c) {
	uint8_t ev[32];
	while (x_next_event(c, ev, 0) > 0) {}
}
