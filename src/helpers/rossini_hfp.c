/*
 * rossini_hfp.c → rossini/bin/rossini-hfp.so (2026-11-28): Bluetooth Hands-Free (the Audio Gateway side) inside
 * Amazon's btmanagerd, so a headset's microphone can reach the Kindle. Loaded with LD_PRELOAD into our own
 * btmanagerd instance (tools/hfp-lab.sh start); `stop` puts Amazon's back (`start btmanagerd`). No rootfs write.
 *
 * Bluedroid (libbluetooth.so, Android 7 era) has the AG built in and exports btif_hf_get_interface(), but nothing
 * of Amazon's ever calls it (libace_bt has no HFP calls; docs/rossini-audio-io.md). This does, on command, and
 * answers what a headset asks while the link comes up (AT+CIND?, +COPS?, +CLCC, …) as a phone with no call would.
 * The audio itself doesn't come through here: Bluedroid sends SCO to the chip's PCM side, and the chip to the
 * SoC's BT-CVSD block: /dev/rossini_sco (rossini/src/kmod/rossini_sco.c).
 *
 * Commands, a line each, into the FIFO /var/tmp/rossini-hfp.cmd (made and opened at load, as root: btmanagerd
 * then drops to uid 1003, and root's echo still reaches it):
 *   init                 btif_hf init (once; after btmanagerd has the stack up)
 *   connect [AA:BB:…]    the Service Level Connection to a paired headset (no address: the one connected for music)
 *   audio AA:BB:…        open SCO (the headset goes into "call" mode: its mic on, A2DP paused)
 *   noaudio AA:BB:…      close SCO
 *   vr AA:BB:…           +BVRA: 1 from our side (voice recognition on; `audio` then opens SCO), novr: off
 *   call AA:BB:…         the codec agreed, then "a call is active" (+CIEV), which opens SCO: what a phone does for a
 *                        real call; endcall: the call over, SCO closed
 *   wbs AA:BB:… 0|1      narrowband (CVSD) or wideband (mSBC) for the next SCO
 *   a2dp-suspend         AVDTP SUSPEND of the A2DP stream (SCO carries nothing while it's started), and no start of
 *                        it until `noaudio` / `endcall` (the stack answers "in call": btif_hf_is_call_idle below)
 *   vol AA:BB:… mic|speaker N   the headset's mic gain (+VGM) or speaker volume (+VGS), 0–15
 *   volume [N]           the headset's own volume for music set to N (0–127, AVRCP's absolute volume); alone: ask it to
 *                        say when its buttons change it
 *   disconnect AA:BB:…
 *   role AA:BB:… [master|slave]   the lab's: who leads the radio link, into the log (`role 0|1 ADDR`: 0 the Kindle);
 *                        with a word: asked to change
 *   drop AA:BB:…         the lab's: the radio link ended from here (HCI Disconnect; its handle into the log).
 *                        `connect AA:BB:…` after it is the Kindle calling the headset back
 * Events, a line each, appended to /var/tmp/rossini-hfp.log: "conn N ADDR", "audio N ADDR", "wbs N", "at …",
 * "button voice|answer|hangup|redial|key", "vol speaker|mic N", "codecs LIST ADDR" (the headset's AT+BAC),
 * "codec 1|2 ADDR" (what the next SCO carries: CVSD or mSBC; just before it opens), "role 0|1 ADDR", "link ADDR: …"
 * (who called whom, at each Accept / Create Connection and at `conn 3`), "audio up in N ms" (the setup command to
 * `audio 2`: ~50 ms, or 1.2 s once the headset has called the Kindle), "err …".
 *
 * Wideband (2026-11-30, docs/review-2026-11-30-bt-audio.md): this Bluedroid is built without it (AT+BAC → ERROR, no
 * +BCS, the link always CVSD), so the codec exchange is done here. Three of libbluetooth's own functions are called
 * through its PLT, so the ones defined here are found first: BTA_AgRegister (the AG says it negotiates codecs),
 * bta_ag_at_parse (AT+BAC, AT+BCS and AT+BCC are renamed in the buffer to +ZAC, +ZCS, +ZCC, which the stack doesn't
 * know and hands to on_unknown) and btsnd_hcic_setup_esco_conn (when mSBC was agreed: the transparent air mode with
 * HFP's T2 settings). All of it only when /var/tmp/rossini-hfp.wbs exists as the AG registers.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define CMD_FIFO "/var/tmp/rossini-hfp.cmd"
#define LOG_FILE "/var/tmp/rossini-hfp.log"
#define PCM_SOCK "/var/tmp/rossini-a2dp.pcm"

/* Android 7's bt_hf.h, as libbluetooth.so lays it out: bthfInterface is 0x4c bytes (size + 18 calls; cleanup at
 * +0x40, connect at +8: libacehal_bt's bthal_hfp_* agree), the callbacks wbs at +0x28 and cind at +0x34. */
typedef struct { unsigned char a[6]; } bdaddr_t;
typedef int bt_status_t;

typedef struct {
	size_t size;
	void (*connection_state_cb)(int state, bdaddr_t *a);
	void (*audio_state_cb)(int state, bdaddr_t *a);
	void (*vr_cmd_cb)(int state, bdaddr_t *a);
	void (*answer_call_cmd_cb)(bdaddr_t *a);
	void (*hangup_call_cmd_cb)(bdaddr_t *a);
	void (*volume_cmd_cb)(int type, int volume, bdaddr_t *a);
	void (*dial_call_cmd_cb)(char *number, bdaddr_t *a);
	void (*dtmf_cmd_cb)(char tone, bdaddr_t *a);
	void (*nrec_cmd_cb)(int nrec, bdaddr_t *a);
	void (*wbs_cb)(int wbs, bdaddr_t *a);
	void (*chld_cmd_cb)(int chld, bdaddr_t *a);
	void (*cnum_cmd_cb)(bdaddr_t *a);
	void (*cind_cmd_cb)(bdaddr_t *a);
	void (*cops_cmd_cb)(bdaddr_t *a);
	void (*clcc_cmd_cb)(bdaddr_t *a);
	void (*unknown_at_cmd_cb)(char *at, bdaddr_t *a);
	/* bind before key_pressed here: the OpenMove's AT+BIND=1,2 arrived in the slot after unknown_at (2026-11-28) */
	void (*bind_cb)(char *at, bdaddr_t *a);
	void (*biev_cb)(int ind, int value, bdaddr_t *a);
	void (*key_pressed_cmd_cb)(bdaddr_t *a);
} hf_callbacks_t;

typedef struct {
	size_t size;
	bt_status_t (*init)(hf_callbacks_t *cb, int max_hf_clients);
	bt_status_t (*connect)(bdaddr_t *a);
	bt_status_t (*disconnect)(bdaddr_t *a);
	bt_status_t (*connect_audio)(bdaddr_t *a);
	bt_status_t (*disconnect_audio)(bdaddr_t *a);
	bt_status_t (*start_voice_recognition)(bdaddr_t *a);
	bt_status_t (*stop_voice_recognition)(bdaddr_t *a);
	bt_status_t (*volume_control)(int type, int volume, bdaddr_t *a);
	bt_status_t (*device_status_notification)(int ntk_state, int svc_type, int signal, int batt_chg);
	bt_status_t (*cops_response)(const char *cops, bdaddr_t *a);
	bt_status_t (*cind_response)(int svc, int num_active, int num_held, int call_setup_state, int signal,
				     int roam, int batt_chg, bdaddr_t *a);
	bt_status_t (*formatted_at_response)(const char *rsp, bdaddr_t *a);
	bt_status_t (*at_response)(int code, int error_code, bdaddr_t *a);
	bt_status_t (*clcc_response)(int index, int dir, int state, int mode, int mpty, const char *number,
				     int type, bdaddr_t *a);
	bt_status_t (*phone_state_change)(int num_active, int num_held, int call_setup_state, const char *number,
					  int type, bdaddr_t *a);
	void (*cleanup)(void);
	bt_status_t (*configure_wbs)(bdaddr_t *a, int config);
	bt_status_t (*bind_response)(int ind_id, int ind_status, bdaddr_t *a);
} hf_interface_t;

enum { AT_ERROR = 0, AT_OK = 1 };
enum { CALL_IDLE = 6 };
enum { WBS_NO = 1, WBS_YES = 2 };

static const hf_interface_t *hf;
static int log_fd = -1;

static void say(const char *fmt, ...)
{
	char b[256];
	struct timespec t;
	int n;
	va_list ap;

	clock_gettime(CLOCK_REALTIME, &t);
	n = snprintf(b, sizeof b, "%ld.%03ld ", (long)t.tv_sec, t.tv_nsec / 1000000);
	va_start(ap, fmt);
	n += vsnprintf(b + n, sizeof b - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof b - 2)
		n = sizeof b - 2;
	b[n++] = '\n';
	if (log_fd >= 0 && write(log_fd, b, n) < 0) {
		/* nowhere else to say it */
	}
}

static const char *fmt_addr(const bdaddr_t *a)
{
	static __thread char s[18];

	if (!a)
		return "-";
	snprintf(s, sizeof s, "%02X:%02X:%02X:%02X:%02X:%02X", a->a[0], a->a[1], a->a[2], a->a[3], a->a[4], a->a[5]);
	return s;
}

static void *lib_sym(const char *name)
{
	/* not RTLD_NEXT: libacehal_bt dlopens libbluetooth locally, outside the global scope (RTLD_NEXT found nothing
	 * and the AG was never registered: "btif_hf_upstreams_evt: Invalid index", 2026-11-28 18:00) */
	void *lib = dlopen("libbluetooth.so", RTLD_NOW | RTLD_NOLOAD);

	return lib ? dlsym(lib, name) : NULL;
}

/* wideband's state (the exchange is further down) */
static int wbs_on;			/* the flag file was there when the AG registered */
static volatile int peer_msbc;		/* the headset's AT+BAC had codec 2 */
static volatile int bcs_answer;		/* the codec its last AT+BCS confirmed */
static volatile int want_msbc;		/* the next eSCO is to be transparent */
static volatile int opening;		/* connect_audio sent, no "audio 2" yet */
static volatile int msbc_failed;	/* an mSBC link didn't come up with this headset: CVSD until it reconnects */
static volatile int codec_agreed;	/* the codec this connection's exchange settled (1, 2); 0: not asked yet */
/* What is known of the headset, for whoever draws it (the control center): /var/tmp/rossini-hfp.state, KEY=value
 * lines, written whole and renamed at every change. calls: 1 connected for calls; battery: 0–100 (1% precision over
 * Apple AAP or HFP 1.7 BIEV, else 10–100 in tens over HFP AT+IPHONEACCEV; -1 not told); battery_charging: 1 charging
 * (AAP), 0 otherwise; call_volume: the headset's own for calls (0–15, its AT+VGS); volume: its own for music (0–127,
 * AVRCP's absolute volume, -1 not known or not offered); kind: what the device says it is (Bluetooth's minor device
 * class of the audio major, from bt_config.conf's DevClass: 1 headset, 2 hands-free, 5 loudspeaker, 6 headphones,
 * 7 portable audio, 8 car audio, 10 hi-fi; 0 not known), for its picture; anc: Apple/Beats AAP listening mode
 * (-1 unsupported, 0 ready/unknown, 1 Off, 2 Noise Cancellation, 3 Transparency). */
#define STATE_FILE "/var/tmp/rossini-hfp.state"
static volatile int st_hf_battery = -1, st_aap_battery = -1, st_aap_charging;
static volatile int st_vgs = -1, st_avvol = -1, st_calls, st_anc = -1;
static char st_addr[18];
static int effective_battery(void) { return st_aap_battery >= 0 ? st_aap_battery : st_hf_battery; }
static int effective_charging(void) { return st_aap_battery >= 0 ? st_aap_charging : 0; }
static int dev_kind(const char *addr)
{
	FILE *f = fopen("/var/local/zbluetooth/bt_config.conf", "r");
	char l[256], want[24];
	int in = 0, kind = 0;

	if (!f || !addr[0]) {
		if (f)
			fclose(f);
		return 0;
	}
	snprintf(want, sizeof want, "[%s]", addr);
	while (fgets(l, sizeof l, f)) {
		if (l[0] == '[')
			in = !strncasecmp(l, want, strlen(want));
		else if (in && !strncmp(l, "DevClass", 8) && strchr(l, '=')) {
			long cod = atol(strchr(l, '=') + 1);

			if (((cod >> 8) & 0x1f) == 4)	/* the audio/video major */
				kind = (int)((cod >> 2) & 0x3f);
		}
	}
	fclose(f);
	return kind;
}
static void state_write(void)
{
	char b[256];
	int n = snprintf(b, sizeof b,
			 "addr=%s\ncalls=%d\nbattery=%d\nbattery_charging=%d\ncall_volume=%d\nvolume=%d\nkind=%d\nanc=%d\n",
			 st_addr, st_calls, effective_battery(), effective_charging(), st_vgs, st_avvol,
			 dev_kind(st_addr), st_anc);
	int fd = open(STATE_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

	if (fd < 0)
		return;
	if (write(fd, b, (size_t)n) == n)
		rename(STATE_FILE ".tmp", STATE_FILE);
	close(fd);
}

/* ---- the call audio and the music ------------------------------------------------------------------------------
 * A headset sends nothing on SCO while its A2DP stream is started, and `a2dp-suspend` alone doesn't keep it stopped:
 * with any stream still open, audiomgrd's A2DP side starts it again within 0.25 s (2026-11-30 11:05: read-aloud was
 * speaking, the recording got 210 packets, none valid). Bluedroid has the answer a phone gives: its A2DP control
 * channel refuses a start "in call" when btif_hf_is_call_idle() says no (one caller, through the PLT). So that is
 * defined here: not idle from `a2dp-suspend` until the session's `noaudio` / `endcall`; then the next audio written
 * starts the music again by itself.
 * And nothing may be left behind by a program that died with the audio open (rossini-mic has no say when it is
 * killed; the headset's own AT+BCC opens SCO with nobody listening): the headset would stay in its call mode, silent
 * for music. sco_watch looks every 2 s while there is something to look at: SCO up and nobody has /dev/rossini_sco
 * open on three looks → closed; the hold with no SCO up or coming on five looks → let go. */
static volatile int sco_hold;		/* a session wants SCO: A2DP isn't started */
static volatile int sco_state;		/* the last audio state: 0 none, 1 connecting, 2 up */
static bdaddr_t sco_addr;
static void a2dp_pcm_abort_for_sco(void);
int btif_hf_is_call_idle(void)
{
	static int (*real)(void);

	if (sco_hold)
		return 0;
	if (!real)
		real = (int (*)(void))lib_sym("btif_hf_is_call_idle");
	return real && (void *)real != (void *)btif_hf_is_call_idle ? real() & 0xff : 1;
}

/* ---- Direct 48 kHz Stereo A2DP (2026-12-10, Phase 2) -----------------------------------------------------------
 * Amazon's audiomgrd downmixes every stream to 1-ch mono before handing 48 kHz PCM to Bluedroid (btif_a2dp_setup_codec
 * hardcodes feeding num_channel=1), even though Bluedroid negotiates 48 kHz Joint Stereo SBC (345 kbps, bitpool 51)
 * over the air. Here we fix that with zero rootfs writes:
 *   1. btif_media_task_audio_feeding_init_req (PLT): patch 48 kHz 16-bit PCM feeding from 1 ch -> 2 ch (stereo), so
 *      btif_media_aa_read_feeding takes its zero-copy same-rate/same-channel path (UIPC_Read(1, ..., 512) -> SBC_Encoder).
 *   2. /var/tmp/rossini-a2dp.pcm (UNIX stream socket, created as root before btmanagerd drops to uid 1003): accepts
 *      framed 48 kHz 16-bit interleaved stereo PCM from rossini-play (bypassing audiomgrd completely), plus instant
 *      flush/pause/drain and low-latency mixed UI clicks.
 *   3. UIPC_Read (PLT): when our stereo client is active, feeds 512-byte stereo frames from our ring buffer (+ optional
 *      mixed click) and masks audiomgrd's idle STOP/SUSPEND on ch 0 (turning them into CHECK_READY so audiomgrd gets
 *      ACK_SUCCESS without killing our stream). When no stereo client is active, reads len/2 mono bytes from audiomgrd
 *      and expands L=R=s so TTS, Pink Noise, Tone, and stock Kindle UI keep working bit-identically.
 *   4. btif_dispatch_sm_event / btif_media_task_{start,stop}_aa_req (PLT): track the 40 ms media alarm state and keep
 *      audiomgrd's .a2dp_data close from stopping an active stereo stream. */
enum { PCM_CMD_PCM = 1, PCM_CMD_FLUSH = 2, PCM_CMD_PAUSE = 3, PCM_CMD_DRAIN = 4, PCM_CMD_CLICK = 5 };
typedef struct { uint32_t cmd, len; } pcm_hdr_t;

#define PCM_RING_SIZE   76800u		/* 400 ms @ 48 kHz 16-bit stereo (10 * 7680 B Bluedroid 40 ms ticks) */
#define PCM_CLICK_MAX   65536u		/* up to 341 ms stereo click overlay */

static pthread_mutex_t pcm_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pcm_data_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t pcm_space_cv = PTHREAD_COND_INITIALIZER;
static int pcm_srv_fd = -1;
static uint8_t pcm_ring[PCM_RING_SIZE];
static uint32_t pcm_r, pcm_w, pcm_used;
static uint8_t pcm_click[PCM_CLICK_MAX];
static uint32_t pcm_click_pos, pcm_click_len;
static volatile int stereo_feeding;	/* 1: patched Bluedroid feeding to 48 kHz 2 ch */
static volatile int aa_running;		/* 1: Bluedroid 40 ms media alarm is scheduled */
static volatile int pcm_streaming;	/* 1: stereo client is actively streaming PCM */
static volatile int pcm_draining;	/* 1: stereo client requested CMD_DRAIN */
static volatile int pcm_started_a2dp;	/* 1: we own/started the active A2DP stream */
static volatile int pcm_internal_sm;	/* 1: we are dispatching our own SUSPEND */
static uint64_t pcm_bytes_out;
static unsigned long pcm_underruns;
static uint8_t mono_carry;
static int mono_carry_have;

static int pcm_owns_a2dp_locked(void)
{
	return pcm_streaming || pcm_used > 0 || pcm_click_pos < pcm_click_len;
}

static int pcm_owns_a2dp(void)
{
	int own;

	pthread_mutex_lock(&pcm_mu);
	own = pcm_owns_a2dp_locked();
	pthread_mutex_unlock(&pcm_mu);
	return own;
}

static void a2dp_pcm_abort_for_sco(void)
{
	pthread_mutex_lock(&pcm_mu);
	pcm_streaming = 0;
	pcm_draining = 0;
	pcm_started_a2dp = 0;
	pcm_r = pcm_w = pcm_used = 0;
	pcm_click_pos = pcm_click_len = 0;
	pthread_cond_broadcast(&pcm_space_cv);
	pthread_cond_broadcast(&pcm_data_cv);
	pthread_mutex_unlock(&pcm_mu);
}

unsigned char btif_media_task_audio_feeding_init_req(void *p_msg)
{
	static unsigned char (*real)(void *);

	if (!real)
		real = (unsigned char (*)(void *))lib_sym("btif_media_task_audio_feeding_init_req");
	if (!real || (void *)real == (void *)btif_media_task_audio_feeding_init_req) {
		say("err a2dp: libbluetooth's btif_media_task_audio_feeding_init_req not found");
		return 0;
	}
	if (p_msg) {
		uint8_t *m = p_msg;
		uint8_t fmt = m[10], bits = m[16];
		uint16_t sf = 0, ch = 0;

		memcpy(&sf, m + 12, 2);
		memcpy(&ch, m + 14, 2);
		if (fmt == 5 /* PCM */ && sf == 48000 && bits == 16 && ch == 1) {
			uint16_t two = 2;

			memcpy(m + 14, &two, 2);
			stereo_feeding = 1;
			say("a2dp: feeding %u Hz %u -> 2 ch (stereo)", sf, ch);
		} else {
			stereo_feeding = (fmt == 5 && sf == 48000 && bits == 16 && ch == 2);
			say("a2dp: feeding fmt %u %u Hz %u ch %u bit", fmt, sf, ch, bits);
		}
	}
	return real(p_msg);
}

unsigned char btif_media_task_start_aa_req(void)
{
	static unsigned char (*real)(void);

	if (!real)
		real = (unsigned char (*)(void))lib_sym("btif_media_task_start_aa_req");
	if (!real || (void *)real == (void *)btif_media_task_start_aa_req)
		return 0;
	mono_carry_have = 0;
	aa_running = 1;
	return real();
}

unsigned char btif_media_task_stop_aa_req(void)
{
	static unsigned char (*real)(void);

	if (!real)
		real = (unsigned char (*)(void))lib_sym("btif_media_task_stop_aa_req");
	if (!real || (void *)real == (void *)btif_media_task_stop_aa_req)
		return 0;
	aa_running = 0;
	mono_carry_have = 0;
	pthread_mutex_lock(&pcm_mu);
	pthread_cond_broadcast(&pcm_space_cv);
	pthread_cond_broadcast(&pcm_data_cv);
	pthread_mutex_unlock(&pcm_mu);
	return real();
}

void btif_dispatch_sm_event(uint16_t event, void *p_param, int param_len)
{
	static void (*real)(uint16_t, void *, int);

	if (!real)
		real = (void (*)(uint16_t, void *, int))lib_sym("btif_dispatch_sm_event");
	if (!real || (void *)real == (void *)btif_dispatch_sm_event)
		return;
	/* audiomgrd closing .a2dp_data fires btif_a2dp_data_cb(UIPC_CLOSE_EVT) -> STOP_STREAM_REQ (26);
	 * ignore it while our direct stereo client owns A2DP so audiomgrd idle cleanup cannot kill music. */
	if (event == 26 && !pcm_internal_sm && pcm_owns_a2dp()) {
		say("a2dp: masked STOP_STREAM_REQ while stereo active");
		return;
	}
	real(event, p_param, param_len);
}

static inline int16_t sat16(int32_t v)
{
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

uint32_t UIPC_Read(uint32_t ch_id, uint16_t *p_msg_evt, uint8_t *p_buf, uint32_t len)
{
	static uint32_t (*real)(uint32_t, uint16_t *, uint8_t *, uint32_t);

	if (!real)
		real = (uint32_t (*)(uint32_t, uint16_t *, uint8_t *, uint32_t))lib_sym("UIPC_Read");
	if (!real || (void *)real == (void *)UIPC_Read)
		return 0;

	if (ch_id == 0 /* CH_ID_AV_CTRL */) {
		uint32_t r = real(ch_id, p_msg_evt, p_buf, len);

		if (r == 1 && len == 1 && p_buf) {
			uint8_t cmd = p_buf[0];

			if ((cmd == 3 /* STOP */ || cmd == 4 /* SUSPEND */) && pcm_owns_a2dp()) {
				/* Reply ACK_SUCCESS via CHECK_READY (1) without touching our active stereo stream */
				p_buf[0] = 1;
				say("a2dp: masked audiomgrd ctrl cmd %u while stereo active", cmd);
			} else if (cmd == 2 /* START */ && !pcm_owns_a2dp()) {
				pcm_started_a2dp = 0;
			}
		}
		return r;
	}

	if (ch_id != 1 /* CH_ID_AV_AUDIO */ || !p_buf || len == 0)
		return real(ch_id, p_msg_evt, p_buf, len);

	pthread_mutex_lock(&pcm_mu);
	if (pcm_owns_a2dp_locked()) {
		if (pcm_streaming && pcm_used < len && !pcm_draining && !sco_hold) {
			struct timespec ts;

			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 5000000L;	/* 5 ms max, matching Bluedroid's UIPC read poll timeout */
			if (ts.tv_nsec >= 1000000000L)
				ts.tv_sec++, ts.tv_nsec -= 1000000000L;
			pthread_cond_timedwait(&pcm_data_cv, &pcm_mu, &ts);
		}
		uint32_t out_n = 0;

		if (pcm_used >= len) {
			uint32_t first = PCM_RING_SIZE - pcm_r;

			if (first >= len)
				memcpy(p_buf, pcm_ring + pcm_r, len);
			else {
				memcpy(p_buf, pcm_ring + pcm_r, first);
				memcpy(p_buf + first, pcm_ring, len - first);
			}
			pcm_r = (pcm_r + len) % PCM_RING_SIZE;
			pcm_used -= len;
			out_n = len;
			pthread_cond_signal(&pcm_space_cv);
		} else if (pcm_used > 0 && (pcm_draining || !pcm_streaming)) {
			uint32_t take = pcm_used;
			uint32_t first = PCM_RING_SIZE - pcm_r;

			if (first >= take)
				memcpy(p_buf, pcm_ring + pcm_r, take);
			else {
				memcpy(p_buf, pcm_ring + pcm_r, first);
				memcpy(p_buf + first, pcm_ring, take - first);
			}
			memset(p_buf + take, 0, len - take);
			pcm_r = pcm_w = pcm_used = 0;
			out_n = len;
			pthread_cond_broadcast(&pcm_space_cv);
		} else if (pcm_click_pos < pcm_click_len) {
			memset(p_buf, 0, len);
			out_n = len;
		} else {
			pcm_underruns++;
			pthread_mutex_unlock(&pcm_mu);
			return 0;
		}
		if (pcm_click_pos < pcm_click_len && out_n > 0) {
			uint32_t avail = pcm_click_len - pcm_click_pos;
			uint32_t mix = (avail < out_n ? avail : out_n) & ~1u;
			int16_t *dst = (int16_t *)p_buf;
			const int16_t *src = (const int16_t *)(pcm_click + pcm_click_pos);

			for (uint32_t i = 0; i < mix / 2; i++)
				dst[i] = sat16((int32_t)dst[i] + (int32_t)src[i]);
			pcm_click_pos += mix;
			if (pcm_click_pos >= pcm_click_len) {
				pcm_click_pos = pcm_click_len = 0;
				pthread_cond_broadcast(&pcm_space_cv);
			}
		}
		pcm_bytes_out += out_n;
		pthread_mutex_unlock(&pcm_mu);
		return out_n;
	}
	pthread_mutex_unlock(&pcm_mu);

	/* Fallback path for audiomgrd (TTS, Pink Noise, Tone, stock Kindle UI): audiomgrd sends 48 kHz mono,
	 * Bluedroid expects 48 kHz stereo when stereo_feeding == 1 -> expand L = R = s with odd-byte carry. */
	if (!stereo_feeding)
		return real(ch_id, p_msg_evt, p_buf, len);
	{
		uint8_t tmp[2048];
		uint32_t max_mono = (len & ~3u) / 2;

		if (max_mono == 0)
			return 0;
		if (max_mono > sizeof tmp)
			max_mono = sizeof tmp;
		uint32_t off = 0;

		if (mono_carry_have) {
			tmp[0] = mono_carry;
			off = 1;
			mono_carry_have = 0;
		}
		uint32_t got = max_mono > off ? real(ch_id, p_msg_evt, tmp + off, max_mono - off) : 0;
		uint32_t tot = off + got;

		if (tot & 1u) {
			mono_carry = tmp[tot - 1];
			mono_carry_have = 1;
			tot--;
		}
		int16_t *dst = (int16_t *)p_buf;
		const int16_t *src = (const int16_t *)tmp;
		uint32_t nsamp = tot / 2;

		for (uint32_t i = 0; i < nsamp; i++) {
			int16_t s = src[i];

			dst[2 * i] = s;
			dst[2 * i + 1] = s;
		}
		return nsamp * 4;
	}
}

static int a2dp_ensure_started(void)
{
	static int (*is_conn)(void);
	static int (*is_ready)(void);
	static int (*is_started)(void);
	static void (*clear_rem)(void);

	if (sco_hold)
		return 0;
	if (!is_conn)
		is_conn = (int (*)(void))lib_sym("btif_av_is_connected");
	if (!is_ready)
		is_ready = (int (*)(void))lib_sym("btif_av_stream_ready");
	if (!is_started)
		is_started = (int (*)(void))lib_sym("btif_av_stream_started_ready");
	if (!clear_rem)
		clear_rem = (void (*)(void))lib_sym("btif_av_clear_remote_suspend_flag");
	if (!is_conn || !is_ready || !is_started || !(is_conn() & 0xff))
		return 0;
	if (is_started() & 0xff) {
		if (!aa_running) {
			btif_media_task_start_aa_req();
			say("a2dp: stereo stream started (media alarm)");
		}
		pcm_started_a2dp = 1;
		return 1;
	}
	if (!(is_ready() & 0xff) && clear_rem)
		clear_rem();
	if (!(is_ready() & 0xff))
		return 0;
	pcm_internal_sm = 1;
	btif_dispatch_sm_event(25 /* BTIF_AV_START_STREAM_REQ_EVT */, NULL, 0);
	pcm_internal_sm = 0;
	for (int i = 0; i < 200; i++) {
		if (sco_hold || !(is_conn() & 0xff))
			return 0;
		if (is_started() & 0xff) {
			if (!aa_running)
				btif_media_task_start_aa_req();
			pcm_started_a2dp = 1;
			say("a2dp: stereo stream started (%d ms)", i * 10);
			return 1;
		}
		usleep(10000);
	}
	say("err a2dp: start timed out");
	return 0;
}

static void a2dp_release(void)
{
	static int (*is_started)(void);

	if (!is_started)
		is_started = (int (*)(void))lib_sym("btif_av_stream_started_ready");
	/* Let a brief pause click finish playing (up to 250 ms) before suspending A2DP */
	pthread_mutex_lock(&pcm_mu);
	if (pcm_click_pos < pcm_click_len && aa_running && !sco_hold) {
		struct timespec ts;

		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += 250000000L;
		if (ts.tv_nsec >= 1000000000L)
			ts.tv_sec++, ts.tv_nsec -= 1000000000L;
		while (pcm_click_pos < pcm_click_len && aa_running && !sco_hold)
			if (pthread_cond_timedwait(&pcm_space_cv, &pcm_mu, &ts) == ETIMEDOUT)
				break;
	}
	pcm_streaming = 0;
	pcm_draining = 0;
	pcm_r = pcm_w = pcm_used = 0;
	pcm_click_pos = pcm_click_len = 0;
	pthread_cond_broadcast(&pcm_space_cv);
	pthread_cond_broadcast(&pcm_data_cv);
	pthread_mutex_unlock(&pcm_mu);

	if (pcm_started_a2dp) {
		pcm_started_a2dp = 0;
		if (!sco_hold && is_started && (is_started() & 0xff)) {
			pcm_internal_sm = 1;
			btif_dispatch_sm_event(27 /* BTIF_AV_SUSPEND_STREAM_REQ_EVT */, NULL, 0);
			pcm_internal_sm = 0;
			say("a2dp: stereo stream suspended");
		} else if (aa_running) {
			btif_media_task_stop_aa_req();
			say("a2dp: stereo media alarm stopped");
		}
	}
}

static int read_full(int fd, void *buf, size_t n)
{
	uint8_t *p = buf;
	size_t got = 0;

	while (got < n) {
		ssize_t r = read(fd, p + got, n - got);

		if (r == 0)
			return -1;
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		got += (size_t)r;
	}
	return 0;
}

static int pcm_push(const uint8_t *data, uint32_t n)
{
	uint32_t off = 0;
	int stall_ms = 0;

	while (off < n) {
		pthread_mutex_lock(&pcm_mu);
		uint32_t space = PCM_RING_SIZE - pcm_used;

		if (space > 0) {
			uint32_t take = n - off;

			if (take > space)
				take = space;
			uint32_t first = PCM_RING_SIZE - pcm_w;

			if (first >= take)
				memcpy(pcm_ring + pcm_w, data + off, take);
			else {
				memcpy(pcm_ring + pcm_w, data + off, first);
				memcpy(pcm_ring, data + off + first, take - first);
			}
			pcm_w = (pcm_w + take) % PCM_RING_SIZE;
			pcm_used += take;
			pthread_cond_signal(&pcm_data_cv);
			pthread_mutex_unlock(&pcm_mu);
			off += take;
			if (!aa_running)
				a2dp_ensure_started();
			stall_ms = 0;
			continue;
		}
		pthread_mutex_unlock(&pcm_mu);

		if (!aa_running && !a2dp_ensure_started()) {
			usleep(20000);
			stall_ms += 20;
			if (stall_ms >= 300)
				return 0;	/* headset absent or in call: drop slice instead of deadlocking client */
			continue;
		}
		stall_ms = 0;
		pthread_mutex_lock(&pcm_mu);
		if (pcm_used >= PCM_RING_SIZE) {
			struct timespec ts;

			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 50000000L;
			if (ts.tv_nsec >= 1000000000L)
				ts.tv_sec++, ts.tv_nsec -= 1000000000L;
			pthread_cond_timedwait(&pcm_space_cv, &pcm_mu, &ts);
			if (pcm_used >= PCM_RING_SIZE && (!aa_running || sco_hold)) {
				pthread_mutex_unlock(&pcm_mu);
				return 0;
			}
		}
		pthread_mutex_unlock(&pcm_mu);
	}
	return 0;
}

static void *pcm_server(void *unused)
{
	int cli = -1;
	int idle_ticks = 0;

	(void)unused;
	for (;;) {
		struct pollfd pf[2];
		int nfds = 1, tmo = -1;

		pf[0].fd = pcm_srv_fd;
		pf[0].events = POLLIN;
		pf[0].revents = 0;
		if (cli >= 0) {
			pf[1].fd = cli;
			pf[1].events = POLLIN;
			pf[1].revents = 0;
			nfds = 2;
		}
		if (pcm_started_a2dp && !pcm_streaming)
			tmo = 50;	/* release A2DP shortly after a standalone click ends */
		int pr = poll(pf, (nfds_t)nfds, tmo);

		if (pr < 0) {
			if (errno == EINTR)
				continue;
			usleep(50000);
			continue;
		}
		if (pr == 0) {
			if (pcm_started_a2dp && !pcm_streaming && !pcm_owns_a2dp()) {
				if (++idle_ticks >= 3) {	/* ~150 ms after click finished */
					idle_ticks = 0;
					a2dp_release();
				}
			} else
				idle_ticks = 0;
			continue;
		}
		idle_ticks = 0;
		if (pf[0].revents & POLLIN) {
			int nfd = accept(pcm_srv_fd, NULL, NULL);

			if (nfd >= 0) {
				int rcv = 16384;

				fcntl(nfd, F_SETFD, FD_CLOEXEC);
				setsockopt(nfd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof rcv);
				if (cli >= 0) {
					close(cli);
					a2dp_release();
				}
				cli = nfd;
				say("a2dp: stereo client connected");
			}
		}
		if (nfds == 2 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			pcm_hdr_t h;

			if (read_full(cli, &h, sizeof h) < 0) {
				close(cli);
				cli = -1;
				a2dp_release();
				say("a2dp: stereo client disconnected (bytes=%llu underruns=%lu)",
				    (unsigned long long)pcm_bytes_out, pcm_underruns);
				continue;
			}
			if (h.cmd == PCM_CMD_PCM) {
				if (h.len > 1048576u || (h.len & 3u)) {
					close(cli);
					cli = -1;
					a2dp_release();
					say("err a2dp: bad pcm packet len %u", h.len);
					continue;
				}
				pthread_mutex_lock(&pcm_mu);
				pcm_streaming = 1;
				pcm_draining = 0;
				pthread_mutex_unlock(&pcm_mu);
				uint32_t rem = h.len;
				uint8_t tmp[7680];
				int ok = 1;

				while (rem > 0) {
					uint32_t chunk = rem > sizeof tmp ? (uint32_t)sizeof tmp : rem;

					if (read_full(cli, tmp, chunk) < 0) {
						ok = 0;
						break;
					}
					pcm_push(tmp, chunk);
					rem -= chunk;
				}
				if (!ok) {
					close(cli);
					cli = -1;
					a2dp_release();
					say("a2dp: stereo client disconnected mid-packet");
				}
			} else if (h.cmd == PCM_CMD_FLUSH) {
				pthread_mutex_lock(&pcm_mu);
				pcm_r = pcm_w = pcm_used = 0;
				pcm_draining = 0;
				pthread_cond_broadcast(&pcm_space_cv);
				pthread_mutex_unlock(&pcm_mu);
			} else if (h.cmd == PCM_CMD_PAUSE) {
				a2dp_release();
			} else if (h.cmd == PCM_CMD_DRAIN) {
				pthread_mutex_lock(&pcm_mu);
				pcm_draining = 1;
				pthread_cond_broadcast(&pcm_data_cv);
				struct timespec ts;

				clock_gettime(CLOCK_REALTIME, &ts);
				ts.tv_sec += 1;
				ts.tv_nsec += 500000000L;
				if (ts.tv_nsec >= 1000000000L)
					ts.tv_sec++, ts.tv_nsec -= 1000000000L;
				while (pcm_used > 0 && aa_running && !sco_hold)
					if (pthread_cond_timedwait(&pcm_space_cv, &pcm_mu, &ts) == ETIMEDOUT)
						break;
				pcm_draining = 0;
				pthread_mutex_unlock(&pcm_mu);
				uint8_t ack = 0;

				if (write(cli, &ack, 1) < 0) {
					close(cli);
					cli = -1;
					a2dp_release();
				}
			} else if (h.cmd == PCM_CMD_CLICK) {
				if (h.len > PCM_CLICK_MAX || (h.len & 3u)) {
					uint8_t trash[512];
					uint32_t rem = h.len;
					int ok = 1;

					while (rem > 0) {
						uint32_t c = rem > sizeof trash ? (uint32_t)sizeof trash : rem;

						if (read_full(cli, trash, c) < 0) {
							ok = 0;
							break;
						}
						rem -= c;
					}
					if (!ok) {
						close(cli);
						cli = -1;
						a2dp_release();
					}
					continue;
				}
				static uint8_t cbuf[PCM_CLICK_MAX];

				if (read_full(cli, cbuf, h.len) < 0) {
					close(cli);
					cli = -1;
					a2dp_release();
					continue;
				}
				pthread_mutex_lock(&pcm_mu);
				memcpy(pcm_click, cbuf, h.len);
				pcm_click_pos = 0;
				pcm_click_len = h.len;
				pthread_cond_broadcast(&pcm_data_cv);
				pthread_mutex_unlock(&pcm_mu);
				if (!aa_running)
					a2dp_ensure_started();
			} else {
				close(cli);
				cli = -1;
				a2dp_release();
				say("err a2dp: unknown pcm cmd %u", h.cmd);
			}
		}
	}
	return NULL;
}

/* ---- the stack's own thread, a sleeping link, who leads it -------------------------------------------------------
 * BTM's calls belong to the stack's one thread (BTU); ours are the FIFO's reader and the callbacks' thread. Bluedroid
 * has the door: bta_dmexecutecallback(fn, arg) runs fn there.
 * A SLEEPING LINK: 7 s after its last traffic the link sniffs (heard every 0.5 s). Bluedroid wakes it before SCO by
 * itself (BTM_CreateSco), but only after our codec exchange had crossed it asleep: two waits in a row. btu_wake asks
 * for the same thing first, so they run together; what it asks for is what the opening would have asked 0.5 s later.
 * WHO LEADS: `role ADDR [master|slave]`, the lab's. It isn't why a call's audio opens 1.16 s late on a connection the
 * headset made (docs/review-2026-12-03-mic-start-latency.md: the controller sits on Setup Synchronous Connection that
 * long on every link it was paged on, whoever leads it then, and 6 ms on one it paged itself). */
typedef struct { bdaddr_t a; int want; } RoleJob;
static void btu_role(void *p)
{
	static uint8_t (*get)(const uint8_t *, uint8_t *);
	static uint8_t (*sw)(const uint8_t *, uint8_t, void *);
	RoleJob *j = p;
	uint8_t role = 0xff, r;

	if (!get)
		get = (uint8_t (*)(const uint8_t *, uint8_t *))lib_sym("BTM_GetRole");
	if (!sw)
		sw = (uint8_t (*)(const uint8_t *, uint8_t, void *))lib_sym("BTM_SwitchRole");
	r = get ? get(j->a.a, &role) : 0xff;
	if (r)
		say("role ? %s (%d)", fmt_addr(&j->a), r);
	else if (j->want < 0 || j->want == role || !sw)
		say("role %d %s", role, fmt_addr(&j->a));
	else	/* (1: started, the answer comes to the stack) */
		say("role %d %s: %d asked: %d", role, fmt_addr(&j->a), j->want, sw(j->a.a, (uint8_t)j->want, NULL));
	free(j);
}
static void btu_wake(void *p)
{
	static uint8_t (*set)(uint8_t, const uint8_t *, void *);
	struct { uint16_t max, min, attempt, timeout; uint8_t mode; } md = {0, 0, 0, 0, 0 /* BTM_PM_MD_ACTIVE */};
	RoleJob *j = p;

	if (!set)
		set = (uint8_t (*)(uint8_t, const uint8_t *, void *))lib_sym("BTM_SetPowerMode");
	if (set)	/* (0x80: BTM_PM_SET_ONLY_ID, as BTM_CreateSco's own) */
		set(0x80, j->a.a, &md);
	free(j);
}
static void on_btu(void (*fn)(void *), const bdaddr_t *a, int want)
{
	static void (*exec)(void (*)(void *), void *);
	RoleJob *j;

	if (!exec)
		exec = (void (*)(void (*)(void *), void *))lib_sym("bta_dmexecutecallback");
	if (!exec || !(j = malloc(sizeof *j)))
		return;
	j->a = *a, j->want = want;
	exec(fn, j);
}
/* ---- whose link: the headset's (it called the Kindle) or the Kindle's -------------------------------------------
 * Said in the log, with how long each opening of the call audio took (on_audio): the two go together. Once a headset
 * has called the Kindle (switched on, it comes by itself: ACL handle 0x32), the controller sits 1.16 s on every Setup
 * Synchronous Connection, and goes on doing so on links the Kindle then makes itself to that headset (handle 0x32
 * again): ending the link and calling back was tried (docs/proposal-headset-start.md task 2, 2026-12-03: seven call
 * backs, 1.18–1.20 s after each) and is not done. Only a start of the stack (the controller reset) brings back the
 * 50 ms (handle 0x33), until the headset next calls. `drop` is what is left of that, for the lab.
 * The stack's own Accept Connection Request and Create Connection, both sent through the PLT, are seen here. */
static bdaddr_t in_addr;		/* the last device whose call the stack accepted */
static volatile int in_have;		/* … and no Create Connection to it since */
unsigned char btsnd_hcic_accept_conn(uint8_t *bda, uint8_t role)
{
	static unsigned char (*real)(uint8_t *, uint8_t);

	if (!real)
		real = (unsigned char (*)(uint8_t *, uint8_t))lib_sym("btsnd_hcic_accept_conn");
	if (!real || (void *)real == (void *)btsnd_hcic_accept_conn) {
		say("err accept: libbluetooth's btsnd_hcic_accept_conn not found");
		return 0;
	}
	memcpy(in_addr.a, bda, 6), in_have = 1;
	say("link %s: it called the Kindle", fmt_addr(&in_addr));
	return real(bda, role);
}
unsigned char btsnd_hcic_create_conn(uint8_t *bda, uint16_t packet_types, uint8_t rep_mode, uint8_t scan_mode, uint16_t clock_offset,
				     uint8_t allow_switch)
{
	static unsigned char (*real)(uint8_t *, uint16_t, uint8_t, uint8_t, uint16_t, uint8_t);
	bdaddr_t a;

	if (!real)
		real = (unsigned char (*)(uint8_t *, uint16_t, uint8_t, uint8_t, uint16_t, uint8_t))lib_sym("btsnd_hcic_create_conn");
	if (!real || (void *)real == (void *)btsnd_hcic_create_conn) {
		say("err create: libbluetooth's btsnd_hcic_create_conn not found");
		return 0;
	}
	memcpy(a.a, bda, 6);
	if (in_have && !memcmp(&a, &in_addr, sizeof a))
		in_have = 0;
	say("link %s: the Kindle calls it", fmt_addr(&a));
	return real(bda, packet_types, rep_mode, scan_mode, clock_offset, allow_switch);
}
static int link_is_theirs(const bdaddr_t *a) { return in_have && !memcmp(a, &in_addr, sizeof *a); }
/* the link ended from here (on the stack's thread): HCI Disconnect, "the user ended it" */
static void btu_drop(void *p)
{
	static uint16_t (*handle)(const uint8_t *, uint8_t);
	static unsigned char (*disc)(uint16_t, uint8_t);
	RoleJob *j = p;
	uint16_t h;

	if (!handle)
		handle = (uint16_t (*)(const uint8_t *, uint8_t))lib_sym("BTM_GetHCIConnHandle");
	if (!disc)
		disc = (unsigned char (*)(uint16_t, uint8_t))lib_sym("btsnd_hcic_disconnect");
	h = handle ? handle(j->a.a, 1 /* BR/EDR */) : 0xffff;
	if (h == 0xffff || !disc)
		say("drop %s: no link", fmt_addr(&j->a));
	else
		say("drop %s: handle 0x%x, %s: %d", fmt_addr(&j->a), h, link_is_theirs(&j->a) ? "its own call" : "the Kindle's call", disc(h, 0x13));
	free(j);
}

/* the headset last connected for calls, and whether one is now */
static bdaddr_t last_hf;
static int have_last_hf, hf_up;
static volatile int hf_state;	/* the last connection state: 0 none, 1 connecting, 2 connected, 3 ready for calls */
static void on_conn(int state, bdaddr_t *a)
{
	say("conn %d %s", state, fmt_addr(a));
	if (state == 3 && a)
		say("link %s: %s", fmt_addr(a), link_is_theirs(a) ? "the headset's own call" : "the Kindle's call");
	hf_state = state;
	if (state == 3 && a)
		last_hf = *a, have_last_hf = 1, hf_up = 1;
	else if (state == 0)
		hf_up = 0, peer_msbc = 0, msbc_failed = 0, codec_agreed = 0, st_hf_battery = -1, st_vgs = -1, sco_hold = 0, sco_state = 0;
	st_calls = state == 3;
	if (a && state)
		snprintf(st_addr, sizeof st_addr, "%s", fmt_addr(a));
	state_write();
}

/* ---- wideband: the codec exchange Bluedroid lacks -------------------------------------------------------------- */

/* ---- the headset's own volume for music: AVRCP's absolute volume -------------------------------------------------
 * Bluedroid can send it (its remote-control interface has set_volume) and Amazon's side never does. Here: the command
 * built and sent with the stack's own AVRC_BldCommand and BTA_AvMetaCmd (PDU 0x50, the volume 0–127), a registration
 * for the headset's "my volume changed" (PDU 0x31, event 0x0d), and btif_rc_handler wrapped (it is called through the
 * PLT) to read the answers: the volume the headset says it has now, when we set it and when its own buttons do. */
typedef struct { uint16_t event, len, offset, layer_specific; } bt_hdr_t;
static int rc_send(int pdu, int arg, int cmd_code, int label)
{
	static uint8_t (*bld)(void *, bt_hdr_t **);
	static void (*meta)(uint8_t, uint8_t, uint8_t, bt_hdr_t *);
	static uint8_t (*handle)(void);
	struct { uint8_t pdu, status, opcode, arg; uint32_t param; uint8_t rest[56]; } cmd;
	bt_hdr_t *pkt = NULL;
	int st;

	if (!bld)
		bld = (uint8_t (*)(void *, bt_hdr_t **))lib_sym("AVRC_BldCommand");
	if (!meta)
		meta = (void (*)(uint8_t, uint8_t, uint8_t, bt_hdr_t *))lib_sym("BTA_AvMetaCmd");
	if (!handle)
		handle = (uint8_t (*)(void))lib_sym("btif_rc_get_connected_peer_handle");
	if (!bld || !meta || !handle)
		return -1;
	memset(&cmd, 0, sizeof cmd);
	cmd.pdu = (uint8_t)pdu, cmd.status = 4 /* AVRC_STS_NO_ERROR */, cmd.opcode = 0 /* AVRC_OP_VENDOR */, cmd.arg = (uint8_t)arg;
	st = bld(&cmd, &pkt);
	if (st != 4 || !pkt)
		return -2 - st;
	{	/* this build's AVRC_BldCommand writes only the head (PDU, 0, a length of 0: seen on the air, 2026-11-30); the
		 * parameters are put after it here: the volume, or the event and its 4-byte interval */
		uint8_t *d = (uint8_t *)(pkt + 1) + pkt->offset;
		int n = pkt->len, plen = pdu == 0x50 ? 1 : 5;

		if (n < 4 || d[n - 4] != pdu || d[n - 2] || d[n - 1]) {
			say("err rc: a packet not as expected (len %d)", n);
			plen = 0;
		} else {
			d[n - 1] = (uint8_t)plen;
			memset(d + n, 0, (size_t)plen);
			d[n] = (uint8_t)arg;
			pkt->len = (uint16_t)(n + plen);
		}
	}
	meta(handle(), (uint8_t)label, (uint8_t)cmd_code, pkt);
	return handle();
}
/* Amazon's A2DP source is enabled with features 0x8049: remote-control target only. A command to the headset (the
 * volume) is dropped inside BTA without the controller role, so that and "absolute volume" are added, which makes it
 * the set Bluedroid's own sink side and every Android phone use (0x824b). btif_av calls BTA_AvEnable through the PLT. */
void BTA_AvEnable(unsigned sec, unsigned features, void *cback)
{
	static void (*real)(unsigned, unsigned, void *);
	unsigned f = features;

	if (!real)
		real = (void (*)(unsigned, unsigned, void *))lib_sym("BTA_AvEnable");
	if (!real || (void *)real == (void *)BTA_AvEnable) {
		say("err av enable: libbluetooth's BTA_AvEnable not found");
		return;
	}
	if ((f & 0xffff) == 0x8049)
		f |= 0x0002 | 0x0200;	/* BTA_AV_FEAT_RCCT, BTA_AV_FEAT_ADV_CTRL */
	say("av enable features 0x%x -> 0x%x", features, f);
	real(sec, f, cback);
}
static int av_addr(bdaddr_t *out);
#define RC_LABEL_VOL 14		/* our transaction labels (0–15; the stack hands its own out from 0) */
#define RC_LABEL_REG 13

void btif_rc_handler(unsigned char event, void *p_data)
{
	static void (*real)(unsigned char, void *);

	if (!real)
		real = (void (*)(unsigned char, void *))lib_sym("btif_rc_handler");
	if (event == 17 /* BTA_AV_META_MSG_EVT */ && p_data) {
		/* tBTA_AV_META_MSG: rc_handle, len at 2, label at 4, code at 5, company_id at 8, p_data at 12 */
		const uint8_t *m = p_data, *d;
		uint16_t len;

		memcpy(&len, m + 2, 2);
		memcpy(&d, m + 12, sizeof d);
		if (m[5] >= 8 && d && len >= 5) {	/* an answer (not implemented … interim): PDU, packet type, length, … */
			int vol = d[0] == 0x50 ? d[4] : d[0] == 0x31 && len >= 6 && d[4] == 0x0d ? d[5] : -1;

			say("rc answer label %d code %d pdu 0x%02x len %d: %02x %02x", m[4], m[5], d[0], len, d[4], len > 5 ? d[5] : 0);
			if (vol >= 0 && (m[5] == 9 || m[5] == 13 || m[5] == 15)) {	/* accepted, changed, interim */
				st_avvol = vol & 0x7f;
				say("volume %d", st_avvol);
				state_write();
			}
			if (d[0] == 0x31 && m[5] == 13)	/* changed: a registration is used up by its answer */
				rc_send(0x31, 0x0d, 3 /* AVRC_CMD_NOTIF */, RC_LABEL_REG);
			if (m[4] == RC_LABEL_VOL || m[4] == RC_LABEL_REG)
				return;	/* ours: the stack never asked */
		}
	} else if (event == 9 /* BTA_AV_RC_CLOSE_EVT */)
		st_avvol = -1, state_write();
	if (getenv("ROSSINI_HFP_DEBUG") && p_data) {
		const uint8_t *m = p_data;
		say("rc event %d: %02x %02x %02x %02x %02x %02x %02x %02x  %02x %02x %02x %02x", event, m[0], m[1], m[2], m[3], m[4], m[5],
		    m[6], m[7], m[8], m[9], m[10], m[11]);
	}
	if (real && (void *)real != (void *)btif_rc_handler)
		real(event, p_data);
	if (event == 19 /* BTA_AV_RC_FEAT_EVT: the remote control is up and what the headset offers is known */) {
		bdaddr_t a;

		if (!st_calls && !av_addr(&a))	/* (a device with no Hands-Free, a speaker: its address from the music's side) */
			snprintf(st_addr, sizeof st_addr, "%s", fmt_addr(&a)), state_write();
		rc_send(0x31, 0x0d, 3 /* AVRC_CMD_NOTIF */, RC_LABEL_REG);	/* its volume now, and when its buttons change it */
	}
}

/* the codec agreed with the headset, then SCO. +BCS: N goes out as an unsolicited result; the headset's AT+BCS=N
 * comes back through on_unknown */
static int ask_codec(bdaddr_t *a, int codec)
{
	char rsp[16];

	bcs_answer = 0;
	snprintf(rsp, sizeof rsp, "+BCS: %d", codec);
	hf->formatted_at_response(rsp, a);
	for (int i = 0; i < 200 && !bcs_answer; i++)
		usleep(10000);
	return bcs_answer == codec;
}

/* The codec is agreed once a connection, at its first opening (HFP 1.6, 4.11.3: the choice stands for the service
 * level connection; a headset that sends its list again, AT+BAC, is asked again): until 2026-12-03 at every opening,
 * 0.05 s on a link that is awake and 0.35–1.1 s on one that sleeps */
static void agree_codec(bdaddr_t *a)
{
	want_msbc = 0;
	if (!wbs_on || !peer_msbc)
		return;
	if (codec_agreed && !(codec_agreed == 2 && msbc_failed)) {
		want_msbc = codec_agreed == 2;
		return;
	}
	on_btu(btu_wake, a, 0);
	if (!msbc_failed && ask_codec(a, 2))
		want_msbc = 1, codec_agreed = 2;
	else if (ask_codec(a, 1))
		codec_agreed = 1;
	else
		say("codec: the headset didn't confirm CVSD (%d)", bcs_answer);
}

static int open_audio(bdaddr_t *a)
{
	agree_codec(a);
	say("codec %d %s", want_msbc ? 2 : 1, fmt_addr(a));
	opening = 1;
	return hf->connect_audio(a);
}

static void *open_audio_thread(void *arg)
{
	bdaddr_t a = last_hf;

	(void)arg;
	say("audio %s %d", fmt_addr(&a), open_audio(&a));
	return NULL;
}

static void detached(void *(*fn)(void *))
{
	pthread_t t;
	pthread_attr_t at;

	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_create(&t, &at, fn, NULL);
}

static struct timespec esco_at;	/* the last Setup Synchronous Connection went to the controller */
static void on_audio(int state, bdaddr_t *a)
{
	say("audio %d %s", state, fmt_addr(a));
	if (state == 2 && esco_at.tv_sec) {	/* (which kind of link it is, without a capture: ~50 ms on one the Kindle made, 1.2 s on the headset's) */
		struct timespec t;

		clock_gettime(CLOCK_MONOTONIC, &t);
		say("audio up in %ld ms", (long)((t.tv_sec - esco_at.tv_sec) * 1000 + (t.tv_nsec - esco_at.tv_nsec) / 1000000));
		esco_at.tv_sec = 0;
	}
	sco_state = state;
	if (a)
		sco_addr = *a;
	if (state == 2)
		opening = 0;
	else if (state == 0 && opening) {
		opening = 0;
		if (want_msbc) {	/* the transparent link was refused: once more as CVSD */
			msbc_failed = 1;
			say("codec: mSBC didn't open; CVSD");
			detached(open_audio_thread);
		}
	}
}

void bta_ag_at_parse(void *cb, char *buf, unsigned short len)
{
	static void (*real)(void *, char *, unsigned short);

	if (!real)
		real = (void (*)(void *, char *, unsigned short))lib_sym("bta_ag_at_parse");
	if (!real || (void *)real == (void *)bta_ag_at_parse) {
		say("err at parse: libbluetooth's bta_ag_at_parse not found");
		return;
	}
	if (wbs_on)
		for (int i = 2; i + 4 <= len; i++)
			if (buf[i] == '+' && (buf[i + 1] | 0x20) == 'b' && (buf[i - 2] | 0x20) == 'a' && (buf[i - 1] | 0x20) == 't') {
				int c2 = buf[i + 2] | 0x20, c3 = buf[i + 3] | 0x20;

				if ((c2 == 'a' && c3 == 'c') || (c2 == 'c' && (c3 == 's' || c3 == 'c')))
					buf[i + 1] = 'Z';
			}
	real(cb, buf, len);
}

unsigned char btsnd_hcic_setup_esco_conn(uint16_t handle, uint32_t tx_bw, uint32_t rx_bw, uint16_t max_latency,
					 uint16_t voice, uint8_t retrans, uint16_t packet_types)
{
	static unsigned char (*real)(uint16_t, uint32_t, uint32_t, uint16_t, uint16_t, uint8_t, uint16_t);

	if (!real)
		real = (unsigned char (*)(uint16_t, uint32_t, uint32_t, uint16_t, uint16_t, uint8_t, uint16_t))
			lib_sym("btsnd_hcic_setup_esco_conn");
	if (!real || (void *)real == (void *)btsnd_hcic_setup_esco_conn) {
		say("err esco: libbluetooth's btsnd_hcic_setup_esco_conn not found");
		return 0;
	}
	clock_gettime(CLOCK_MONOTONIC, &esco_at);
	if (want_msbc) {
		/* HFP 1.6's T2 for mSBC: transparent air data, 13 ms, retransmit for quality, EV3 or 2-EV3 */
		say("esco: transparent for mSBC (the stack asked voice 0x%04x latency %u retrans %u types 0x%04x)", voice,
		    max_latency, retrans, packet_types);
		tx_bw = rx_bw = 8000;
		voice = 0x0063;
		max_latency = 13;
		retrans = 2;
		packet_types = 0x0388;
	}
	return real(handle, tx_bw, rx_bw, max_latency, voice, retrans, packet_types);
}
static void on_wbs(int wbs, bdaddr_t *a) { say("wbs %d %s", wbs, fmt_addr(a)); }
static void on_nrec(int nrec, bdaddr_t *a) { say("nrec %d %s", nrec, fmt_addr(a)); }

static void on_vr(int state, bdaddr_t *a)
{
	/* the headset's voice-assistant press (AT+BVRA=1/0): yes, and our side opens the audio */
	say("button voice %d %s", state, fmt_addr(a));
	hf->at_response(AT_OK, 0, a);
}

static void on_answer(bdaddr_t *a) { say("button answer %s", fmt_addr(a)); hf->at_response(AT_OK, 0, a); }
static void on_hangup(bdaddr_t *a) { say("button hangup %s", fmt_addr(a)); hf->at_response(AT_OK, 0, a); }
static void on_key(bdaddr_t *a) { say("button key %s", fmt_addr(a)); }

static void on_dial(char *number, bdaddr_t *a)
{
	/* no number: AT+BLDN, "call the last number again", what a double press sends on many headsets */
	say("button %s %s", number && *number ? "dial" : "redial", fmt_addr(a));
	hf->at_response(AT_ERROR, 0, a);
}

static void on_volume(int type, int volume, bdaddr_t *a)
{
	say("vol %s %d %s", type ? "mic" : "speaker", volume, fmt_addr(a));
	if (!type)
		st_vgs = volume, state_write();
}

static void on_dtmf(char tone, bdaddr_t *a) { say("at dtmf %c", tone); hf->at_response(AT_OK, 0, a); }
static void on_chld(int chld, bdaddr_t *a) { say("at chld %d", chld); hf->at_response(AT_OK, 0, a); }
static void on_cnum(bdaddr_t *a) { say("at cnum"); hf->at_response(AT_OK, 0, a); }

static void on_cind(bdaddr_t *a)
{
	/* service on, no calls, signal 5, not roaming, battery 5 */
	say("at cind");
	hf->cind_response(1, 0, 0, CALL_IDLE, 5, 0, 5, a);
}

static void on_cops(bdaddr_t *a) { say("at cops"); hf->cops_response("CyberSlate", a); }

static void on_clcc(bdaddr_t *a)
{
	/* index 0: the end of an empty list (Bluedroid sends OK) */
	say("at clcc");
	hf->clcc_response(0, 0, 0, 0, 0, "", 0, a);
}

static void on_unknown(char *at, bdaddr_t *a)
{
	if (wbs_on && at && !strncasecmp(at, "+ZAC=", 5)) {		/* AT+BAC=1,2: the codecs the headset has */
		int m = 0;

		for (const char *p = at + 5; *p; p++)
			if (*p == '2' && (p == at + 5 || p[-1] == ',') && (p[1] == ',' || !p[1] || p[1] == '\r'))
				m = 1;
		peer_msbc = m, codec_agreed = 0;
		say("codecs %s %s", at + 5, fmt_addr(a));
		hf->at_response(AT_OK, 0, a);
		return;
	}
	if (wbs_on && at && !strncasecmp(at, "+ZCS=", 5)) {		/* AT+BCS=N: yes to the codec we named */
		hf->at_response(AT_OK, 0, a);
		bcs_answer = atoi(at + 5);
		return;
	}
	if (wbs_on && at && !strncasecmp(at, "+ZCC", 4)) {		/* AT+BCC: the headset wants the audio opened */
		say("button audio %s", fmt_addr(a));
		hf->at_response(AT_OK, 0, a);
		detached(open_audio_thread);
		return;
	}
	/* Apple's accessory commands, which every headset made for phones sends: AT+XAPL=vendor-product-version,features
	 * is answered as an iPhone answers (2: "tell me your battery"), and AT+IPHONEACCEV=count,key,value,… then brings
	 * the battery (key 1: 0–9, tenths) at the connect and as it changes. Android's Bluetooth does the same */
	if (at && !strncasecmp(at, "+XAPL=", 6)) {
		hf->formatted_at_response("+XAPL=iPhone,2", a);
		hf->at_response(AT_OK, 0, a);
		return;
	}
	if (at && !strncasecmp(at, "+IPHONEACCEV=", 13)) {
		int n = atoi(at + 13);
		const char *p = strchr(at + 13, ',');

		for (int i = 0; i < n && p; i++) {
			int key = atoi(p + 1), val;

			p = strchr(p + 1, ',');
			if (!p)
				break;
			val = atoi(p + 1);
			p = strchr(p + 1, ',');
			if (key == 1) {
				st_hf_battery = (val < 0 ? 0 : val > 9 ? 9 : val) * 10 + 10;
				if (st_aap_battery < 0)
					say("battery %d %s", st_hf_battery, fmt_addr(a));
				state_write();
			}
		}
		hf->at_response(AT_OK, 0, a);
		return;
	}
	say("at unknown %s", at ? at : "");
	hf->at_response(AT_ERROR, 0, a);
}

static void on_bind(char *at, bdaddr_t *a) { say("at bind %s %s", at ? at : "", fmt_addr(a)); }
static void on_biev(int ind, int value, bdaddr_t *a)
{
	say("at biev %d %d %s", ind, value, fmt_addr(a));
	if (ind == 2 && value >= 0 && value <= 100) {	/* HFP 1.7 HF Indicator 2: Battery Level (0–100%) */
		st_hf_battery = value;
		if (st_aap_battery < 0)
			say("battery %d %s (biev)", st_hf_battery, fmt_addr(a));
		state_write();
	}
}

static hf_callbacks_t cbs = {
	.size = sizeof(hf_callbacks_t),
	.connection_state_cb = on_conn,
	.audio_state_cb = on_audio,
	.vr_cmd_cb = on_vr,
	.answer_call_cmd_cb = on_answer,
	.hangup_call_cmd_cb = on_hangup,
	.volume_cmd_cb = on_volume,
	.dial_call_cmd_cb = on_dial,
	.dtmf_cmd_cb = on_dtmf,
	.nrec_cmd_cb = on_nrec,
	.wbs_cb = on_wbs,
	.chld_cmd_cb = on_chld,
	.cnum_cmd_cb = on_cnum,
	.cind_cmd_cb = on_cind,
	.cops_cmd_cb = on_cops,
	.clcc_cmd_cb = on_clcc,
	.unknown_at_cmd_cb = on_unknown,
	.bind_cb = on_bind,
	.biev_cb = on_biev,
	.key_pressed_cmd_cb = on_key,
};

/* Bluedroid registers the AG without codec negotiation: its +BRSF is 3431 (0xd67), bit 9 (BTA_AG_FEAT_CODEC) clear,
 * so a headset that could do mSBC (the OpenMove's AT+BRSF=959 has bit 7) never sends AT+BAC and SCO stays CVSD
 * (btsnoop, 2026-11-28). btif_hf_execute_service calls BTA_AgRegister through the PLT, so ours comes first: it adds
 * the bit when /var/tmp/rossini-hfp.wbs exists, and logs what was asked either way. */
#define AG_FEAT_CODEC 0x200
/* Hands-Free follows the music. Amazon's connection manager brings a headset in for A2DP only ("HFP Not Supported in
 * auto-connect"), and a headset the Kindle called doesn't ask for Hands-Free itself: after Bluetooth went off and on
 * (2026-11-28 20:11, Butler found none), and with any headset other than the last one (2026-11-30: the user put the
 * OpenRun on instead of the OpenMove, and Voice Memo said "No headset connected for calls" while it played music).
 * So: every 5 s, when a headset is connected for music and none for calls, that one is asked. Four tries 15 s apart
 * for one headset, then it is left alone until the music's headset changes or goes (a speaker has no Hands-Free). */
static void *sco_watch(void *unused)
{
	int nobody = 0, stale = 0;

	(void)unused;
	for (;;) {
		sleep(2);
		if (sco_state == 2) {
			char b[32] = "";
			int fd = open("/proc/rossini_sco", O_RDONLY | O_CLOEXEC);

			if (fd >= 0) {
				if (read(fd, b, sizeof b - 1) < 0)
					b[0] = 0;
				close(fd);
			}
			nobody = strncmp(b, "open 1", 6) ? nobody + 1 : 0;
			if (nobody >= 3) {
				bdaddr_t a = sco_addr;

				nobody = 0, opening = 0, sco_hold = 0;
				say("audio: nobody has the call audio open: closed %s %d", fmt_addr(&a), hf ? hf->disconnect_audio(&a) : -1);
			}
		} else
			nobody = 0;
		stale = sco_hold && sco_state == 0 && !opening ? stale + 1 : 0;
		if (stale >= 5) {	/* (10 s: the codec exchange before an open can take 4) */
			stale = 0, sco_hold = 0;
			say("audio: no call audio came: the music may start again");
		}
	}
	return NULL;
}

static int av_addr(bdaddr_t *out)
{
	static int (*connected)(void);
	static bdaddr_t (*addr)(void);

	if (!connected)
		connected = (int (*)(void))lib_sym("btif_av_is_connected");
	if (!addr)
		addr = (bdaddr_t (*)(void))lib_sym("btif_av_get_addr");
	if (!connected || !addr || !(connected() & 0xff))
		return -1;
	*out = addr();
	return 0;
}

static void *follow_music(void *unused)
{
	bdaddr_t tried = {{0}}, a;
	int tries = 0, wait = 0;

	(void)unused;
	for (;;) {
		sleep(5);
		if (!hf || av_addr(&a)) {
			tries = 0;
			memset(&tried, 0, sizeof tried);
			continue;
		}
		if (memcmp(&a, &tried, sizeof a))
			tried = a, tries = 0, wait = 1;   /* (a new one: A2DP's own setup first, then at the next look) */
		else if (wait > 0)
			wait--;
		else if (hf_state == 0 && tries < 4) {
			tries++, wait = 2;
			say("connect %s for calls (it is here for music): %d", fmt_addr(&a), hf->connect(&a));
		} else if (hf_state == 3)
			tries = 0;
	}
	return NULL;
}

/* ---- Apple Accessory Protocol (AAP / AACP) over Classic L2CAP PSM 0x1001 (2026-12-10) --------------------------
 * Beats Studio Pro (VID 0x004C, PID 0x2017) and AirPods Pro/Max expose Apple Accessory Protocol (UUID
 * 74ec2172-0bad-4d01-8f77-997b2be0722a; stored byte-reversed in Bluedroid's bt_config.conf as
 * 2a72e02b-7b99-778f-014d-ad0b7221ec74) on Classic L2CAP PSM 0x1001. Connecting via Bluedroid's
 * btsock_l2cap_connect (SOCK_SEQPACKET socketpair) lets us read and toggle Listening Mode (Off=1, ANC=2,
 * Transparency=3) in sync with the headset's physical earcup button. */
#define AAP_PSM 0x1001
static pthread_mutex_t aap_mu = PTHREAD_MUTEX_INITIALIZER;
static int aap_fd = -1;
static volatile int aap_reprobe;

struct __attribute__((packed)) l2cap_conn_sig {
	int16_t size;
	uint8_t bd_addr[6];
	int32_t channel;
	int32_t status;
	uint16_t max_tx;
	uint16_t max_rx;
};

static int dev_has_aap(const char *addr)
{
	FILE *f = fopen("/var/local/zbluetooth/bt_config.conf", "r");
	char l[1024], want[24];
	int in = 0, found = 0;

	if (!f || !addr[0]) {
		if (f)
			fclose(f);
		return 0;
	}
	snprintf(want, sizeof want, "[%s]", addr);
	while (fgets(l, sizeof l, f)) {
		if (l[0] == '[')
			in = !strncasecmp(l, want, strlen(want));
		else if (in && !strncmp(l, "Service", 7)) {
			if (strcasestr(l, "2a72e02b-7b99-778f-014d-ad0b7221ec74") ||
			    strcasestr(l, "74ec2172-0bad-4d01-8f77-997b2be0722a")) {
				found = 1;
				break;
			}
		}
	}
	fclose(f);
	return found;
}

static int aap_send_raw(const uint8_t *pkt, size_t len)
{
	int rc = -1;

	pthread_mutex_lock(&aap_mu);
	if (aap_fd >= 0) {
		ssize_t w = write(aap_fd, pkt, len);

		rc = (w == (ssize_t)len) ? 0 : -1;
	}
	pthread_mutex_unlock(&aap_mu);
	return rc;
}

static int aap_set_anc(int mode)
{
	if (mode < 1 || mode > 4)
		return -1;
	uint8_t pkt[11] = {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x0D, (uint8_t)mode, 0x00, 0x00, 0x00};
	int rc = aap_send_raw(pkt, sizeof pkt);

	if (rc == 0) {
		st_anc = mode;
		say("anc %d (set)", mode);
		state_write();
	} else
		say("err anc %d: aap not connected", mode);
	return rc;
}

int BTA_JvL2capConnect(int conn_type, uint16_t sec_mask, int role, const void *ertm_info,
		       uint16_t remote_psm, uint16_t rx_mtu, void *cfg,
		       const uint8_t *peer_bd_addr, void *p_cback, void *user_data)
{
	static int (*real)(int, uint16_t, int, const void *, uint16_t, uint16_t, void *, const uint8_t *, void *, void *);

	if (!real)
		real = (int (*)(int, uint16_t, int, const void *, uint16_t, uint16_t, void *, const uint8_t *, void *, void *))
			lib_sym("BTA_JvL2capConnect");
	if (!real || (void *)real == (void *)BTA_JvL2capConnect)
		return 1;
	uint8_t basic_ertm[10] = {0, 1, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10};

	if (remote_psm == AAP_PSM) {
		/* Apple AAP on PSM 0x1001 requires L2CAP Basic Mode; Bluedroid's btsock forces ERTM,
		 * and passing ertm_info=NULL skips GAP_ConnOpen's allowed_modes init (leaving it 0). */
		if (ertm_info)
			memcpy(basic_ertm, ertm_info, sizeof basic_ertm);
		basic_ertm[0] = 0;	/* L2CAP_FCR_BASIC_MODE */
		basic_ertm[1] = 1;	/* L2CAP_FCR_CHAN_OPT_BASIC */
		say("aap: forcing L2CAP Basic Mode for psm 0x%x (mtu 672)", remote_psm);
		ertm_info = basic_ertm;
		cfg = NULL;
		rx_mtu = 672;
	}
	return real(conn_type, sec_mask, role, ertm_info, remote_psm, rx_mtu, cfg, peer_bd_addr, p_cback, user_data);
}

static int aap_connect_l2cap(const bdaddr_t *a, int flags)
{
	static int (*l2cap_conn)(const bdaddr_t *, int, int *, int, int);

	if (!l2cap_conn)
		l2cap_conn = (int (*)(const bdaddr_t *, int, int *, int, int))lib_sym("btsock_l2cap_connect");
	if (!l2cap_conn) {
		say("err aap: btsock_l2cap_connect not found");
		return -1;
	}
	int fd = -1;
	int rc = l2cap_conn(a, AAP_PSM, &fd, flags, 0);

	if (rc != 0 || fd < 0) {
		say("aap: l2cap connect %s flags=%d rc=%d", fmt_addr(a), flags, rc);
		if (fd >= 0)
			close(fd);
		return -1;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	/* Bluedroid SOCK_SEQPACKET handshake: 4-byte channel/PSM, then 20-byte sock_connect_signal_t */
	struct pollfd pf = {.fd = fd, .events = POLLIN};
	uint8_t b1[32], b2[32];
	int32_t ch = 0;

	int pr1 = poll(&pf, 1, 5000);
	ssize_t n1 = pr1 > 0 ? read(fd, b1, sizeof b1) : -2;

	if (n1 != 4) {
		say("aap: connect chan read failed (poll=%d n=%zd errno=%d)", pr1, n1, errno);
		close(fd);
		return -1;
	}
	memcpy(&ch, b1, 4);
	if (poll(&pf, 1, 5000) <= 0) {
		say("aap: connect signal timeout (psm 0x%x)", (unsigned)ch);
		close(fd);
		return -1;
	}
	ssize_t n2 = read(fd, b2, sizeof b2);
	struct l2cap_conn_sig sig;

	if (n2 < (ssize_t)sizeof sig) {
		say("aap: connect signal short (%zd)", n2);
		close(fd);
		return -1;
	}
	memcpy(&sig, b2, sizeof sig);
	if (sig.status != 0) {
		say("aap: l2cap failed status=%d (flags=%d)", sig.status, flags);
		close(fd);
		return -1;
	}
	say("aap: connected %s psm=0x%x tx=%u rx=%u (flags=%d)", fmt_addr(a), (unsigned)sig.channel,
	    sig.max_tx, sig.max_rx, flags);
	return fd;
}

static void aap_handle_battery(const uint8_t *buf, ssize_t n)
{
	/* AAP Battery Status (op 0x0004): 04 00 04 00 04 00 <count> [<comp> 01 <pct> <status> <flags>] * count
	 * Components: 0x01 single headset (Beats Studio Pro, AirPods Max), 0x02 right, 0x04 left, 0x08 case.
	 * Status: 0x01 charging, 0x02 discharging, 0x04 disconnected. */
	if (n < 12)
		return;
	int count = buf[6];
	int single_lvl = -1, single_chg = 0;
	int left_lvl = -1, left_chg = 0;
	int right_lvl = -1, right_chg = 0;
	int case_lvl = -1, case_chg = 0;
	int any_lvl = -1, any_chg = 0;

	for (int i = 0; i < count && i < 8; i++) {
		ssize_t off = 7 + (ssize_t)i * 5;

		if (off + 5 > n)
			break;
		uint8_t comp = buf[off];
		uint8_t lvl = buf[off + 2];
		uint8_t st = buf[off + 3];

		if (st == 0x04 || lvl > 100)
			continue;
		int chg = (st == 0x01);

		if (comp == 0x01)
			single_lvl = lvl, single_chg = chg;
		else if (comp == 0x04)
			left_lvl = lvl, left_chg = chg;
		else if (comp == 0x02)
			right_lvl = lvl, right_chg = chg;
		else if (comp == 0x08)
			case_lvl = lvl, case_chg = chg;
		else if (any_lvl < 0)
			any_lvl = lvl, any_chg = chg;
	}
	int batt = -1, chg = 0;

	if (single_lvl >= 0)
		batt = single_lvl, chg = single_chg;
	else if (left_lvl >= 0 && right_lvl >= 0)
		batt = left_lvl < right_lvl ? left_lvl : right_lvl, chg = left_chg && right_chg;
	else if (left_lvl >= 0)
		batt = left_lvl, chg = left_chg;
	else if (right_lvl >= 0)
		batt = right_lvl, chg = right_chg;
	else if (any_lvl >= 0)
		batt = any_lvl, chg = any_chg;

	if (batt < 0)
		return;
	if (batt != st_aap_battery || chg != st_aap_charging) {
		st_aap_battery = batt;
		st_aap_charging = chg;
		if (left_lvl >= 0 || right_lvl >= 0 || case_lvl >= 0)
			say("battery %d%s %s (aap L=%d R=%d C=%d)", st_aap_battery, st_aap_charging ? " charging" : "",
			    st_addr[0] ? st_addr : "-", left_lvl, right_lvl, case_lvl);
		else
			say("battery %d%s %s (aap)", st_aap_battery, st_aap_charging ? " charging" : "",
			    st_addr[0] ? st_addr : "-");
		state_write();
	}
	(void)case_chg;
}

static const uint8_t AAP_HANDSHAKE[16] = {
	0x00, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
static const uint8_t AAP_NOTIFY[10] = {
	0x04, 0x00, 0x04, 0x00, 0x0F, 0x00, 0xFF, 0xFF, 0xFF, 0xFF
};
static const uint8_t AAP_FEAT[14] = {
	0x04, 0x00, 0x04, 0x00, 0x4D, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
static volatile int aap_subscribed;

static void aap_subscribe(void)
{
	aap_send_raw(AAP_FEAT, sizeof AAP_FEAT);
	usleep(50000);
	aap_send_raw(AAP_NOTIFY, sizeof AAP_NOTIFY);
	aap_subscribed = 1;
	say("aap: subscribed notifications");
}

static void aap_handle_pkt(const uint8_t *buf, ssize_t n)
{
	char hex[80];
	int h = 0, lim = n > 20 ? 20 : (int)n;

	for (int i = 0; i < lim && h < (int)sizeof hex - 4; i++)
		h += snprintf(hex + h, sizeof hex - (size_t)h, "%s%02x", i ? " " : "", buf[i]);
	/* Handshake ACK: 01 00 04 00 ... -> subscribe to features & notifications only AFTER handshake completes */
	if (n >= 6 && buf[0] == 0x01 && buf[1] == 0x00 && buf[2] == 0x04 && buf[3] == 0x00) {
		say("aap: handshake ack len=%zd: %s", n, hex);
		if (!aap_subscribed)
			aap_subscribe();
		return;
	}
	/* Battery Status notification: 04 00 04 00 04 00 <count> ... */
	if (n >= 12 && buf[0] == 0x04 && buf[1] == 0x00 && buf[2] == 0x04 && buf[3] == 0x00 &&
	    buf[4] == 0x04 && buf[5] == 0x00) {
		aap_handle_battery(buf, n);
		return;
	}
	/* Control Command / Listening Mode notification: 04 00 04 00 09 00 0D <mode> ... */
	if (n >= 8 && buf[0] == 0x04 && buf[1] == 0x00 && buf[2] == 0x04 && buf[3] == 0x00 &&
	    buf[4] == 0x09 && buf[5] == 0x00) {
		if (buf[6] == 0x0D) {
			int m = buf[7];

			if (m >= 1 && m <= 4) {
				st_anc = m;
				say("anc %d", st_anc);
				state_write();
			} else
				say("aap: listening mode unknown %d (%s)", m, hex);
			return;
		}
		say("aap: ctrl id=0x%02x len=%zd: %s", buf[6], n, hex);
		return;
	}
	/* Log metadata/features for verification; skip noisy unknown bursts */
	if (n >= 6 && buf[2] == 0x04 && buf[3] == 0x00) {
		uint16_t op = (uint16_t)(buf[4] | (buf[5] << 8));

		if (op == 0x0002 || op == 0x001d || op == 0x004d)
			say("aap: rx op=0x%04x len=%zd: %s", op, n, hex);
	}
}

static void *aap_watch(void *unused)
{
	bdaddr_t checked = {{0}}, a;
	int checked_has = 0, tries = 0;

	(void)unused;
	for (;;) {
		sleep(2);
		if (av_addr(&a)) {
			if (st_anc != -1 || st_aap_battery != -1 || st_aap_charging) {
				st_anc = -1;
				st_aap_battery = -1;
				st_aap_charging = 0;
				say("anc -1 (disconnected)");
				state_write();
			}
			memset(&checked, 0, sizeof checked);
			checked_has = 0, tries = 0;
			continue;
		}
		if (aap_reprobe) {
			aap_reprobe = 0;
			memset(&checked, 0, sizeof checked);
			tries = 0;
		}
		if (memcmp(&a, &checked, sizeof a)) {
			checked = a;
			checked_has = dev_has_aap(fmt_addr(&a));
			tries = 0;
			if (checked_has) {
				say("aap: %s advertises AAP", fmt_addr(&a));
				sleep(2);	/* let A2DP/AVRCP/HFP settle first */
			}
		}
		if (!checked_has || tries >= 4)
			continue;
		int flags = (tries & 1) ? 0 : 1;	/* try BTSOCK_FLAG_ENCRYPT (1) first, then 0 */
		tries++;
		int fd = aap_connect_l2cap(&a, flags);

		if (fd < 0)
			continue;
		pthread_mutex_lock(&aap_mu);
		aap_fd = fd;
		pthread_mutex_unlock(&aap_mu);
		snprintf(st_addr, sizeof st_addr, "%s", fmt_addr(&a));
		aap_subscribed = 0;
		aap_send_raw(AAP_HANDSHAKE, sizeof AAP_HANDSHAKE);
		if (st_anc < 0) {	/* AAP connected: show Noise Control pills even before first mode echo */
			st_anc = 0;
			say("anc 0 (ready)");
			state_write();
		}
		tries = 0;
		int idle_polls = 0, retried_notify = 0;
		uint8_t buf[1024];

		for (;;) {
			struct pollfd pf = {.fd = fd, .events = POLLIN};
			int pr = poll(&pf, 1, 2000);

			if (pr < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (pr == 0) {
				bdaddr_t cur;

				if (av_addr(&cur) || memcmp(&cur, &a, sizeof a))
					break;
				idle_polls++;
				if (!aap_subscribed) {
					/* Fallback if device didn't send an explicit 01 00 handshake ACK */
					aap_subscribe();
				} else if (!retried_notify && st_aap_battery < 0 && idle_polls >= 2) {
					retried_notify = 1;
					aap_send_raw(AAP_NOTIFY, sizeof AAP_NOTIFY);
					say("aap: retried notify for battery");
				}
				continue;
			}
			if (pf.revents & (POLLHUP | POLLERR | POLLNVAL))
				break;
			ssize_t n = read(fd, buf, sizeof buf);

			if (n <= 0)
				break;
			aap_handle_pkt(buf, n);
		}
		pthread_mutex_lock(&aap_mu);
		if (aap_fd == fd)
			aap_fd = -1;
		pthread_mutex_unlock(&aap_mu);
		close(fd);
		if (st_anc != -1 || st_aap_battery != -1 || st_aap_charging) {
			st_anc = -1;
			st_aap_battery = -1;
			st_aap_charging = 0;
			say("anc -1 (disconnected)");
			state_write();
		}
		say("aap: disconnected %s", fmt_addr(&a));
		sleep(3);
	}
	return NULL;
}
void BTA_AgRegister(unsigned int services, unsigned char sec, unsigned int features, const char *names[], unsigned char app_id)
{
	static void (*real)(unsigned int, unsigned char, unsigned int, const char *[], unsigned char);
	unsigned int f = features;

	if (!real)
		real = (void (*)(unsigned int, unsigned char, unsigned int, const char *[], unsigned char))lib_sym("BTA_AgRegister");
	if (!real || (void *)real == (void *)BTA_AgRegister) {
		say("err ag register: libbluetooth's BTA_AgRegister not found");
		return;
	}
	wbs_on = access("/var/tmp/rossini-hfp.wbs", F_OK) == 0;
	if (wbs_on)
		f |= AG_FEAT_CODEC;
	say("ag register services 0x%x sec 0x%x features 0x%x -> 0x%x app %u", services, sec, features, f, app_id);
	real(services, sec, f, names, app_id);
}

static int parse_addr(const char *s, bdaddr_t *a)
{
	unsigned v[6];

	if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
		return -1;
	for (int i = 0; i < 6; i++)
		a->a[i] = (unsigned char)v[i];
	return 0;
}

static void command(char *line)
{
	char *cmd = strtok(line, " \t\r\n"), *arg = strtok(NULL, " \t\r\n"), *arg2 = strtok(NULL, " \t\r\n");
	bdaddr_t a;
	int r;

	if (!cmd)
		return;
	if (!strcmp(cmd, "init")) {
		if (hf) {
			say("err init: already");
			return;
		}
		void *lib = dlopen("libbluetooth.so", RTLD_NOW | RTLD_NOLOAD);
		const hf_interface_t *(*get)(void) = lib ? (const hf_interface_t *(*)(void))dlsym(lib, "btif_hf_get_interface") : NULL;
		const hf_interface_t *i = get ? get() : NULL;

		if (!i || i->size != sizeof(hf_interface_t)) {
			say("err init: no handsfree interface (lib %p get %p size %u)", lib, (void *)get, i ? (unsigned)i->size : 0);
			return;
		}
		hf = i;
		r = hf->init(&cbs, 1);
		say("init %d", r);
		detached(follow_music);
		detached(sco_watch);
		detached(aap_watch);
		return;
	}
	if (!strcmp(cmd, "a2dp-suspend")) {
		/* BTA_AvStop(true): AVDTP SUSPEND, what btif_av's started state does on a suspend request. A headset
		 * sends nothing on SCO while its A2DP stream is started (2026-11-28 17:48–17:58) */
		void *lib = dlopen("libbluetooth.so", RTLD_NOW | RTLD_NOLOAD);
		void (*stop)(int) = lib ? (void (*)(int))dlsym(lib, "BTA_AvStop") : NULL;

		if (!stop) {
			say("err a2dp-suspend: no BTA_AvStop");
			return;
		}
		sco_hold = 1;	/* (before the stop: audiomgrd asks for a start as soon as its stream breaks) */
		a2dp_pcm_abort_for_sco();
		stop(1);
		say("a2dp-suspend sent");
		return;
	}
	if (!strcmp(cmd, "a2dp-status")) {
		say("a2dp status: stereo_feeding=%d aa=%d streaming=%d owned=%d bytes=%llu underruns=%lu",
		    stereo_feeding, aa_running, pcm_streaming, pcm_started_a2dp,
		    (unsigned long long)pcm_bytes_out, pcm_underruns);
		return;
	}
	if (!strcmp(cmd, "anc")) {
		int m = !arg ? -1 : !strcmp(arg, "off") ? 1 : !strcmp(arg, "nc") || !strcmp(arg, "anc") ? 2 :
			!strcmp(arg, "trans") || !strcmp(arg, "transparency") ? 3 : atoi(arg);
		if (m >= 1 && m <= 4)
			aap_set_anc(m);
		else
			say("err anc: expected off|nc|trans or 1..3");
		return;
	}
	if (!strcmp(cmd, "aap-probe")) {
		aap_reprobe = 1;
		say("aap: reprobe requested (anc=%d batt=%d chg=%d hf_batt=%d fd=%d)",
		    st_anc, st_aap_battery, st_aap_charging, st_hf_battery, aap_fd);
		return;
	}
	if (!strcmp(cmd, "volume")) {	/* volume N (0–127): the headset's own, for music; `volume` alone: ask to be told */
		if (arg)
			say("volume %s: %d", arg, rc_send(0x50, atoi(arg) & 0x7f, 0 /* AVRC_CMD_CTRL */, RC_LABEL_VOL));
		else
			say("volume watch: %d", rc_send(0x31, 0x0d, 3, RC_LABEL_REG));
		return;
	}
	if (!hf) {
		say("err %s: init first", cmd);
		return;
	}
	if (!strcmp(cmd, "connect") && !arg) {	/* no address: the headset that is here for music */
		if (av_addr(&a)) {
			say("err connect: no headset connected");
			return;
		}
	} else if (parse_addr(arg, &a)) {
		say("err %s: address?", cmd);
		return;
	}
	if (!strcmp(cmd, "connect"))
		r = hf->connect(&a);
	else if (!strcmp(cmd, "disconnect"))
		r = hf->disconnect(&a);
	else if (!strcmp(cmd, "audio"))
		r = open_audio(&a);
	else if (!strcmp(cmd, "noaudio"))
		opening = 0, sco_hold = 0, r = hf->disconnect_audio(&a);
	else if (!strcmp(cmd, "call")) {
		agree_codec(&a);
		say("codec %d %s", want_msbc ? 2 : 1, fmt_addr(&a));
		opening = 1;
		r = hf->phone_state_change(1, 0, CALL_IDLE, "", 0x81, &a);
	} else if (!strcmp(cmd, "endcall"))
		opening = 0, sco_hold = 0, r = hf->phone_state_change(0, 0, CALL_IDLE, "", 0x81, &a);
	else if (!strcmp(cmd, "vr"))
		r = hf->start_voice_recognition(&a);
	else if (!strcmp(cmd, "novr"))
		r = hf->stop_voice_recognition(&a);
	else if (!strcmp(cmd, "vol"))	/* vol ADDR mic|speaker 0..15: +VGM / +VGS to the headset */
		r = hf->volume_control(arg2 && !strcmp(arg2, "mic") ? 1 : 0, atoi(strtok(NULL, " \t\r\n") ?: "15"), &a);
	else if (!strcmp(cmd, "wbs"))
		r = hf->configure_wbs(&a, arg2 && *arg2 == '1' ? WBS_YES : WBS_NO);
	else if (!strcmp(cmd, "role")) {
		on_btu(btu_role, &a, !arg2 ? -1 : !strcmp(arg2, "slave") ? 1 : 0);
		return;
	} else if (!strcmp(cmd, "drop")) {	/* the lab's: the radio link ended from here */
		on_btu(btu_drop, &a, 0);
		return;
	}
	else {
		say("err %s: unknown", cmd);
		return;
	}
	say("%s %s %d", cmd, fmt_addr(&a), r);
}

static int cmd_fd = -1;

static void *reader(void *unused)
{
	char buf[256];
	size_t have = 0;
	int fd = cmd_fd;

	(void)unused;
	for (;;) {
		ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
		char *nl;

		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			say("err fifo read: %s", n ? strerror(errno) : "eof");
			return NULL;
		}
		have += n;
		buf[have] = 0;
		while ((nl = strchr(buf, '\n'))) {
			*nl = 0;
			command(buf);
			memmove(buf, nl + 1, have - (nl + 1 - buf) + 1);
			have -= nl + 1 - buf;
		}
		if (have == sizeof buf - 1)
			have = 0;	/* a line too long: dropped */
	}
}

__attribute__((constructor)) static void start(void)
{
	pthread_t t;
	pthread_attr_t at;

	/* only in btmanagerd: LD_PRELOAD reaches whatever it starts too */
	char exe[64] = "";
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);

	if (n <= 0 || !strstr(exe, "btmanagerd"))
		return;
	log_fd = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	unlink(CMD_FIFO);
	if (mkfifo(CMD_FIFO, 0600)) {
		say("err mkfifo: %s", strerror(errno));
		return;
	}
	/* opened here, before btmanagerd drops root for uid bluetooth (1003); O_RDWR: never EOF between writers */
	cmd_fd = open(CMD_FIFO, O_RDWR | O_CLOEXEC);
	if (cmd_fd < 0) {
		say("err fifo: %s", strerror(errno));
		return;
	}
	say("loaded in pid %d", (int)getpid());
	{
		int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct sockaddr_un sa;

		unlink(PCM_SOCK);
		if (sfd >= 0) {
			memset(&sa, 0, sizeof sa);
			sa.sun_family = AF_UNIX;
			snprintf(sa.sun_path, sizeof sa.sun_path, "%s", PCM_SOCK);
			if (bind(sfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(sfd, 4) == 0) {
				chmod(PCM_SOCK, 0600);
				pcm_srv_fd = sfd;
				say("a2dp: stereo socket ready at %s", PCM_SOCK);
			} else {
				say("err a2dp socket: %s", strerror(errno));
				close(sfd);
			}
		}
	}
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_create(&t, &at, reader, NULL);
	if (pcm_srv_fd >= 0) {
		pthread_t tp;

		pthread_create(&tp, &at, pcm_server, NULL);
	}
}
