/*
 * vault.c — persistent IPC bridge to `cyberslate-vault` + shared QR code renderer (`draw_qr_box`).
 *
 * Launches `cyberslate-vault` inside its own mount namespace (`jail_enter_with`) as `jail_uid("cashu-vault")`
 * with access ONLY to `/var/local/cashu` (0700, vault UID) and a private RAM tmpfs at `/tmp` (no `/mnt/us`,
 * no other app data, no filesystem socket path). On macOS host builds or when `CYBERSLATE_PREVIEW` /
 * `CYBERSLATE_VAULT_MOCK=1` is set, launches `cyberslate-vault-host` (with `--mock` in preview mode).
 */
#define _GNU_SOURCE
#include "vault.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "helper.h"
#include "jail.h"
#include "json.h"
#include "qrcodegen.h"
#include "cyberslate.h"
#include "ui.h"

/* ---- shared QR drawer (used by pyapp.c `d.qr` and vault_ui.c trusted Send QR) ----------------------------------- */
int draw_qr_box(double x, double y, double size, const char *text, int invert) {
	if (!text || !*text || size < 40) return -1;
	uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
	if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true))
		return -1;
	int n = qrcodegen_getSize(qr);
	int quiet = 4;
	int m = px(size) / (n + 2 * quiet); /* whole device pixels per module */
	if (m < 1) return -2;
	int side = m * n;
	int dx = (int)(X(x + size / 2.0) - side / 2.0);
	int dy = (int)(Y(y + size / 2.0) - side / 2.0);
	double d = m / U;
	double q = quiet * m / U;
	int bg = invert ? BLACK : WHITE, fg = invert ? WHITE : BLACK;
	fill_rect(ux(dx) - q, uy(dy) - q, side / U + 2 * q, side / U + 2 * q, bg);
	for (int r = 0; r < n; r++)
		for (int c = 0; c < n; c++)
			if (qrcodegen_getModule(qr, c, r)) fill_rect(ux(dx + c * m), uy(dy + r * m), d, d, fg);
	return 0;
}

/* ---- persistent `cyberslate-vault` child over private pipes + helper_watch ----------------------------------------- */
#define VAULT_QMAX 32
typedef struct {
	unsigned long id;
	vault_cb cb;
	void *ctx;
} VaultWait;

static Helper vh = HELPER_INIT;
static VaultWait vq[VAULT_QMAX];
static int vqn;
static unsigned long vseq = 1;
static int vwatched;

static void vq_fail_all(const char *msg) {
	char err[256];
	snprintf(err, sizeof(err), "{\"error\":\"%s\"}", msg);
	int n = vqn;
	VaultWait copy[VAULT_QMAX];
	memcpy(copy, vq, (size_t)n * sizeof(copy[0]));
	vqn = 0;
	for (int i = 0; i < n; i++)
		if (copy[i].cb) copy[i].cb(0, err, copy[i].ctx);
}

static void on_vault_line(char *l) {
	static jtok t[4096];
	int nt = json_parse(l, strlen(l), t, 4096);
	if (nt < 1 || t[0].type != J_OBJ) return;
	int ik = json_get(l, t, 0, "id"), okk = json_get(l, t, 0, "ok");
	unsigned long id = ik >= 0 ? (unsigned long)json_int(l, t, ik) : 0;
	int ok = okk >= 0 && t[okk].type == J_PRIM && (t[okk].end - t[okk].start) == 4 && !memcmp(l + t[okk].start, "true", 4);
	for (int i = 0; i < vqn; i++) {
		if (vq[i].id != id) continue;
		vault_cb cb = vq[i].cb;
		void *ctx = vq[i].ctx;
		memmove(&vq[i], &vq[i + 1], (size_t)(vqn - 1 - i) * sizeof(vq[0]));
		vqn--;
		if (cb) cb(ok, l, ctx);
		return;
	}
}

static void vault_poll(void) {
	if (!vh.pid) return;
	if (helper_poll(&vh, on_vault_line) < 0) {
		logm("vault: process ended");
		vq_fail_all("vault process stopped");
	}
}

static int find_vault_bin(char *out, size_t n) {
	const char *env = getenv("CYBERSLATE_VAULT_BIN");
	if (env && !access(env, X_OK)) { snprintf(out, n, "%s", env); return 0; }
#ifndef __linux__
	/* Mac host builds: prefer host Mach-O binary relative to cyberslate-host or cwd */
	if (self_exe[0]) {
		char dir[600];
		snprintf(dir, sizeof(dir), "%s", self_exe);
		char *sl = strrchr(dir, '/');
		if (sl) {
			*sl = 0;
			snprintf(out, n, "%s/cyberslate-vault-host", dir);
			if (!access(out, X_OK)) return 0;
			snprintf(out, n, "%s/../cashu/cyberslate-vault-host", dir);
			if (!access(out, X_OK)) return 0;
		}
	}
	const char *try[] = {
		".build/cashu/cyberslate-vault-host",
		"../.build/cashu/cyberslate-vault-host",
		"../../.build/cashu/cyberslate-vault-host",
	};
	for (size_t i = 0; i < sizeof(try) / sizeof(try[0]); i++)
		if (!access(try[i], X_OK)) { snprintf(out, n, "%s", try[i]); return 0; }
#endif
	snprintf(out, n, "%s/bin/cyberslate-vault", env_or("CYBERSLATE_DIR", cs_dir));
	if (!access(out, X_OK)) return 0;
	return -1;
}

static int vault_start(void) {
	if (helper_running(&vh)) return 1;
	char bin[700];
	if (find_vault_bin(bin, sizeof(bin)) != 0) {
		logm("vault: binary not found");
		return 0;
	}
	int mock = getenv("CYBERSLATE_PREVIEW") != NULL || (getenv("CYBERSLATE_VAULT_MOCK") && getenv("CYBERSLATE_VAULT_MOCK")[0] == '1');
	int mock_locked = getenv("CYBERSLATE_VAULT_MOCK_LOCKED") && getenv("CYBERSLATE_VAULT_MOCK_LOCKED")[0] == '1';
	char data_dir[700];
	const char *env_dir = getenv("CYBERSLATE_VAULT_DIR");
	if (env_dir && env_dir[0]) snprintf(data_dir, sizeof(data_dir), "%s", env_dir);
#ifdef __linux__
	/* On Kindle 5.19+, /var/local is fscrypt-encrypted under root's keyring (ENOKEY for non-root UIDs);
	 * /var/base-local is the same persistent ext4 partition without root-only fscrypt (vault.enc is Argon2id+XChaCha20). */
	else if (!access("/var/base-local", W_OK)) snprintf(data_dir, sizeof(data_dir), "/var/base-local/cashu");
	else snprintf(data_dir, sizeof(data_dir), "/var/local/cashu");
#else
	else snprintf(data_dir, sizeof(data_dir), "%s/.vault", cs_home);
#endif
	mkdir(data_dir, 0700);
	uid_t vuid = jail_uid("cashu-vault");
#ifdef __linux__
	if (geteuid() == 0) {
		if (chown(data_dir, vuid, vuid) != 0) logm("vault: chown %s failed (%d)", data_dir, errno);
		chmod(data_dir, 0700);
	}
#else
	(void)vuid;
#endif
	int in[2], out[2];
	if (pipe(in) || pipe(out)) return 0;
	pid_t p = fork();
	if (p < 0) { close(in[0]), close(in[1]), close(out[0]), close(out[1]); return 0; }
	if (p == 0) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) dup2(devnull, 2), close(devnull);
		close(in[0]), close(in[1]), close(out[0]), close(out[1]);
#ifdef __linux__
		if (!mock && geteuid() == 0) {
			/* Bind-mount ONLY the binary (ro), data_dir (rw), and TLS certs/DNS (ro). Private RAM tmpfs at /tmp. */
			char bindir[700];
			snprintf(bindir, sizeof(bindir), "%s", bin);
			char *sl = strrchr(bindir, '/');
			if (sl && sl != bindir) *sl = 0;
			JailPath jp[3] = {{bindir, 0}, {data_dir, 1}, {"/etc/ssl", 0}};
			if (jail_enter_with(jp, 3, JAIL_DNS) != 0 || priv_drop_to(vuid, vuid) != 0) _exit(126);
		}
#endif
		if (mock) {
			if (mock_locked) execl(bin, bin, "--mock", "--locked", (char *)NULL);
			else execl(bin, bin, "--mock", (char *)NULL);
		} else {
			execl(bin, bin, "--dir", data_dir, "--work", "/tmp/vault", (char *)NULL);
		}
		_exit(127);
	}
	close(in[0]), close(out[1]);
	fcntl(in[1], F_SETFL, O_NONBLOCK), fcntl(out[0], F_SETFL, O_NONBLOCK);
	fcntl(in[1], F_SETFD, FD_CLOEXEC), fcntl(out[0], F_SETFD, FD_CLOEXEC);
	vh.pid = p, vh.wfd = in[1], vh.rfd = out[0], vh.gen++, vh.line_max = 256 * 1024;
	if (!vwatched) helper_watch(&vh, vault_poll), vwatched = 1;
	logm("vault: started pid %d (%s)", (int)p, mock ? "mock" : data_dir);
	return 1;
}

unsigned long vault_req(const char *role, const char *cmd, const char *args_json, vault_cb cb, void *ctx) {
	if (!role || !cmd || (strcmp(role, "app") && strcmp(role, "trusted") && strcmp(role, "receive"))) {
		if (cb) cb(0, "{\"error\":\"invalid vault role\"}", ctx);
		return 0;
	}
	if (vqn >= VAULT_QMAX) {
		if (cb) cb(0, "{\"error\":\"vault busy\"}", ctx);
		return 0;
	}
	if (!vault_start()) {
		if (cb) cb(0, "{\"error\":\"vault unavailable\"}", ctx);
		return 0;
	}
	unsigned long id = vseq++;
	const char *aj = (args_json && *args_json) ? args_json : "{}";
	size_t need = strlen(role) + strlen(cmd) + strlen(aj) + 96;
	char *msg = malloc(need);
	if (!msg) {
		if (cb) cb(0, "{\"error\":\"out of memory\"}", ctx);
		return 0;
	}
	int len = snprintf(msg, need, "{\"id\":%lu,\"role\":\"%s\",\"cmd\":\"%s\",\"args\":%s}\n", id, role, cmd, aj);
	if (cb) vq[vqn++] = (VaultWait){id, cb, ctx};
	helper_send(&vh, msg, (size_t)len);
	free(msg);
	return id;
}

static int sleep_lock_done;
static void sleep_lock_cb(int ok, const char *l, void *ctx) {
	(void)ok, (void)l, (void)ctx;
	sleep_lock_done = 1;
}

static int vault_lock_sync(int timeout_ms) {
	if (!helper_running(&vh)) return 1;
	sleep_lock_done = 0;
	unsigned long id = vault_req("trusted", "lock", "{}", sleep_lock_cb, NULL);
	if (!id) {
		const char *msg = "{\"id\":0,\"role\":\"trusted\",\"cmd\":\"lock\",\"args\":{}}\n";
		helper_send(&vh, msg, strlen(msg));
		helper_flush(&vh, timeout_ms);
		return 0;
	}
	helper_flush(&vh, timeout_ms / 2);
	double end = now_ms() + timeout_ms;
	while (!sleep_lock_done && helper_running(&vh) && vh.rfd >= 0 && now_ms() < end) {
		int left = (int)(end - now_ms());
		if (left < 1) break;
		struct pollfd p = {vh.rfd, POLLIN, 0};
		if (poll(&p, 1, left > 50 ? 50 : left) > 0) vault_poll();
	}
	return sleep_lock_done;
}

void vault_on_sleep(void) {
	ui_pop_secure();
	if (helper_running(&vh)) {
		int ack = vault_lock_sync(600);
		logm("vault: locked before sleep (%s)", ack ? "ack" : "timeout");
	}
}

void vault_shutdown(void) {
	if (helper_running(&vh)) {
		(void)vault_lock_sync(400);
		helper_stop(&vh);
	}
	vqn = 0;
}
