/*
 * vault.h — isolated Cashu & Seeds Rust vault IPC bridge, trusted C screens, and nobody receive server.
 *
 * Security boundary:
 *   - `cyberslate-vault` runs as its own UID inside a private mount namespace (jail.c) over a private pipe.
 *   - `vault_req()` tags requests with "app" (from pyapps/cashu/ with core-only `"vault": 1` manifest)
 *     or "trusted" (ONLY from vault_ui.c's `.secure` C screens).
 *   - `vault_on_sleep()` pops any `.secure` screens and locks the vault before sleep or exit.
 */
#ifndef CYBERSLATE_VAULT_H
#define CYBERSLATE_VAULT_H
#include <stddef.h>

typedef void (*vault_cb)(int ok, const char *json, void *ctx);

/* Start `cyberslate-vault` if not running and enqueue one JSON-line request.
 * `role` MUST be "app", "trusted", or "receive". `args_json` is a JSON object string (or NULL / "{}").
 * Returns request id > 0 on enqueue, or 0 on immediate failure (cb called with ok=0). */
unsigned long vault_req(const char *role, const char *cmd, const char *args_json, vault_cb cb, void *ctx);

/* Lock the vault immediately (best-effort) and close any `.secure` screens before sleep/exit. */
void vault_on_sleep(void);
void vault_shutdown(void);

/* Open a trusted C screen (`vault_ui.c`). `action` is one of:
 *   "unlock", "init", "change_passphrase", "restore", "backup_words",
 *   "pay", "pay_amount", "pending_qr", "add_mint", "seeds_gen", "seeds_show", "wipe"
 * Calls `cb(ok, result_json, ctx)` once when the user finishes or cancels (never returning raw secrets). */
void vault_ui_open(const char *action, const char *args_json, vault_cb cb, void *ctx);

/* Nobody-privileged HTTP receive service (`cyberslate cashu-receive-serve PORT MINT AMOUNT PUBKEY [CREQ]`). */
int cashu_receive_serve_main(int argc, char **argv);
/* Nobody-privileged LAN watch-only xpub upload page (`cyberslate seeds-serve PORT TOKEN`). */
int seeds_serve_main(int argc, char **argv);

/* Draw a QR code in design units (x, y, size) with optional invert, snapped to whole device pixels.
 * Returns 0 on ok, -2 if too dense for this box size, -1 on encode/input error. */
int draw_qr_box(double x, double y, double size, const char *text, int invert);

#endif
