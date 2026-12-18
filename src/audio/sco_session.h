/*
 * sco_session.h: a headset's call audio, both ways (shared by cyberslate_mic.c, cyberslate_call.c and cyberslate_duplex.c).
 * Our Bluetooth stack (cyberslate/btstack.sh) runs cyberslate-hfp.so in btmanagerd (a FIFO of commands, a log of events) and
 * rossini_sco.ko gives the SCO packets (/dev/rossini_sco: 32-byte RX packets, 60-byte TX packets).
 */
#ifndef SCO_SESSION_H
#define SCO_SESSION_H
#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#include "cvsd.h"
#include "msbc.h"

#define SCO_DEV "/dev/rossini_sco"
#define HFP_CMD "/tmp/cyberslate/hfp.cmd"
#define HFP_LOG "/tmp/cyberslate/hfp.log"

double sco_now(void);                          /* CLOCK_MONOTONIC seconds */
int sco_hfp(const char *line);                 /* a command to cyberslate-hfp (never blocks): 0 sent */
long sco_log_size(void);
int sco_log_has(const char *what, long from);  /* cyberslate-hfp's log has WHAT after byte FROM */
int sco_last_addr(char *out);                  /* the headset connected for calls (18 bytes): 0, or -1 none */
void sco_cue(int fd, const double *freq, int ntones);   /* tones (0: a 0.1 s gap) into the headset */
/* A2DP suspended, SCO opened, the device opened, once the headset's microphone sends:
 *   sco_open:       waits for valid RX packets, then plays the rising C5->G5 chime (active recording starts now)
 *   sco_open_warm:  waits for valid RX packets, silent (session starts paused: no chime until capture starts)
 *   sco_open_quiet: opens immediately without RX warmup or chime
 * Returns fd, or -1 (an `err …` line on stdout; SCO closed again). ADDR gets the headset's address (ADDR_ARG: that one). */
extern int sco_wide;                           /* after an open: 1 when the link carries mSBC (16 kHz), 0 CVSD */
extern int sco_nocall;                         /* set to 1 before open to skip +CIEV:2,1 (raw diagnostics only) */
extern volatile sig_atomic_t sco_abort;        /* set by SIGTERM handler so sco_open/sco_lock abort promptly */
int sco_open(char *addr, const char *addr_arg);
int sco_open_warm(char *addr, const char *addr_arg);    /* RX warmup, silent */
int sco_open_quiet(char *addr, const char *addr_arg);   /* no RX warmup, silent */
void sco_close(int fd, const char *addr);       /* the end beeps, the device closed, SCO closed */
void sco_close_quiet(int fd, const char *addr);
void sco_close_sent(int fd, const char *addr);  /* the "sent" chime in place of the end beeps: the words go on to another program */
/* sco_skip_s: after an open with its beep, how much of what the microphone gives next is the beep itself (what to
 * skip). The end is two beeps. */
extern double sco_skip_s;

/* a bad packet concealed: the last good one again, half as loud each time in a row */
typedef struct {
	int16_t last[64];
	size_t nlast;
	float fade;
} Plc;
size_t sco_packet(cvsd_dec *d, Plc *p, const uint8_t *b, int16_t *out);   /* one RX packet → 30 or 60 samples */

/* The link's codec behind one pair of calls: CVSD at 8 kHz or, when cyberslate-hfp agreed it with the
 * headset, mSBC at 16 kHz (sco_wide, set by the open). What is heard always comes out at 16 kHz. What is said goes in
 * at sco_tx_rate(), a 60-byte packet (7.5 ms) at a time: 60 samples on a CVSD link, 120 on an mSBC one. */
typedef struct {
	int wide;
	cvsd_dec cvsd;
	Plc plc;
	msbc_dec msbc;
} ScoRx;
#define SCO_RX_MAX 120                          /* the most samples one RX packet gives */
void sco_rx_init(ScoRx *r);
size_t sco_rx(ScoRx *r, const uint8_t *b, int16_t *out);   /* one 32-byte RX packet → 0 to SCO_RX_MAX samples */

typedef struct {
	int wide;
	cvsd_enc cvsd;
	msbc_enc msbc;
} ScoTx;
void sco_tx_init(ScoTx *t);
int sco_tx_rate(void);                          /* 8000 or 16000 */
int sco_tx_samples(void);                       /* samples in a packet: 60 or 120 */
void sco_tx_packet(ScoTx *t, const int16_t *pcm, uint8_t air[60]);

/* Append a gentle Hann-windowed volume-feedback pop (100 ms lead + 110 ms tone + 20 ms trail, padded to PER)
 * into circular TX ring RING[0..CAP-1]. */
void sco_vol_pip_push(int16_t *ring, size_t cap, size_t head, size_t *len, int rate, size_t per, int vol127);
/* Scale 16 kHz mono WAV samples (stepping by STEP: 1 for 16 kHz mSBC, 2 for 8 kHz CVSD) for comfortable SCO playback. */
void sco_wav_scale_tx(const int16_t *src, int step, int16_t *dst, size_t per);

void sco_wav_header(uint8_t *h, int rate, uint32_t samples);   /* 44 bytes, 16-bit mono */
#endif
