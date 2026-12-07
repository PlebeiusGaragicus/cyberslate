/* msbc.c: see msbc.h */
#include "msbc.h"

#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "sbc/sbc.h"

#define FRAME 57
static const uint8_t H2[4] = {0x08, 0x38, 0xc8, 0xf8};

static int at_header(const uint8_t *p)
{
	return p[0] == 0x01 && (p[1] & 0x0f) == 0x08 && p[2] == 0xad;
}

static sbc_t *new_sbc(void)
{
	sbc_t *s = calloc(1, sizeof *s);

	if (s && sbc_init_msbc(s, 0)) {
		free(s);
		return NULL;
	}
	if (s)
		s->endian = SBC_LE;
	return s;
}

static void free_sbc(void *p)
{
	if (p) {
		sbc_finish(p);
		free(p);
	}
}

int msbc_dec_init(msbc_dec *d)
{
	memset(d, 0, sizeof *d);
	d->valid = 1;
	d->sbc = new_sbc();
	return d->sbc ? 0 : -1;
}

void msbc_dec_free(msbc_dec *d)
{
	free_sbc(d->sbc);
	d->sbc = NULL;
}

static size_t conceal(msbc_dec *d, int16_t *out)
{
	d->concealed++;
	d->fade *= 0.5f;
	for (int i = 0; i < MSBC_SAMPLES; i++)
		out[i] = d->have_last ? (int16_t)(d->last[i] * d->fade) : 0;
	return MSBC_SAMPLES;
}

size_t msbc_decode(msbc_dec *d, const uint8_t *half, int valid, int16_t *out)
{
	size_t written = 0;
	int good;

	memcpy(d->buf + d->have, half, 30);
	d->have += 30;
	d->valid &= valid != 0;
	if (d->have < MSBC_PACKET)
		return 0;
	d->frames++;
	good = d->valid && at_header(d->buf) &&
	       sbc_decode(d->sbc, d->buf + 2, FRAME, out, MSBC_SAMPLES * 2, &written) == FRAME && written == MSBC_SAMPLES * 2;
	if (good) {
		memcpy(d->last, out, sizeof d->last);
		d->have_last = 1, d->fade = 1, d->misses = 0;
	} else {
		/* headers at another place three packets running: the stream slipped, follow it (the bytes before the
		 * header go; this packet is concealed like any other bad one) */
		if (d->valid && !at_header(d->buf) && ++d->misses >= 3)
			for (size_t i = 1; i + 3 <= d->have; i++)
				if (at_header(d->buf + i)) {
					memmove(d->buf, d->buf + i, d->have - i);
					d->have -= i;
					d->misses = 0;
					d->valid = 1;
					return conceal(d, out);
				}
		conceal(d, out);
	}
	d->have -= MSBC_PACKET;		/* (not 0 after a slip was followed: the halves no longer end where packets do) */
	memmove(d->buf, d->buf + MSBC_PACKET, d->have);
	d->valid = 1;
	return MSBC_SAMPLES;
}

int msbc_enc_init(msbc_enc *e)
{
	e->seq = 0;
	e->sbc = new_sbc();
	return e->sbc ? 0 : -1;
}

void msbc_enc_free(msbc_enc *e)
{
	free_sbc(e->sbc);
	e->sbc = NULL;
}

void msbc_encode(msbc_enc *e, const int16_t pcm[MSBC_SAMPLES], uint8_t packet[MSBC_PACKET])
{
	ssize_t written = 0;

	packet[0] = 0x01;
	packet[1] = H2[e->seq++ & 3];
	packet[MSBC_PACKET - 1] = 0;
	if (sbc_encode(e->sbc, pcm, MSBC_SAMPLES * 2, packet + 2, FRAME, &written) != MSBC_SAMPLES * 2 || written != FRAME)
		memset(packet + 2, 0, FRAME);	/* (never seen; a frame the headset will conceal) */
}
