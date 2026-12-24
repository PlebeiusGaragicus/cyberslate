/*
 * app_messages.h — what Messages' rows in the app table name (src/shell/app_apps.c), and what its protocols share.
 */
#ifndef APP_MESSAGES_H
#define APP_MESSAGES_H
#include <stddef.h>

#include "ui.h"

/* app_messages.c: one tile for White Noise and Bitchat: the first open's cards (nothing connects until one is chosen),
 * then the chosen one's screen, whose title (a pill) opens messages_menu, the popover to switch */
extern Screen messages_pick_screen, messages_menu_screen;
void messages_menu(void);        /* the popover under the protocol's title */
const char *messages_proto(void);   /* the chosen protocol ("whitenoise", "bitchat"), "" before one is chosen */
int messages_bitchat_on(void);   /* Bitchat turned on (the header's ✦ in Messages); off by default */
void messages_set_bitchat(int on);
double messages_settings(double y);
int messages_settings_tap(const Ev *e);

/* app_whitenoise.c: White Noise (through wnkit: device/whitenoise/wnkit.sh): the key from a scribble, its QR, the chats,
 * a chat */
extern Screen whitenoise_screen, whitenoise_code_screen, whitenoise_chat_screen;
void wn_bech32(const char *hrp, const unsigned char *data, size_t len, char *out);   /* (exposed for tests) */

/* app_bitchat.c: Bitchat */
extern Screen bitchat_screen, bitchat_dm_screen, bitchat_name_screen;

#endif
