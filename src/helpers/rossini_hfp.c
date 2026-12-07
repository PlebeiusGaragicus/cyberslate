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
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CMD_FIFO "/var/tmp/rossini-hfp.cmd"
#define LOG_FILE "/var/tmp/rossini-hfp.log"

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
 * lines, written whole and renamed at every change. calls: 1 connected for calls; battery: 10–100 in tens, -1 not
 * told; call_volume: the headset's own for calls (0–15, its AT+VGS); volume: its own for music (0–127, AVRCP's
 * absolute volume, -1 not known or not offered); kind: what the device says it is (Bluetooth's minor device class of
 * the audio major, from bt_config.conf's DevClass: 1 headset, 2 hands-free, 5 loudspeaker, 6 headphones, 7 portable
 * audio, 8 car audio, 10 hi-fi; 0 not known), for its picture. */
#define STATE_FILE "/var/tmp/rossini-hfp.state"
static volatile int st_battery = -1, st_vgs = -1, st_avvol = -1, st_calls;
static char st_addr[18];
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
	char b[240];
	int n = snprintf(b, sizeof b, "addr=%s\ncalls=%d\nbattery=%d\ncall_volume=%d\nvolume=%d\nkind=%d\n", st_addr, st_calls,
			 st_battery, st_vgs, st_avvol, dev_kind(st_addr));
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
int btif_hf_is_call_idle(void)
{
	static int (*real)(void);

	if (sco_hold)
		return 0;
	if (!real)
		real = (int (*)(void))lib_sym("btif_hf_is_call_idle");
	return real && (void *)real != (void *)btif_hf_is_call_idle ? real() & 0xff : 1;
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
		hf_up = 0, peer_msbc = 0, msbc_failed = 0, codec_agreed = 0, st_battery = -1, st_vgs = -1, sco_hold = 0, sco_state = 0;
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
				st_battery = (val < 0 ? 0 : val > 9 ? 9 : val) * 10 + 10;
				say("battery %d %s", st_battery, fmt_addr(a));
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
static void on_biev(int ind, int value, bdaddr_t *a) { say("at biev %d %d %s", ind, value, fmt_addr(a)); }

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
		stop(1);
		say("a2dp-suspend sent");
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
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_create(&t, &at, reader, NULL);
}
