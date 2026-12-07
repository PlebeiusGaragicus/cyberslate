/*
 * stubs.c — what the shared kapps files reach for but the Kindle Basic 2024's apps leave out.
 * rich.c renders nostr: links when it can decode them; without Nostr they stay plain text. (Until 2026-10-31
 * the Reader was stubbed out here too: the Agent was BookChat in plain mode; now it reads books and papers, and
 * the Reader, kapps' app_reader.c and reader/, is built in.)
 */
#include <stdio.h>

#include "apps.h"
#include "nostr.h"

int nostr_decode_hex(const char *bech, char hex[65]) {
	(void)bech;
	hex[0] = 0;
	return -1;
}
void nostr_npub(const char hex[65], char *out, size_t n) {
	(void)hex;
	if (n) out[0] = 0;
}
