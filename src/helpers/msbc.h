/*
 * msbc.h: mSBC, the wideband codec of Bluetooth calls (HFP 1.6), for the headset's call audio (2026-11-30,
 * docs/review-2026-11-30-bt-audio.md). 16 kHz mono in 7.5 ms frames: 120 samples ↔ 57 bytes. On the air each frame
 * rides in one 60-byte eSCO packet: the H2 header (0x01, then 0x08, 0x38, 0xc8, 0xf8 in turn: a 2-bit count), the
 * frame (it starts 0xad), a pad byte. The coding itself is BlueZ's libsbc (sbc_init_msbc; LGPL-2.1, fetched and
 * checked by tools/build-rossini.sh).
 *
 * /dev/rossini_sco gives 30-byte halves of those packets, each with the chip's "valid" mark. The decoder takes them
 * as they come and gives 120 samples for every two, whatever happened: a frame that is marked bad, has no header
 * where one must be, or fails its checksum is concealed (the last good frame again, half as loud each time in a
 * row), so the sound keeps its length. If the header keeps turning up somewhere else, it follows it there.
 */
#ifndef MSBC_H
#define MSBC_H
#include <stddef.h>
#include <stdint.h>

#define MSBC_SAMPLES 120	/* a frame: 7.5 ms at 16 kHz */
#define MSBC_PACKET 60		/* what carries it */

typedef struct {
	void *sbc;		/* libsbc's state */
	uint8_t buf[2 * MSBC_PACKET];
	size_t have;
	int valid;		/* every half in buf was marked valid */
	int misses;		/* packets in a row with no header at their start */
	int16_t last[MSBC_SAMPLES];
	int have_last;
	float fade;
	unsigned long frames, concealed;
} msbc_dec;

int msbc_dec_init(msbc_dec *d);		/* 0, or -1 (no memory) */
void msbc_dec_free(msbc_dec *d);
/* one half packet (30 bytes, VALID as the chip marked it) → 0 or 120 samples */
size_t msbc_decode(msbc_dec *d, const uint8_t *half, int valid, int16_t *out);

typedef struct {
	void *sbc;
	unsigned seq;
} msbc_enc;

int msbc_enc_init(msbc_enc *e);
void msbc_enc_free(msbc_enc *e);
void msbc_encode(msbc_enc *e, const int16_t pcm[MSBC_SAMPLES], uint8_t packet[MSBC_PACKET]);

#endif
