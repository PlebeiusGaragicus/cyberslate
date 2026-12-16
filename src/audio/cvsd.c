/* cvsd.c: see cvsd.h */
#include "cvsd.h"

#include <math.h>
#include <string.h>

#define J_MASK 0xF		/* J = 4 */
#define DMIN 10.0
#define DMAX 1280.0
#define BETA (1.0 - 1.0 / 1024)
#define H (1.0 - 1.0 / 32)
#define YMAX 32767.0

static double fir[CVSD_TAPS];
static int fir_ready;

static void fir_init(void)
{
	/* windowed sinc, 3.4 kHz at 64 kHz (Hamming), unity gain at DC */
	double fc = 3400.0 / 64000.0, g = 0;
	int m = CVSD_TAPS / 2;

	for (int n = 0; n < CVSD_TAPS; n++) {
		int t = n - m;
		double s = t ? sin(2 * M_PI * fc * t) / (M_PI * t) : 2 * fc;

		fir[n] = s * (0.54 - 0.46 * cos(2 * M_PI * n / (CVSD_TAPS - 1)));
		g += fir[n];
	}
	for (int n = 0; n < CVSD_TAPS; n++)
		fir[n] /= g;
	fir_ready = 1;
}

/* one step of the spec's coder: the new step size and estimate after bit b */
static double step(double *delta, double *xhat, unsigned *hist, int b)
{
	double y;

	*hist = ((*hist << 1) | (unsigned)b) & J_MASK;
	if (*hist == 0 || *hist == J_MASK)
		*delta = fmin(*delta + DMIN, DMAX);
	else
		*delta = fmax(BETA * *delta, DMIN);
	y = *xhat + (b ? *delta : -*delta);
	if (y > YMAX)
		y = YMAX;
	if (y < -YMAX)
		y = -YMAX;
	*xhat = H * y;
	return y;
}

void cvsd_dec_init(cvsd_dec *d)
{
	memset(d, 0, sizeof *d);
	d->delta = DMIN;
	d->every = 8;
	if (!fir_ready)
		fir_init();
}

void cvsd_dec_rate(cvsd_dec *d, int rate)
{
	d->every = rate >= 16000 ? 4 : 8;
}

size_t cvsd_decode(cvsd_dec *d, const uint8_t *in, size_t n, int16_t *out)
{
	size_t k = 0;

	for (size_t i = 0; i < n; i++)
		for (int bit = 0; bit < 8; bit++) {	/* the first bit in time is the byte's lowest (cvsd.h) */
			d->ring[d->pos] = step(&d->delta, &d->xhat, &d->hist, (in[i] >> bit) & 1);
			d->pos = (d->pos + 1) % CVSD_TAPS;
			if (++d->phase == d->every) {
				double acc = 0;

				d->phase = 0;
				for (int t = 0; t < CVSD_TAPS; t++)
					acc += fir[t] * d->ring[(d->pos + t) % CVSD_TAPS];
				out[k++] = (int16_t)lrint(fmax(-32767, fmin(32767, acc)));
			}
		}
	return k;
}

void cvsd_enc_init(cvsd_enc *e)
{
	memset(e, 0, sizeof *e);
	e->delta = DMIN;
}

size_t cvsd_encode(cvsd_enc *e, const int16_t *in, size_t n, uint8_t *out)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t byte = 0;

		for (int s = 1; s <= 8; s++) {
			double x = e->last + (in[i] - e->last) * s / 8.0;
			int b = x >= e->xhat;

			step(&e->delta, &e->xhat, &e->hist, b);
			byte |= (uint8_t)(b << (s - 1));	/* lowest bit first, as the decoder reads */
		}
		e->last = in[i];
		out[i] = byte;
	}
	return n;
}
