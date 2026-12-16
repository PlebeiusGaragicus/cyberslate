/*
 * stubs.c — stub definitions for optional toolkit hooks omitted from the CyberSlate build.
 * rich.c renders nostr: links when it can decode them; without Nostr support they stay plain text.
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
