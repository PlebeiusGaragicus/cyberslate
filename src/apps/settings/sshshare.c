/*
 * sshshare.c — SSH › Add a computer (the CyberSlate only, 2026-11-13; the user: "tap a button and show a QR code that
 * has encoded the connection string and private key so I can connect … a new laptop … I could use the webcam or a
 * mobile phone to extract the data", and Web config "copy/download an id_ed25519 … (name that file better) and it can
 * have instructions for setting up and getting connected").
 *
 * One key for computers: made here (dropbearkey -t ed25519, its file turned into OpenSSH's own format, which ssh reads),
 * its public half added to sshd's authorized_keys (/mnt/us/sshd/authorized_keys, and the live copy dropbear reads while
 * SSH is on) with the comment COMMENT, its private half kept in the secrets folder (/var/local/rossini, root's, never
 * /mnt/us: anything over USB sees that). Forget (two taps) takes both away: that computer can't log in any more.
 * Shown as a QR code (a few lines to paste into a Terminal: the key saved as ~/.ssh/cyberslate_ed25519, then ssh), and
 * as a download from Web config's page (webconfig.c: /TOKEN/ssh). Anyone who sees the code can log in as root.
 *
 * Bitchit (the credit chit, keys of money) never has this: app_ssh.c reaches it only through ssh_share_open, which only
 * cyberslate.c's prog_init sets, and this file isn't in Bitchit's build (AGENTS.md, "Bitchit holds keys").
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfg.h"
#include "qrcodegen.h"
#include "rossini.h"
#include "sshshare.h"

extern const char *ssh_keys_file, *ssh_dropbear, *ssh_name;   /* (app_ssh.c, set by shell.c for the Basic's sshd/) */
#define COMMENT "cyberslate-computer"
#define SECRET "ssh-computer-key"            /* the private key, OpenSSH's format */
#define LIVE_KEYS "/var/run/kssh/authorized_keys /dev/kssh/authorized_keys"   /* (sshd.sh's AUTHDIRS: the copy dropbear reads) */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static size_t b64(const uint8_t *s, size_t n, char *o) {   /* O: 4 * ((N + 2) / 3) + 1 */
	size_t k = 0;
	for (size_t i = 0; i < n; i += 3) {
		uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? (uint32_t)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
		o[k++] = B64[v >> 18 & 63], o[k++] = B64[v >> 12 & 63];
		o[k++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
		o[k++] = i + 2 < n ? B64[v & 63] : '=';
	}
	o[k] = 0;
	return k;
}
typedef struct { uint8_t b[512]; size_t n; } Buf;
static void put32(Buf *b, uint32_t v) { for (int i = 3; i >= 0; i--) b->b[b->n++] = (uint8_t)(v >> (i * 8)); }
static void putb(Buf *b, const void *p, size_t n) { memcpy(b->b + b->n, p, n), b->n += n; }
static void puts_(Buf *b, const void *p, size_t n) { put32(b, (uint32_t)n), putb(b, p, n); }

static void key_path(char *p, size_t n) { secret_path(p, n, SECRET); }
int ssh_share_have(void) {   /* (sshshare.h) the key for computers is made (and not forgotten) */
	char p[600];
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_SSH_SHARE_DEMO")) return 1;
	key_path(p, sizeof(p));
	return access(p, R_OK) == 0;
}
int ssh_share_pem(char *o, size_t n) {   /* (sshshare.h) the private key, OpenSSH's format; 0: none */
	char p[600];
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_SSH_SHARE_DEMO")) {   /* (previews: a made-up key, the length of a real one) */
		snprintf(o, n, "-----BEGIN OPENSSH PRIVATE KEY-----\n");
		for (int i = 0; i < 5; i++) strncat(o, "b3BlbnNzaC1rZXktdjEAAAAABG5vbmUAAAAEbm9uZQAAAAAAAAABAAAAMwAAAAtzc2gtZW\n", n - strlen(o) - 1);
		strncat(o, "-----END OPENSSH PRIVATE KEY-----\n", n - strlen(o) - 1);
		return 1;
	}
	key_path(p, sizeof(p));
	return read_file(p, o, n) > 0 && strstr(o, "BEGIN OPENSSH PRIVATE KEY");
}
const char *ssh_share_host(void) { return ssh_name ? ssh_name : "cyberslate.local"; }   /* (sshshare.h) */

/* every authorized_keys: lines with COMMENT dropped; LINE (if any) added */
static void keys_edit(const char *line) {
	char files[700];
	snprintf(files, sizeof(files), "%s %s", ssh_keys_file ? ssh_keys_file : "/mnt/us/sshd/authorized_keys", LIVE_KEYS);
	for (char *f = strtok(files, " "); f; f = strtok(NULL, " ")) {
		static char in[16384], out[16384];
		int had = read_file(f, in, sizeof(in));
		if (had < 0 && f != files) continue;   /* (the live copy: only while SSH is on) */
		if (had < 0) in[0] = 0;
		size_t k = 0;
		for (char *l = in; *l;) {
			char *e = strchr(l, '\n');
			size_t len = e ? (size_t)(e - l) : strlen(l);
			char keep = l[len];
			l[len] = 0;
			int ours = strstr(l, " " COMMENT) != NULL;   /* (ours: made here) */
			l[len] = keep;
			if (!ours && len && k + len + 2 < sizeof(out)) memcpy(out + k, l, len), k += len, out[k++] = '\n';
			l += len + (e ? 1 : 0);
		}
		if (line && k + strlen(line) + 2 < sizeof(out)) k += (size_t)snprintf(out + k, sizeof(out) - k, "%s\n", line);
		out[k] = 0;
		if (write_file(f, out) == 0) chmod(f, 0600);
		else logm("ssh: can't write %s", f);
	}
}

/* (sshshare.h) the key made: 0, or why not in ERR */
int ssh_share_make(char *err, size_t en) {
	char tmp[600], cmd[1400], out[512];
	secret_path(tmp, sizeof(tmp), "ssh-computer.dropbear");
	unlink(tmp);
	snprintf(cmd, sizeof(cmd), "'%s' dropbearkey -t ed25519 -f '%s' 2>&1", ssh_dropbear ? ssh_dropbear : "/mnt/us/sshd/dropbearmulti", tmp);
	int st = run(cmd, out, sizeof(out));
	uint8_t k[128];
	int fd = open(tmp, O_RDONLY), n = fd >= 0 ? (int)read(fd, k, sizeof(k)) : -1;
	if (fd >= 0) close(fd);
	unlink(tmp);
	/* dropbear's: string "ssh-ed25519", uint32 64, the seed (32), the public key (32) */
	if (st != 0 || n != 83 || memcmp(k, "\0\0\0\x0bssh-ed25519\0\0\0\x40", 19)) {
		snprintf(err, en, "Couldn't make the key (dropbearkey: %d, %d bytes)", st, n);
		logm("ssh: %s", err);
		return -1;
	}
	const uint8_t *seed = k + 19, *pub = k + 51;
	Buf pb = {.n = 0}, pv = {.n = 0}, f = {.n = 0};
	puts_(&pb, "ssh-ed25519", 11), puts_(&pb, pub, 32);   /* the public key's blob */
	uint32_t check;
	int rf = open("/dev/urandom", O_RDONLY);
	if (rf < 0 || read(rf, &check, 4) != 4) check = (uint32_t)getpid() * 2654435761u;
	if (rf >= 0) close(rf);
	put32(&pv, check), put32(&pv, check);   /* (OpenSSH's private section: two checks, the key, its comment, padding) */
	puts_(&pv, "ssh-ed25519", 11), puts_(&pv, pub, 32);
	put32(&pv, 64), putb(&pv, seed, 32), putb(&pv, pub, 32);
	puts_(&pv, COMMENT, strlen(COMMENT));
	for (uint8_t i = 1; pv.n % 8; i++) pv.b[pv.n++] = i;
	putb(&f, "openssh-key-v1", 15);   /* (with its NUL) */
	puts_(&f, "none", 4), puts_(&f, "none", 4), puts_(&f, "", 0), put32(&f, 1);
	puts_(&f, pb.b, pb.n), puts_(&f, pv.b, pv.n);
	char b[800], pem[1200], line[200];
	size_t bl = b64(f.b, f.n, b), o = (size_t)snprintf(pem, sizeof(pem), "-----BEGIN OPENSSH PRIVATE KEY-----\n");
	for (size_t i = 0; i < bl; i += 70) o += (size_t)snprintf(pem + o, sizeof(pem) - o, "%.70s\n", b + i);
	snprintf(pem + o, sizeof(pem) - o, "-----END OPENSSH PRIVATE KEY-----\n");
	b64(pb.b, pb.n, b);
	snprintf(line, sizeof(line), "ssh-ed25519 %s %s", b, COMMENT);
	memset(k, 0, sizeof(k)), memset(&pv, 0, sizeof(pv)), memset(&f, 0, sizeof(f));
	char p[600];
	key_path(p, sizeof(p));
	if (write_file(p, pem) != 0) {
		memset(pem, 0, sizeof(pem));
		snprintf(err, en, "Couldn't save the key in %s", secrets_dir());
		return -1;
	}
	chmod(p, 0600);
	memset(pem, 0, sizeof(pem));
	keys_edit(line);
	logm("ssh: a key for computers made (%s)", COMMENT);
	return 0;
}
/* (sshshare.h) forgotten: out of every authorized_keys, the private half deleted */
void ssh_share_forget(void) {
	char p[600];
	keys_edit(NULL);
	key_path(p, sizeof(p));
	unlink(p);
	logm("ssh: the key for computers forgotten");
}
/* (sshshare.h) the lines a Terminal takes: the key saved as ~/.ssh/cyberslate_ed25519, then ssh */
int ssh_share_script(char *o, size_t n) {
	char pem[1200];
	if (!ssh_share_pem(pem, sizeof(pem))) return 0;
	snprintf(o, n,
		 "mkdir -p ~/.ssh && cat > ~/.ssh/" SSH_SHARE_FILE " <<'KEY'\n%sKEY\n"
		 "chmod 600 ~/.ssh/" SSH_SHARE_FILE " && ssh -i ~/.ssh/" SSH_SHARE_FILE " -p 2222 root@%s\n",
		 pem, ssh_share_host());
	memset(pem, 0, sizeof(pem));
	return 1;
}

/* ---- the screen: SSH › Add a computer -------------------------------------------------------------------------------- */
enum { HOT_MAKE = 1, HOT_SHOW, HOT_FORGET, HOT_KEEP, HOT_FORGET_IT };
static int shown, armed;   /* the QR code up; the card's Forget tapped once */
static char done_msg[160];   /* after a Forget: said under the header */
Screen ssh_forget_screen;
static int other_keys(void) {   /* authorized_keys' lines that aren't ours (the Mac's deploy key, …) */
	char b[16384];
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_SSH_SHARE_DEMO")) return 1;   /* (previews: the Mac's key) */
	if (read_file(ssh_keys_file ? ssh_keys_file : "/mnt/us/sshd/authorized_keys", b, sizeof(b)) <= 0) return 0;
	int n = 0;
	for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n"))
		if (*l && *l != '#' && !strstr(l, " " COMMENT)) n++;
	return n;
}
/* Forget, a small link at the foot (the user, 2026-11-13: "a very large forget this key button.. that's so dangerous...
 * a warning popup explaining how dangerous that is.. and we need confirmations for sure"): it opens a card saying what
 * goes, Keep the key the big black button; Forget the key asks a second tap there (relabelled), a tap outside: kept */
static void forget_link(double y) {
	const char *l = "Forget this key\xe2\x80\xa6";
	double w = text_w(SEMI, 10, l);
	text_box(SEMI, 10, (DW - w) / 2, y, w, 44, CENTRE, DARK, l);
	hline((DW - w) / 2, (DW + w) / 2, y + 36, 1.5, DARK);
	hot(HOT_FORGET, (DW - w) / 2 - 30, y - 14, w + 60, 72, 20);
}
static char err[160];
#define QR_Y (HEADER_H + 30)
#define QR_BOX 560.0
static void qr_big(const char *text, double cx, double y, double box) {   /* (up to version 25: a key is ~650 bytes) */
	static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(25)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(25)];
	if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 25, qrcodegen_Mask_AUTO, true)) {
		text_box(SANS, 10, MARGIN, y + box / 2 - 30, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Too long for a QR code");
		return;
	}
	int nm = qrcodegen_getSize(qr), m = px(box) / (nm + 8);
	int side = m * nm, dx = (int)(X(cx) - side / 2.0), dy = (int)(Y(y + box / 2) - side / 2.0);
	double d = m / U;
	for (int r = 0; r < nm; r++)
		for (int c = 0; c < nm; c++)
			if (qrcodegen_getModule(qr, c, r)) fill_rect(ux(dx + c * m), uy(dy + r * m), d, d, BLACK);
	memset(qr, 0, sizeof(qr)), memset(tmp, 0, sizeof(tmp));
}
static void sh_draw(void) {
	clear_screen(WHITE);
	header("Add a computer", NULL, 0);
	double y = HEADER_H + 30;
	if (!ssh_share_have()) {
		text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, BLACK,
			  "Makes a key that logs in to this Kindle as root, for a laptop or a phone. It's shown here as a QR "
			  "code and offered by Web config as a file to download, with the steps to connect.");
		text_wrap(SANS, 11, MARGIN, y + 200, DW - 2 * MARGIN, 0, 0, LEFT, BLACK,
			  "Anyone who sees the code or gets the file can log in. Forget the key here when your computers "
			  "have it, or if it's been seen.");
		if (err[0] || done_msg[0]) text_wrap(SEMI, 10, MARGIN, y + 400, DW - 2 * MARGIN, 2, 0, CENTRE, BLACK, err[0] ? err : done_msg);
		button(HOT_MAKE, MARGIN, 840, DW - 2 * MARGIN, 110, "Make the key", 1);
		return;
	}
	if (shown) {
		forget_link(DH - 80);
		char s[2400];
		if (ssh_share_script(s, sizeof(s))) qr_big(s, DW / 2, QR_Y, QR_BOX), memset(s, 0, sizeof(s));
		text_wrap(SANS, 10, MARGIN, QR_Y + QR_BOX + 6, DW - 2 * MARGIN, 3, 0, CENTRE, BLACK,
			  "Scan it with a phone or a camera, then paste the text into a Terminal on the computer: it saves "
			  "the key as ~/.ssh/" SSH_SHARE_FILE " and connects (SSH on).");
	} else {
		text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, BLACK,
			  "A key for computers is set up. Show it as a QR code to scan, or open Web config on the computer "
			  "and download " SSH_SHARE_FILE " with the steps to connect.");
		char s[200];
		snprintf(s, sizeof(s), "ssh -i ~/.ssh/" SSH_SHARE_FILE " -p 2222 root@%s", ssh_share_host());
		text_wrap(MONO, 9, MARGIN, y + 200, DW - 2 * MARGIN, 3, 0, CENTRE, DARK, s);
		text_wrap(SANS, 10, MARGIN, y + 330, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
			  "SSH must be on for the computer to connect (SSH, or the control center). Anyone who sees the code "
			  "can log in as root: show it only where no one else can see it.");
		button(HOT_SHOW, MARGIN, 800, DW - 2 * MARGIN, 110, "Show the QR code", 1);
	}
	forget_link(DH - 80);
}
static void sh_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_MAKE) {
		err[0] = done_msg[0] = 0;
		ssh_share_make(err, sizeof(err));
		redraw(RD_FAST);
	} else if (e->hot == HOT_SHOW) {
		shown = 1;
		logm("ssh: the key for computers shown");
		redraw(RD_FLASH);   /* (the code: every module clean) */
	} else if (e->hot == HOT_FORGET) {
		armed = 0;
		push(&ssh_forget_screen);   /* (the warning card) */
	}
}

/* ---- the warning card ---------------------------------------------------------------------------------------------- */
#define FC_X (MARGIN - 14)
#define FC_W (DW - 2 * MARGIN + 28)
#define FC_H 680.0
#define FC_Y ((DH - FC_H) / 2)
static Rect fc_area(void) { return drect(FC_X - 4, FC_Y - 4, FC_W + 16, FC_H + 16); }
static void fc_draw(void) {
	round_rect(FC_X + 8, FC_Y + 8, FC_W, FC_H, 24, BLACK);   /* (the control center's look: a hard shadow) */
	round_rect(FC_X, FC_Y, FC_W, FC_H, 24, WHITE);
	round_frame(FC_X, FC_Y, FC_W, FC_H, 24, 4, BLACK);
	double x = FC_X + 32, w = FC_W - 64, y = FC_Y + 28;
	disc(x + 26, y + 26, 26, BLACK);   /* (a warning: ! in a black disc) */
	text_box(BOLD, 15, x, y, 52, 52, CENTRE, WHITE, "!");
	text_box(BOLD, 14, x + 70, y, w - 70, 52, LEFT, BLACK, "Forget the key?");
	int others = other_keys();
	char b[600];
	snprintf(b, sizeof(b), "Every computer or phone that has %s can no longer log in to this Kindle over SSH, from now on. "
		 "To let one in again you'll need the Kindle in your hands: Add a computer makes a new key.", SSH_SHARE_FILE);
	double ty = text_wrap(SANS, 10.5, x, y + 76, w, 0, 0, LEFT, BLACK, b);
	if (others) snprintf(b, sizeof(b), "Other keys (%d) in authorized_keys stay as they are.", others);
	else snprintf(b, sizeof(b), "It's the only key: after this nothing can log in over SSH until you make a new one here.");
	text_wrap(SEMI, 10.5, x, ty + 14, w, 0, 0, LEFT, BLACK, b);
	button(HOT_KEEP, x, FC_Y + FC_H - 210, w, 92, "Keep the key", 1);
	button(HOT_FORGET_IT, x, FC_Y + FC_H - 106, w, 80, armed ? "Tap again to forget it" : "Forget the key", 0);
}
static void fc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_FORGET_IT) {
		if (!armed) { armed = 1; logm("ssh: forget the key for computers? (armed)"); redraw_overlay(); return; }
		armed = shown = 0;
		ssh_share_forget();
		snprintf(done_msg, sizeof(done_msg), "Forgotten: computers with it can't log in any more.");
		pop();
		redraw(RD_FLASH);
		return;
	}
	armed = 0;   /* (Keep the key, or a tap outside the card: kept) */
	logm("ssh: the key for computers kept");
	pop();
}
static void fc_enter(void) { armed = 0; }
Screen ssh_forget_screen = {.name = "ssh_forget", .enter = fc_enter, .draw = fc_draw, .event = fc_event, .overlay = 1, .blur = 1,
				   .area = fc_area};
static void sh_enter(void) {
	shown = armed = 0, err[0] = done_msg[0] = 0;
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_SSH_SHARE_DEMO")) shown = atoi(getenv("KAPPS_SSH_SHARE_DEMO")) > 1;   /* (2: the code) */
}
static void sh_leave(void) { shown = armed = 0; }
Screen ssh_share_screen = {.name = "ssh_share", .enter = sh_enter, .leave = sh_leave, .draw = sh_draw, .event = sh_event};
void ssh_share_push(void) { push(&ssh_share_screen); }   /* (cyberslate.c: ssh_share_open) */
