/*
 * playout.h — what a call's far end said, queued for the headset (rossini_duplex.c; 2026-12-02). The sound comes in
 * frames over a network that stalls and then delivers at once; it is played `lead` after it arrives so the next
 * frame is there when this one ends. No locks and no clock of its own: the caller holds its mutex and says the time.
 */
#ifndef PLAYOUT_H
#define PLAYOUT_H
#include <stddef.h>
#include <stdint.h>

#define PO_Q (16000 * 4)

typedef struct {
	int rate;                  /* of the samples in q (the link's: 16000 or 8000) */
	int16_t q[PO_Q];
	size_t head, len;
	int playing;               /* the queue is being played; 0: it ran dry (or nothing came yet) */
	double play_at, lead, dry_at;   /* (dry_at: when it ran dry in a call, until the next frame comes) */
	double recent[4];          /* what was still queued as each of the last frames came */
	unsigned nrecent;
	size_t debt, hold;         /* samples to take out; samples to play before the next shortening of speech */
	double low, low_since;     /* the least that was queued as a frame came, since when: the lead comes down by it */
	unsigned gaps;             /* times it ran dry in a call */
	double dropped_s, squeezed_s, quiet_s;   /* cut whole (far behind) · speech shortened · quiet skipped */
} Playout;

void playout_init(Playout *p, int rate);
void playout_clear(Playout *p);
/* N samples that came at NOW. AT_ONCE: a tone of ours, played with no lead and never shortened. */
void playout_push(Playout *p, const int16_t *s, size_t n, double now, int at_once);
/* PER samples for the link into OUT: 1; 0: nothing is to be played now. TONES: a queue run dry is a tone's end. */
int playout_pop(Playout *p, int16_t *out, size_t per, double now, int tones);
#endif
