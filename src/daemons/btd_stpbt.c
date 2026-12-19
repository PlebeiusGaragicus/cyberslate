/*
 * btd_stpbt.c — BlueKitchen BTstack HCI H4 transport for MediaTek MT6631 /dev/stpbt (Kindle Basic 2024)
 *               and UNIX-socket H4 transport for Mac host testing.
 *
 * /dev/stpbt (wmt_cdev_bt.ko) powers MT6631 Bluetooth on automatically at open() and off at close().
 * It is a packetized H4 character device (no UART termios): each write() delivers one complete H4 packet
 * [type, payload...] up to 2048 B, and read() returns H4 event/ACL/SCO bytes.
 *
 * Also implements MT6631 vendor init (0xFC1A Write BD_ADDR from /proc/idme/bt_mac_addr, 0xFC79 Set Radio
 * from /proc/idme/bt_mfg) and translates BTstack's 0x0043 transparent voice setting in HCI_Setup_Synchronous_Connection
 * (0x0428) to MT6631's 0x0063 for /dev/rossini_sco wideband mSBC.
 */
#include "btd_stpbt.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "btstack_debug.h"
#include "btstack_run_loop.h"
#include "btstack_util.h"
#include "hci.h"

#define RX_BUF_SIZE (HCI_INCOMING_PRE_BUFFER_SIZE + 1 + HCI_ACL_PAYLOAD_SIZE + 64)

static btd_stpbt_config_t g_cfg;
static int g_fd = -1;
static btstack_data_source_t g_ds;
static void (*g_packet_handler)(uint8_t packet_type, uint8_t *packet, uint16_t size);

/* H4 RX accumulator (offset by HCI_INCOMING_PRE_BUFFER_SIZE so BTstack can prepend headers in place) */
static uint8_t g_rx_buf[RX_BUF_SIZE];
static size_t  g_rx_len;

static size_t h4_expected_len(const uint8_t *p, size_t n) {
	if (n < 1) return 0;
	switch (p[0]) {
	case HCI_EVENT_PACKET:
		if (n < 3) return 0;
		return 3u + p[2];
	case HCI_ACL_DATA_PACKET:
		if (n < 5) return 0;
		return 5u + (size_t)little_endian_read_16(p, 3);
	case HCI_SCO_DATA_PACKET:
		if (n < 4) return 0;
		return 4u + p[3];
	case HCI_COMMAND_DATA_PACKET:
		if (n < 4) return 0;
		return 4u + p[3];
	default:
		return 1;   /* unknown sync byte: skip */
	}
}

static void stpbt_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	(void)ds;
	if (cb_type != DATA_SOURCE_CALLBACK_READ || g_fd < 0) return;

	uint8_t *base = g_rx_buf + HCI_INCOMING_PRE_BUFFER_SIZE;
	size_t avail = sizeof(g_rx_buf) - HCI_INCOMING_PRE_BUFFER_SIZE - g_rx_len;
	if (avail == 0) {
		g_rx_len = 0;
		avail = sizeof(g_rx_buf) - HCI_INCOMING_PRE_BUFFER_SIZE;
	}
	ssize_t n = read(g_fd, base + g_rx_len, avail);
	if (n <= 0) {
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
		/* Transport EOF or fatal error: disable read callback */
		btstack_run_loop_disable_data_source_callbacks(&g_ds, DATA_SOURCE_CALLBACK_READ);
		return;
	}
	g_rx_len += (size_t)n;

	while (g_rx_len > 0) {
		uint8_t ptype = base[0];
		if (ptype != HCI_EVENT_PACKET && ptype != HCI_ACL_DATA_PACKET && ptype != HCI_SCO_DATA_PACKET) {
			memmove(base, base + 1, --g_rx_len);
			continue;
		}
		size_t need = h4_expected_len(base, g_rx_len);
		if (need == 0 || g_rx_len < need) break;
		if (need > sizeof(g_rx_buf) - HCI_INCOMING_PRE_BUFFER_SIZE) {
			g_rx_len = 0;
			break;
		}
		/* Deliver payload in-place (BTstack expects payload starting after HCI_INCOMING_PRE_BUFFER_SIZE) */
		uint8_t pkt_copy[HCI_INCOMING_PRE_BUFFER_SIZE + HCI_ACL_PAYLOAD_SIZE + 32];
		size_t payload_len = need - 1;
		if (payload_len <= HCI_ACL_PAYLOAD_SIZE + 32) {
			memcpy(pkt_copy + HCI_INCOMING_PRE_BUFFER_SIZE, base + 1, payload_len);
		}
		size_t rem = g_rx_len - need;
		if (rem > 0) memmove(base, base + need, rem);
		g_rx_len = rem;

		if (g_packet_handler && payload_len <= HCI_ACL_PAYLOAD_SIZE + 32) {
			g_packet_handler(ptype, pkt_copy + HCI_INCOMING_PRE_BUFFER_SIZE, (uint16_t)payload_len);
		}
	}
}

static void stpbt_init(const void *config) {
	if (config) g_cfg = *(const btd_stpbt_config_t *)config;
	if (!g_cfg.dev_path || !g_cfg.dev_path[0]) g_cfg.dev_path = "/dev/stpbt";
	if (!g_cfg.mac_path || !g_cfg.mac_path[0]) g_cfg.mac_path = "/proc/idme/bt_mac_addr";
	if (!g_cfg.mfg_path || !g_cfg.mfg_path[0]) g_cfg.mfg_path = "/proc/idme/bt_mfg";
}

static int stpbt_open(void) {
	if (g_fd >= 0) return 0;
	g_rx_len = 0;

	if (g_cfg.is_unix_sock) {
		int s = socket(AF_UNIX, SOCK_STREAM, 0);
		if (s < 0) return -1;
		struct sockaddr_un sa;
		memset(&sa, 0, sizeof(sa));
		sa.sun_family = AF_UNIX;
		snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", g_cfg.dev_path);
		if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(s);
			return -1;
		}
		int fl = fcntl(s, F_GETFL, 0);
		if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
		fcntl(s, F_SETFD, FD_CLOEXEC);
		g_fd = s;
	} else {
		g_fd = open(g_cfg.dev_path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
		if (g_fd < 0) return -1;
	}

	btstack_run_loop_set_data_source_fd(&g_ds, g_fd);
	btstack_run_loop_set_data_source_handler(&g_ds, stpbt_process);
	btstack_run_loop_enable_data_source_callbacks(&g_ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_add_data_source(&g_ds);
	return 0;
}

static int stpbt_close(void) {
	if (g_fd < 0) return 0;
	btstack_run_loop_disable_data_source_callbacks(&g_ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_remove_data_source(&g_ds);
	close(g_fd);
	g_fd = -1;
	g_rx_len = 0;
	return 0;
}

static void stpbt_register_packet_handler(void (*handler)(uint8_t packet_type, uint8_t *packet, uint16_t size)) {
	g_packet_handler = handler;
}

static int stpbt_can_send_now(uint8_t packet_type) {
	(void)packet_type;
	return g_fd >= 0 ? 1 : 0;
}

static int stpbt_send_packet(uint8_t packet_type, uint8_t *packet, int size) {
	if (g_fd < 0 || size < 0 || size > 2046) return -1;
	uint8_t out[2048];
	out[0] = packet_type;
	memcpy(out + 1, packet, (size_t)size);

	/* MT6631 /dev/rossini_sco eSCO parameters for HCI_Setup_Synchronous_Connection (0x0428):
	 * - BTstack 1.8.3's hfp_ag.c sends hfp_ag_send_ok() before hfp_init_link_settings(), which can fire
	 *   0x0428 with link_setting=0 (D0: lat=4, retrans=0xff, pkt=0x03c1) instead of T2/S4.
	 * - MT6631 /dev/rossini_sco wideband mSBC requires HFP T2: lat=13, voice=0x0063, retrans=2, pkt=0x0388. */
	if (packet_type == HCI_COMMAND_DATA_PACKET && size >= 20) {
		uint16_t opcode = little_endian_read_16(out, 1);
		if (opcode == 0x0428) {
			uint16_t handle  = little_endian_read_16(out, 4);
			uint16_t lat     = little_endian_read_16(out, 14);
			uint16_t voice   = little_endian_read_16(out, 16);
			uint8_t  retrans = out[18];
			uint16_t pkt     = little_endian_read_16(out, 19);
			uint16_t nlat = lat, nvoice = voice, npkt = pkt;
			uint8_t  nretrans = retrans;
			if (voice == 0x0043 || voice == 0x0063) {
				nlat     = 13;
				nvoice   = 0x0063;
				nretrans = 2;
				npkt     = 0x0388;
			} else if ((pkt & 0x003F) == 0 || (lat == 4 && retrans == 0xFF)) {
				nlat     = 12;
				nretrans = 2;
				npkt     = 0x0388;
			}
			little_endian_store_16(out, 14, nlat);
			little_endian_store_16(out, 16, nvoice);
			out[18] = nretrans;
			little_endian_store_16(out, 19, npkt);
			fprintf(stderr, "stpbt: 0x0428 handle=0x%04x lat=%u->%u retrans=%u->%u voice=0x%04x->0x%04x pkt=0x%04x->0x%04x\n",
				handle, lat, nlat, retrans, nretrans, voice, nvoice, pkt, npkt);
			fflush(stderr);
		}
	}

	size_t total = (size_t)size + 1;
	size_t off = 0;
	int tries = 0;
	while (off < total) {
		ssize_t w = write(g_fd, out + off, total - off);
		if (w > 0) {
			off += (size_t)w;
			continue;
		}
		if (w < 0 && errno == EINTR) continue;
		if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && ++tries < 50) {
			usleep(1000);
			continue;
		}
		return -1;
	}
	/* Emit HCI_EVENT_TRANSPORT_PACKET_SENT so BTstack's HCI state machine advances immediately */
	if (g_packet_handler) {
		uint8_t ev[2] = {HCI_EVENT_TRANSPORT_PACKET_SENT, 0};
		g_packet_handler(HCI_EVENT_PACKET, ev, sizeof(ev));
	}
	return 0;
}

static const hci_transport_t g_stpbt_transport = {
	"stpbt-h4",
	stpbt_init,
	stpbt_open,
	stpbt_close,
	stpbt_register_packet_handler,
	stpbt_can_send_now,
	stpbt_send_packet,
	NULL,
	NULL,
	NULL,
};

const hci_transport_t *btd_stpbt_transport_instance(void) {
	return &g_stpbt_transport;
}

/* ---- MT6631 Vendor Init (btstack_chipset_t) ---------------------------------------------------------------------- */
static int g_chip_step;
static int g_have_mac, g_have_mfg;
static uint8_t g_mac[6];       /* big-endian bytes as read from /proc/idme/bt_mac_addr */
static uint8_t g_mfg[64];

static int hex_val(int c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void mt6631_init(const void *config) {
	(void)config;
	g_chip_step = 0;
	g_have_mac = g_have_mfg = 0;

	const char *mp = g_cfg.mac_path ? g_cfg.mac_path : "/proc/idme/bt_mac_addr";
	FILE *f = fopen(mp, "rb");
	if (f) {
		char b[64];
		size_t n = fread(b, 1, sizeof(b) - 1, f);
		fclose(f);
		b[n] = 0;
		uint8_t nibs[12];
		int k = 0;
		for (size_t i = 0; i < n && k < 12; i++) {
			int v = hex_val((unsigned char)b[i]);
			if (v >= 0) nibs[k++] = (uint8_t)v;
		}
		if (k == 12) {
			for (int i = 0; i < 6; i++) g_mac[i] = (uint8_t)((nibs[i * 2] << 4) | nibs[i * 2 + 1]);
			g_have_mac = 1;
		}
	}

	const char *fp = g_cfg.mfg_path ? g_cfg.mfg_path : "/proc/idme/bt_mfg";
	f = fopen(fp, "rb");
	if (f) {
		size_t n = fread(g_mfg, 1, sizeof(g_mfg), f);
		fclose(f);
		if (n >= 0x2A) g_have_mfg = 1;
	}

	/* Fallback for MediaTek ap_nvram_btradio_struct (e.g. Kobo /data/BT_Addr, 64 bytes:
	 * [0x00..0x05] BD_ADDR, [0x0C..0x11] Radio, [0x24..0x25] Radio_ext; no 4-byte IDME prefix). */
	if (!g_have_mac && !g_have_mfg) {
		f = fopen("/data/BT_Addr", "rb");
		if (f) {
			uint8_t nv[64];
			size_t n = fread(nv, 1, sizeof(nv), f);
			fclose(f);
			if (n >= 0x26) {
				int nz = 0;
				for (int i = 0; i < 6; i++) nz |= nv[i];
				if (nz) {
					memcpy(g_mac, nv, 6);
					g_have_mac = 1;
				}
				memset(g_mfg, 0, sizeof(g_mfg));
				memcpy(g_mfg + 0x10, nv + 0x0C, 6);
				g_mfg[0x28] = nv[0x24];
				g_mfg[0x29] = nv[0x25];
				g_have_mfg = 1;
			}
		}
	}
}

static btstack_chipset_result_t mt6631_next_command(uint8_t *hci_cmd_buffer) {
	while (g_chip_step < 2) {
		int step = g_chip_step++;
		if (step == 0 && g_have_mac) {
			/* 0xFC1A: MTK Write BD_ADDR (6 bytes LSB-first) */
			little_endian_store_16(hci_cmd_buffer, 0, 0xFC1A);
			hci_cmd_buffer[2] = 6;
			for (int i = 0; i < 6; i++) hci_cmd_buffer[3 + i] = g_mac[5 - i];
			return BTSTACK_CHIPSET_VALID_COMMAND;
		}
		if (step == 1 && g_have_mfg) {
			/* 0xFC79: MTK Set Radio (8 bytes: bt_mfg[0x10..0x15, 0x28..0x29]) */
			little_endian_store_16(hci_cmd_buffer, 0, 0xFC79);
			hci_cmd_buffer[2] = 8;
			memcpy(hci_cmd_buffer + 3, g_mfg + 0x10, 6);
			hci_cmd_buffer[9]  = g_mfg[0x28];
			hci_cmd_buffer[10] = g_mfg[0x29];
			return BTSTACK_CHIPSET_VALID_COMMAND;
		}
	}
	return BTSTACK_CHIPSET_DONE;
}

static const btstack_chipset_t g_mt6631_chipset = {
	"MT6631",
	mt6631_init,
	mt6631_next_command,
	NULL,
	NULL,
};

const btstack_chipset_t *btd_mt6631_chipset_instance(void) {
	return &g_mt6631_chipset;
}
