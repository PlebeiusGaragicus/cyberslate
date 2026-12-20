/*
 * hwkbd.c — Bluetooth keyboard and hardware page-turn button reader. Once a Bluetooth keyboard is paired, btmanagerd
 * creates an input device via /dev/uhid each time it connects (a keypress reconnects it); this finds it among
 * /dev/input/event* (a device with letter keys) and emits the toolkit's FIFO lines:
 *   CS kbd 1 | CS kbd 0      connected / disconnected (ui.c: hw_keyboard; on-screen keyboard hides)
 *   CS type KEY              key press and repeats (ui.c: EV_TYPE; names in ui.h), US layout
 *   CS key pageup|pagedown   Page Up / Page Down (EV_KEY)
 * Not grabbed: nothing else reads it (Amazon's X server adds no input devices after startup).
 * Hardware page-turn buttons (e.g. Oasis 3 gpio-keys: KEY_PAGEUP, KEY_PAGEDOWN, no letters) are read here too as
 * `key pageup|pagedown`, ungrabbed so Amazon's UI beneath still sees them.
 * uhid_allow: btmanagerd runs as group `bluetooth` while /dev/uhid resets to root:root 0660 on tmpfs at boot, so
 * permissions must be opened before a paired keyboard can register as an input device.
 */
#include <stddef.h>
#include <stdint.h>
#include "cyberslate.h"   /* (before linux/input.h: its EV_KEY macro would break ui.h's enum; below it, EV_KEY is the kernel's) */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

void uhid_allow(void) {
	struct stat st;
	struct group *g = getgrnam("bluetooth");
	if (!g || stat("/dev/uhid", &st) != 0) return;
	if (st.st_gid == g->gr_gid && (st.st_mode & 0660) == 0660) return;
	if (chown("/dev/uhid", 0, g->gr_gid) == 0 && chmod("/dev/uhid", 0660) == 0)
		logm("hwkbd: /dev/uhid is root:bluetooth 0660 now (Bluetooth keyboards become input devices)");
	else
		logm("hwkbd: /dev/uhid: %s", strerror(errno));
}

#define BIT(b, n) ((b)[(n) / 8] & (1 << ((n) % 8)))
static int open_keyboard(char *name, size_t n) {
	DIR *d = opendir("/dev/input");
	struct dirent *de;
	int found = -1;
	while (d && found < 0 && (de = readdir(d))) {
		if (strncmp(de->d_name, "event", 5)) continue;
		char p[300];
		snprintf(p, sizeof(p), "/dev/input/%s", de->d_name);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		unsigned char keys[KEY_MAX / 8 + 1] = {0};
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && BIT(keys, KEY_A) && BIT(keys, KEY_Z) &&
		    BIT(keys, KEY_SPACE)) {
			found = fd;
			name[0] = 0;
			if (ioctl(fd, EVIOCGNAME(n - 1), name) < 0) snprintf(name, n, "%s", de->d_name);
			name[n - 1] = 0;
		} else
			close(fd);
	}
	if (d) closedir(d);
	return found;
}
static int open_pagekeys(void) {   /* hardware page-turn buttons (Oasis 3 PAGEUP/PAGEDOWN, Kobo F23/F24), -1 none */
	for (int i = 0; i < 16; i++) {
		char p[32];
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		unsigned char keys[KEY_MAX / 8 + 1] = {0};
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && !BIT(keys, KEY_A) &&
		    ((BIT(keys, KEY_PAGEUP) && BIT(keys, KEY_PAGEDOWN)) ||
		     (BIT(keys, KEY_F23) && BIT(keys, KEY_F24))))
			return fd;
		close(fd);
	}
	return -1;
}
int hwkbd_present(void) {
	char name[128];
	int fd = open_keyboard(name, sizeof(name));
	if (fd < 0) return 0;
	close(fd);
	return 1;
}
int hwkbd_has_pagekeys(void) {
	static int cached = -1;
	const char *e = getenv("CYBERSLATE_PAGEKEYS");
	if (e && *e) return e[0] == '1';
	if (cached >= 0) return cached;
	int fd = open_pagekeys();
	if (fd >= 0) { close(fd); cached = 1; }
	else cached = 0;
	return cached;
}

static char ch(int code, int shift, int caps) {
	static const struct { int from; const char *lo, *hi; } R[] = {
		{KEY_1, "1234567890-=", "!@#$%^&*()_+"},
		{KEY_Q, "qwertyuiop[]", "QWERTYUIOP{}"},
		{KEY_A, "asdfghjkl;'`", "ASDFGHJKL:\"~"},
		{KEY_BACKSLASH, "\\zxcvbnm,./", "|ZXCVBNM<>?"},
	};
	for (size_t i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
		int k = code - R[i].from;
		if (k < 0 || k >= (int)strlen(R[i].lo)) continue;
		char c = R[i].lo[k];
		if (c >= 'a' && c <= 'z') shift ^= caps;
		return shift ? R[i].hi[k] : c;
	}
	return code == KEY_KPASTERISK ? '*' : code == KEY_SPACE ? ' ' : 0;
}
static const char *named(int code) {
	switch (code) {
	case KEY_BACKSPACE: return "backspace";
	case KEY_TAB: return "tab";
	case KEY_ENTER: case KEY_KPENTER: return "enter";
	case KEY_ESC: return "esc";
	case KEY_DELETE: return "delete";
	case KEY_HOME: return "home";
	case KEY_END: return "end";
	case KEY_UP: return "up";
	case KEY_DOWN: return "down";
	case KEY_LEFT: return "left";
	case KEY_RIGHT: return "right";
	}
	return NULL;
}

static int fb0_rotate(void) {
	char b[16] = "";
	int fd = open("/sys/class/graphics/fb0/rotate", O_RDONLY);
	if (fd < 0) return 1;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0) return 1;
	b[n] = 0;
	return atoi(b) & 3;
}

/* ---- Direct non-blocking in-process reader (polled inside ui_loop()) ------------------------------------------- */
static struct {
	int pk_fd, kbd_fd;
	int shift, ctrl, alt, caps;
	int f23_top, f24_top;
	char name[128];
} g_hk = {.pk_fd = -1, .kbd_fd = -1, .f23_top = 1, .f24_top = 0};

int hwkbd_ctx_open(void) {
	if (g_hk.pk_fd < 0) g_hk.pk_fd = open_pagekeys();
	if (g_hk.kbd_fd < 0 && (g_hk.kbd_fd = open_keyboard(g_hk.name, sizeof(g_hk.name))) >= 0) {
		logm("hwkbd: %s connected", g_hk.name);
		g_hk.shift = g_hk.ctrl = g_hk.alt = g_hk.caps = 0;
		ui_inject_kbd(1);
	}
	return 0;
}

int hwkbd_ctx_pk_fd(void) { return g_hk.pk_fd; }
int hwkbd_ctx_kbd_fd(void) { return g_hk.kbd_fd; }

int hwkbd_ctx_poll_hotplug(void) {
	if (g_hk.kbd_fd >= 0) return -1;
	int fd = open_keyboard(g_hk.name, sizeof(g_hk.name));
	if (fd < 0) return -1;
	g_hk.kbd_fd = fd;
	g_hk.shift = g_hk.ctrl = g_hk.alt = g_hk.caps = 0;
	logm("hwkbd: %s connected", g_hk.name);
	ui_inject_kbd(1);
	return fd;
}

void hwkbd_ctx_step_pk(void) {
	if (g_hk.pk_fd < 0) return;
	struct input_event ev[64];
	for (;;) {
		ssize_t m = read(g_hk.pk_fd, ev, sizeof(ev));
		if (m <= 0) break;
		for (int i = 0; i < (int)(m / (ssize_t)sizeof(ev[0])); i++) {
			if (ev[i].type == EV_MSC && ev[i].code == MSC_RAW) {
				if (ev[i].value == 0x18) on_power("rot", 1);
				else if (ev[i].value == 0x17) on_power("rot", 3);
				continue;
			}
			if (ev[i].type != EV_KEY || (ev[i].value != 0 && ev[i].value != 1)) continue;
			int down = ev[i].value == 1;
			if (ev[i].code == KEY_PAGEUP) ui_inject_pagebtn(0, down);
			else if (ev[i].code == KEY_PAGEDOWN) ui_inject_pagebtn(1, down);
			else if (ev[i].code == KEY_F23 || ev[i].code == KEY_F24) {
				int *slot = ev[i].code == KEY_F23 ? &g_hk.f23_top : &g_hk.f24_top;
				if (down) *slot = (ev[i].code == KEY_F23) ^ (fb0_rotate() == 3);
				ui_inject_pagebtn(*slot ? 0 : 1, down);
			}
		}
	}
}

int hwkbd_ctx_step_kbd(void) {
	if (g_hk.kbd_fd < 0) return -1;
	struct input_event ev[64];
	for (;;) {
		ssize_t n = read(g_hk.kbd_fd, ev, sizeof(ev));
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
		if (n <= 0) {
			logm("hwkbd: %s gone", g_hk.name);
			close(g_hk.kbd_fd);
			g_hk.kbd_fd = -1;
			ui_inject_kbd(0);
			return -1;
		}
		for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++) {
			if (ev[i].type != EV_KEY) continue;
			int c = ev[i].code, v = ev[i].value;
			if (c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT) { g_hk.shift = v != 0; continue; }
			if (c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL || c == KEY_LEFTMETA || c == KEY_RIGHTMETA) { g_hk.ctrl = v != 0; continue; }
			if (c == KEY_LEFTALT || c == KEY_RIGHTALT) { g_hk.alt = v != 0; continue; }
			if (!v) continue;
			if (c == KEY_CAPSLOCK) { g_hk.caps ^= v == 1; continue; }
			if (c == KEY_PAGEUP || c == KEY_PAGEDOWN) { ui_inject_key(c == KEY_PAGEUP ? "pageup" : "pagedown"); continue; }
			const char *nm = named(c);
			char k[24], one[2] = {ch(c, g_hk.shift && !g_hk.ctrl && !g_hk.alt, g_hk.caps), 0};
			if (!nm && !one[0]) continue;
			if (!nm) nm = one[0] == ' ' ? "space" : one;
			snprintf(k, sizeof(k), "%s%s%s", g_hk.shift && !one[0] ? "s+" : "", g_hk.ctrl ? "c+" : g_hk.alt ? "a+" : "", nm);
			ui_inject_type(k);
		}
	}
}

void hwkbd_ctx_close(void) {
	if (g_hk.pk_fd >= 0) close(g_hk.pk_fd), g_hk.pk_fd = -1;
	if (g_hk.kbd_fd >= 0) close(g_hk.kbd_fd), g_hk.kbd_fd = -1;
}

/* Legacy FIFO runner (kept unused for compatibility if needed) */
static int out_fd;
static void emit(const char *what, const char *arg) {
	char s[64];
	int n = snprintf(s, sizeof(s), "%ld %s %s 0 0 0\n", boot_cs(), what, arg);
	if (write(out_fd, s, (size_t)n) < 0) _exit(1);
}
static void emit_btn(const char *which, int down) {
	char s[64];
	int n = snprintf(s, sizeof(s), "%ld pagebtn %s %d 0 0\n", boot_cs(), which, down ? 1 : 0);
	if (write(out_fd, s, (size_t)n) < 0) _exit(1);
}

/* the child's loop (main.c): never returns */
void hwkbd_run(int out) {
	out_fd = out;
	int fd = -1, shift = 0, ctrl = 0, alt = 0, caps = 0, pk = open_pagekeys();
	int f23_top = 1, f24_top = 0;   /* latch rotation-resolved slot on press so release matches even if tilted mid-hold */
	char name[128];
	for (;;) {
		if (fd < 0 && (fd = open_keyboard(name, sizeof(name))) >= 0) {
			logm("hwkbd: %s connected", name);
			shift = ctrl = alt = caps = 0;
			emit("kbd", "1");
		}
		struct pollfd p[2] = {{fd, POLLIN, 0}, {pk, POLLIN, 0}};   /* (poll skips a -1) */
		if (poll(p, 2, fd < 0 ? 2000 : -1) < 0) continue;   /* (no keyboard: looked for again every 2 s) */
		struct input_event ev[64];
		if (pk >= 0 && p[1].revents) {   /* hardware page-turn buttons and KX122 tilt events on gpio-keys */
			ssize_t m = read(pk, ev, sizeof(ev));
			for (int i = 0; i < (int)(m / (ssize_t)sizeof(ev[0])); i++) {
				if (ev[i].type == EV_MSC && ev[i].code == MSC_RAW) {
					/* KX122 hardware-debounced portrait orientation (0x18 right-handed, 0x17 left-handed) */
					if (ev[i].value == 0x18) emit("rot", "1");
					else if (ev[i].value == 0x17) emit("rot", "3");
					continue;
				}
				if (ev[i].type != EV_KEY || (ev[i].value != 0 && ev[i].value != 1)) continue;
				int down = ev[i].value == 1;
				if (ev[i].code == KEY_PAGEUP) emit_btn("top", down);
				else if (ev[i].code == KEY_PAGEDOWN) emit_btn("bot", down);
				else if (ev[i].code == KEY_F23 || ev[i].code == KEY_F24) {
					int *slot = ev[i].code == KEY_F23 ? &f23_top : &f24_top;
					if (down) *slot = (ev[i].code == KEY_F23) ^ (fb0_rotate() == 3);
					emit_btn(*slot ? "top" : "bot", down);
				}
			}
		}
		if (fd < 0 || !p[0].revents) continue;
		ssize_t n = read(fd, ev, sizeof(ev));
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
		if (n <= 0) {   /* (ENODEV: it disconnected; a keypress on it reconnects it) */
			logm("hwkbd: %s gone", name);
			close(fd), fd = -1;
			emit("kbd", "0");
			continue;
		}
		for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++) {
			if (ev[i].type != EV_KEY) continue;
			int c = ev[i].code, v = ev[i].value;   /* (v: 1 down, 2 a repeat, 0 up) */
			if (c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT) { shift = v != 0; continue; }
			if (c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL || c == KEY_LEFTMETA || c == KEY_RIGHTMETA) { ctrl = v != 0; continue; }
			if (c == KEY_LEFTALT || c == KEY_RIGHTALT) { alt = v != 0; continue; }
			if (!v) continue;
			if (c == KEY_CAPSLOCK) { caps ^= v == 1; continue; }
			if (c == KEY_PAGEUP || c == KEY_PAGEDOWN) { emit("key", c == KEY_PAGEUP ? "pageup" : "pagedown"); continue; }
			const char *nm = named(c);
			char k[24], one[2] = {ch(c, shift && !ctrl && !alt, caps), 0};   /* (a shortcut: its plain letter) */
			if (!nm && !one[0]) continue;
			if (!nm) nm = one[0] == ' ' ? "space" : one;   /* (a character: shift is already in it) */
			snprintf(k, sizeof(k), "%s%s%s", shift && !one[0] ? "s+" : "", ctrl ? "c+" : alt ? "a+" : "", nm);
			emit("type", k);
		}
	}
}
