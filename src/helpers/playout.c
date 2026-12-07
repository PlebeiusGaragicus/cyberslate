/*
 * playout.c — a call's sound for the headset: late frames, bursts, and catching up without cutting words
 * (2026-12-02, after the first calls through a headset: 5-9% of what the models said was thrown away, NOTES).
 *
 * A frame is played `lead` after it comes. The network stalls (the queue runs dry: a gap) and then gives what it held
 * at once: that much is then queued past the lead, and stays as delay unless it is taken out. It is taken out as a
 * listener minds least:
 *   quiet first     10 ms at a time where the next 30 ms are below PO_QUIET (the models are silent half the time);
 *   then speech     one pitch period (2.5-15 ms, found by correlation, cross-faded) every 40 ms: about a fifth faster,
 *                   the pitch unchanged; nothing where no period is found (a consonant's burst);
 *   cut whole       only when PO_FAR past the lead (seconds behind: no shortening catches that up).
 * What is past the lead is the least that was still queued as each of the last four frames came (one frame early
 * after a late one is not it), less PO_SLACK.
 * The lead: PO_LEAD0 to start. After a gap it is what would have covered it (the lead then, and how long it was dry)
 * when that is no more than PO_LEAD_MAX: lateness a buffer can hide. A longer wait is a stall, which no lead worth
 * its delay hides: the lead stays. PO_LEAD_DOWN shorter when for PO_CALM seconds every frame came with PO_SPARE
 * still queued (to PO_LEAD_MIN).
 * tools/playout-test.py runs it on the Mac against arrivals made up to stall and burst.
 */
#include <math.h>
#include <string.h>

#include "playout.h"

#define PO_LEAD0 0.18
#define PO_LEAD_MIN 0.10
#define PO_LEAD_MAX 0.40
#define PO_LEAD_OVER 0.02          /* past what a gap needed */
#define PO_LEAD_DOWN 0.02
#define PO_SPARE 0.10
#define PO_CALM 30.0
#define PO_SLACK 0.04
#define PO_FAR 1.5
#define PO_KEEP 0.3                /* after a cut: this much past the lead is left to be shortened */
#define PO_QUIET 200               /* a sample's size under which 30 ms count as quiet (of 32768) */
#define PO_PERIODIC 0.5f           /* the correlation from which a lag counts as the pitch's period */

void playout_clear(Playout *p)
{
	p->head = p->len = 0;
	p->playing = 0, p->nrecent = 0, p->debt = p->hold = 0, p->dry_at = 0;
}
void playout_init(Playout *p, int rate)
{
	memset(p, 0, sizeof *p);
	p->rate = rate, p->lead = PO_LEAD0, p->low = 1e9;
}

void playout_push(Playout *p, const int16_t *s, size_t n, double now, int at_once)
{
	double q = (double)p->len / p->rate;
	if (!at_once && q > p->lead + PO_FAR) {   /* seconds behind: the oldest goes */
		size_t drop = (size_t)((q - p->lead - PO_KEEP) * p->rate);
		p->head = (p->head + drop) % PO_Q, p->len -= drop;
		p->dropped_s += (double)drop / p->rate;
		q = (double)p->len / p->rate;
	}
	if (!at_once && p->playing && now >= p->play_at) {   /* (while it plays: what is left as a frame comes is the margin) */
		p->recent[p->nrecent++ % 4] = q;
		double least = q;
		for (unsigned i = 0; i < 4 && i < p->nrecent; i++)
			if (p->recent[i] < least)
				least = p->recent[i];
		p->debt = p->nrecent >= 4 && least > p->lead + PO_SLACK ? (size_t)((least - p->lead) * p->rate) : 0;
		if (q < p->low)
			p->low = q;
		if (now - p->low_since > PO_CALM) {
			if (p->low > PO_SPARE && p->lead > PO_LEAD_MIN + PO_LEAD_DOWN / 2)
				p->lead -= PO_LEAD_DOWN;
			p->low = 1e9, p->low_since = now;
		}
	}
	for (size_t i = 0; i < n && p->len < PO_Q; i++)
		p->q[(p->head + p->len++) % PO_Q] = s[i];
	if (!p->playing) {
		if (!at_once && p->dry_at > 0) {
			double need = p->lead + (now - p->dry_at) + PO_LEAD_OVER;
			if (need <= PO_LEAD_MAX)
				p->lead = need;
		}
		p->dry_at = 0;
		p->playing = 1, p->play_at = at_once ? 0 : now + p->lead;
		p->nrecent = 0, p->debt = 0, p->low = 1e9, p->low_since = now;
	}
}

/* Samples to take from the front of X (N of them, 45 ms), X changed so that what follows them joins on: 10 ms of
 * quiet (*SPEECH 0), or with PITCH one period of speech (*SPEECH 1), cross-faded into the next; 0: nothing here. */
static size_t cut_front(int16_t *x, size_t n, int rate, int pitch, int *speech)
{
	size_t q30 = (size_t)rate * 30 / 1000, lo = (size_t)rate / 400, hi = (size_t)rate / 66, w = (size_t)rate * 15 / 1000;
	int peak = 0;
	for (size_t i = 0; i < q30 && i < n; i++) {
		int a = x[i] < 0 ? -x[i] : x[i];
		if (a > peak)
			peak = a;
	}
	*speech = 0;
	if (peak < PO_QUIET)
		return (size_t)rate / 100;
	if (!pitch || n < hi + w || n < 2 * hi)
		return 0;
	float c[256], best = -1, e0 = 1;
	for (size_t i = 0; i < w; i++)
		e0 += (float)x[i] * x[i];
	for (size_t lag = lo; lag <= hi; lag++) {
		float num = 0, e1 = 1;
		for (size_t i = 0; i < w; i++)
			num += (float)x[i] * x[i + lag], e1 += (float)x[i + lag] * x[i + lag];
		c[lag - lo] = num / sqrtf(e0 * e1);
		if (c[lag - lo] > best)
			best = c[lag - lo];
	}
	if (best < PO_PERIODIC)
		return 0;
	size_t l = lo;
	for (size_t lag = lo; lag <= hi; lag++)   /* (the longest as good as the best: two periods where two fit) */
		if (c[lag - lo] >= 0.97f * best)
			l = lag;
	for (size_t i = 0; i < l; i++) {
		float f = ((float)i + 0.5f) / (float)l;
		x[l + i] = (int16_t)lrintf((1 - f) * x[i] + f * x[l + i]);
	}
	*speech = 1;
	return l;
}

int playout_pop(Playout *p, int16_t *out, size_t per, double now, int tones)
{
	if (p->playing && p->len < per) {   /* it ran dry: silence until more comes, and a longer lead after */
		p->playing = 0, p->nrecent = 0, p->debt = 0;
		if (!tones)
			p->gaps++, p->dry_at = now;
	}
	if (!p->playing || now < p->play_at)
		return 0;
	size_t need = (size_t)p->rate * 45 / 1000;
	while (!tones && p->debt >= (size_t)p->rate / 400 && p->len >= need + per) {
		int16_t x[16000 * 45 / 1000];
		int speech;
		for (size_t i = 0; i < need; i++)
			x[i] = p->q[(p->head + i) % PO_Q];
		size_t cut = cut_front(x, need, p->rate, !p->hold, &speech);
		if (!cut || (speech && cut > p->debt + (size_t)p->rate / 250))
			break;
		if (cut > p->debt)
			cut = speech ? cut : p->debt;
		if (speech)
			for (size_t i = cut; i < 2 * cut; i++)
				p->q[(p->head + i) % PO_Q] = x[i];
		p->head = (p->head + cut) % PO_Q, p->len -= cut;
		p->debt -= cut < p->debt ? cut : p->debt;
		*(speech ? &p->squeezed_s : &p->quiet_s) += (double)cut / p->rate;
		if (speech) {
			p->hold = (size_t)p->rate * 40 / 1000;
			break;
		}
	}
	for (size_t i = 0; i < per; i++)
		out[i] = p->q[p->head], p->head = (p->head + 1) % PO_Q, p->len--;
	p->hold -= p->hold < per ? p->hold : per;
	return 1;
}
