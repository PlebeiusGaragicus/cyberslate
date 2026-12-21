/*
 * nostr.h — a read-only Nostr client for the slate: fetch the long-form
 * articles (kind 30023) and short notes (kind 1) of the people an npub follows,
 * check every signature, and keep them on disk for the Nostr app.
 * No keys on the device: nothing is ever signed or published.
 */
#ifndef CYBERSLATE_NOSTR_H
#define CYBERSLATE_NOSTR_H
#include <stddef.h>

typedef struct {
	char id[65], pubkey[65];
	long long created_at, published_at;
	int kind;
	char *content, *title, *summary, *d;   /* malloc'd ("" when missing) */
	char key[140];                          /* what "read" is remembered by: pubkey:d, or the id */
	char reply[65], quote[65];              /* kind 1: the note it answers (NIP-10), the one it quotes; "" = none */
	char reply_hint[120], quote_hint[120];  /* relays the tags suggest for them */
} NEvent;

/* bech32 (npub1…, nprofile1…, note1…, nevent1…): the 32-byte key/id as hex. 0 = ok */
int nostr_decode_hex(const char *bech, char hex[65]);
void nostr_npub(const char hex[65], char *out, size_t n);   /* hex → npub1… */

/* the cache directory: CYBERSLATE_HOME/cache/nostr */
const char *nostr_dir(void);
/* `cyberslate nostr-sync`: fetch, verify, merge, prune; progress on stdout. Exit status */
int nostr_sync_main(void);

/* the stored events, newest first. Free with nostr_free */
int nostr_load(NEvent **out);
void nostr_free(NEvent *ev, int n);
/* replied-to and quoted notes (cache/nostr/context.jsonl), by id; NULL = not fetched */
void nostr_context_load(void);
const NEvent *nostr_context(const char *id);
/* a picture from the image cache (cache/nostr/img/): the local file and its size, NULL = not there */
const char *nostr_image(const char *url, int *w, int *h);
void nostr_images_load(void);
int nostr_is_image_url(const char *u, int n);
int nostr_image_urls(const char *text, char urls[][400], int max);   /* picture URLs in a text */
/* names from kind 0 profiles: "" when unknown */
const char *nostr_name(const char *pubkey);
void nostr_names_load(void);
/* read state */
int nostr_is_read(const char *key);
void nostr_mark_read(const char *key);
long long nostr_last_sync(void);
void nostr_last_result(char *out, size_t n);

#endif
