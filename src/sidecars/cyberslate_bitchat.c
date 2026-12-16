/*
 * cyberslate_bitchat.c — `cyberslate-bitchat`: bitchat over Bluetooth LE for the Bitchat app (cyberslate/src/app_bitchat.c).
 * Uses Amazon's libace_bt.so on the Basic (btmanagerd keeps the radio, so headphones and keyboards stay connected;
 * declarations in ace_ble.h) or Broadcom's libbsa.so on the Oasis 3 (bsa_ble.h), and dlopen'ed zlib for raw inflate,
 * so it is a glibc helper like cyberslate-play. Crypto is built in (Monocypher and SHA-256) so it does not depend on
 * OpenSSL 3. The app starts it with pipes; it exits on `quit`, stdin EOF, SIGTERM, or parent exit (PR_SET_PDEATHSIG),
 * sending a LEAVE first (bounded to 10 s on shutdown). It scans, links to the best bitchat phone as a GATT client
 * (matching the service UUID first, else Apple's overflow bit of a backgrounded iPhone), and rescans if the link drops.
 *
 * Lines in (stdin) and out (stdout): fields split by tabs; in text, \ n and tab are written \\ \n \t.
 *   in:  nick NAME | say MID TEXT (a public message, split under 100 bytes; MID the app's) | dm PEER MSGID TEXT
 *        (private, Noise; a handshake first if needed) | read PEER MSGID (a read receipt) | quit
 *   out: me ID FINGERPRINT | state scanning|linking|linked|lost | peer ID DIRECT NICK TRUST (0 announced, 1 proven over
 *        Noise, 2 contested) | gone ID | pub ID TS NICK TEXT (TS: ms since 1970, on our clock) | dm ID MSGID TS TEXT
 *        (once per message ID) | sent MID | unsent MID | secure ID 1 FINGERPRINT | secure ID 0 |
 *        ack ID MSGID delivered|read|failed | log TEXT
 * Live packets are accepted within ±120 s of the linked phone's clock (which ours tracks), signing keys are bound over
 * Noise, unsigned handshakes and mismatched fragments from strangers cannot disrupt sessions or crash reassembly, a
 * lockfile (LOCKF) keeps one helper at a time, and stdout is non-blocking and buffered.
 * Keys: /var/local/cyberslate-bitchat/keys (64 bytes, made once and kept: phones pin our signing key to our ID), until a
 *   wipe: `cyberslate-bitchat -W` (the app's triple tap on its title) overwrites and deletes them, a new ID next time.
 *
 * Build (tools/build.sh): zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s cyberslate_bitchat.c
 *   -ldl -lpthread; no stdio data symbols (write() only, as cyberslate-play). On the Mac, `-T` tests the packets and
 *   Noise against a simulated phone (BITCHAT_LIBZ and BITCHAT_KEYS override the zlib and key paths).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "ace_ble.h"
#include "bsa_ble.h"

static const unsigned char SVC[16] = {0xF4, 0x7B, 0x5E, 0x2D, 0x4A, 0x9E, 0x4C, 0x5A, 0x9B, 0x3F, 0x8E, 0x1D, 0x2C, 0x3A, 0x4B, 0x5C};
static const unsigned char CHR[16] = {0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x4A, 0x5B, 0x8C, 0x9D, 0x0E, 0x1F, 0x2A, 0x3B, 0x4C, 0x5D};
static const unsigned char BCAST[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
#define KEYDIR "/var/local/cyberslate-bitchat"
#define PEER_TTL 180   /* s without an announce or a message: gone (Android's timeout) */

static pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER, lk = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s, stop = 1; }
static double now_s(void) {
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return tv.tv_sec + tv.tv_usec / 1e6;
}
static uint64_t now_ms(void) {
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
}
/* Mesh time: iPhones drop every live packet more than 120 s off their clock, and a Kindle long
 * offline drifts, so ours follows the linked phone's (learned from its own announces: clock_learn) */
static int64_t clk_off;   /* the phone's clock − ours, ms */
static int64_t ts_bias;   /* (the self-test's: frames built as if sent at another time) */
static uint64_t mesh_ms(void) { return (uint64_t)((int64_t)now_ms() + clk_off + ts_bias); }
static uint64_t local_ms(uint64_t ts) { return ts - (uint64_t)clk_off; }   /* a packet's time on our clock, for the app */
static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Output lines are buffered (up to 1 MiB) over non-blocking stdout so writes never stall the main loop or libace_bt
 * callbacks while holding lk if the app is busy on another screen. */
static char *obuf;
static size_t olen, ocap;
static void out_flush_locked(void) {
	size_t done = 0;
	while (done < olen) {
		ssize_t w = write(1, obuf + done, olen - done);
		if (w <= 0) break;
		done += (size_t)w;
	}
	if (done) memmove(obuf, obuf + done, olen - done), olen -= done;
}
static void out_flush(void) {
	pthread_mutex_lock(&out_mu);
	out_flush_locked();
	pthread_mutex_unlock(&out_mu);
}
static void out(const char *fmt, ...) {
	char b[2400];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	pthread_mutex_lock(&out_mu);
	if (olen + (size_t)n > ocap) {
		size_t c = ocap ? ocap * 2 : 16384;
		while (c < olen + (size_t)n) c *= 2;
		char *nb = c <= (1u << 20) ? realloc(obuf, c) : NULL;
		if (nb) obuf = nb, ocap = c;
	}
	if (olen + (size_t)n <= ocap) memcpy(obuf + olen, b, (size_t)n), olen += (size_t)n;   /* (else dropped: 1 MiB unread) */
	out_flush_locked();
	pthread_mutex_unlock(&out_mu);
}
#define logl(...) out("log\t" __VA_ARGS__)
/* text for a line: \ newline tab escaped, other control characters dropped */
static void esc(char *o, size_t cap, const unsigned char *s, int n) {
	size_t k = 0;
	for (int i = 0; i < n && k + 3 < cap; i++) {
		unsigned char c = s[i];
		if (c == '\\') o[k++] = '\\', o[k++] = '\\';
		else if (c == '\n') o[k++] = '\\', o[k++] = 'n';
		else if (c == '\t') o[k++] = '\\', o[k++] = 't';
		else if (c >= 0x20 && c != 0x7f) o[k++] = (char)c;
	}
	o[k] = 0;
}
static int unesc(char *s) {   /* in place; returns the length */
	int k = 0;
	for (int i = 0; s[i]; i++) {
		if (s[i] == '\\' && s[i + 1]) {
			i++;
			s[k++] = s[i] == 'n' ? '\n' : s[i] == 't' ? '\t' : s[i];
		} else s[k++] = s[i];
	}
	s[k] = 0;
	return k;
}
static void hexid(const unsigned char id[8], char out_[17]) { for (int i = 0; i < 8; i++) snprintf(out_ + 2 * i, 3, "%02x", id[i]); }
static int unhex8(const char *s, unsigned char id[8]) {
	for (int i = 0; i < 8; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
		id[i] = (unsigned char)v;
	}
	return s[16] ? -1 : 0;
}

/* ---- crypto: Monocypher 4.0.2 (third_party/monocypher: X25519, Ed25519, ChaCha20-Poly1305) and SHA-256 here --------
 * Built in (not dlopen'ed from OpenSSL) because the Oasis 3 only ships OpenSSL 1.0, which lacks these primitives. */
#include "third_party/monocypher/monocypher.h"
#include "third_party/monocypher/monocypher-ed25519.h"
typedef struct { unsigned char sk[64]; } EdKey;   /* Monocypher's Ed25519 secret key: the seed's expansion, then the public key */
static void ed_new(const unsigned char seed[32], EdKey *k) {
	unsigned char s[32], pub[32];
	memcpy(s, seed, 32);   /* (crypto_ed25519_key_pair wipes the seed it's given) */
	crypto_ed25519_key_pair(k->sk, pub, s);
}
static void ed_pubkey(const EdKey *k, unsigned char pub[32]) { memcpy(pub, k->sk + 32, 32); }
static int rand_bytes(unsigned char *b, int n) {   /* 1 = ok, as RAND_bytes */
	int f = open("/dev/urandom", O_RDONLY | O_CLOEXEC), got = 0;
	while (f >= 0 && got < n) {
		ssize_t r = read(f, b + got, (size_t)(n - got));
		if (r <= 0) break;
		got += (int)r;
	}
	if (f >= 0) close(f);
	return got == n;
}
/* SHA-256 (FIPS 180-4) */
typedef struct { uint32_t h[8]; unsigned char b[64]; uint64_t n; } Sha256;
static uint32_t ror32(uint32_t x, int r) { return x >> r | x << (32 - r); }
static void sha256_block(Sha256 *c, const unsigned char *p) {
	static const uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
		0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
		0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
		0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
		0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
		0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
		0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
	uint32_t w[64], a[8];
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	memcpy(a, c->h, sizeof(a));
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = a[7] + (ror32(a[4], 6) ^ ror32(a[4], 11) ^ ror32(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + K[i] + w[i];
		uint32_t t2 = (ror32(a[0], 2) ^ ror32(a[0], 13) ^ ror32(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
		memmove(a + 1, a, 7 * sizeof(a[0]));
		a[4] += t1, a[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++) c->h[i] += a[i];
}
static void sha256_init(Sha256 *c) {
	static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	memcpy(c->h, H0, sizeof(H0)), c->n = 0;
}
static void sha256_add(Sha256 *c, const unsigned char *d, size_t n) {
	while (n) {
		size_t k = c->n % 64, m = 64 - k < n ? 64 - k : n;
		memcpy(c->b + k, d, m), c->n += m, d += m, n -= m;
		if (c->n % 64 == 0) sha256_block(c, c->b);
	}
}
static void sha256_end(Sha256 *c, unsigned char o[32]) {
	uint64_t bits = c->n * 8;
	unsigned char pad[72] = {0x80}, len[8];
	size_t k = c->n % 64, pl = (k < 56 ? 56 : 120) - k;
	for (int i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - 8 * i));
	sha256_add(c, pad, pl), sha256_add(c, len, 8);
	for (int i = 0; i < 8; i++) o[4 * i] = (unsigned char)(c->h[i] >> 24), o[4 * i + 1] = (unsigned char)(c->h[i] >> 16),
					o[4 * i + 2] = (unsigned char)(c->h[i] >> 8), o[4 * i + 3] = (unsigned char)c->h[i];
	crypto_wipe(c, sizeof(*c));
}
static void sha256(const unsigned char *d, size_t n, unsigned char o[32]) {
	Sha256 c;
	sha256_init(&c), sha256_add(&c, d, n), sha256_end(&c, o);
}
static void hmac_sha256(const unsigned char *key, size_t kl, const unsigned char *d, size_t n, unsigned char o[32]) {
	unsigned char k[64] = {0}, ip[64], op[64], ih[32];
	if (kl > 64) sha256(key, kl, k);
	else memcpy(k, key, kl);
	for (int i = 0; i < 64; i++) ip[i] = k[i] ^ 0x36, op[i] = k[i] ^ 0x5c;
	Sha256 c;
	sha256_init(&c), sha256_add(&c, ip, 64), sha256_add(&c, d, n), sha256_end(&c, ih);
	sha256_init(&c), sha256_add(&c, op, 64), sha256_add(&c, ih, 32), sha256_end(&c, o);
	crypto_wipe(k, sizeof(k)), crypto_wipe(ip, sizeof(ip)), crypto_wipe(op, sizeof(op));
}
static EdKey my_ed;
static const EdKey *ed_key = &my_ed;
static unsigned char x_priv[32], x_pub[32], ed_pub[32], my_id[8];
static char my_fp[65];

static void fingerprint(const unsigned char key[32], char o[65]) {
	unsigned char h[32];
	sha256(key, 32, h);
	for (int i = 0; i < 32; i++) snprintf(o + 2 * i, 3, "%02x", h[i]);
}
static int sign(const unsigned char *m, size_t n, unsigned char sig[64]) {
	crypto_ed25519_sign(sig, ed_key->sk, m, n);
	return 0;
}
static int ed_verify(const unsigned char pub[32], const unsigned char *m, size_t n, const unsigned char sig[64]) {
	return crypto_ed25519_check(sig, pub, m, n) == 0;
}
/* the keys: made once (the Curve25519 private key, the Ed25519 seed), kept for good */
static int keys_load(void) {
	const char *path = getenv("BITCHAT_KEYS") ? getenv("BITCHAT_KEYS") : KEYDIR "/keys";
	unsigned char k[64];
	int f = open(path, O_RDONLY);
	if (f >= 0 && read(f, k, 64) == 64) close(f);
	else {
		if (f >= 0) { close(f); logl("%s is short: not replaced (phones pin our signing key to our ID)", path); return -1; }
		if (rand_bytes(k, 64) != 1) return -1;
		if (!getenv("BITCHAT_KEYS")) mkdir(KEYDIR, 0700);
		f = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (f < 0 || write(f, k, 64) != 64) { logl("can't write %s: %s", path, strerror(errno)); return -1; }
		fsync(f), close(f);
		logl("made our keys: %s", path);
	}
	crypto_x25519_public_key(x_pub, k);
	ed_new(k + 32, &my_ed), ed_pubkey(&my_ed, ed_pub);
	memcpy(x_priv, k, 32);
	crypto_wipe(k, sizeof(k));
	unsigned char h[32];
	sha256(x_pub, 32, h);
	memcpy(my_id, h, 8);
	fingerprint(x_pub, my_fp);
	return 0;
}

/* ---- zlib (dlopen): raw inflate ---------------------------------------------------------------------------------- */
typedef struct {
	const unsigned char *next_in;
	unsigned avail_in;
	unsigned long total_in;
	unsigned char *next_out;
	unsigned avail_out;
	unsigned long total_out;
	const char *msg;
	void *state, *zalloc, *zfree, *opaque;
	int data_type;
	unsigned long adler, reserved;
} ZStream;
static int (*z_init2)(ZStream *, int, const char *, int);
static int (*z_inflate)(ZStream *, int);
static int (*z_end)(ZStream *);
static void zlib_load(void) {
	const char *lib = getenv("BITCHAT_LIBZ");
	void *h = dlopen(lib ? lib : "libz.so.1", RTLD_NOW);
	if (!h) { logl("zlib: %s (compressed packets will be skipped)", dlerror()); return; }
	*(void **)&z_init2 = dlsym(h, "inflateInit2_"), *(void **)&z_inflate = dlsym(h, "inflate"), *(void **)&z_end = dlsym(h, "inflateEnd");
}
static int inflate_raw(const unsigned char *in, size_t n, unsigned char *o, size_t want) {
	if (!z_init2 || !z_inflate || !z_end) return -1;
	ZStream z;
	memset(&z, 0, sizeof(z));
	if (z_init2(&z, -15, "1.2.13", (int)sizeof(z)) != 0) return -1;
	z.next_in = in, z.avail_in = (unsigned)n, z.next_out = o, z.avail_out = (unsigned)want;
	int r = z_inflate(&z, 4 /* Z_FINISH */);
	size_t got = z.total_out;
	z_end(&z);
	return (r == 1 /* Z_STREAM_END */ && got == want) ? 0 : -1;
}

/* ---- bitchat packets --------------------------------------------------------------------------------------------- */
static void put64(unsigned char *p, uint64_t v) { for (int i = 7; i >= 0; i--) p[i] = (unsigned char)v, v >>= 8; }
static uint64_t get64(const unsigned char *p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
static uint32_t get32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
/* PKCS#7 to the smallest of 256/512/1024/2048 holding LEN + 16; none if that needs more than 255 bytes */
static int pad(unsigned char *m, int len) {
	static const int BS[] = {256, 512, 1024, 2048};
	for (int i = 0; i < 4; i++)
		if (len + 16 <= BS[i]) {
			int p = BS[i] - len;
			if (p > 255) return len;
			memset(m + len, p, (size_t)p);
			return BS[i];
		}
	return len;
}
/* M (LEN bytes, room to pad): a frame as signed (TTL 0, no 0x02) → OUT as sent (TTL, 0x02, the signature) */
static int sign_frame(unsigned char *m, int len, unsigned char ttl, unsigned char *o) {
	unsigned char sig[64];
	if (sign(m, (size_t)pad(m, len), sig)) return -1;
	memcpy(o, m, (size_t)len);
	o[2] = ttl, o[11] |= 0x02;
	memcpy(o + len, sig, 64);
	return len + 64;
}
/* a v1 packet of ours, signed: TYPE, TTL, to RECIP (NULL: no recipient field), PAYLOAD → OUT (n + 94 bytes at most) */
static int build(unsigned char type, unsigned char ttl, const unsigned char *recip, const unsigned char *pl, int n, unsigned char *o) {
	unsigned char m[2048 + 256];
	if (n > 1800) return -1;
	int k = 0;
	m[k++] = 1, m[k++] = type, m[k++] = 0;
	put64(m + k, mesh_ms()), k += 8;
	m[k++] = recip ? 0x01 : 0;
	m[k++] = (unsigned char)(n >> 8), m[k++] = (unsigned char)n;
	memcpy(m + k, my_id, 8), k += 8;
	if (recip) memcpy(m + k, recip, 8), k += 8;
	if (n) memcpy(m + k, pl, (size_t)n), k += n;
	return sign_frame(m, k, ttl, o);
}
/* unsigned, to RECIP: Noise packets (iOS sends them so) */
static int build_plain(unsigned char type, const unsigned char *recip, const unsigned char *pl, int n, unsigned char *o) {
	int k = 0;
	o[k++] = 1, o[k++] = type, o[k++] = 7;
	put64(o + k, mesh_ms()), k += 8;
	o[k++] = 0x01;
	o[k++] = (unsigned char)(n >> 8), o[k++] = (unsigned char)n;
	memcpy(o + k, my_id, 8), k += 8;
	memcpy(o + k, recip, 8), k += 8;
	memcpy(o + k, pl, (size_t)n);
	return k + n;
}
static char nick[64] = "kindle";
static int build_announce(unsigned char *o) {
	unsigned char p[128];
	int n = 0, nl = (int)strlen(nick);
	if (nl > 29) nl = 29;   /* the payload under 100 bytes: iOS re-compresses bigger ones to check them */
	p[n++] = 0x01, p[n++] = (unsigned char)nl, memcpy(p + n, nick, (size_t)nl), n += nl;
	p[n++] = 0x02, p[n++] = 32, memcpy(p + n, x_pub, 32), n += 32;
	p[n++] = 0x03, p[n++] = 32, memcpy(p + n, ed_pub, 32), n += 32;
	return build(0x01, 7, NULL, p, n, o);
}
static int build_sync(const unsigned char *to, unsigned char *o) {   /* "send me everything": P 7, M 1, no filter */
	static const unsigned char P[] = {0x01, 0x00, 0x01, 0x07, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00};
	return build(0x21, 0, to, P, (int)sizeof(P), o);
}
static int frame_sig_ok(const unsigned char *d, int end, const unsigned char *sig, const unsigned char pub[32]) {
	unsigned char m[4096 + 256];
	if (end > 4096) return 0;
	memcpy(m, d, (size_t)end);
	m[2] = 0, m[11] &= (unsigned char)~0x12;
	return ed_verify(pub, m, (size_t)pad(m, end), sig);
}

/* ---- Noise: Noise_XX_25519_ChaChaPoly_SHA256, empty prologue and payloads; transport nonces sent first (4 bytes, big-
 * endian), matching iOS and Android. A session per peer. ----------------------------------------------------------- */
static int x25519(const unsigned char priv[32], const unsigned char pub[32], unsigned char o[32]) {
	crypto_x25519(o, priv, pub);
	unsigned char z = 0;   /* (reject all-zero shared secret from low-order points) */
	for (int i = 0; i < 32; i++) z |= o[i];
	return z ? 0 : -1;
}
static int x25519_pub(const unsigned char priv[32], unsigned char pub[32]) {
	crypto_x25519_public_key(pub, priv);
	return 0;
}
/* ChaCha20-Poly1305 (RFC 8439): Noise's nonce in the IV's last 8 bytes, little-endian; out: the text, then the tag.
 * A fresh context each message: Monocypher's first message is the plain RFC construction (it ratchets after) */
static int aead(int enc, const unsigned char k[32], uint64_t n, const unsigned char *ad, int adl, const unsigned char *in, int inl, unsigned char *o) {
	unsigned char iv[12] = {0};
	for (int i = 0; i < 8; i++) iv[4 + i] = (unsigned char)(n >> (8 * i));
	crypto_aead_ctx c;
	if (enc) {
		crypto_aead_init_ietf(&c, k, iv);
		crypto_aead_write(&c, o, o + inl, ad, (size_t)adl, in, (size_t)inl);
		crypto_wipe(&c, sizeof(c));
		return inl + 16;
	}
	if (inl < 16) return -1;
	crypto_aead_init_ietf(&c, k, iv);
	int bad = crypto_aead_read(&c, o, in + inl - 16, ad, (size_t)adl, in, (size_t)(inl - 16));
	crypto_wipe(&c, sizeof(c));
	return bad ? -1 : inl - 16;
}
static void hkdf(const unsigned char ck[32], const unsigned char *ikm, size_t n, unsigned char *o1, unsigned char *o2, unsigned char *o3) {
	unsigned char t[32], b[33];
	hmac_sha256(ck, 32, ikm ? ikm : b, n, t);
	b[0] = 1, hmac_sha256(t, 32, b, 1, o1);
	memcpy(b, o1, 32), b[32] = 2, hmac_sha256(t, 32, b, 33, o2);
	if (o3) memcpy(b, o2, 32), b[32] = 3, hmac_sha256(t, 32, b, 33, o3);
	crypto_wipe(t, sizeof(t)), crypto_wipe(b, sizeof(b));
}
typedef struct { unsigned char tx[32], rx[32]; uint64_t tx_n, rx_hi, rx_seen; int rx_any; } Transport;
typedef struct {
	char role;   /* 'i' initiator, 'r' responder, 0 none */
	int step;    /* handshake messages done; 3: up */
	const unsigned char *s, *s_pub;
	unsigned char ck[32], h[32], k[32], e[32], e_pub[32], re[32], rs[32], peer[8];
	int has_k, tries;
	uint64_t n;
	Transport t;      /* the session (step 3) */
	Transport old;    /* the session before a new handshake: kept until the new one finishes, since anyone can send an
			   * unsigned message 1 under a peer's ID */
	int has_old;
	unsigned char m1[32], m2[96];   /* a repeated message 1 gets the same message 2 */
	double at;                      /* the handshake's start */
	double used;                    /* last sealed or opened with (which slot goes when all 16 are taken) */
	char seen[32][40];              /* their last private message IDs: each shown once (phones resend until receipts) */
	int nseen;
} Noise;
/* Handshake message payloads are ≤ NZ_PL bytes, plus the 16-byte AEAD tag once a key is set (messages 2 and 3).
 * nz_hash hashes the ciphertext, so its buffer must hold 32 + NZ_PL + 16 bytes. */
#define NZ_PL 256
static void nz_hash(Noise *z, const unsigned char *d, size_t n) {
	unsigned char b[32 + NZ_PL + 16];
	if (n > NZ_PL + 16) n = NZ_PL + 16;   /* (the readers refuse more before they get here) */
	memcpy(b, z->h, 32);
	if (n) memcpy(b + 32, d, n);
	sha256(b, 32 + n, z->h);
}
static void nz_init(Noise *z, char role, const unsigned char peer[8]) {   /* a new handshake; a session up goes to old */
	static Noise was;   /* (under lk, or in the self-test) */
	unsigned char p[8];
	memcpy(p, peer, 8), peer = p;   /* (PEER may alias z->peer, e.g. from nz_start, so copy before memset(z, 0)) */
	was = *z;
	memset(z, 0, sizeof(*z));
	z->s = was.s ? was.s : x_priv, z->s_pub = was.s_pub ? was.s_pub : x_pub, z->role = role, z->at = now_s(), z->tries = was.tries;
	if (was.step == 3) z->old = was.t, z->has_old = 1;
	else z->old = was.old, z->has_old = was.has_old;
	memcpy(z->seen, was.seen, sizeof(z->seen)), z->nseen = was.nseen, z->used = now_s();
	memcpy(z->peer, peer, 8);
	memcpy(z->h, "Noise_XX_25519_ChaChaPoly_SHA256", 32), memcpy(z->ck, z->h, 32);
	nz_hash(z, NULL, 0);
}
static int nz_dh(Noise *z, const unsigned char *priv, const unsigned char *pub) {
	unsigned char d[32];
	if (x25519(priv, pub, d)) return -1;
	hkdf(z->ck, d, 32, z->ck, z->k, NULL);
	z->has_k = 1, z->n = 0;
	memset(d, 0, 32);
	return 0;
}
static int nz_enc(Noise *z, const unsigned char *pt, int n, unsigned char *o) {
	int l = n;
	if (z->has_k) {
		if ((l = aead(1, z->k, z->n, z->h, 32, pt, n, o)) < 0) return -1;
		z->n++;
	} else if (n) memcpy(o, pt, (size_t)n);
	nz_hash(z, o, (size_t)l);
	return l;
}
static int nz_dec(Noise *z, const unsigned char *ct, int n, unsigned char *o) {
	int l = n;
	if (z->has_k) {
		if ((l = aead(0, z->k, z->n, z->h, 32, ct, n, o)) < 0) return -1;
		z->n++;
	} else if (n) memcpy(o, ct, (size_t)n);
	nz_hash(z, ct, (size_t)n);
	return l;
}
static int nz_ephemeral(Noise *z, unsigned char *o) {
	if (rand_bytes(z->e, 32) != 1 || x25519_pub(z->e, z->e_pub)) return -1;
	memcpy(o, z->e_pub, 32), nz_hash(z, z->e_pub, 32);
	return 32;
}
static void nz_split(Noise *z) {
	unsigned char k1[32], k2[32];
	hkdf(z->ck, NULL, 0, k1, k2, NULL);
	memset(&z->t, 0, sizeof(z->t));
	memcpy(z->role == 'i' ? z->t.tx : z->t.rx, k1, 32), memcpy(z->role == 'i' ? z->t.rx : z->t.tx, k2, 32);
	z->step = 3;
}
static int rs_ok(const Noise *z) {   /* their static key is the one their peer ID is the hash of */
	unsigned char h[32];
	sha256(z->rs, 32, h);
	return !memcmp(h, z->peer, 8);
}
static int nz_write1(Noise *z, unsigned char *o) {
	int k = nz_ephemeral(z, o);
	if (k < 0) return -1;
	z->step = 1;
	return k + nz_enc(z, NULL, 0, o + k);
}
static int nz_read1_write2(Noise *z, const unsigned char *m, int n, unsigned char *o) {
	unsigned char pl[NZ_PL];
	if (n < 32 || n - 32 > (int)sizeof(pl)) return -1;
	memcpy(z->re, m, 32), nz_hash(z, z->re, 32);
	if (nz_dec(z, m + 32, n - 32, pl) < 0) return -1;
	int k = nz_ephemeral(z, o), l;
	if (k < 0 || nz_dh(z, z->e, z->re)) return -1;               /* ee */
	if ((l = nz_enc(z, z->s_pub, 32, o + k)) < 0) return -1;      /* s */
	k += l;
	if (nz_dh(z, z->s, z->re)) return -1;                         /* es */
	if ((l = nz_enc(z, NULL, 0, o + k)) < 0) return -1;
	z->step = 2;
	return k + l;
}
/* (P3, N3: message 3's payload; ours has none, the self-test sends the longest) */
static int nz_read2_write3_pl(Noise *z, const unsigned char *m, int n, unsigned char *o, const unsigned char *p3, int n3) {
	unsigned char pl[NZ_PL];
	if (n < 96 || n - 80 > (int)sizeof(pl) + 16 || n3 < 0 || n3 > NZ_PL) return -1;
	memcpy(z->re, m, 32), nz_hash(z, z->re, 32);
	if (nz_dh(z, z->e, z->re)) return -1;                         /* ee */
	if (nz_dec(z, m + 32, 48, z->rs) != 32) return -1;            /* s */
	if (nz_dh(z, z->e, z->rs)) return -1;                         /* es */
	if (nz_dec(z, m + 80, n - 80, pl) < 0) return -1;
	int k = nz_enc(z, z->s_pub, 32, o), l;                        /* s */
	if (k < 0 || nz_dh(z, z->s, z->re)) return -1;                /* se */
	if ((l = nz_enc(z, p3, n3, o + k)) < 0) return -1;
	nz_split(z);
	return k + l;
}
static int nz_read2_write3(Noise *z, const unsigned char *m, int n, unsigned char *o) {
	return nz_read2_write3_pl(z, m, n, o, NULL, 0);
}
static int nz_read3(Noise *z, const unsigned char *m, int n) {
	unsigned char pl[NZ_PL];
	if (n < 64 || n - 48 > (int)sizeof(pl) + 16) return -1;
	if (nz_dec(z, m, 48, z->rs) != 32) return -1;                 /* s */
	if (nz_dh(z, z->e, z->rs)) return -1;                         /* se */
	if (nz_dec(z, m + 48, n - 48, pl) < 0) return -1;
	nz_split(z);
	return 0;
}
static int nz_seal(Noise *z, const unsigned char *pt, int n, unsigned char *o) {   /* the session, or the one before */
	Transport *t = z->step == 3 ? &z->t : z->has_old ? &z->old : NULL;
	if (!t || t->tx_n > 0xfffffffeu) return -1;
	uint64_t c = t->tx_n++;
	z->used = now_s();
	o[0] = (unsigned char)(c >> 24), o[1] = (unsigned char)(c >> 16), o[2] = (unsigned char)(c >> 8), o[3] = (unsigned char)c;
	int l = aead(1, t->tx, c, NULL, 0, pt, n, o + 4);
	return l < 0 ? -1 : l + 4;
}
static int tr_open(Transport *t, const unsigned char *in, int n, unsigned char *o) {   /* −2: a replay */
	if (n < 20) return -1;
	uint64_t c = get32(in);
	if (t->rx_any && c <= t->rx_hi && (t->rx_hi - c >= 64 || (t->rx_seen >> (t->rx_hi - c) & 1))) return -2;
	int l = aead(0, t->rx, c, NULL, 0, in + 4, n - 4, o);
	if (l < 0) return -1;
	if (!t->rx_any || c > t->rx_hi) {
		t->rx_seen = (t->rx_any && c - t->rx_hi < 64 ? t->rx_seen << (c - t->rx_hi) : 0) | 1;
		t->rx_hi = c, t->rx_any = 1;
	} else t->rx_seen |= 1ULL << (t->rx_hi - c);
	return l;
}
static int nz_open(Noise *z, const unsigned char *in, int n, unsigned char *o) {   /* −2: a replay */
	int l = z->step == 3 ? tr_open(&z->t, in, n, o) : -1;
	if (l == -1 && z->has_old) l = tr_open(&z->old, in, n, o);
	if (l >= 0) z->used = now_s();
	return l;
}

/* ---- the state shared with libace_bt's callback thread (under lk) ------------------------------------------------- */
/* ed: the signing key pinned to the ID, first by an announce; bound: by the peer itself over Noise (its peer state,
 * 0x21), which no one else can send; contested: two announces with different signing keys for an unbound ID (anyone
 * can copy an ID's public Noise key into an announce of their own): its public messages and LEAVEs are ignored until
 * a handshake binds the right key */
static struct {
	unsigned char id[8], ed[32], nk[32];
	char nick[64], told[64];
	int direct, told_direct, bound, contested, told_trust;
	double last, asked;   /* asked: our last handshake to bind its key (verify_peer) */
} peer[64];
static int npeer;
static Noise ses[16];
static int nses;
static struct { unsigned char d[600]; int n; char mid[48]; } outq[32];   /* n 0: a mark, `sent MID` once written up to it */
static int nout;
static struct { unsigned char peer[8]; char id[40]; char text[256]; } dmq[32];   /* private messages waiting for a session */
static int ndmq;
static unsigned char direct_id[8];
static int have_direct;
static unsigned char seen[256][27];
static int nseen;
static int npub;   /* public messages passed on (the self-test counts them) */

static int peer_find(const unsigned char id[8]) {
	for (int i = 0; i < npeer; i++)
		if (!memcmp(peer[i].id, id, 8)) return i;
	return -1;
}
/* MAKE 0: find only; 1: else a slot (when all 16 are taken, a session not up goes first, the oldest, else the least
 * used); 2: else a slot only if one is free or not up: for IDs we have no verified announce of, so random IDs can't
 * push established sessions out */
static Noise *ses_find(const unsigned char id[8], int make) {
	for (int i = 0; i < nses; i++)
		if (!memcmp(ses[i].peer, id, 8)) return &ses[i];
	if (!make) return NULL;
	int i = -1;
	if (nses < 16) i = nses++;
	else {
		for (int k = 0; k < 16; k++)
			if (ses[k].step != 3 && !ses[k].has_old && (i < 0 || ses[k].at < ses[i].at)) i = k;
		if (i < 0 && make == 2) return NULL;
		if (i < 0)
			for (int k = 0; k < 16; k++)
				if (i < 0 || ses[k].used < ses[i].used) i = k;
	}
	memset(&ses[i], 0, sizeof(ses[i]));
	memcpy(ses[i].peer, id, 8), ses[i].used = now_s();
	return &ses[i];
}
static void outbox(const unsigned char *d, int n) {
	if (n <= 0 || n > (int)sizeof(outq[0].d) || nout >= 32) { logl("outbox: a frame of %d bytes dropped", n); return; }
	memcpy(outq[nout].d, d, (size_t)n), outq[nout].n = n, outq[nout].mid[0] = 0, nout++;
}
static void outmark(const char *mid) {
	if (nout < 32) outq[nout].n = 0, snprintf(outq[nout].mid, sizeof(outq[0].mid), "%s", mid), nout++;
	else out("unsent\t%s", mid);
}
static int seen_before(const unsigned char *sender, const unsigned char *ts, int type, const unsigned char *pl, int pn) {
	unsigned char k[27] = {0};
	memcpy(k, sender, 8), memcpy(k + 8, ts, 8), k[16] = (unsigned char)type, k[17] = (unsigned char)(pn >> 8), k[18] = (unsigned char)pn;
	memcpy(k + 19, pl, (size_t)(pn < 8 ? pn : 8));
	for (int i = 0; i < nseen && i < 256; i++)
		if (!memcmp(seen[i], k, 27)) return 1;
	memcpy(seen[nseen++ % 256], k, 27);
	return 0;
}
/* `peer ID DIRECT NICK TRUST` when it's new or its nickname, link or trust changed (not before its nickname is known);
 * TRUST 0: its signing key only announced, 1: proven over Noise (bound), 2: contested */
static int trust(int i) { return peer[i].bound ? 1 : peer[i].contested ? 2 : 0; }
static void tell_peer(int i) {
	char id[17], nk[140];
	if (!peer[i].nick[0]) return;
	if (!strcmp(peer[i].told, peer[i].nick) && peer[i].told_direct == peer[i].direct && peer[i].told_trust == trust(i)) return;
	hexid(peer[i].id, id), esc(nk, sizeof(nk), (const unsigned char *)peer[i].nick, (int)strlen(peer[i].nick));
	out("peer\t%s\t%d\t%s\t%d", id, peer[i].direct, nk, trust(i));
	snprintf(peer[i].told, sizeof(peer[i].told), "%s", peer[i].nick), peer[i].told_direct = peer[i].direct;
	peer[i].told_trust = trust(i);
}
static void peer_gone(int i) {
	char id[17];
	hexid(peer[i].id, id);
	if (peer[i].told[0]) out("gone\t%s", id);
	peer[i] = peer[--npeer];
}

/* ---- Noise traffic ------------------------------------------------------------------------------------------------- */
static void nz_send(Noise *z, const unsigned char *pl, int n) {
	unsigned char c[700], f[800];
	int l = n <= 600 ? nz_seal(z, pl, n, c) : -1;
	if (l > 0) outbox(f, build_plain(0x11, z->peer, c, l, f));
}
static void dm_now(Noise *z, const char *mid, const char *text) {   /* a private message: type 0x01, TLVs 0x00 ID, 0x01 text */
	unsigned char p[320];
	int il = (int)strlen(mid), tl = (int)strlen(text), n = 0;
	if (il > 64) il = 64;
	if (tl > 240) tl = 240;
	p[n++] = 0x01, p[n++] = 0x00, p[n++] = (unsigned char)il, memcpy(p + n, mid, (size_t)il), n += il;
	p[n++] = 0x01, p[n++] = (unsigned char)tl, memcpy(p + n, text, (size_t)tl), n += tl;
	nz_send(z, p, n);
}
static void receipt(Noise *z, int type, const char *mid) {   /* 0x02 read, 0x03 delivered: the message ID */
	unsigned char r[80];
	int il = (int)strlen(mid);
	if (il > 70) il = 70;
	r[0] = (unsigned char)type, memcpy(r + 1, mid, (size_t)il);
	nz_send(z, r, il + 1);
}
static void nz_start(Noise *z) {   /* we initiate */
	unsigned char m1[64], f[120];
	nz_init(z, 'i', z->peer);
	z->tries++;
	int l = nz_write1(z, m1);
	if (l > 0) outbox(f, build_plain(0x10, z->peer, m1, l, f));
}
static void dmq_flush(Noise *z) {   /* what waited for this session */
	for (int i = 0; i < ndmq;)
		if (!memcmp(dmq[i].peer, z->peer, 8)) dm_now(z, dmq[i].id, dmq[i].text), dmq[i] = dmq[--ndmq];
		else i++;
}
static void nz_up(Noise *z) {   /* (their static key checked against their ID already: rs_ok) */
	char id[17], fp[65];
	hexid(z->peer, id);
	fingerprint(z->rs, fp);
	out("secure\t%s\t1\t%s", id, fp);
	z->tries = 0, z->has_old = 0;
	memset(&z->old, 0, sizeof(z->old));
	/* our authenticated peer state, as iOS sends after each handshake: version 1, no capabilities, our signing key */
	unsigned char st[39] = {0x21, 0x01, 0x01, 0x01, 0x00, 0x02, 0x20};
	memcpy(st + 7, ed_pub, 32);
	nz_send(z, st, 39);
	dmq_flush(z);
}
static void nz_resume(Noise *z) {   /* a new handshake went nowhere: the session before it goes on */
	char id[17];
	hexid(z->peer, id);
	z->t = z->old, z->has_old = 0, z->step = 3, z->tries = 0;
	memset(&z->old, 0, sizeof(z->old));
	logl("%s: a new handshake went nowhere in 10 s; the session before it goes on", id);
	dmq_flush(z);
}
/* handshakes that went nowhere in 10 s (from the main loop, under lk): back to the session before, or ours again
 * (three times), else the messages waiting for it fail */
static void ses_tick(void) {
	for (int i = 0; i < nses; i++) {
		Noise *z = &ses[i];
		if (!((z->role == 'i' && z->step == 1) || (z->role == 'r' && z->step == 2)) || now_s() - z->at <= 10) continue;
		if (z->has_old) { nz_resume(z); continue; }
		if (z->role == 'r') { z->role = 0; continue; }
		if (z->tries < 3) { nz_start(z); continue; }
		char id[17];
		hexid(z->peer, id);
		for (int k = 0; k < ndmq;)
			if (!memcmp(dmq[k].peer, z->peer, 8)) out("ack\t%s\t%s\tfailed", id, dmq[k].id), dmq[k] = dmq[--ndmq];
			else k++;
		z->role = 0, z->tries = 0;
	}
}
/* handshake messages are unsigned, so anyone can send one under a peer's ID: one that fails changes nothing (the state
 * before it is restored), and an established session stays usable until a new one finishes */
static void on_handshake(const unsigned char *sender, const unsigned char *m, int n) {
	unsigned char o[200], f[300];
	char id[17];
	int l;
	hexid(sender, id);
	Noise *z = ses_find(sender, peer_find(sender) >= 0 ? 1 : 2);
	if (!z) return;
	static Noise was;   /* (under lk) */
	was = *z;
	if (n == 32) {   /* message 1: they start */
		if (z->role == 'r' && z->step == 2 && !memcmp(z->m1, m, 32)) { outbox(f, build_plain(0x10, sender, z->m2, 96, f)); return; }
		if (z->role == 'i' && z->step == 1 && memcmp(my_id, sender, 8) < 0) return;   /* crossed: the lower ID keeps initiating */
		nz_init(z, 'r', sender);
		if ((l = nz_read1_write2(z, m, n, o)) != 96) { logl("%s's handshake 1/3 failed", id); *z = was; return; }
		memcpy(z->m1, m, 32), memcpy(z->m2, o, 96);
		outbox(f, build_plain(0x10, sender, o, l, f));
	} else if (z->role == 'i' && z->step == 1) {   /* message 2 */
		if ((l = nz_read2_write3(z, m, n, o)) <= 0 || !rs_ok(z)) { logl("%s's handshake 2/3 failed", id); *z = was; return; }
		outbox(f, build_plain(0x10, sender, o, l, f));
		nz_up(z);
	} else if (z->role == 'r' && z->step == 2) {   /* message 3 */
		if (nz_read3(z, m, n) || !rs_ok(z)) { logl("%s's handshake 3/3 failed", id); *z = was; return; }
		nz_up(z);
	}
}
/* their signing key, sent over Noise in their peer state: only the holder of the ID's static key can, so it beats
 * whatever an announce claimed first */
static void peer_bind(const unsigned char id[8], const unsigned char nk[32], const unsigned char ed[32]) {
	int i = peer_find(id);
	char hx[17];
	hexid(id, hx);
	if (i < 0) {
		if (npeer == 64) return;
		i = npeer++;
		memset(&peer[i], 0, sizeof(peer[i]));   /* (no nickname yet: the app hears of it with its next announce) */
		memcpy(peer[i].id, id, 8), peer[i].last = now_s();
	} else if (memcmp(peer[i].ed, ed, 32)) logl("%s: the signing key from its Noise session replaces the one announced first", hx);
	if (peer[i].contested) logl("%s: no longer contested", hx);
	memcpy(peer[i].ed, ed, 32), memcpy(peer[i].nk, nk, 32), peer[i].bound = 1, peer[i].contested = 0;
	tell_peer(i);
}
/* a handshake to a peer whose signing key isn't proven yet (once a minute at most), so its peer state binds it: the
 * phone we're linked to, and whoever speaks in the public chat */
static void verify_peer(int i) {
	if (peer[i].bound || now_s() - peer[i].asked < 60) return;
	Noise *z = ses_find(peer[i].id, 1);
	if (z->step == 3 || z->has_old || (z->role && now_s() - z->at <= 10)) return;   /* (up, or a handshake going) */
	peer[i].asked = now_s(), z->tries = 0;
	nz_start(z);
}
static void on_encrypted(const unsigned char *sender, const unsigned char *m, int n, uint64_t ts) {
	unsigned char pt[1400];
	char id[17], mid[80] = "", txt[700];
	hexid(sender, id);
	Noise *z = ses_find(sender, 0);
	if (!z || (z->step != 3 && !z->has_old)) {   /* no session (they lost theirs, or ours ended with us): start one, */
		if (peer_find(sender) < 0) return;          /* only for known peers */
		if (!z || z->role == 0 || now_s() - z->at > 10) nz_start(z ? z : ses_find(sender, 1));
		return;
	}
	int l = n - 20 <= (int)sizeof(pt) ? nz_open(z, m, n, pt) : -1;
	if (l < 1) { if (l == -1) logl("a private packet from %s didn't decrypt", id); return; }
	if (pt[0] == 0x01) {
		const unsigned char *tp = NULL;
		int tl = 0;
		for (int i = 1; i + 2 <= l;) {
			int t = pt[i], vl = pt[i + 1];
			if (i + 2 + vl > l) break;
			if (t == 0x00) esc(mid, sizeof(mid), pt + i + 2, vl);
			else if (t == 0x01) tp = pt + i + 2, tl = vl;
			i += 2 + vl;
		}
		if (!mid[0] || !tp) return;
		receipt(z, 0x03, mid);
		for (int i = 0; i < z->nseen && i < 32; i++)
			if (!strcmp(z->seen[i], mid)) return;
		snprintf(z->seen[z->nseen++ % 32], sizeof(z->seen[0]), "%s", mid);
		esc(txt, sizeof(txt), tp, tl);
		out("dm\t%s\t%s\t%llu\t%s", id, mid, (unsigned long long)local_ms(ts), txt);
	} else if (pt[0] == 0x02 || pt[0] == 0x03) {
		esc(mid, sizeof(mid), pt + 1, l - 1);
		out("ack\t%s\t%s\t%s", id, mid, pt[0] == 0x02 ? "read" : "delivered");
	} else if (pt[0] == 0x21 && l >= 2 && z->step == 3) {   /* their peer state: version, TLVs; 0x02 their signing key */
		for (int i = 2; i + 2 <= l;) {
			int t = pt[i], vl = pt[i + 1];
			if (i + 2 + vl > l) break;
			if (t == 0x02 && vl == 32) peer_bind(sender, z->rs, pt + i + 2);
			i += 2 + vl;
		}
	}   /* (the rest: nothing to do) */
}

/* ---- incoming frames ------------------------------------------------------------------------------------------------ */
static struct { unsigned char fid[8]; int total, have; double at; unsigned char *part[64]; int len[64]; } frag[4];
static void handle_frame(const unsigned char *d, int n, int depth);
static void frag_free(int s) {
	for (int k = 0; k < 64; k++) free(frag[s].part[k]), frag[s].part[k] = NULL, frag[s].len[k] = 0;
	frag[s].total = frag[s].have = 0;
}
/* Fragments are unsigned, so a later one may claim a different total count for the same ID; ignore mismatched totals
 * so reassembly never dereferences a missing NULL part. The first count stands. */
static void handle_fragment(const unsigned char *p, int n, int depth) {
	if (n < 13) return;
	int idx = p[8] << 8 | p[9], total = p[10] << 8 | p[11], s = -1;
	if (total < 1 || total > 64 || idx >= total) return;
	for (int i = 0; i < 4; i++)
		if (frag[i].total && !memcmp(frag[i].fid, p, 8)) s = i;
	if (s >= 0 && frag[s].total != total) return;
	if (s < 0) {
		for (int i = 0; i < 4 && s < 0; i++)
			if (!frag[i].total || now_s() - frag[i].at > 30) s = i;
		if (s < 0) s = 0;
		frag_free(s);
		memcpy(frag[s].fid, p, 8), frag[s].total = total, frag[s].at = now_s();
	}
	if (!frag[s].part[idx] && (frag[s].part[idx] = malloc((size_t)(n - 13 + 1)))) {
		memcpy(frag[s].part[idx], p + 13, (size_t)(n - 13));
		frag[s].len[idx] = n - 13, frag[s].have++;
	}
	if (frag[s].have < frag[s].total) return;
	int tot = 0;
	for (int k = 0; k < frag[s].total; k++) {
		if (!frag[s].part[k]) { frag_free(s); return; }   /* (can't happen: each index counted once, all below total) */
		tot += frag[s].len[k];
	}
	unsigned char *all = malloc((size_t)tot + 1);
	if (all) {
		for (int k = 0, o = 0; k < frag[s].total; k++) memcpy(all + o, frag[s].part[k], (size_t)frag[s].len[k]), o += frag[s].len[k];
		frag_free(s);   /* (before: the frame inside may be handled at length) */
		handle_frame(all, tot, depth + 1);
		free(all);
	} else frag_free(s);
}
/* the phone's clock, from its own announces (TTL 7: no relay between): two within 5 s of each other make it ours */
static int64_t clk_cand;
static int clk_n;
static void clock_learn(uint64_t ts) {
	int64_t d = (int64_t)(ts - now_ms());
	if (clk_n && llabs(d - clk_cand) < 5000) clk_n++;
	else clk_cand = d, clk_n = 1;
	if (clk_n >= 2 && llabs(d - clk_off) > 1000) {
		logl("our clock is %lld s off the phone's: using the phone's", (long long)(d / 1000));
		clk_off = d;
	}
}
/* Timestamp freshness (matching iOS): live packets must be within ±120 s of the phone's clock; sync replies (RSR flag
 * 0x10 on iOS, or TTL 0 within 30 s of our REQUEST_SYNC on Android) may be of any past age but not from the future.
 * Rejects replays of old signed messages and far-future timestamps that would pin at the bottom of chat. */
static double sync_at = -1e9;
static int fresh(uint64_t ts, int ttl, int flags) {
	int64_t skew = (int64_t)(ts - (uint64_t)((int64_t)now_ms() + clk_off));
	if (skew > 120000) return 0;
	if (skew >= -120000) return 1;
	return (flags & 0x10) || (ttl == 0 && now_s() - sync_at < 30);
}
static void on_announce(const unsigned char *d, int end, const unsigned char *sig, const unsigned char *sender, int ttl,
			const unsigned char *pl, int pn, uint64_t ts) {
	char nk[64] = "";
	const unsigned char *nkey = NULL, *skey = NULL;
	for (int i = 0; i + 2 <= pn;) {
		int t = pl[i], l = pl[i + 1];
		if (i + 2 + l > pn) break;
		if (t == 0x01) esc(nk, sizeof(nk), pl + i + 2, l < 60 ? l : 60);
		else if (t == 0x02 && l == 32) nkey = pl + i + 2;
		else if (t == 0x03 && l == 32) skey = pl + i + 2;
		i += 2 + l;
	}
	unsigned char h[32];
	if (!nkey || !skey || !sig) return;
	sha256(nkey, 32, h);
	if (memcmp(h, sender, 8) || !frame_sig_ok(d, end, sig, skey)) return;   /* (only verified announces count) */
	int i = peer_find(sender);
	if (i >= 0 && memcmp(peer[i].ed, skey, 32)) {   /* a different signing key for a known ID: refused, as the apps */
		if (!peer[i].bound && !peer[i].contested) {   /* and unless Noise bound it, which of the two is real is unknown */
			char hx[17];
			hexid(sender, hx);
			peer[i].contested = 1, peer[i].asked = now_s();
			tell_peer(i);
			logl("%s: two signing keys announced; its public messages wait for a handshake to tell", hx);
			Noise *z = ses_find(sender, 1);   /* only the ID's owner can finish one, and then sends its signing key */
			if (z->role == 0 || z->step == 3 || now_s() - z->at > 10) z->tries = 0, nz_start(z);
		}
		return;
	}
	if (i < 0) {
		if (npeer == 64) return;
		i = npeer++;
		memset(&peer[i], 0, sizeof(peer[i]));
		memcpy(peer[i].id, sender, 8), memcpy(peer[i].ed, skey, 32), memcpy(peer[i].nk, nkey, 32);
	}
	snprintf(peer[i].nick, sizeof(peer[i].nick), "%s", nk[0] ? nk : "anon");
	peer[i].last = now_s();
	if (ttl == 7) {   /* a direct announce: the phone we're linked to */
		clock_learn(ts);
		for (int k = 0; k < npeer; k++)
			if (k != i && peer[k].direct) peer[k].direct = 0, tell_peer(k);
		peer[i].direct = 1, memcpy(direct_id, sender, 8), have_direct = 1;
		tell_peer(i);
		verify_peer(i);
	}
	tell_peer(i);
}
static void handle_frame(const unsigned char *d, int n, int depth) {
	if (depth > 2 || n < 22 || (d[0] != 1 && d[0] != 2)) return;
	int ver = d[0], type = d[1], ttl = d[2], flags = d[11], o = ver == 1 ? 14 : 16;
	if (ver == 2 && n < 24) return;
	uint32_t plen = ver == 1 ? (uint32_t)(d[12] << 8 | d[13]) : get32(d + 12);
	const unsigned char *sender = d + o, *recip = NULL;
	o += 8;
	if (flags & 0x01) recip = d + o, o += 8;
	if (ver >= 2 && (flags & 0x08)) {
		if (o >= n) return;
		o += 1 + 8 * d[o];
	}
	if (o > n || plen > (uint32_t)(n - o)) return;
	int end = o + (int)plen;
	const unsigned char *sig = (flags & 0x02) && end + 64 <= n ? d + end : NULL;
	if (!memcmp(sender, my_id, 8)) return;   /* our own, back through a relay */
	uint64_t ts = get64(d + 3);
	if (type != 0x20 && !(type == 0x01 && ttl == 7) && !fresh(ts, ttl, flags)) return;   /* (fragments: their frame is) */
	if (type != 0x20 && seen_before(sender, d + 3, type, d + o, (int)plen)) return;
	const unsigned char *pl = d + o;
	int pn = (int)plen;
	unsigned char *buf = NULL;
	if (flags & 0x04) {
		int ol = ver == 1 ? 2 : 4;
		if (pn < ol) return;
		uint32_t orig = ol == 2 ? (uint32_t)(pl[0] << 8 | pl[1]) : get32(pl);
		if (orig > 1 << 20 || !(buf = malloc(orig ? orig : 1)) || inflate_raw(pl + ol, (size_t)(pn - ol), buf, orig)) { free(buf); return; }
		pl = buf, pn = (int)orig;
	}
	int pi = peer_find(sender);
	if (pi >= 0) peer[pi].last = now_s();
	char id[17], nk[140], txt[2000];
	hexid(sender, id);
	switch (type) {
	case 0x01: on_announce(d, end, sig, sender, ttl, pl, pn, ts); break;
	case 0x02:   /* a public message: from a verified peer, its signature checked (as both apps) */
		if ((!recip || !memcmp(recip, BCAST, 8)) && pi >= 0 && !peer[pi].contested && sig && frame_sig_ok(d, end, sig, peer[pi].ed)) {
			esc(nk, sizeof(nk), (const unsigned char *)peer[pi].nick, (int)strlen(peer[pi].nick));
			esc(txt, sizeof(txt), pl, pn < 900 ? pn : 900);
			out("pub\t%s\t%llu\t%s\t%s", id, (unsigned long long)local_ms(ts), nk, txt);
			npub++;
			verify_peer(pi);
		}
		break;
	case 0x03:
		if (pi >= 0 && !peer[pi].contested && sig && frame_sig_ok(d, end, sig, peer[pi].ed)) peer_gone(pi);
		break;
	case 0x20: handle_fragment(pl, pn, depth); break;
	case 0x10: case 0x11:
		if (recip && !memcmp(recip, my_id, 8)) {
			if (type == 0x10) on_handshake(sender, pl, pn);
			else on_encrypted(sender, pl, pn, ts);
		}
		break;
	}
	free(buf);
}

/* ---- Bluetooth: Amazon's libace_bt.so (dlopen; ace_ble.h) ----------------------------------------------------------- */
static AceStatus (*b_open)(int, void *, AceSession *);
static AceStatus (*b_close)(AceSession);
static AceStatus (*b_ble_reg)(AceSession, AceBleCbs *);
static AceStatus (*b_ble_dereg)(AceSession);
static AceStatus (*b_gattc_reg)(AceSession, AceGattcCbs *, int);
static AceStatus (*b_gattc_dereg)(AceSession);
static AceStatus (*b_connect)(AceSession, AceAddr *, int, int, bool, int);
static AceStatus (*b_cancel)(AceSession, AceAddr *);
static AceStatus (*b_disconnect)(AceConn);
static AceStatus (*b_req_mtu)(AceConn, int);
static AceStatus (*b_get_mtu)(AceSession, AceConn, int *);
static AceStatus (*b_discover)(AceSession, AceConn);
static AceStatus (*b_get_db)(AceConn);
static AceStatus (*b_clone_db)(AceService **, const AceService *, int);
static AceStatus (*b_free_db)(AceService *, int);
static AceStatus (*b_notify)(AceSession, AceConn, AceCharValue, bool);
static AceStatus (*b_write)(AceSession, AceConn, AceCharValue *, int);
static AceStatus (*b_beacon_reg)(AceSession, AceBeaconCbs *);
static AceStatus (*b_beacon_dereg)(AceSession);
static AceStatus (*b_scan)(AceSession, uint16_t, AceScan *);
static AceStatus (*b_scan_stop)(AceScan);
static int ace_load(void) {
	void *h = dlopen("libace_bt.so", RTLD_NOW);
	if (!h) { logl("libace_bt: %s", dlerror()); return -1; }
#define L(v, n) if (!(*(void **)&v = dlsym(h, n))) { logl("libace_bt.so lacks %s", n); return -1; }
	L(b_open, "aceBT_openSession") L(b_close, "aceBT_closeSession") L(b_ble_reg, "aceBT_bleRegister") L(b_ble_dereg, "aceBT_bleDeRegister")
	L(b_gattc_reg, "aceBt_bleRegisterGattClient") L(b_gattc_dereg, "aceBT_bleDeRegisterGattClient") L(b_connect, "aceBt_bleConnect")
	L(b_cancel, "aceBT_bleCancelConnect") L(b_disconnect, "aceBT_bleDisconnect") L(b_req_mtu, "aceBT_bleRequestMtu")
	L(b_get_mtu, "aceBT_getMtu") L(b_discover, "aceBT_bleDiscoverAllServices") L(b_get_db, "aceBT_bleGetService")
	L(b_clone_db, "aceBT_bleCloneGattService") L(b_free_db, "aceBT_bleCleanupGattService") L(b_notify, "aceBT_bleSetNotification")
	L(b_write, "aceBT_bleWriteCharacteristics") L(b_beacon_reg, "aceBT_RegisterBeaconClient")
	L(b_beacon_dereg, "aceBT_deregisterBeaconClient") L(b_scan, "aceBT_startBeaconScanWithDefaultParams") L(b_scan_stop, "aceBT_stopBeaconScan")
#undef L
	return 0;
}
static volatile int conn_state = -1, conn_ev, mtu = -1, mtu_ev, disc_status = -1, disc_ev, db_ev;
static AceConn volatile conn;
static AceService *db;
static uint32_t ndb;
static AceSession sess;
static AceCharRec *chr;

static void cb_registered(AceStatus s) { (void)s; }
static void cb_conn(int state, int status, AceConn h, AceAddr *a) {
	(void)a;
	if (state == 0 && status == 0) conn = h;
	conn_state = state, conn_ev++;
}
static void cb_mtu(AceStatus s, AceConn h, int m) {
	(void)h;
	if (s == 0) mtu = m;
	mtu_ev++;
}
static void cb_discovered(AceConn h, AceStatus s) { (void)h, disc_status = s, disc_ev++; }
static void cb_db(AceConn h, AceService *svc, uint32_t n) {
	(void)h;
	pthread_mutex_lock(&lk);
	AceService *c = NULL;
	if (b_clone_db(&c, svc, (int)n) == 0) {   /* (replace prior db, unless chr currently points into it) */
		if (chr) b_free_db(c, (int)n);
		else {
			if (db) b_free_db(db, (int)ndb);
			db = c, ndb = n;
		}
	}
	pthread_mutex_unlock(&lk);
	db_ev++;
}
static void cb_notify(AceConn h, AceCharValue v) {
	(void)h;
	if (!v.blob.data || !v.blob.size) return;
	pthread_mutex_lock(&lk);
	handle_frame(v.blob.data, v.blob.size, 0);
	pthread_mutex_unlock(&lk);
}
static void cb_write(AceConn h, AceCharValue v, AceStatus s) { (void)h, (void)v, (void)s; }
static void cb_wdesc(AceConn h, AceCharValue v, AceStatus s) { (void)h, (void)v, (void)s; }
static AceBleCbs ble_cbs = {.size = sizeof(AceBleCbs) - sizeof(ble_cbs.spare), .registered = cb_registered,
			    .conn_state = cb_conn, .mtu = cb_mtu};
static AceGattcCbs gattc_cbs = {.size = sizeof(AceGattcCbs) - sizeof(gattc_cbs.spare), .discovered = cb_discovered,
				.write = cb_write, .notify = cb_notify, .write_desc = cb_wdesc, .gatt_db = cb_db};

/* the scan: devices with bitchat's UUID, or its bit in Apple's overflow area (a backgrounded iPhone) */
static struct { unsigned char a[6]; int n, rssi, uuid, atype; } cand[32];
static int ncand;
static struct { unsigned char a[6]; double until; } bad[16];   /* no bitchat service there: not again for a while */
static void on_scan_result(AceScan h, AceScanRecord *r) {
	(void)h;
	int uuid = 0, ovf = 0, len = r->len < 250 ? r->len : 250;
	const unsigned char *d = r->data;
	for (int i = 0; i + 1 < len;) {
		int l = d[i];
		if (l == 0 || i + 1 + l > len) break;
		int t = d[i + 1], vl = l - 1;
		const unsigned char *v = d + i + 2;
		if (t == 0x06 || t == 0x07)
			for (int k = 0; k + 15 < vl; k += 16) {
				int m = 1;
				for (int j = 0; j < 16; j++) m &= v[k + 15 - j] == SVC[j];
				uuid |= m;
			}
		if (t == 0xff && vl >= 19 && v[0] == 0x4c && v[1] == 0x00 && v[2] == 0x01 && (v[15] & 0x80)) ovf = 1;
		i += 1 + l;
	}
	if (!uuid && !ovf) return;
	pthread_mutex_lock(&lk);
	int i;
	for (i = 0; i < ncand; i++)
		if (!memcmp(cand[i].a, r->addr.a, 6)) break;
	if (i == ncand && ncand < 32) memset(&cand[i], 0, sizeof(cand[i])), memcpy(cand[ncand++].a, r->addr.a, 6);
	if (i < ncand) cand[i].n++, cand[i].rssi = r->rssi, cand[i].uuid |= uuid;
	pthread_mutex_unlock(&lk);
}
static void on_scan_state(AceScan h, int s, uint32_t a, uint32_t b) { (void)h, (void)s, (void)a, (void)b; }
static void on_beacon_registered(AceStatus s) { (void)s; }
static AceBeaconCbs beacon_cbs = {.size = sizeof(AceBeaconCbs) - sizeof(beacon_cbs.spare), .scan_state = on_scan_state,
				  .scan_result = on_scan_result, .registered = on_beacon_registered};
static int cand_cmp(const void *x, const void *y) {
	const __typeof__(cand[0]) *a = x, *b = y;
	if (a->uuid != b->uuid) return b->uuid - a->uuid;
	return b->rssi - a->rssi;
}
static int uuid_is(const AceUuid *u, const unsigned char be[16]) {
	int f = 1, r = 1;
	for (int i = 0; i < 16; i++) f &= u->uu[i] == be[i], r &= u->uu[i] == be[15 - i];
	return f || r;
}

/* ---- commands from the app ------------------------------------------------------------------------------------------ */
static char inbuf[8192];
static int inlen, in_eof, ann_now;
static struct { char mid[48], text[100]; int last; } sayq[48];   /* public messages waiting for a link, in parts */
static int nsayq;
/* parts under 100 bytes, cut at a space or a UTF-8 boundary; all of a message or none (`unsent MID`) */
static void say_split(const char *mid, char *s, int n) {
	int n0 = nsayq;
	while (n > 0) {
		if (nsayq == 48) { nsayq = n0, out("unsent\t%s", mid); return; }
		int k = n;
		if (k > 99) {
			k = 99;
			while (k > 60 && s[k] != ' ') k--;
			if (s[k] != ' ') for (k = 99; k > 0 && ((unsigned char)s[k] & 0xC0) == 0x80; k--) {}
		}
		memcpy(sayq[nsayq].text, s, (size_t)k), sayq[nsayq].text[k] = 0;
		snprintf(sayq[nsayq].mid, sizeof(sayq[0].mid), "%s", mid), sayq[nsayq].last = 0, nsayq++;
		while (k < n && s[k] == ' ') k++;
		s += k, n -= k;
	}
	if (nsayq > n0) sayq[nsayq - 1].last = 1;
}
static void command(char *line) {
	char *f[4] = {line, NULL, NULL, NULL};
	int nf = 1;
	for (char *p = line; *p && nf < 4; p++)
		if (*p == '\t') *p = 0, f[nf++] = p + 1;
	if (!strcmp(f[0], "quit")) stop = 1;
	else if (!strcmp(f[0], "nick") && nf >= 2) {
		unesc(f[1]);
		if (f[1][0]) snprintf(nick, sizeof(nick), "%s", f[1]), ann_now = 1;
	} else if (!strcmp(f[0], "say") && nf >= 2) {   /* say MID TEXT (`sent MID` once it's out); say TEXT */
		const char *mid = nf >= 3 ? f[1] : "";
		char *t = nf >= 3 ? f[2] : f[1];
		pthread_mutex_lock(&lk);
		say_split(mid, t, unesc(t));
		pthread_mutex_unlock(&lk);
	} else if (!strcmp(f[0], "dm") && nf >= 4) {
		unsigned char p[8];
		if (unhex8(f[1], p)) return;
		unesc(f[3]);
		pthread_mutex_lock(&lk);
		Noise *z = ses_find(p, 1);
		if (z->step == 3) dm_now(z, f[2], f[3]);
		else if (ndmq < 32) {
			memcpy(dmq[ndmq].peer, p, 8), snprintf(dmq[ndmq].id, sizeof(dmq[0].id), "%s", f[2]);
			snprintf(dmq[ndmq].text, sizeof(dmq[0].text), "%s", f[3]), ndmq++;
			if (z->role == 0 || now_s() - z->at > 10) z->tries = 0, nz_start(z);
		}
		pthread_mutex_unlock(&lk);
	} else if (!strcmp(f[0], "read") && nf >= 3) {
		unsigned char p[8];
		if (unhex8(f[1], p)) return;
		pthread_mutex_lock(&lk);
		Noise *z = ses_find(p, 0);
		if (z && z->step == 3) receipt(z, 0x02, f[2]);
		pthread_mutex_unlock(&lk);
	}
}
static void pump(void) {   /* the app's lines, without blocking; ours to it */
	struct pollfd p = {.fd = 0, .events = POLLIN};
	out_flush();
	while (!in_eof && poll(&p, 1, 0) > 0) {
		int r = (int)read(0, inbuf + inlen, sizeof(inbuf) - 1 - (size_t)inlen);
		if (r <= 0) { in_eof = 1, stop = 1; break; }
		inlen += r;
		char *s = inbuf, *nl;
		while ((nl = memchr(s, '\n', (size_t)(inbuf + inlen - s)))) *nl = 0, command(s), s = nl + 1;
		inlen -= (int)(s - inbuf);
		memmove(inbuf, s, (size_t)inlen);
		if (inlen >= (int)sizeof(inbuf) - 1) inlen = 0;   /* (a line too long: dropped) */
	}
}
static void nap(double secs) {   /* wait, still hearing the app */
	for (double e = now_s() + secs; now_s() < e && !stop;) pump(), usleep(30000);
}
#define WAIT(cond, secs) for (double _e = now_s() + (secs); !(cond) && now_s() < _e && !stop;) pump(), usleep(30000)

static int use_btd;   /* pure-Linux cyberslate-btd BLE GATT Client bridge (/var/run/cyberslate/btd.sock) */
static int use_bsa;   /* the Oasis 3: Broadcom's BSA (bsa_server) in place of Amazon's ACE (below) */
static int btd_open(void);
static int btd_write(const unsigned char *d, int n);
static int btd_link_up(void);
static void btd_link_down(int leave);
static void btd_close(void);
static int bsa_write(const unsigned char *d, int n);
static int bsa_link_up(void);
static void bsa_link_down(int leave);
static int ble_write(const unsigned char *d, int n) {   /* 0: handed to BT backend */
	if (use_btd) return btd_write(d, n);
	if (use_bsa) return bsa_write(d, n);
	if (!chr || !conn) return -1;
	AceCharValue v = chr->value;
	v.blob.size = (uint16_t)n, v.blob.offset = 0, v.blob.data = (uint8_t *)d, v.format = 0xFF;
	AceStatus s = b_write(sess, conn, &v, mtu > 0 && n > mtu - 3);   /* a write command (0) must fit one ATT packet */
	if (s) logl("a write of %d bytes failed: status %d", n, s);
	usleep(25000);
	return s ? -1 : 0;
}

/* one scan, then a link to the best candidate: 0 when linked */
static int link_up(void) {
	if (use_btd) return btd_link_up();
	if (use_bsa) return bsa_link_up();
	AceScan sc = NULL;
	pthread_mutex_lock(&lk);
	ncand = 0;
	pthread_mutex_unlock(&lk);
	out("state\tscanning");
	if (b_scan(sess, 0xFF, &sc)) { logl("the scan didn't start"); return -1; }
	nap(6);
	b_scan_stop(sc);
	nap(0.3);
	pthread_mutex_lock(&lk);
	qsort(cand, (size_t)ncand, sizeof(cand[0]), cand_cmp);
	int n = ncand, nu = 0;
	__typeof__(cand) c;
	memcpy(c, cand, sizeof(cand[0]) * (size_t)n);
	pthread_mutex_unlock(&lk);
	for (int i = 0; i < n; i++) nu += c[i].uuid;
	if (n) logl("scan: %d with bitchat's UUID, %d with the overflow bit alone", nu, n - nu);
	for (int i = 0; i < n && i < 3 && !stop; i++) {
		int skip = i && c[0].uuid && !c[i].uuid;   /* (the overflow bit alone only when no UUID: other apps share it) */
		for (int k = 0; k < 16; k++)
			if (!memcmp(bad[k].a, c[i].a, 6) && bad[k].until > now_s()) skip = 1;
		if (skip) continue;
		AceAddr a;
		memcpy(a.a, c[i].a, 6);
		out("state\tlinking");
		conn = NULL, conn_state = -1, mtu = -1, disc_status = -1;
		int ev = conn_ev;
		if (b_connect(sess, &a, 2 /* balanced */, 0 /* GATT client */, false, 10 /* medium */)) continue;
		WAIT(conn || (conn_ev != ev && conn_state == 3), 15);
		if (!conn) { logl("%02X:%02X:…:%02X: no connection", a.a[0], a.a[1], a.a[5]); b_cancel(sess, &a); nap(0.5); continue; }
		/* Bluedroid runs GATT discovery on connect and serializes one GATT command per link, so request MTU first
		 * (completing after its discovery) before our own discovery. */
		ev = mtu_ev;
		b_req_mtu(conn, 517);
		WAIT(mtu_ev != ev || conn_state == 3, 40);
		int m = -1;
		if (mtu < 0 && conn && !b_get_mtu(sess, conn, &m) && m > 0) mtu = m;
		for (int k = 0; k < 3 && disc_status != 0 && conn_state == 0 && !stop; k++) {
			ev = disc_ev;
			b_discover(sess, conn);
			WAIT(disc_ev != ev, 15);
		}
		ev = db_ev;
		if (disc_status == 0 && conn_state == 0) {
			b_get_db(conn);
			WAIT(db_ev != ev, 5);
		}
		pthread_mutex_lock(&lk);
		chr = NULL;
		for (uint32_t s = 0; db && s < ndb && !chr; s++)
			for (AceCharRec *r = db[s].chars.first; r && !chr; r = r->next)
				if (uuid_is(&r->value.rec.uuid, CHR)) chr = r;
		pthread_mutex_unlock(&lk);
		if (chr && conn_state == 0) {
			b_notify(sess, conn, chr->value, true);
			nap(0.3);
			logl("linked: MTU %d, %s", mtu, c[i].uuid ? "bitchat advertised" : "a backgrounded iPhone");
			return 0;
		}
		logl("%02X:%02X:…:%02X: %s", a.a[0], a.a[1], a.a[5], conn_state != 0 ? "the link dropped while setting up" : "no bitchat service there (not for 5 minutes)");
		for (int k = 0; k < 16 && conn_state == 0; k++)
			if (bad[k].until < now_s()) { memcpy(bad[k].a, c[i].a, 6), bad[k].until = now_s() + 300; break; }
		ev = conn_ev;
		if (conn) b_disconnect(conn);
		WAIT(conn_ev != ev, 5);
		pthread_mutex_lock(&lk);
		if (db) b_free_db(db, (int)ndb), db = NULL;
		pthread_mutex_unlock(&lk);
		conn = NULL;
	}
	return -1;
}
static void link_down(int leave) {
	if (use_btd) { btd_link_down(leave); return; }
	if (use_bsa) { bsa_link_down(leave); return; }
	if (conn && chr) {
		if (leave) {
			unsigned char f[200];
			int n = build(0x03, 7, NULL, NULL, 0, f);
			ble_write(f, n);
			usleep(200000);
		}
		b_notify(sess, conn, chr->value, false);
		usleep(150000);
	}
	if (conn) {
		int ev = conn_ev;
		b_disconnect(conn);
		for (double e = now_s() + 2; conn_ev == ev && now_s() < e;) usleep(30000);
	}
	pthread_mutex_lock(&lk);
	if (db) b_free_db(db, (int)ndb), db = NULL;
	chr = NULL, conn = NULL, have_direct = 0;
	for (int i = 0; i < npeer; i++)
		if (peer[i].direct) peer[i].direct = 0, tell_peer(i);
	pthread_mutex_unlock(&lk);
}

/* ---- Bluetooth: Broadcom BSA (Oasis 3): libbsa.so, the client of Amazon's bsa_server; bsa_ble.h --------------------
 * The Oasis stack has no ACE: btd, btfd and this helper are all clients of bsa_server. Sequence: MgtOpen (its first
 * BleEnable can time out with 109; reopening answers), BleEnable (one client owns BLE: 0 ours, 203 another's),
 * AppRegister; DiscStart (LE general, ~5 s, returning raw AD structures); Connect → OPEN, then CACHE_LOAD (must be
 * answered with empty cache or the link stalls); Search → services; GetFirstChar (UUIDs LSB-first); NotifRegister and
 * CCCD write; then MTU 517 after discovery (requesting MTU before discovery can drop the link or crash bsa_server).
 * Writes carry at most 255 bytes (BSA limit), so larger frames go as unsigned bitchat fragments (type 0x20, matching
 * iOS). The main loop is shared with ACE: `chr` points at a stand-in while linked and conn_state becomes 3 on drop.
 * Callbacks run on libbsa's thread. */
__attribute__((visibility("default"))) unsigned int g_lab126_log_mask = 0;   /* (libbsa reads it from the program: -rdynamic) */
static struct {
	pfn_BSA_MgtOpenInit mo_i; pfn_BSA_MgtOpen mo; pfn_BSA_MgtCloseInit mc_i; pfn_BSA_MgtClose mc;
	pfn_BSA_BleEnableInit be_i; pfn_BSA_BleEnable be; pfn_BSA_BleDisableInit bd_i; pfn_BSA_BleDisable bd;
	pfn_BSA_DiscStartInit ds_i; pfn_BSA_DiscStart ds; pfn_BSA_DiscAbortInit da_i; pfn_BSA_DiscAbort da;
	pfn_BSA_BleClAppRegisterInit ar_i; pfn_BSA_BleClAppRegister ar; pfn_BSA_BleClAppDeregisterInit ad_i; pfn_BSA_BleClAppDeregister ad;
	pfn_BSA_BleClConnectInit co_i; pfn_BSA_BleClConnect co; pfn_BSA_BleClCloseInit cl_i; pfn_BSA_BleClClose cl;
	pfn_BSA_BleClSearchInit se_i; pfn_BSA_BleClSearch se; pfn_BSA_BleClGetFirstCharInit gc_i; pfn_BSA_BleClGetFirstChar gc;
	pfn_BSA_BleClGetFirstCharDescrInit gd_i; pfn_BSA_BleClGetFirstCharDescr gd; pfn_BSA_BleClWriteInit wr_i; pfn_BSA_BleClWrite wr;
	pfn_BSA_BleClNotifRegisterInit nr_i; pfn_BSA_BleClNotifRegister nr; pfn_BSA_BleClNotifDeregisterInit nd_i;
	pfn_BSA_BleClNotifDeregister nd; pfn_BSA_BleClCfgMtuInit mt_i; pfn_BSA_BleClCfgMtu mt; pfn_BSA_BleClCacheLoadInit cc_i;
	pfn_BSA_BleClCacheLoad cc;
} B;
static int bsa_load(void) {
	dlopen("libpthread.so.0", RTLD_NOW | RTLD_GLOBAL);   /* (libbsa uses it without linking it) */
	void *h = dlopen("/usr/lib/libbsa.so.1", RTLD_LAZY);   /* (RTLD_LAZY required on glibc 2.20) */
	if (!h) { logl("libbsa: %s", dlerror()); return -1; }
#define L(v, n) if (!(*(void **)&B.v = dlsym(h, n))) { logl("libbsa.so lacks %s", n); return -1; }
	L(mo_i, "BSA_MgtOpenInit") L(mo, "BSA_MgtOpen") L(mc_i, "BSA_MgtCloseInit") L(mc, "BSA_MgtClose")
	L(be_i, "BSA_BleEnableInit") L(be, "BSA_BleEnable") L(bd_i, "BSA_BleDisableInit") L(bd, "BSA_BleDisable")
	L(ds_i, "BSA_DiscStartInit") L(ds, "BSA_DiscStart") L(da_i, "BSA_DiscAbortInit") L(da, "BSA_DiscAbort")
	L(ar_i, "BSA_BleClAppRegisterInit") L(ar, "BSA_BleClAppRegister") L(ad_i, "BSA_BleClAppDeregisterInit")
	L(ad, "BSA_BleClAppDeregister") L(co_i, "BSA_BleClConnectInit") L(co, "BSA_BleClConnect") L(cl_i, "BSA_BleClCloseInit")
	L(cl, "BSA_BleClClose") L(se_i, "BSA_BleClSearchInit") L(se, "BSA_BleClSearch") L(gc_i, "BSA_BleClGetFirstCharInit")
	L(gc, "BSA_BleClGetFirstChar") L(gd_i, "BSA_BleClGetFirstCharDescrInit") L(gd, "BSA_BleClGetFirstCharDescr")
	L(wr_i, "BSA_BleClWriteInit") L(wr, "BSA_BleClWrite") L(nr_i, "BSA_BleClNotifRegisterInit") L(nr, "BSA_BleClNotifRegister")
	L(nd_i, "BSA_BleClNotifDeregisterInit") L(nd, "BSA_BleClNotifDeregister") L(mt_i, "BSA_BleClCfgMtuInit")
	L(mt, "BSA_BleClCfgMtu") L(cc_i, "BSA_BleClCacheLoadInit") L(cc, "BSA_BleClCacheLoad")
#undef L
	return 0;
}
static volatile int bs_open = -1, bs_mtu = -1, bs_cmpl = -1, bs_wev, bs_wstatus, bs_cache, bs_disc_done, bs_nsvc;
static volatile uint16_t bs_conn;
static tBTA_GATT_SRVC_ID bs_svc[16];
static tBTA_GATTC_CHAR_ID bs_chr;
static unsigned char bs_peer[6];
static uint8_t bs_if;
static int bs_mgt, bs_owned, bs_registered;
static AceCharRec bs_linked;   /* (`chr` points here while linked: the main loop's "linked") */
static void bs_mgt_cb(int ev, tBSA_MGT_MSG *p) { (void)p; if (ev == BSA_MGT_DISCONNECT_EVT) logl("bsa_server went away"), conn_state = 3; }
static void bs_disc_cb(int ev, tBSA_DISC_MSG *p) {
	if (ev == BSA_DISC_CMPL_EVT) { bs_disc_done = 1; return; }
	if (ev != BSA_DISC_NEW_EVT || !p) return;
	AceScanRecord r;   /* (as ACE's, so on_scan_result reads it: the same candidates) */
	memset(&r, 0, sizeof(r));
	memcpy(r.addr.a, p->disc_new.bd_addr, 6);
	int n = 0;
	while (n + 1 < BSA_EIR_DATA_LENGTH && p->disc_new.eir_data[n] && n + 1 + p->disc_new.eir_data[n] <= BSA_EIR_DATA_LENGTH)
		n += 1 + p->disc_new.eir_data[n];
	memcpy(r.data, p->disc_new.eir_data, (size_t)n), r.len = (uint16_t)n, r.rssi = p->disc_new.rssi;
	on_scan_result(NULL, &r);
}
static void bs_cl_cb(int ev, tBSA_BLE_MSG *p) {
	switch (ev) {
	case BSA_BLE_CL_OPEN_EVT: bs_conn = p->cli_open.conn_id, bs_open = p->cli_open.status; break;
	case BSA_BLE_CL_CACHE_LOAD_EVT: bs_cache = 1; break;
	case BSA_BLE_CL_CLOSE_EVT: conn_state = 3, conn_ev++; break;
	case BSA_BLE_CL_SEARCH_RES_EVT: if (bs_nsvc < 16) bs_svc[bs_nsvc] = p->cli_search_res.service_uuid, bs_nsvc++; break;
	case BSA_BLE_CL_SEARCH_CMPL_EVT: bs_cmpl = p->cli_search_cmpl.status; break;
	case BSA_BLE_CL_CFG_MTU_EVT: bs_mtu = p->cli_cfg_mtu.status ? 0 : p->cli_cfg_mtu.mtu; break;
	case BSA_BLE_CL_WRITE_EVT: bs_wstatus = p->cli_write.status, bs_wev++; break;
	case BSA_BLE_CL_NOTIF_EVT: {
		int n = p->cli_notif.len;
		if (n <= 0 || n > 600) break;
		pthread_mutex_lock(&lk);
		handle_frame(p->cli_notif.value, n, 0);
		pthread_mutex_unlock(&lk);
		break;
	}
	}
}
static int bsa_open(void) {
	if (bsa_load()) return -1;
	int r = 109;
	for (int k = 0; k < 4 && r == 109 && !stop; k++) {   /* (109: its BleEnable went unanswered; a new connection is answered) */
		if (k) { tBSA_MGT_CLOSE x; B.mc_i(&x), B.mc(&x), bs_mgt = 0, nap(1); }
		tBSA_MGT_OPEN o;
		B.mo_i(&o), snprintf(o.uipc_path, sizeof(o.uipc_path), "/var/local/zbluetooth/"), o.callback = bs_mgt_cb;
		if ((r = B.mo(&o))) { logl("bsa_server: MgtOpen %d (Bluetooth off?)", r); return -1; }
		bs_mgt = 1;
		nap(0.3);
		tBSA_BLE_ENABLE e;
		B.be_i(&e), r = B.be(&e);
	}
	if (r == 203) { logl("bsa_server: another program holds Bluetooth LE (BleEnable 203)"); return -1; }
	if (r) { logl("bsa_server: BleEnable %d", r); return -1; }
	bs_owned = 1;
	tBSA_BLE_CL_REGISTER g;
	B.ar_i(&g);
	g.uuid.len = 16;
	memcpy(g.uuid.uu.uuid128, my_id, 8), memcpy(g.uuid.uu.uuid128 + 8, "rossinib", 8);   /* (an app UUID of our own) */
	g.p_cback = bs_cl_cb;
	if ((r = B.ar(&g))) { logl("bsa_server: AppRegister %d", r); return -1; }
	bs_if = g.client_if, bs_registered = 1;
	return 0;
}
static void bsa_close(void) {
	if (bs_registered) { tBSA_BLE_CL_DEREGISTER d; B.ad_i(&d), d.client_if = bs_if, B.ad(&d), bs_registered = 0; }
	if (bs_owned) { tBSA_BLE_DISABLE d; B.bd_i(&d), B.bd(&d), bs_owned = 0; }   /* (only ours: btd's would be refused anyway) */
	if (bs_mgt) { tBSA_MGT_CLOSE c; B.mc_i(&c), B.mc(&c), bs_mgt = 0; }
}
static int bsa_write1(const unsigned char *d, int n) {   /* one write, with a response (so its status): ≤ 255 bytes */
	tBSA_BLE_CL_WRITE w;
	B.wr_i(&w), w.conn_id = bs_conn, w.char_id = bs_chr, w.write_type = BSA_BLE_WRITE_TYPE_WRITE, w.len = (uint16_t)n;
	memcpy(w.value, d, (size_t)n);
	int ev = bs_wev, r = B.wr(&w);
	if (r) { logl("a write of %d bytes failed: %d", n, r); return -1; }
	WAIT(bs_wev != ev || conn_state == 3, 3);
	if (bs_wev == ev || bs_wstatus) { logl("a write of %d bytes: %s", n, bs_wev == ev ? "no answer" : "refused"); return -1; }
	return 0;
}
static int bsa_write(const unsigned char *d, int n) {
	if (!chr || conn_state != 0) return -1;
	if (n <= BSA_BLE_CL_WRITE_MAX) return bsa_write1(d, n);
	/* bitchat fragments: unsigned type 0x20, the frame's TTL and recipient; payload: an ID, index, count, the frame's
	 * type, a slice of the whole frame (handle_fragment's format) */
	if (n < 22) return -1;
	int has_to = (d[11] & 0x01) && n >= 30, hdr = 22 + (has_to ? 8 : 0), part = BSA_BLE_CL_WRITE_MAX - hdr - 13;
	int total = (n + part - 1) / part;
	unsigned char fid[8], f[BSA_BLE_CL_WRITE_MAX];
	if (total > 64 || rand_bytes(fid, 8) != 1) return -1;
	for (int i = 0; i < total; i++) {
		int off = i * part, len = n - off < part ? n - off : part, k = 0, pl = 13 + len;
		f[k++] = 1, f[k++] = 0x20, f[k++] = d[2];
		put64(f + k, mesh_ms()), k += 8;
		f[k++] = has_to ? 0x01 : 0;
		f[k++] = (unsigned char)(pl >> 8), f[k++] = (unsigned char)pl;
		memcpy(f + k, my_id, 8), k += 8;
		if (has_to) memcpy(f + k, d + 22, 8), k += 8;
		memcpy(f + k, fid, 8), k += 8;
		f[k++] = (unsigned char)(i >> 8), f[k++] = (unsigned char)i, f[k++] = (unsigned char)(total >> 8), f[k++] = (unsigned char)total;
		f[k++] = d[1];
		memcpy(f + k, d + off, (size_t)len), k += len;
		if (bsa_write1(f, k)) return -1;
	}
	return 0;
}
static int bsa_link_up(void) {
	pthread_mutex_lock(&lk);
	ncand = 0;
	pthread_mutex_unlock(&lk);
	out("state\tscanning");
	tBSA_DISC_START ds;
	B.ds_i(&ds), ds.duration = 4, ds.mode = BSA_BLE_GENERAL_INQUIRY, ds.cback = bs_disc_cb, bs_disc_done = 0;
	int r = B.ds(&ds);
	if (r) { logl("the scan didn't start: %d", r); return -1; }
	WAIT(bs_disc_done, 7);
	if (!bs_disc_done) { tBSA_DISC_ABORT a; B.da_i(&a), B.da(&a); }
	nap(0.3);
	pthread_mutex_lock(&lk);
	qsort(cand, (size_t)ncand, sizeof(cand[0]), cand_cmp);
	int n = ncand, nu = 0;
	__typeof__(cand) c;
	memcpy(c, cand, sizeof(cand[0]) * (size_t)n);
	pthread_mutex_unlock(&lk);
	for (int i = 0; i < n; i++) nu += c[i].uuid;
	if (n) logl("scan: %d with bitchat's UUID, %d with the overflow bit alone", nu, n - nu);
	for (int i = 0; i < n && i < 3 && !stop; i++) {
		int skip = i && c[0].uuid && !c[i].uuid;
		for (int k = 0; k < 16; k++)
			if (!memcmp(bad[k].a, c[i].a, 6) && bad[k].until > now_s()) skip = 1;
		if (skip) continue;
		out("state\tlinking");
		memcpy(bs_peer, c[i].a, 6);
		conn_state = -1, bs_open = -1, bs_cache = 0, bs_cmpl = -1, bs_nsvc = 0, bs_mtu = -1, mtu = -1;
		tBSA_BLE_CL_OPEN o;
		B.co_i(&o), o.client_if = bs_if, memcpy(o.bd_addr, bs_peer, 6), o.is_direct = 1;
		if ((r = B.co(&o))) { logl("connect: %d", r); continue; }
		WAIT(bs_open >= 0 || conn_state == 3, 15);
		if (bs_open != 0) {
			logl("%02X:%02X:…:%02X: no connection (%d)", bs_peer[0], bs_peer[1], bs_peer[5], bs_open);
			tBSA_BLE_CL_CLOSE x;
			if (bs_open > 0 || bs_open == -1) B.cl_i(&x), x.conn_id = bs_conn, B.cl(&x);
			nap(0.5);
			continue;
		}
		conn_state = 0;
		WAIT(bs_cache || conn_state == 3, 2);   /* the server waits for this answer before anything else on the link */
		tBSA_BLE_CL_CACHE_LOAD cl;
		B.cc_i(&cl), cl.conn_id = bs_conn, memcpy(cl.bd_addr, bs_peer, 6), cl.more = 0, cl.num_attr = 0;
		B.cc(&cl);
		tBSA_BLE_CL_SEARCH s;
		B.se_i(&s), s.conn_id = bs_conn, s.uuid.len = 0;
		if (!B.se(&s)) WAIT(bs_cmpl != -1 || conn_state == 3, 20);
		int si = -1;
		for (int k = 0; k < bs_nsvc && si < 0; k++)
			if (bs_svc[k].id.uuid.len == 16 && uuid_is((const AceUuid *)bs_svc[k].id.uuid.uu.uuid128, SVC)) si = k;
		int ok = 0;
		if (si >= 0 && conn_state == 0) {
			tBSA_BLE_CL_GET_FIRST_CHAR g;
			B.gc_i(&g), g.conn_id = bs_conn, g.srvc_id = bs_svc[si], g.char_uuid_cond.len = 16;
			for (int k = 0; k < 16; k++) g.char_uuid_cond.uu.uuid128[k] = CHR[15 - k];   /* (least significant byte first) */
			if (!B.gc(&g)) {
				bs_chr = g.char_result;
				tBSA_BLE_CL_NOTIFREG nr;
				B.nr_i(&nr), nr.client_if = bs_if, nr.notification_id = bs_chr, memcpy(nr.bd_addr, bs_peer, 6), B.nr(&nr);
				tBSA_BLE_CL_GET_FIRST_CHAR_DESCR gd;
				B.gd_i(&gd), gd.conn_id = bs_conn, gd.char_id = bs_chr, gd.descr_uuid_cond.len = 2;
				gd.descr_uuid_cond.uu.uuid16 = BSA_GATT_UUID_CHAR_CLIENT_CONFIG;
				tBSA_BLE_CL_WRITE w;
				B.wr_i(&w), w.conn_id = bs_conn, w.char_id = bs_chr, w.write_type = BSA_BLE_WRITE_TYPE_WRITE, w.len = 2;
				w.value[0] = 1, w.value[1] = 0, w.descr = 1;
				if (!B.gd(&gd)) w.descr_id = gd.descr_result;
				else w.descr_id.char_id = bs_chr, w.descr_id.descr_id.uuid.len = 2, w.descr_id.descr_id.uuid.uu.uuid16 = BSA_GATT_UUID_CHAR_CLIENT_CONFIG;
				int ev = bs_wev;
				if (!B.wr(&w)) WAIT(bs_wev != ev || conn_state == 3, 5);
				ok = bs_wev != ev && !bs_wstatus && conn_state == 0;
			}
		}
		if (ok) {   /* the MTU: asked now, after discovery */
			tBSA_BLE_CL_CFG_MTU m;
			B.mt_i(&m), m.conn_id = bs_conn, m.mtu = 517;
			if (!B.mt(&m)) WAIT(bs_mtu != -1 || conn_state == 3, 10);
			mtu = bs_mtu > 0 ? bs_mtu : 23;
		}
		if (ok && conn_state == 0) {
			chr = &bs_linked;
			logl("linked: MTU %d, %s", mtu, c[i].uuid ? "bitchat advertised" : "a backgrounded iPhone");
			return 0;
		}
		logl("%02X:%02X:…:%02X: %s", bs_peer[0], bs_peer[1], bs_peer[5], conn_state != 0 ? "the link dropped while setting up" :
		     si < 0 ? "no bitchat service there (not for 5 minutes)" : "bitchat's characteristic didn't answer");
		if (si < 0 && conn_state == 0)
			for (int k = 0; k < 16; k++)
				if (bad[k].until < now_s()) { memcpy(bad[k].a, c[i].a, 6), bad[k].until = now_s() + 300; break; }
		if (conn_state != 3) {
			tBSA_BLE_CL_CLOSE x;
			B.cl_i(&x), x.conn_id = bs_conn, B.cl(&x);
			WAIT(conn_state == 3, 5);
		}
	}
	return -1;
}
static void bsa_link_down(int leave) {
	if (chr && conn_state == 0) {
		if (leave) {
			unsigned char f[200];
			int n = build(0x03, 7, NULL, NULL, 0, f);
			bsa_write(f, n);
		}
		tBSA_BLE_CL_NOTIFDEREG nd;
		B.nd_i(&nd), nd.client_if = bs_if, nd.notification_id = bs_chr, memcpy(nd.bd_addr, bs_peer, 6), B.nd(&nd);
	}
	if (conn_state == 0) {
		tBSA_BLE_CL_CLOSE x;
		B.cl_i(&x), x.conn_id = bs_conn, B.cl(&x);
		for (double e = now_s() + 2; conn_state != 3 && now_s() < e;) usleep(30000);
	}
	pthread_mutex_lock(&lk);
	chr = NULL, have_direct = 0;
	for (int i = 0; i < npeer; i++)
		if (peer[i].direct) peer[i].direct = 0, tell_peer(i);
	pthread_mutex_unlock(&lk);
}

/* ---- Bluetooth: pure-Linux cyberslate-btd UNIX socket BLE GATT Client bridge ------------------------------------------- */
static AceCharRec btd_linked;
static int btd_sub_fd = -1, btd_thr_up = 0;
static volatile int btd_stop_rx = 0, btd_link_st = 0, btd_mtu = -1;
static pthread_t btd_thr;

static const char *btd_sock_path(void) {
	const char *p = getenv("CYBERSLATE_BTD_SOCK");
	return (p && p[0]) ? p : "/var/run/cyberslate/btd.sock";
}

static int btd_dial(void) {
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", btd_sock_path());
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int btd_rpc(const char *cmd, char *rep, size_t rn) {
	int fd = btd_dial();
	if (fd < 0) return -1;
	char line[1400];
	int n = snprintf(line, sizeof(line), "%s\n", cmd);
	if (n <= 0 || n >= (int)sizeof(line)) { close(fd); return -1; }
	int off = 0;
	while (off < n) {
		ssize_t w = write(fd, line + off, (size_t)(n - off));
		if (w > 0) off += (int)w;
		else if (w < 0 && errno == EINTR) continue;
		else { close(fd); return -1; }
	}
	struct pollfd p = {.fd = fd, .events = POLLIN};
	char buf[256];
	int got = 0;
	while (got < (int)sizeof(buf) - 1 && poll(&p, 1, 2000) > 0) {
		ssize_t r = read(fd, buf + got, sizeof(buf) - 1 - (size_t)got);
		if (r <= 0) break;
		got += (int)r;
		buf[got] = 0;
		char *nl = strchr(buf, '\n');
		if (nl) { *nl = 0; break; }
	}
	close(fd);
	buf[got] = 0;
	if (rep && rn) snprintf(rep, rn, "%s", buf);
	return !strncmp(buf, "ok", 2) ? 0 : -1;
}

static int btd_unhex(const char *s, unsigned char *out, int max_n) {
	int n = 0;
	while (*s && *s != ' ' && *s != '\r' && *s != '\n') {
		int hi = (*s >= '0' && *s <= '9') ? *s - '0'
		       : (*s >= 'a' && *s <= 'f') ? *s - 'a' + 10
		       : (*s >= 'A' && *s <= 'F') ? *s - 'A' + 10 : -1;
		if (hi < 0 || !s[1]) break;
		int lo = (s[1] >= '0' && s[1] <= '9') ? s[1] - '0'
		       : (s[1] >= 'a' && s[1] <= 'f') ? s[1] - 'a' + 10
		       : (s[1] >= 'A' && s[1] <= 'F') ? s[1] - 'A' + 10 : -1;
		if (lo < 0 || n >= max_n) break;
		out[n++] = (unsigned char)((hi << 4) | lo);
		s += 2;
	}
	return n;
}

static void btd_on_event(char *line) {
	if (!strncmp(line, "event ble adv ", 14)) {
		unsigned b[6], atype = 1;
		int rssi = -100, off = 0;
		if (sscanf(line + 14, "%x:%x:%x:%x:%x:%x %u %d %n",
			   &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &atype, &rssi, &off) < 8 || off <= 0)
			return;
		unsigned char addr[6], raw[256];
		for (int i = 0; i < 6; i++) addr[i] = (unsigned char)b[i];
		int len = btd_unhex(line + 14 + off, raw, (int)sizeof(raw));
		int uuid = 0, ovf = 0;
		for (int i = 0; i + 1 < len;) {
			int l = raw[i];
			if (l == 0 || i + 1 + l > len) break;
			int t = raw[i + 1], vl = l - 1;
			const unsigned char *v = raw + i + 2;
			if (t == 0x06 || t == 0x07)
				for (int k = 0; k + 15 < vl; k += 16) {
					int m = 1;
					for (int j = 0; j < 16; j++) m &= v[k + 15 - j] == SVC[j];
					uuid |= m;
				}
			if (t == 0xff && vl >= 19 && v[0] == 0x4c && v[1] == 0x00 && v[2] == 0x01 && (v[15] & 0x80)) ovf = 1;
			i += 1 + l;
		}
		if (!uuid && !ovf) return;
		pthread_mutex_lock(&lk);
		int i;
		for (i = 0; i < ncand; i++)
			if (!memcmp(cand[i].a, addr, 6)) break;
		if (i == ncand && ncand < 32) memset(&cand[i], 0, sizeof(cand[i])), memcpy(cand[ncand++].a, addr, 6);
		if (i < ncand) cand[i].n++, cand[i].rssi = rssi, cand[i].uuid |= uuid, cand[i].atype = (int)atype;
		pthread_mutex_unlock(&lk);
	} else if (!strncmp(line, "event ble linked ", 17)) {
		btd_mtu = atoi(line + 17);
		conn_state = 0;
		btd_link_st = 1;
	} else if (!strcmp(line, "event ble nosvc")) {
		btd_link_st = -2;
	} else if (!strncmp(line, "event ble failed", 16)) {
		btd_link_st = -1;
	} else if (!strcmp(line, "event ble closed")) {
		conn_state = 3;
		btd_link_st = -3;
	} else if (!strncmp(line, "event ble notify ", 17)) {
		unsigned char buf[600];
		int n = btd_unhex(line + 17, buf, (int)sizeof(buf));
		if (n > 0) {
			pthread_mutex_lock(&lk);
			handle_frame(buf, n, 0);
			pthread_mutex_unlock(&lk);
		}
	}
}

static void *btd_rx_main(void *arg) {
	(void)arg;
	char buf[2048];
	size_t len = 0;
	while (!btd_stop_rx && btd_sub_fd >= 0) {
		struct pollfd p = {.fd = btd_sub_fd, .events = POLLIN};
		int r = poll(&p, 1, 200);
		if (r <= 0) continue;
		ssize_t n = read(btd_sub_fd, buf + len, sizeof(buf) - 1 - len);
		if (n <= 0) {
			conn_state = 3;
			btd_link_st = -3;
			break;
		}
		len += (size_t)n;
		buf[len] = 0;
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = 0;
			if (nl > buf && nl[-1] == '\r') nl[-1] = 0;
			btd_on_event(buf);
			size_t rem = len - (size_t)(nl - buf + 1);
			memmove(buf, nl + 1, rem);
			len = rem;
			buf[len] = 0;
		}
		if (len >= sizeof(buf) - 1) len = 0;
	}
	return NULL;
}

static int btd_ensure_sub(void) {
	if (btd_thr_up && btd_sub_fd >= 0) return 0;
	if (btd_thr_up) {
		btd_stop_rx = 1;
		if (btd_sub_fd >= 0) close(btd_sub_fd), btd_sub_fd = -1;
		pthread_join(btd_thr, NULL);
		btd_thr_up = 0;
	}
	int fd = btd_dial();
	if (fd < 0) return -1;
	if (write(fd, "subscribe\n", 10) != 10) { close(fd); return -1; }
	btd_sub_fd = fd;
	btd_stop_rx = 0;
	if (pthread_create(&btd_thr, NULL, btd_rx_main, NULL) != 0) {
		close(btd_sub_fd), btd_sub_fd = -1;
		return -1;
	}
	btd_thr_up = 1;
	return 0;
}

static int btd_open(void) {
	if (btd_rpc("ping", NULL, 0) != 0) return -1;
	return btd_ensure_sub();
}

static int btd_write(const unsigned char *d, int n) {
	if (!chr || conn_state != 0 || n <= 0 || n > 600) return -1;
	static const char hx[] = "0123456789abcdef";
	char cmd[1240];
	memcpy(cmd, "ble write ", 10);
	int k = 10;
	for (int i = 0; i < n; i++) cmd[k++] = hx[d[i] >> 4], cmd[k++] = hx[d[i] & 0x0F];
	cmd[k] = 0;
	int rc = btd_rpc(cmd, NULL, 0);
	usleep(25000);
	return rc;
}

static int btd_link_up(void) {
	if (btd_ensure_sub() != 0) return -1;
	pthread_mutex_lock(&lk);
	ncand = 0;
	pthread_mutex_unlock(&lk);
	out("state\tscanning");
	if (btd_rpc("ble scan", NULL, 0) != 0) { logl("btd BLE scan didn't start"); return -1; }
	nap(6);
	btd_rpc("ble scan-stop", NULL, 0);
	nap(0.3);
	pthread_mutex_lock(&lk);
	qsort(cand, (size_t)ncand, sizeof(cand[0]), cand_cmp);
	int n = ncand, nu = 0;
	__typeof__(cand) c;
	memcpy(c, cand, sizeof(cand[0]) * (size_t)n);
	pthread_mutex_unlock(&lk);
	for (int i = 0; i < n; i++) nu += c[i].uuid;
	if (n) logl("scan: %d with bitchat's UUID, %d with the overflow bit alone", nu, n - nu);
	static const char hx[] = "0123456789abcdef";
	char svc_hex[33], chr_hex[33];
	for (int j = 0; j < 16; j++) {
		svc_hex[2 * j] = hx[SVC[j] >> 4], svc_hex[2 * j + 1] = hx[SVC[j] & 0x0F];
		chr_hex[2 * j] = hx[CHR[j] >> 4], chr_hex[2 * j + 1] = hx[CHR[j] & 0x0F];
	}
	svc_hex[32] = chr_hex[32] = 0;
	for (int i = 0; i < n && i < 3 && !stop; i++) {
		int skip = i && c[0].uuid && !c[i].uuid;
		for (int k = 0; k < 16; k++)
			if (!memcmp(bad[k].a, c[i].a, 6) && bad[k].until > now_s()) skip = 1;
		if (skip) continue;
		out("state\tlinking");
		conn_state = -1, btd_link_st = 0, btd_mtu = -1, mtu = -1;
		char cmd[160];
		snprintf(cmd, sizeof(cmd), "ble connect %02X:%02X:%02X:%02X:%02X:%02X %d %s %s",
			 c[i].a[0], c[i].a[1], c[i].a[2], c[i].a[3], c[i].a[4], c[i].a[5],
			 c[i].atype, svc_hex, chr_hex);
		if (btd_rpc(cmd, NULL, 0) != 0) continue;
		WAIT(btd_link_st != 0, 20);
		if (btd_link_st == 1 && conn_state == 0) {
			mtu = btd_mtu > 0 ? btd_mtu : 23;
			chr = &btd_linked;
			logl("linked (btd): MTU %d, %s", mtu, c[i].uuid ? "bitchat advertised" : "a backgrounded iPhone");
			return 0;
		}
		logl("%02X:%02X:…:%02X: %s", c[i].a[0], c[i].a[1], c[i].a[5],
		     btd_link_st == -2 ? "no bitchat service there (not for 5 minutes)" : "BLE link setup failed");
		if (btd_link_st == -2)
			for (int k = 0; k < 16; k++)
				if (bad[k].until < now_s()) { memcpy(bad[k].a, c[i].a, 6), bad[k].until = now_s() + 300; break; }
		btd_rpc("ble disconnect", NULL, 0);
		nap(0.3);
	}
	return -1;
}

static void btd_link_down(int leave) {
	if (chr && conn_state == 0 && leave) {
		unsigned char f[200];
		int n = build(0x03, 7, NULL, NULL, 0, f);
		btd_write(f, n);
		usleep(200000);
	}
	btd_rpc("ble disconnect", NULL, 0);
	pthread_mutex_lock(&lk);
	chr = NULL, have_direct = 0;
	for (int i = 0; i < npeer; i++)
		if (peer[i].direct) peer[i].direct = 0, tell_peer(i);
	pthread_mutex_unlock(&lk);
}

static void btd_close(void) {
	btd_rpc("ble scan-stop", NULL, 0);
	btd_rpc("ble disconnect", NULL, 0);
	btd_stop_rx = 1;
	if (btd_sub_fd >= 0) { shutdown(btd_sub_fd, SHUT_RDWR); close(btd_sub_fd); btd_sub_fd = -1; }
	if (btd_thr_up) { pthread_join(btd_thr, NULL); btd_thr_up = 0; }
}

/* ---- one helper at a time: any previous instance still running (hung, or its app gone) is ended first, so two
 * never share the radio and our keys ------------------------------------------------------------------------------------ */
#define LOCKF "/tmp/cyberslate/bitchat.pid"
static int is_helper(pid_t p) {
	char path[40], b[256] = "";
	snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)p);
	int f = open(path, O_RDONLY);
	if (f < 0) return 0;
	ssize_t r = read(f, b, sizeof(b) - 1);
	close(f);
	return r > 0 && strstr(b, "cyberslate-bitchat") != NULL;   /* (argv[0], the program's path) */
}
static void only_one(void) {
	if (mkdir("/tmp/cyberslate", 0777) == 0) chmod("/tmp/cyberslate", 01777);
	int f = open(LOCKF, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (f < 0) return;
	for (int t = 0; flock(f, LOCK_EX | LOCK_NB); t++) {   /* SIGTERM, 3 s; SIGKILL, 3 s more */
		if (t == 0 || t == 30) {
			char b[24] = "";
			if (pread(f, b, sizeof(b) - 1, 0) > 0) {
				pid_t p = (pid_t)atoi(b);
				if (p > 1 && p != getpid() && is_helper(p)) {
					logl("an older cyberslate-bitchat (%d) still runs: %s", (int)p, t ? "killed" : "ended");
					kill(p, t ? SIGKILL : SIGTERM);
				}
			}
		}
		if (t == 60) { logl("the older cyberslate-bitchat holds on; going on anyway"); break; }
		usleep(100000);
	}
	char b[24];
	int n = snprintf(b, sizeof(b), "%d\n", (int)getpid());
	if (ftruncate(f, 0) == 0 && pwrite(f, b, (size_t)n, 0) < 0) {}
}   /* (f stays open: the lock lasts as long as we do) */

/* -W, Bitchat's wipe (the app's triple tap): once no other helper runs (only_one ends it, and it sends
 * its LEAVE on the way out), our keys are overwritten and deleted. The next start makes new ones: a new peer ID, which
 * phones know nothing of. 0: gone */
static int wipe_keys(void) {
	only_one();
	const char *path = getenv("BITCHAT_KEYS") ? getenv("BITCHAT_KEYS") : KEYDIR "/keys";
	unsigned char r[64];
	int u = open("/dev/urandom", O_RDONLY), f = open(path, O_WRONLY);
	if (f >= 0) {
		if (u >= 0 && read(u, r, 64) == 64 && write(f, r, 64) == 64) fsync(f);
		close(f);
	}
	if (u >= 0) close(u);
	if (unlink(path) && errno != ENOENT) { logl("can't delete %s: %s", path, strerror(errno)); return 1; }
	sync();
	return 0;
}

/* ---- -T: the packets and Noise against a simulated phone (on the Mac too) ------------------------------------------- */
/* a frame built as someone else (the self-test's strangers): their keys in place of ours for one build */
static int as_other(const EdKey *edk, const unsigned char xpub[32], const char *nk, int type, const char *text, unsigned char *o) {
	static unsigned char id0[8], x0[32], ed0[32];
	static char nk0[64];
	const EdKey *k0 = ed_key;
	unsigned char h[32];
	usleep(2000);   /* (another millisecond: otherwise two builds alike can look like one packet seen twice) */
	memcpy(id0, my_id, 8), memcpy(x0, x_pub, 32), memcpy(ed0, ed_pub, 32), memcpy(nk0, nick, 64);
	sha256(xpub, 32, h), memcpy(my_id, h, 8), memcpy(x_pub, xpub, 32), ed_pubkey(edk, ed_pub), ed_key = edk;
	snprintf(nick, sizeof(nick), "%s", nk);
	int n = type == 0x01 ? build_announce(o) : build((unsigned char)type, 7, NULL, (const unsigned char *)text, (int)strlen(text), o);
	memcpy(my_id, id0, 8), memcpy(x_pub, x0, 32), memcpy(ed_pub, ed0, 32), memcpy(nick, nk0, 64), ed_key = k0;
	return n;
}
static int outq_find(int type, const unsigned char to[8]) {   /* a frame of ours waiting to go: TYPE, to TO */
	for (int i = 0; i < nout; i++)
		if (outq[i].d[1] == type && (outq[i].d[11] & 0x01) && !memcmp(outq[i].d + 22, to, 8)) return i;
	return -1;
}
static int selftest(void) {
	static Noise ph;
	unsigned char ts[32], tsp[32], pid[8], h[32], m[400], f[600], pt[400];
	int n, l, ok = 1;
	rand_bytes(ts, 32), x25519_pub(ts, tsp), sha256(tsp, 32, h), memcpy(pid, h, 8);
	logl("self-test: we are %02x%02x…, a phone %02x%02x… (its own Noise key; no announce, so no public messages from it)",
	     my_id[0], my_id[1], pid[0], pid[1]);
#define AS_FROM(who, t, p, len) (n = build_plain(t, my_id, p, len, f), memcpy(f + 14, who, 8), handle_frame(f, n, 0))
#define AS_PHONE(t, p, len) AS_FROM(pid, t, p, len)
	ph.s = ts, ph.s_pub = tsp;
	nz_init(&ph, 'i', my_id);
	l = nz_write1(&ph, m);
	AS_PHONE(0x10, m, l);
	ok &= nout == 1 && outq[0].n == 30 + 96;
	l = nz_read2_write3(&ph, outq[0].d + 30, 96, m);
	ok &= l == 64, nout = 0;
	AS_PHONE(0x10, m, l);   /* → secure */
	ok &= nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 39 && pt[0] == 0x21, nout = 0;
	static const unsigned char PM[] = {0x01, 0x00, 0x04, 'm', 's', 'g', '1', 0x01, 0x0d, 'h', 'e', 'l', 'l', 'o', '\n', 't', 'h', 'e', 'r', 'e', '\t', '!'};
	l = nz_seal(&ph, PM, (int)sizeof(PM), m);
	AS_PHONE(0x11, m, l);   /* → dm, our delivered */
	ok &= nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 5 && !memcmp(pt, "\x03msg1", 5), nout = 0;
	l = nz_seal(&ph, PM, (int)sizeof(PM), m);
	AS_PHONE(0x11, m, l);   /* the same message ID resent: no second dm line, a receipt again */
	ok &= nout == 1, nout = 0;
	char line[200], hx[17];
	hexid(pid, hx);
	snprintf(line, sizeof(line), "dm\t%s\tAAAA-1\thi from the kindle", hx);
	command(line);
	ok &= nout == 1 && (l = nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt)) == 1 + 8 + 2 + 18 && !memcmp(pt + 11, "hi from the kindle", 18);
	nout = 0;
	snprintf(line, sizeof(line), "read\t%s\tmsg1", hx);
	command(line);
	ok &= nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 5 && !memcmp(pt, "\x02msg1", 5), nout = 0;
	char said[] = "say\tthis is a long public message that has to go out as two parts because bitchat's signed payloads stay under one hundred bytes";
	command(said);
	ok &= nsayq == 2 && strlen(sayq[0].text) < 100 && strlen(sayq[1].text) < 100;
	n = build_announce(f);
	ok &= n == 162 || strlen(nick) != 6;
	/* Security invariants. 1: fragments claiming a mismatched count for the same ID are ignored (no NULL copy) */
	int ok_fr = 1, ok_id = 1, ok_hs = 1;
	unsigned char fr[13 + 40];
	static const int FS[][3] = {{'A', 0, 3}, {'A', 1, 3}, {'A', 2, 3}, {'B', 0, 2}, {'B', 1, 3}, {'B', 1, 2}};
	nout = 0;
	for (int s = 0; s < 6; s++) {
		memset(fr, FS[s][0], 8), fr[8] = 0, fr[9] = (unsigned char)FS[s][1], fr[10] = 0, fr[11] = (unsigned char)FS[s][2], fr[12] = 0x02;
		memset(fr + 13, 'x', 40);
		AS_PHONE(0x20, fr, (int)sizeof(fr));
	}
	for (int s = 0; s < 4; s++) ok_fr &= !frag[s].total;
	/* 2: a stranger announcing another's ID (its public Noise key, their own signing key) before the owner does */
	unsigned char vs[32], vx[32], vid[8], ved[32], seed[32];
	rand_bytes(vs, 32), x25519_pub(vs, vx), sha256(vx, 32, h), memcpy(vid, h, 8);
	rand_bytes(seed, 32);
	EdKey vk_, sk_, *vk = &vk_, *sk = &sk_;
	ed_new(seed, vk);
	rand_bytes(seed, 32);
	ed_new(seed, sk);
	ed_pubkey(vk, ved);
	int p0 = npub;
	n = as_other(sk, vx, "satoshi", 0x01, NULL, f), handle_frame(f, n, 0);   /* the stranger, first */
	n = as_other(vk, vx, "satoshi", 0x01, NULL, f), handle_frame(f, n, 0);   /* the owner: contested, a handshake to it */
	int vi = peer_find(vid), hs = outq_find(0x10, vid);
	ok_id &= vi >= 0 && peer[vi].contested && hs >= 0;
	n = as_other(sk, vx, "satoshi", 0x02, "meet me at the back door", f), handle_frame(f, n, 0);
	n = as_other(vk, vx, "satoshi", 0x02, "hello", f), handle_frame(f, n, 0);
	ok_id &= npub == p0;   /* neither shown while it's contested */
	static Noise vz;       /* the owner finishes the handshake and sends its peer state: its key binds */
	vz.s = vs, vz.s_pub = vx;
	nz_init(&vz, 'r', my_id);
	l = hs >= 0 ? nz_read1_write2(&vz, outq[hs].d + 30, 32, m) : -1;
	nout = 0;
	if (l == 96) AS_FROM(vid, 0x10, m, l);
	int m3 = outq_find(0x10, vid);
	ok_id &= l == 96 && m3 >= 0 && !nz_read3(&vz, outq[m3].d + 30, outq[m3].n - 30);
	unsigned char st[39] = {0x21, 0x01, 0x01, 0x01, 0x00, 0x02, 0x20};
	memcpy(st + 7, ved, 32);
	if ((l = nz_seal(&vz, st, 39, m)) > 0) AS_FROM(vid, 0x11, m, l);
	ok_id &= vi >= 0 && peer[vi].bound && !peer[vi].contested && !memcmp(peer[vi].ed, ved, 32);
	n = as_other(sk, vx, "satoshi", 0x02, "meet me by the river", f), handle_frame(f, n, 0);
	ok_id &= npub == p0;
	n = as_other(vk, vx, "satoshi", 0x02, "hello again", f), handle_frame(f, n, 0);
	ok_id &= npub == p0 + 1;
	/* 3: a stranger's message 1 under the phone's ID does not disrupt the established session */
	Noise *zs = ses_find(pid, 0);
	nout = 0;
	rand_bytes(m, 32);
	AS_PHONE(0x10, m, 32);
	ok_hs &= zs && zs->has_old && zs->step == 2 && nout == 1;
	static const unsigned char PM2[] = {0x01, 0x00, 0x04, 'm', 's', 'g', '2', 0x01, 0x02, 'h', 'i'};
	static const unsigned char PM3[] = {0x01, 0x00, 0x04, 'm', 's', 'g', '3', 0x01, 0x02, 'h', 'i'};
	nout = 0;
	l = nz_seal(&ph, PM2, (int)sizeof(PM2), m);
	AS_PHONE(0x11, m, l);   /* the phone, in the session still: our "delivered" under it */
	ok_hs &= nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 5 && !memcmp(pt, "\x03msg2", 5);
	nout = 0;
	if (zs) zs->at -= 11, ses_tick();   /* 10 s on and nobody finished it: the session is the one again */
	ok_hs &= zs && zs->step == 3 && !zs->has_old;
	l = nz_seal(&ph, PM3, (int)sizeof(PM3), m);
	AS_PHONE(0x11, m, l);
	ok_hs &= nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 5 && !memcmp(pt, "\x03msg3", 5);
	nout = 0;   /* and a real new handshake from the phone (it lost its session) replaces it */
	nz_init(&ph, 'i', my_id);
	l = nz_write1(&ph, m);
	AS_PHONE(0x10, m, l);
	ok_hs &= nout == 1 && (l = nz_read2_write3(&ph, outq[0].d + 30, 96, m)) == 64;
	nout = 0;
	if (l == 64) AS_PHONE(0x10, m, l);
	ok_hs &= zs && zs->step == 3 && !zs->has_old && nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 39;
	nout = 0;
	/* 4: message 3 with the maximum handshake payload (NZ_PL: 272 bytes hashed with tag) succeeds, and one byte more
	 * is rejected while keeping the established session */
	int ok_pl = 1;
	static unsigned char pl3[NZ_PL];
	memset(pl3, 'p', sizeof(pl3));
	nz_init(&ph, 'i', my_id);
	l = nz_write1(&ph, m);
	AS_PHONE(0x10, m, l);
	ok_pl &= nout == 1 && (l = nz_read2_write3_pl(&ph, outq[0].d + 30, 96, m, pl3, NZ_PL)) == 48 + NZ_PL + 16;
	nout = 0;
	if (l > 0) AS_PHONE(0x10, m, l);
	ok_pl &= zs && zs->step == 3 && nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 39;
	nout = 0;
	nz_init(&ph, 'i', my_id);
	l = nz_write1(&ph, m);
	AS_PHONE(0x10, m, l);
	ok_pl &= nout == 1 && nz_read2_write3(&ph, outq[0].d + 30, 96, m) == 64;
	nout = 0;
	memset(m + 64, 'x', 48 + NZ_PL + 1 + 16 - 64), AS_PHONE(0x10, m, 48 + NZ_PL + 1 + 16);   /* (a byte too long: refused unopened) */
	ok_pl &= zs && zs->step == 2 && zs->has_old && !nout;   /* as before it: waiting for message 3, the old session usable */
	nout = 0;
	nz_init(&ph, 'i', my_id);   /* and the phone's session again, for what follows */
	l = nz_write1(&ph, m);
	AS_PHONE(0x10, m, l);
	ok_pl &= nout == 1 && (l = nz_read2_write3(&ph, outq[0].d + 30, 96, m)) == 64;
	nout = 0;
	if (l == 64) AS_PHONE(0x10, m, l);
	ok_pl &= zs && zs->step == 3 && nout == 1 && nz_open(&ph, outq[0].d + 30, outq[0].n - 30, pt) == 39;
	nout = 0;
	logl("self-test: a handshake's longest payload %s", ok_pl ? "ok" : "FAILED");
	ok &= ok_pl;
	logl("self-test: fragments %s, a borrowed ID %s, a stranger's handshake %s", ok_fr ? "ok" : "FAILED", ok_id ? "ok" : "FAILED",
	     ok_hs ? "ok" : "FAILED");
	ok &= ok_fr && ok_id && ok_hs;
	/* Timestamps, phone clock tracking, session-slot eviction, and atomic `say MID` splitting */
	int ok_ts = 1, ok_clk = 1, ok_ses = 1, ok_say = 1;
	unsigned char ws[32], wx[32];
	rand_bytes(ws, 32), x25519_pub(ws, wx), rand_bytes(seed, 32);
	EdKey wk_, *wk = &wk_;
	ed_new(seed, wk);
	n = as_other(wk, wx, "walker", 0x01, NULL, f), handle_frame(f, n, 0);   /* a verified peer */
	int p1 = npub;
	ts_bias = -600000, n = as_other(wk, wx, "walker", 0x02, "ten minutes ago", f), handle_frame(f, n, 0);
	ts_bias = 600000, n = as_other(wk, wx, "walker", 0x02, "ten minutes ahead", f), handle_frame(f, n, 0);
	ok_ts &= npub == p1;   /* both dropped */
	ts_bias = -600000, n = as_other(wk, wx, "walker", 0x02, "an old one, a sync reply", f), f[11] |= 0x10, handle_frame(f, n, 0);
	ok_ts &= npub == p1 + 1;   /* the RSR flag: any age */
	ts_bias = 600000, n = as_other(wk, wx, "walker", 0x02, "a sync reply from the future", f), f[11] |= 0x10, handle_frame(f, n, 0);
	ts_bias = 0, n = as_other(wk, wx, "walker", 0x02, "now", f), handle_frame(f, n, 0);
	ok_ts &= npub == p1 + 2;
	/* Phone clock 10 min ahead of ours: two direct announces adopt it as mesh time */
	ts_bias = 600000;
	n = as_other(wk, wx, "walker", 0x01, NULL, f), handle_frame(f, n, 0);
	n = as_other(wk, wx, "walker", 0x01, NULL, f), handle_frame(f, n, 0);
	ts_bias = 0;
	ok_clk &= llabs(clk_off - 600000) < 2000;
	n = as_other(wk, wx, "walker", 0x02, "on the phone's time", f), handle_frame(f, n, 0);
	ok_clk &= npub == p1 + 3 && llabs((int64_t)get64(f + 3) - (int64_t)now_ms() - 600000) < 2000;   /* ours stamped so */
	clk_off = 0, clk_n = 0;
	unsigned char wid[8];   /* walker spoke with an unbound key: a verification handshake is under way */
	sha256(wx, 32, h), memcpy(wid, h, 8);
	ok_ts &= ses_find(wid, 0) && ses_find(wid, 0)->role == 'i' && peer[peer_find(wid)].asked > 0;
	/* 20 strangers' message 1s from unannounced IDs cannot evict established sessions */
	for (int s = 0; s < 20; s++) {
		unsigned char rid[8];
		rand_bytes(rid, 8), rand_bytes(m, 32);
		AS_FROM(rid, 0x10, m, 32);
	}
	nout = 0;
	ok_ses &= nses == 16 && ses_find(pid, 0) && ses_find(pid, 0)->step == 3 && ses_find(vid, 0) && ses_find(vid, 0)->step == 3;
	for (int s = 0; s < 16; s++)   /* all 16 up (as if): a stranger then gets no slot at all */
		if (ses[s].step != 3) ses[s].step = 3, ses[s].used = now_s();
	unsigned char rid[8];
	rand_bytes(rid, 8), rand_bytes(m, 32);
	AS_FROM(rid, 0x10, m, 32);
	nout = 0;
	ok_ses &= !ses_find(rid, 0) && ses_find(pid, 0) && ses_find(vid, 0);
	/* Atomic `say MID`: queue all parts of a message or none */
	static char big[6000] = "say\tM9\t";
	for (int s = 0; s < 1000; s++) strcat(big, "word ");
	nsayq = 0;
	command(big);
	ok_say &= nsayq == 0;   /* (51 parts: more than 48; `unsent M9`) */
	char sm[] = "say\tM8\thello";
	command(sm);
	ok_say &= nsayq == 1 && !strcmp(sayq[0].mid, "M8") && sayq[0].last && !strcmp(sayq[0].text, "hello");
	nsayq = 0;
	logl("self-test: timestamps %s, the phone's clock %s, session slots %s, say's MID %s", ok_ts ? "ok" : "FAILED",
	     ok_clk ? "ok" : "FAILED", ok_ses ? "ok" : "FAILED", ok_say ? "ok" : "FAILED");
	ok &= ok_ts && ok_clk && ok_ses && ok_say;
	logl("self-test %s", ok ? "ok" : "FAILED");
	return !ok;
}

int main(int argc, char **argv) {
	signal(SIGINT, on_sig), signal(SIGTERM, on_sig), signal(SIGHUP, on_sig), signal(SIGPIPE, SIG_IGN);
#ifdef __linux__
	prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
	int test = argc > 1 && !strcmp(argv[1], "-T");
	if (argc > 1 && !strcmp(argv[1], "-W")) return wipe_keys();
	if (!test) only_one();   /* (before our keys: a wipe may be ending) */
	if (keys_load()) { out("state\terror"); return 1; }
	zlib_load();
	char me[17];
	hexid(my_id, me);
	out("me\t%s\t%s", me, my_fp);
	if (test) return selftest();
	fcntl(1, F_SETFL, fcntl(1, F_GETFL) | O_NONBLOCK);   /* (out() buffers what the app hasn't read yet) */
	int ble_on = 0, gattc_on = 0, beacon_on = 0;
	use_btd = (btd_open() == 0);
	if (use_btd) {
		logl("using pure-Linux cyberslate-btd BLE");
	} else {
		use_bsa = ace_load() != 0;   /* (no ACE: the Oasis 3; Broadcom's BSA then) */
		if (use_bsa) {
			logl("no libace_bt: Broadcom BSA (bsa_server)");
			if (bsa_open()) { out("state\terror"); stop = 1; }
		} else {
			if (b_open(1 /* dual mode */, NULL, &sess)) { out("state\terror"); return 1; }
			ble_on = !b_ble_reg(sess, &ble_cbs), gattc_on = ble_on && !b_gattc_reg(sess, &gattc_cbs, 4 /* gadgets */);
			beacon_on = gattc_on && !b_beacon_reg(sess, &beacon_cbs);
			if (!beacon_on) { out("state\terror"); logl("BLE registration failed"); stop = 1; }
		}
	}
	nap(0.5);
	double next_ann = 0, last_peer_check = now_s(), backoff = 0;
	int synced = 0;
	while (!stop) {
		pump();
		if (!chr) {   /* no link: scan for one (and again after a pause) */
			if (now_s() < backoff) { nap(0.2); continue; }
			if (link_up()) { backoff = now_s() + 4; continue; }
			out("state\tlinked");
			next_ann = 0, synced = 0;
		}
		if (conn_state == 3) {   /* the phone went away */
			out("state\tlost");
			link_down(0);
			backoff = now_s() + 2;
			continue;
		}
		unsigned char f[600];
		if (ann_now) next_ann = 0, ann_now = 0;   /* (a new nickname: at once) */
		if (now_s() >= next_ann) ble_write(f, build_announce(f)), next_ann = now_s() + 20;
		pthread_mutex_lock(&lk);
		if (have_direct && !synced) outbox(f, build_sync(direct_id, f)), synced = 1, sync_at = now_s();
		int si = 0;
		for (; si < nsayq && nout < 30; si++) {   /* (the rest next time round) */
			outbox(f, build(0x02, 7, NULL, (const unsigned char *)sayq[si].text, (int)strlen(sayq[si].text), f));
			if (sayq[si].last && sayq[si].mid[0]) outmark(sayq[si].mid);
		}
		memmove(sayq, sayq + si, sizeof(sayq[0]) * (size_t)(nsayq - si)), nsayq -= si;
		ses_tick();   /* handshakes that went unanswered */
		if (now_s() - last_peer_check > 5) {
			for (int i = 0; i < npeer;)
				if (!peer[i].direct && now_s() - peer[i].last > PEER_TTL) peer_gone(i);
				else i++;
			last_peer_check = now_s();
		}
		int k = nout;
		static __typeof__(outq) q;
		memcpy(q, outq, sizeof(q[0]) * (size_t)k), nout = 0;
		pthread_mutex_unlock(&lk);
		for (int i = 0, failed = 0; i < k; i++)
			if (!q[i].n) out("%s\t%s", failed ? "unsent" : "sent", q[i].mid), failed = 0;
			else if (ble_write(q[i].d, q[i].n)) failed = 1;
		if (!k) nap(0.05);
	}
	alarm(10);   /* (bound shutdown: link_down and deregistering wait on BT daemon; SIGALRM ends us) */
	link_down(1);
	if (use_btd) btd_close();
	else if (use_bsa) bsa_close();
	else {
		if (beacon_on) b_beacon_dereg(sess);
		if (gattc_on) b_gattc_dereg(sess);
		if (ble_on) b_ble_dereg(sess);
		b_close(sess);
	}
	fcntl(1, F_SETFL, fcntl(1, F_GETFL) & ~O_NONBLOCK), out_flush();   /* (what's left, if the app still reads) */
	return 0;
}
