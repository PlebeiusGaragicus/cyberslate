#!/usr/bin/env python3
"""
tests/callaudio-test.py — the headset's call audio coders on the Mac: cyberslate/src/helpers/cvsd.c and
msbc.c, built here with cc and run on made-up sound and on captures from the Basic (recon/bt-mic/).
  1. CVSD: a tone through the encoder and back; the encoder writes a byte's lowest bit first (Bluetooth's order: read
     that way its bits run on across a byte's edge nearly as they do inside one; read the other way they don't).
  2. CVSD: a narrowband device capture decodes to sound that stops at 4 kHz, as an 8 kHz codec's must (the wrong bit
     order smears it past).
  3. mSBC: a tone through the encoder and back; a wideband device capture decodes with few frames concealed; a stream
     that slips by some bytes is followed; a frame marked bad or broken is concealed, the length kept.
mSBC needs BlueZ's libsbc in BUILD_DIR/sbc-2.0 (tools/build.sh fetches it with the Kindle's build); without it
those checks say so and pass.
Usage: python3 -I tests/callaudio-test.py [BUILD_DIR/cyberslate-host]
"""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.dirname(os.path.abspath(sys.argv[1])) if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate"
H = f"{ROOT}/src/audio"
SBC = f"{B}/sbc-2.0"
def check(n, g, why=""):
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)))

C = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cvsd.h"
#ifdef WITH_MSBC
#include "msbc.h"
#endif

static double snr(const int16_t *in, const int16_t *out, int from, int to, int maxlag)
{
	double best = -99;
	for (int lag = 0; lag < maxlag; lag++) {
		double s = 0, n = 0;
		for (int i = from; i < to; i++) { s += (double)in[i] * in[i]; n += (double)(out[i + lag] - in[i]) * (out[i + lag] - in[i]); }
		if (10 * log10(s / n) > best) best = 10 * log10(s / n);
	}
	return best;
}
/* the power of x around f (a Goertzel bank over a band), per sample */
static double band(const int16_t *x, int n, int rate, double f0, double f1)
{
	double p = 0;
	for (double f = f0; f < f1; f += 50) {
		double w = 2 * M_PI * f / rate, c = 2 * cos(w), s0, s1 = 0, s2 = 0;
		for (int i = 0; i < n; i++) s0 = x[i] + c * s1 - s2, s2 = s1, s1 = s0;
		p += (s1 * s1 + s2 * s2 - c * s1 * s2) / ((double)n * n);
	}
	return p;
}
int main(int argc, char **argv)
{
	static int16_t in[16000], out[16400];
	static uint8_t air[16000];
	cvsd_enc e; cvsd_dec d;

	/* 1 */
	cvsd_enc_init(&e); cvsd_dec_init(&d);
	for (int i = 0; i < 16000; i++) in[i] = (int16_t)(3000 * sin(2 * M_PI * 440 * i / 8000.0));
	cvsd_encode(&e, in, 16000, air);
	cvsd_decode(&d, air, 16000, out);
	printf("cvsd_trip %.1f\n", snr(in, out, 4000, 12000, 12));
	{	/* a quiet noisy signal: equal neighbours inside bytes, and across their edges read lowest-first / highest-first */
		unsigned seed = 7; long eq_in = 0, n_in = 0, eq_lo = 0, eq_hi = 0, n_edge = 0; double y = 0;
		cvsd_enc_init(&e);
		for (int i = 0; i < 16000; i++) { seed = seed * 1103515245u + 12345u; y = 0.9 * y + ((int)(seed >> 16 & 0x3ff) - 512) * 0.3; in[i] = (int16_t)y; }
		cvsd_encode(&e, in, 16000, air);
		for (int i = 0; i + 1 < 16000; i++) {
			for (int b = 0; b < 7; b++) eq_in += ((air[i] >> b) & 1) == ((air[i] >> (b + 1)) & 1), n_in++;
			eq_lo += (air[i] >> 7) == (air[i + 1] & 1);		/* lowest first: bit 7, then the next byte's bit 0 */
			eq_hi += (air[i] & 1) == (air[i + 1] >> 7);
			n_edge++;
		}
		printf("cvsd_order %.3f %.3f %.3f\n", (double)eq_in / n_in, (double)eq_lo / n_edge, (double)eq_hi / n_edge);
	}
	/* 2 */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb"); uint8_t b[32]; static int16_t pcm[400000]; int n = 0;
		cvsd_dec_init(&d); cvsd_dec_rate(&d, 16000);
		while (f && fread(b, 1, 32, f) == 32 && n < 399000) n += (int)cvsd_decode(&d, b, 30, pcm + n);
		if (f) fclose(f);
		/* the loudest second */
		int best = 0; double bp = 0;
		for (int s = 0; s + 16000 <= n; s += 4000) { double p = 0; for (int i = 0; i < 16000; i++) p += (double)pcm[s + i] * pcm[s + i]; if (p > bp) bp = p, best = s; }
		printf("cvsd_capture %d %.1f\n", n, 10 * log10(band(pcm + best, 16000, 16000, 500, 3000) / band(pcm + best, 16000, 16000, 5000, 7500)));
	}
#ifdef WITH_MSBC
	/* 3 */
	{
		msbc_enc me; msbc_dec md; uint8_t pk[60]; size_t m = 0;
		msbc_enc_init(&me); msbc_dec_init(&md);
		for (int i = 0; i < 16000; i++) in[i] = (int16_t)(8000 * sin(2 * M_PI * 1000 * i / 16000.0) + 3000 * sin(2 * M_PI * 5200 * i / 16000.0));
		for (int i = 0; i + 120 <= 16000; i += 120) {
			msbc_encode(&me, in + i, pk);
			m += msbc_decode(&md, pk, 1, out + m);
			m += msbc_decode(&md, pk + 30, 1, out + m);
		}
		printf("msbc_trip %zu %.1f %lu\n", m, snr(in, out, 2000, 12000, 200), md.concealed);
		/* seven stray bytes after the 20th packet, one half marked bad at the 60th, one frame broken at the 80th */
		msbc_enc_init(&me); msbc_dec_init(&md);
		static uint8_t st[60 * 140 + 30]; size_t ns = 0; m = 0;
		for (int k = 0; k < 133; k++) {
			msbc_encode(&me, in + 120 * k, st + ns), ns += 60;
			if (k == 80) st[ns - 60 + 6] ^= 0x55;	/* (in the scale factors: the checksum covers those, not the samples) */
			if (k == 20) memset(st + ns, 0x77, 7), ns += 7;
		}
		unsigned long before = 0, after_slip = 0;
		for (size_t i = 0, h = 0; i + 30 <= ns; i += 30, h++) {
			m += msbc_decode(&md, st + i, h != 120, out);
			if (h == 40) before = md.concealed;
			if (h == 110) after_slip = md.concealed;
		}
		printf("msbc_slip %zu %lu %lu %lu %lu\n", m, md.frames, before, after_slip, md.concealed);
	}
	if (argc > 2) {
		FILE *f = fopen(argv[2], "rb"); uint8_t b[32]; msbc_dec md; int16_t pcm[120]; size_t m = 0;
		msbc_dec_init(&md);
		while (f && fread(b, 1, 32, f) == 32) m += msbc_decode(&md, b, b[30] | b[31], pcm);
		if (f) fclose(f);
		printf("msbc_capture %zu %lu %lu\n", m, md.frames, md.concealed);
	}
#endif
	return 0;
}
'''

tmp = tempfile.mkdtemp(prefix="callaudio-test-")
open(f"{tmp}/t.c", "w").write(C)
have_sbc = os.path.isfile(f"{SBC}/sbc/sbc.c")
cmd = ["cc", "-O2", "-Wall", "-Wextra", f"-I{H}", "-o", f"{tmp}/t", f"{tmp}/t.c", f"{H}/cvsd.c"]
if have_sbc:
    cmd += ["-DWITH_MSBC", "-DSBC_HIGH_PRECISION", f"-I{SBC}", f"{H}/msbc.c", f"{tmp}/sbc.o", f"{tmp}/sbc_primitives.o"]
    for f in ("sbc", "sbc_primitives"):
        subprocess.run(["cc", "-O2", "-w", "-DSBC_HIGH_PRECISION", f"-I{SBC}", "-c", f"{SBC}/sbc/{f}.c", "-o", f"{tmp}/{f}.o"], check=True)
r = subprocess.run(cmd + ["-lm"], capture_output=True, text=True)
check("the coders build with no warnings", r.returncode == 0 and not r.stderr.strip(), r.stderr[:400])
def find_cap(name):
    for base in (ROOT, os.path.dirname(ROOT)):
        p = f"{base}/recon/bt-mic/{name}"
        if os.path.isfile(p): return p
    return f"{ROOT}/recon/bt-mic/{name}"
cap1 = find_cap("sco-nb-2026-11-28-1737.raw")
cap2 = find_cap("sco-2026-11-30-090509.raw")
out = subprocess.run([f"{tmp}/t", cap1, cap2], capture_output=True, text=True).stdout
v = {l.split()[0]: [float(x) for x in l.split()[1:]] for l in out.splitlines() if l.strip()}

check("CVSD: 440 Hz through the encoder and back, over 20 dB", v.get("cvsd_trip", [0])[0] > 20, v.get("cvsd_trip"))
o = v.get("cvsd_order", [0, 0, 1])
check("CVSD: the encoder writes the lowest bit first (a byte's edge read that way is far more like its inside)", abs(o[1] - o[0]) < 0.1 and o[2] - o[1] > 0.2, o)
c = v.get("cvsd_capture", [0, 0])
check("CVSD: the 2026-11-28 capture decodes to sound that stops at 4 kHz (over 15 dB down)", c[0] > 100000 and c[1] > 15, c)
if not have_sbc:
    print(f"ok   mSBC: not checked (no {SBC}: the Kindle's build fetches libsbc)")
else:
    t = v.get("msbc_trip", [0, 0, 9])
    check("mSBC: two tones through the encoder and back, over 30 dB, nothing concealed", t[0] == 15960 and t[1] > 30 and t[2] == 0, t)
    s = v.get("msbc_slip", [0] * 5)
    check("mSBC: every packet gives 120 samples, bad or not", s[0] == s[1] * 120 and s[1] >= 133, s)
    check("mSBC: a stream that slipped 7 bytes is found again within a few frames", 1 <= s[3] - s[2] <= 5 and s[2] == 0, s)
    check("mSBC: a half marked bad and a broken frame are concealed, nothing else", s[4] - s[3] == 2, s)
    m = v.get("msbc_capture", [0, 0, 0])
    check("mSBC: the 2026-11-30 capture decodes, under 8 % concealed", m[1] > 700 and m[2] < 0.08 * m[1], m)
