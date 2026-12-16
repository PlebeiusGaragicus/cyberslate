/*
 * x11.h — the few X11 requests our apps need, spoken directly over /tmp/.X11-unix/X0
 * (no libX11: the binary stays static, with nothing from the device's libraries).
 * The Kindle's Xorg runs without -auth, so a local client connects with no cookie.
 */
#ifndef CYBERSLATE_X11_H
#define CYBERSLATE_X11_H
#include <stdint.h>

typedef struct {
	int fd;
	uint32_t idbase, nextid, root;
	unsigned maxreq;      /* bytes per request */
	int width, height, depth;
	uint16_t seq;         /* requests sent (the server numbers replies with it) */
} XConn;

/* event masks */
#define XM_BUTTON_PRESS 0x4
#define XM_BUTTON_RELEASE 0x8
#define XM_POINTER_MOTION 0x40
#define XM_EXPOSURE 0x8000
#define XM_VISIBILITY 0x10000
#define XM_STRUCTURE 0x20000
/* event codes (byte 0 & 0x7f) */
enum { XE_ERROR = 0, XE_REPLY = 1, XE_BUTTON_PRESS = 4, XE_BUTTON_RELEASE = 5, XE_MOTION = 6, XE_EXPOSE = 12,
       XE_VISIBILITY = 15, XE_MAP = 19, XE_CONFIGURE = 22 };   /* (VisibilityNotify: byte 8, 2 = fully covered) */

int x_open(XConn *c);                       /* connect and read the setup; -1 on failure */
void x_close(XConn *c);
uint32_t x_new_id(XConn *c);
/* a top-level InputOutput window. PAINTED: white, backing store Always (X keeps its pixels while covered).
 * Not painted: background None and no backing store, so X never draws it (the app draws on the
 * framebuffer itself; X sends Expose when a window over it goes away) */
int x_create_window(XConn *c, uint32_t win, int w, int h, uint32_t event_mask, int painted);
int x_set_name(XConn *c, uint32_t win, const char *name);   /* WM_NAME: Amazon's winmgr reads it */
int x_select_input(XConn *c, uint32_t win, uint32_t event_mask);
int x_map(XConn *c, uint32_t win);
int x_unmap(XConn *c, uint32_t win);
int x_create_gc(XConn *c, uint32_t gc, uint32_t win);
/* the rect (x, y, w, h) of an 8-bit grey buffer (row pitch STRIDE) into WIN at the same place;
 * x and w are widened to multiples of 4 (ZPixmap rows pad to 32 bits) */
int x_put_image(XConn *c, uint32_t win, uint32_t gc, const uint8_t *buf, int stride, int x, int y, int w, int h,
		int maxw, int maxh);
/* a rect of SRC into DST (the server copies it: a window onto itself changes nothing but reports damage) */
int x_copy_area(XConn *c, uint32_t src, uint32_t dst, uint32_t gc, int sx, int sy, int dx, int dy, int w, int h);
uint32_t x_intern(XConn *c, const char *name);   /* round trip; 0 on failure */
/* a ClientMessage to the window manager about WIN (sent to the root) with 20 bytes of data */
int x_wm_message(XConn *c, uint32_t win, uint32_t type, const uint8_t data[20]);
/* EV (32 bytes) to DEST with MASK (SendEvent, no propagation) */
int x_send_event(XConn *c, uint32_t dest, uint32_t mask, const uint8_t ev[32]);
int x_sync(XConn *c);                       /* round trip: everything sent so far is done */
/* the next event (32 bytes), skipping replies; errors are returned too (code 0).
 * TIMEOUT_MS < 0 waits forever; returns 0 on timeout, -1 if the connection is gone */
int x_next_event(XConn *c, uint8_t ev[32], int timeout_ms);
void x_drain(XConn *c);                     /* discard whatever arrived (events, errors) without blocking */

static inline uint16_t x_g16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t x_g32(const uint8_t *p) { return x_g16(p) | (uint32_t)x_g16(p + 2) << 16; }
#endif
