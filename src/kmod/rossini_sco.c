// SPDX-License-Identifier: GPL-2.0
/*
 * rossini_sco.c: the Kindle Basic 2024's Bluetooth call audio (SCO) as a character device, /dev/rossini_sco.
 *
 * The MT8512's Bluetooth chip (connsys, MT6631) hands SCO audio to the SoC's BT-CVSD block (DT node
 * mtk-btcvsd-snd@18050000), not to the HCI link, and Amazon's kernel has no driver for that block (no
 * CONFIG_SND_SOC). This is a port of the BSP's own driver, sound/soc/mediatek/common/mtk-btcvsd.c in Amazon's
 * 5.19.6 GPL release, without ASoC: the same interrupt handler and SRAM copies, exported as a chardev.
 *
 *   read():  whole RX packets of 32 bytes: 30 bytes of what the air carried (CVSD bits for narrowband, a
 *            slice of an mSBC frame for wideband) + a u16, 1 when the chip marked it valid.
 *   write(): whole TX packets of 60 bytes, encoded the same way. When nothing was written in time the
 *            handler sends silence (0xAA for CVSD, mSBC's silent frame for wideband).
 *   ioctl ROSSINI_SCO_BAND 0|1: narrowband (CVSD, 8 kHz) or wideband (mSBC, 16 kHz); set it before audio.
 *   /proc/rossini_sco: counters (interrupts, packets, overruns, the chip's own overflow and underflow flags, the
 *            time between interrupts, the last control word), for the tests.
 *   ioctl ROSSINI_SCO_SNAP n: the lab's look at what connsys does (2026-11-30, the break between an interrupt's
 *            second and third packet): the next n interrupts (≤ 512) each keep the time, the control word, both
 *            pointers and 1 KiB of the SRAM around the read pointer, taken after the packets were copied. They are
 *            read, binary, from /proc/rossini_sco_snap (struct snap, below). 0 frees them.
 *
 * While the device is open the CPUs are kept out of deep idle (a PM QoS latency request of 1 ms, which rules out
 * the `dpidle` state, exit latency 1.8 ms): this interrupt doesn't wake a CPU from it, so it came up to 100 ms late,
 * and connsys, which fills two SRAM buffers in turn, had written over a block before it was read: 15 % of the audio
 * lost, with its "RX overflow" flag set (found 2026-11-30; every recording before that had it).
 *
 * Nothing runs until the device is opened: the interrupt is requested at open and freed at close, and the
 * infra mask bit that lets connsys raise it is set only while open. A storm guard turns the interrupt off if
 * it fires far faster than SCO can (one per 22.5 ms; > 400 in a second is wrong). Unload: rmmod rossini_sco.
 * Built by tools/build-kmod.sh against Amazon's 4.9.77-lab126 source, the device's config and gcc 4.9.
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/pm_qos.h>
#include <linux/poll.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/wait.h>
#include <linux/jiffies.h>

#define DRV "rossini_sco"

#define BT_CVSD_TX_NREADY	BIT(21)
#define BT_CVSD_RX_READY	BIT(22)
#define BT_CVSD_TX_UNDERFLOW	BIT(23)
#define BT_CVSD_RX_OVERFLOW	BIT(24)
#define BT_CVSD_INTERRUPT	BIT(31)
#define BT_CVSD_CLEAR (BT_CVSD_TX_NREADY | BT_CVSD_RX_READY | BT_CVSD_TX_UNDERFLOW | \
		       BT_CVSD_RX_OVERFLOW | BT_CVSD_INTERRUPT)

#define SCO_TX_ENCODE_SIZE	60
#define SCO_TX_PACKER_BUF_NUM	18
#define SCO_RX_PLC_SIZE		30
#define SCO_RX_PACKER_BUF_NUM	64
#define SCO_RX_PACKET_MASK	0x3F
#define SCO_CVSD_PACKET_VALID_SIZE 2
#define SCO_PACKET_120		120
#define SCO_PACKET_180		180
#define RX_PACKET_SIZE		(SCO_RX_PLC_SIZE + SCO_CVSD_PACKET_VALID_SIZE)	/* 32 */
#define TX_PACKET_SIZE		SCO_TX_ENCODE_SIZE				/* 60 */

#define ROSSINI_SCO_BAND	_IOW('S', 1, int)
#define ROSSINI_SCO_SNAP	_IOW('S', 2, int)
#define SNAP_MAX		512
#define SNAP_BYTES		1024

struct snap {
	u64 t_ns;		/* ktime at the interrupt */
	u32 ctl, r, w, base;	/* the control word, the pointers as read, the SRAM offset sram[] starts at */
	u8 sram[SNAP_BYTES];
};

enum { CVSD_30, CVSD_60, CVSD_90, CVSD_120, CVSD_10, CVSD_20, CVSD_MAX };

static const unsigned int valid_mask[CVSD_MAX][6] = {
	{0x1, 0x1 << 1, 0x1 << 2, 0x1 << 3, 0x1 << 4, 0x1 << 5},
	{0x1, 0x1, 0x2, 0x2, 0x4, 0x4},
	{0x1, 0x1, 0x1, 0x2, 0x2, 0x2},
	{0x1, 0x1, 0x1, 0x1, 0x0, 0x0},
	{0x7, 0x7 << 3, 0x7 << 6, 0x7 << 9, 0x7 << 12, 0x7 << 15},
	{0x3, 0x3 << 1, 0x3 << 3, 0x3 << 4, 0x3 << 6, 0x3 << 7},
};

/* packet length, packets per interrupt, TX packets (60 bytes) per interrupt, RX packets (30) per interrupt */
static const unsigned int packet_info[CVSD_MAX][4] = {
	{30, 6, SCO_PACKET_180 / SCO_TX_ENCODE_SIZE, SCO_PACKET_180 / SCO_RX_PLC_SIZE},
	{60, 3, SCO_PACKET_180 / SCO_TX_ENCODE_SIZE, SCO_PACKET_180 / SCO_RX_PLC_SIZE},
	{90, 2, SCO_PACKET_180 / SCO_TX_ENCODE_SIZE, SCO_PACKET_180 / SCO_RX_PLC_SIZE},
	{120, 1, SCO_PACKET_120 / SCO_TX_ENCODE_SIZE, SCO_PACKET_120 / SCO_RX_PLC_SIZE},
	{10, 18, SCO_PACKET_180 / SCO_TX_ENCODE_SIZE, SCO_PACKET_180 / SCO_RX_PLC_SIZE},
	{20, 9, SCO_PACKET_180 / SCO_TX_ENCODE_SIZE, SCO_PACKET_180 / SCO_RX_PLC_SIZE},
};

static const u8 msbc_silence[SCO_PACKET_180] = {
	0x01, 0x38, 0xad, 0x00, 0x00, 0xc5, 0x00, 0x00, 0x00, 0x00,
	0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d,
	0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7,
	0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd,
	0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77,
	0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6c, 0x00,
	0x01, 0xc8, 0xad, 0x00, 0x00, 0xc5, 0x00, 0x00, 0x00, 0x00,
	0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d,
	0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7,
	0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd,
	0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77,
	0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6c, 0x00,
	0x01, 0xf8, 0xad, 0x00, 0x00, 0xc5, 0x00, 0x00, 0x00, 0x00,
	0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d,
	0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7,
	0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77, 0x6d, 0xb6, 0xdd,
	0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6d, 0xdd, 0xb6, 0xdb, 0x77,
	0x6d, 0xb6, 0xdd, 0xdb, 0x6d, 0xb7, 0x76, 0xdb, 0x6c, 0x00
};

struct sco {
	void __iomem *pkv;		/* BT regs, 0x18050000 */
	void __iomem *sram;		/* BT SRAM bank 2, 0x18080000 */
	void __iomem *infra;		/* infracfg, 0x10001000 */
	u32 infra_misc, cvsd_mask, reg_r, reg_w, reg_ctl;
	int irq;

	spinlock_t lock;
	wait_queue_head_t rx_wait, tx_wait;
	int open, irq_on, wb, storm;
	struct pm_qos_request qos;

	u8 rx_buf[RX_PACKET_SIZE * SCO_RX_PACKER_BUF_NUM];
	unsigned int rx_w, rx_r;	/* packet counters */
	u8 tx_buf[TX_PACKET_SIZE * SCO_TX_PACKER_BUF_NUM];
	unsigned int tx_w, tx_r;
	u8 tmp[SCO_PACKET_180];
	/* every TX SRAM slot connsys has handed us, and the packet shape: release fills them all with silence,
	 * or connsys keeps sending the last packets written for as long as SCO stays up (a loud buzz, 2026-11-28) */
	u32 tx_slot[20];
	unsigned int n_tx_slot, tx_len, tx_num;

	/* counters for /proc */
	unsigned long n_irq, n_idle, n_noint, n_badtype, n_rx, n_rx_valid, n_rx_xrun, n_tx, n_tx_silence,
		      n_dead, n_rx_ovf, n_tx_udf, n_reread[3];
	u64 last_t;
	u32 gap_min_us, gap_max_us;
	u8 tmp2[SCO_PACKET_180];
	struct snap *snap;
	unsigned int snap_n, snap_max;
	u32 last_ctl, last_r, last_w;
	unsigned long storm_t;
	unsigned int storm_n;

	dev_t devt;
	struct cdev cdev;
	struct class *cls;
};

static struct sco *g;

/* SRAM <-> memory, the BSP's mtk_btcvsd_snd_data_transfer with I/O accessors: 30/10/90-byte packets sit in
 * the SRAM at a stride two bytes longer than they are (a u16 of padding after each). */
static void sram_read(void __iomem *src, u8 *dst, unsigned int len, unsigned int num)
{
	unsigned int i, j;

	if (len == 60 || len == 120 || len == 20) {
		for (i = 0; i < len * num / 4; i++)
			((u32 *)dst)[i] = readl(src + 4 * i);
		return;
	}
	for (j = 0; j < num; j++) {
		for (i = 0; i < len / 2; i++) {
			*(u16 *)dst = readw(src);
			dst += 2;
			src += 2;
		}
		src += 2;
	}
}

static void sram_write(const u8 *src, void __iomem *dst, unsigned int len, unsigned int num)
{
	unsigned int i, j;

	if (len == 60 || len == 120 || len == 20) {
		for (i = 0; i < len * num / 4; i++)
			writel(((const u32 *)src)[i], dst + 4 * i);
		return;
	}
	for (j = 0; j < num; j++) {
		for (i = 0; i < len / 2; i++) {
			writew(*(const u16 *)src, dst);
			src += 2;
			dst += 2;
		}
		dst += 2;
	}
}

static void infra_mask(struct sco *s, int on)
{
	u32 v = readl(s->infra + s->infra_misc);

	v = on ? (v | s->cvsd_mask) : (v & ~s->cvsd_mask);
	writel(v, s->infra + s->infra_misc);
}

static void clear_ctl(struct sco *s)
{
	writel(readl(s->pkv + s->reg_ctl) & ~BT_CVSD_CLEAR, s->pkv + s->reg_ctl);
}

static irqreturn_t sco_irq(int irq, void *data)
{
	struct sco *s = data;
	unsigned int type, len, num, ntx, nrx, i;
	u32 ctl, r, w;
	u64 now;

	s->n_irq++;
	if (time_after(jiffies, s->storm_t + HZ)) {
		s->storm_t = jiffies;
		s->storm_n = 0;
	}
	if (++s->storm_n > 400) {
		/* far faster than SCO: stop before it takes the CPU */
		s->storm = 1;
		infra_mask(s, 0);
		clear_ctl(s);
		disable_irq_nosync(irq);
		s->irq_on = 0;
		wake_up_interruptible(&s->rx_wait);
		wake_up_interruptible(&s->tx_wait);
		return IRQ_HANDLED;
	}
	if (!s->open) {
		s->n_idle++;
		goto out;
	}
	ctl = readl(s->pkv + s->reg_ctl);
	s->last_ctl = ctl;
	if (!(ctl & BT_CVSD_INTERRUPT)) {
		s->n_noint++;
		goto out;
	}
	type = (ctl >> 18) & 0x7;
	if (type >= CVSD_MAX) {
		s->n_badtype++;
		goto out;
	}
	len = packet_info[type][0];
	num = packet_info[type][1];
	ntx = packet_info[type][2];
	nrx = packet_info[type][3];
	if (ctl & BT_CVSD_RX_OVERFLOW)
		s->n_rx_ovf++;
	if (ctl & BT_CVSD_TX_UNDERFLOW)
		s->n_tx_udf++;
	now = ktime_get_ns();
	if (s->last_t) {
		u32 us = (u32)div_u64(now - s->last_t, 1000);

		if (us < s->gap_min_us)
			s->gap_min_us = us;
		if (us > s->gap_max_us)
			s->gap_max_us = us;
	}
	s->last_t = now;

	/* RX */
	r = readl(s->pkv + s->reg_r);
	s->last_r = r;
	if (r == 0xdeadfeed) {
		s->n_dead++;
		goto out;
	}
	spin_lock(&s->lock);
	if (s->rx_w - s->rx_r <= SCO_RX_PACKER_BUF_NUM - nrx) {
		sram_read(s->sram + (r & 0xFFFF), s->tmp, len, num);
		for (i = 0; i < nrx; i++) {
			u8 *p = s->rx_buf + (s->rx_w & SCO_RX_PACKET_MASK) * RX_PACKET_SIZE;
			u16 pv = (ctl & valid_mask[type][i]) == valid_mask[type][i];

			memcpy(p, s->tmp + SCO_RX_PLC_SIZE * i, SCO_RX_PLC_SIZE);
			memcpy(p + SCO_RX_PLC_SIZE, &pv, sizeof(pv));
			s->rx_w++;
			s->n_rx++;
			s->n_rx_valid += pv;
		}
		if (s->snap_max && len * num == SCO_PACKET_180) {
			/* is connsys still writing while we read? the same bytes again, by third */
			sram_read(s->sram + (r & 0xFFFF), s->tmp2, len, num);
			for (i = 0; i < 3; i++)
				if (memcmp(s->tmp + 60 * i, s->tmp2 + 60 * i, 60))
					s->n_reread[i]++;
		}
	} else {
		s->n_rx_xrun++;
	}

	/* TX: what was written, else silence */
	w = readl(s->pkv + s->reg_w);
	s->last_w = w;
	if (w != 0xdeadfeed) {
		if (s->tx_w - s->tx_r >= ntx) {
			for (i = 0; i < ntx; i++) {
				memcpy(s->tmp + TX_PACKET_SIZE * i,
				       s->tx_buf + (s->tx_r % SCO_TX_PACKER_BUF_NUM) * TX_PACKET_SIZE,
				       TX_PACKET_SIZE);
				s->tx_r++;
			}
			s->n_tx++;
		} else {
			if (s->wb)
				memcpy(s->tmp, msbc_silence, SCO_PACKET_180);
			else
				memset(s->tmp, 0xAA, SCO_PACKET_180);
			s->n_tx_silence++;
		}
		sram_write(s->tmp, s->sram + (w & 0xFFFF), len, num);
		for (i = 0; i < s->n_tx_slot && s->tx_slot[i] != (w & 0xFFFF); i++)
			;
		if (i == s->n_tx_slot && i < ARRAY_SIZE(s->tx_slot))
			s->tx_slot[s->n_tx_slot++] = w & 0xFFFF;
		s->tx_len = len;
		s->tx_num = num;
	}
	if (s->snap && s->snap_n < s->snap_max) {
		struct snap *p = &s->snap[s->snap_n];

		p->t_ns = now;
		p->ctl = ctl;
		p->r = r;
		p->w = w;
		p->base = (r & 0xFFFF) & ~(SNAP_BYTES - 1);
		memcpy_fromio(p->sram, s->sram + p->base, SNAP_BYTES);
		s->snap_n++;
	}
	spin_unlock(&s->lock);
	wake_up_interruptible(&s->rx_wait);
	wake_up_interruptible(&s->tx_wait);
out:
	clear_ctl(s);
	return IRQ_HANDLED;
}

static int sco_open(struct inode *ino, struct file *f)
{
	struct sco *s = g;
	unsigned long fl;
	int ret;

	spin_lock_irqsave(&s->lock, fl);
	if (s->open) {
		spin_unlock_irqrestore(&s->lock, fl);
		return -EBUSY;
	}
	s->open = 1;
	s->storm = 0;
	s->rx_w = s->rx_r = s->tx_w = s->tx_r = 0;
	s->last_t = 0;
	s->gap_min_us = ~0U;
	s->gap_max_us = 0;
	spin_unlock_irqrestore(&s->lock, fl);

	ret = request_irq(s->irq, sco_irq, IRQF_TRIGGER_LOW, "rossini_sco", s);
	if (ret) {
		s->open = 0;
		return ret;
	}
	s->irq_on = 1;
	pm_qos_add_request(&s->qos, PM_QOS_CPU_DMA_LATENCY, 1000);
	infra_mask(s, 1);
	return nonseekable_open(ino, f);
}

static int sco_release(struct inode *ino, struct file *f)
{
	struct sco *s = g;
	unsigned int i;

	infra_mask(s, 0);
	if (s->irq_on)
		disable_irq(s->irq);
	free_irq(s->irq, s);
	/* the BSP's btcvsd_tx_clean_buffer: silence in every slot, so a link left up after us is quiet */
	if (s->wb)
		memcpy(s->tmp, msbc_silence, SCO_PACKET_180);
	else
		memset(s->tmp, 0xAA, SCO_PACKET_180);
	for (i = 0; i < s->n_tx_slot; i++)
		sram_write(s->tmp, s->sram + s->tx_slot[i], s->tx_len, s->tx_num);
	s->n_tx_slot = 0;
	s->irq_on = 0;
	pm_qos_remove_request(&s->qos);
	s->open = 0;
	return 0;
}

static ssize_t sco_read(struct file *f, char __user *buf, size_t count, loff_t *pos)
{
	struct sco *s = g;
	size_t done = 0;
	unsigned long fl;
	int ret;

	count -= count % RX_PACKET_SIZE;
	if (!count)
		return -EINVAL;
	while (done < count) {
		u8 pkt[RX_PACKET_SIZE];
		int have;

		spin_lock_irqsave(&s->lock, fl);
		have = s->rx_w != s->rx_r;
		if (have) {
			memcpy(pkt, s->rx_buf + (s->rx_r & SCO_RX_PACKET_MASK) * RX_PACKET_SIZE, RX_PACKET_SIZE);
			s->rx_r++;
		}
		spin_unlock_irqrestore(&s->lock, fl);
		if (!have) {
			if (done || (f->f_flags & O_NONBLOCK))
				break;
			if (s->storm)
				return -EIO;
			ret = wait_event_interruptible_timeout(s->rx_wait, s->rx_w != s->rx_r || s->storm, HZ);
			if (ret < 0)
				return ret;
			if (ret == 0)
				return -ETIMEDOUT;	/* no SCO audio for a second */
			continue;
		}
		if (copy_to_user(buf + done, pkt, RX_PACKET_SIZE))
			return -EFAULT;
		done += RX_PACKET_SIZE;
	}
	return done ? done : -EAGAIN;
}

static ssize_t sco_write(struct file *f, const char __user *buf, size_t count, loff_t *pos)
{
	struct sco *s = g;
	size_t done = 0;
	unsigned long fl;
	int ret;

	count -= count % TX_PACKET_SIZE;
	if (!count)
		return -EINVAL;
	while (done < count) {
		u8 pkt[TX_PACKET_SIZE];
		int room;

		if (copy_from_user(pkt, buf + done, TX_PACKET_SIZE))
			return -EFAULT;
		spin_lock_irqsave(&s->lock, fl);
		room = s->tx_w - s->tx_r < SCO_TX_PACKER_BUF_NUM;
		if (room) {
			memcpy(s->tx_buf + (s->tx_w % SCO_TX_PACKER_BUF_NUM) * TX_PACKET_SIZE, pkt, TX_PACKET_SIZE);
			s->tx_w++;
		}
		spin_unlock_irqrestore(&s->lock, fl);
		if (!room) {
			if (done || (f->f_flags & O_NONBLOCK))
				break;
			if (s->storm)
				return -EIO;
			ret = wait_event_interruptible_timeout(s->tx_wait,
				s->tx_w - s->tx_r < SCO_TX_PACKER_BUF_NUM || s->storm, HZ);
			if (ret < 0)
				return ret;
			if (ret == 0)
				return -ETIMEDOUT;
			continue;
		}
		done += TX_PACKET_SIZE;
	}
	return done ? done : -EAGAIN;
}

static unsigned int sco_poll(struct file *f, poll_table *wait)
{
	struct sco *s = g;
	unsigned int m = 0;

	poll_wait(f, &s->rx_wait, wait);
	poll_wait(f, &s->tx_wait, wait);
	if (s->rx_w != s->rx_r)
		m |= POLLIN | POLLRDNORM;
	if (s->tx_w - s->tx_r < SCO_TX_PACKER_BUF_NUM)
		m |= POLLOUT | POLLWRNORM;
	if (s->storm)
		m |= POLLERR;
	return m;
}

static long sco_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct sco *s = g;
	struct snap *new = NULL, *old;
	unsigned long fl;

	if (cmd == ROSSINI_SCO_BAND) {
		s->wb = arg ? 1 : 0;
		return 0;
	}
	if (cmd != ROSSINI_SCO_SNAP)
		return -ENOTTY;
	if (arg > SNAP_MAX)
		return -EINVAL;
	if (arg) {
		new = vzalloc(arg * sizeof(*new));
		if (!new)
			return -ENOMEM;
	}
	spin_lock_irqsave(&s->lock, fl);
	old = s->snap;
	s->snap = new;
	s->snap_n = 0;
	s->snap_max = arg;
	s->n_reread[0] = s->n_reread[1] = s->n_reread[2] = 0;
	spin_unlock_irqrestore(&s->lock, fl);
	vfree(old);
	return 0;
}

static const struct file_operations sco_fops = {
	.owner = THIS_MODULE,
	.open = sco_open,
	.release = sco_release,
	.read = sco_read,
	.write = sco_write,
	.poll = sco_poll,
	.unlocked_ioctl = sco_ioctl,
	.llseek = no_llseek,
};

static int stats_show(struct seq_file *m, void *v)
{
	struct sco *s = g;

	seq_printf(m, "open %d irq %d irq_on %d wb %d storm %d\n", s->open, s->irq, s->irq_on, s->wb, s->storm);
	seq_printf(m, "irqs %lu idle %lu noint %lu badtype %lu dead %lu\n", s->n_irq, s->n_idle, s->n_noint,
		   s->n_badtype, s->n_dead);
	seq_printf(m, "rx %lu valid %lu xrun %lu queued %u\n", s->n_rx, s->n_rx_valid, s->n_rx_xrun,
		   s->rx_w - s->rx_r);
	seq_printf(m, "tx %lu silence %lu queued %u\n", s->n_tx, s->n_tx_silence, s->tx_w - s->tx_r);
	seq_printf(m, "ctl 0x%08x r 0x%08x w 0x%08x infra_misc 0x%08x\n", s->last_ctl, s->last_r, s->last_w,
		   readl(s->infra + s->infra_misc));
	seq_printf(m, "chip rx_overflow %lu tx_underflow %lu gap_us %u..%u\n", s->n_rx_ovf, s->n_tx_udf,
		   s->gap_max_us ? s->gap_min_us : 0, s->gap_max_us);
	seq_printf(m, "snap %u of %u reread_differs %lu %lu %lu\n", s->snap_n, s->snap_max, s->n_reread[0],
		   s->n_reread[1], s->n_reread[2]);
	return 0;
}

/* /proc/rossini_sco_snap: the kept interrupts, binary (struct snap each). Read after the recording: the handler
 * only ever adds, and snap_n is read once */
static ssize_t snap_read(struct file *f, char __user *buf, size_t count, loff_t *pos)
{
	struct sco *s = g;
	size_t have, n;

	if (!s->snap)
		return 0;
	have = (size_t)s->snap_n * sizeof(struct snap);
	if (*pos >= have)
		return 0;
	n = min(count, have - (size_t)*pos);
	if (copy_to_user(buf, (u8 *)s->snap + *pos, n))
		return -EFAULT;
	*pos += n;
	return n;
}

static const struct file_operations snap_fops = {
	.owner = THIS_MODULE,
	.read = snap_read,
	.llseek = default_llseek,
};

static int stats_open(struct inode *ino, struct file *f)
{
	return single_open(f, stats_show, NULL);
}

static const struct file_operations stats_fops = {
	.owner = THIS_MODULE,
	.open = stats_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int sco_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node, *inp;
	struct sco *s;
	u32 off[5];
	int ret;

	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	spin_lock_init(&s->lock);
	init_waitqueue_head(&s->rx_wait);
	init_waitqueue_head(&s->tx_wait);

	ret = of_property_read_u32_array(np, "mediatek,offset", off, 5);
	if (ret)
		goto fail;
	s->infra_misc = off[0];
	s->cvsd_mask = off[1];
	s->reg_r = off[2];
	s->reg_w = off[3];
	s->reg_ctl = off[4];

	ret = -EIO;
	s->pkv = of_iomap(np, 0);
	s->sram = of_iomap(np, 1);
	inp = of_parse_phandle(np, "mediatek,infracfg", 0);
	if (inp) {
		s->infra = of_iomap(inp, 0);
		of_node_put(inp);
	}
	if (!s->pkv || !s->sram || !s->infra)
		goto fail;
	s->irq = irq_of_parse_and_map(np, 0);
	if (s->irq <= 0)
		goto fail;
	/* the infra mask is left as found (logged below) until a reader opens the device */

	ret = alloc_chrdev_region(&s->devt, 0, 1, DRV);
	if (ret)
		goto fail;
	cdev_init(&s->cdev, &sco_fops);
	s->cdev.owner = THIS_MODULE;
	ret = cdev_add(&s->cdev, s->devt, 1);
	if (ret)
		goto fail_region;
	s->cls = class_create(THIS_MODULE, DRV);
	if (IS_ERR(s->cls)) {
		ret = PTR_ERR(s->cls);
		goto fail_cdev;
	}
	device_create(s->cls, NULL, s->devt, NULL, DRV);
	proc_create_data(DRV, 0444, NULL, &stats_fops, NULL);
	proc_create_data(DRV "_snap", 0400, NULL, &snap_fops, NULL);
	g = s;
	platform_set_drvdata(pdev, s);
	pr_info(DRV ": irq %d, offsets 0x%x 0x%x 0x%x 0x%x 0x%x, infra_misc 0x%08x\n", s->irq, off[0], off[1],
		off[2], off[3], off[4], readl(s->infra + s->infra_misc));
	return 0;

fail_cdev:
	cdev_del(&s->cdev);
fail_region:
	unregister_chrdev_region(s->devt, 1);
fail:
	if (s->pkv)
		iounmap(s->pkv);
	if (s->sram)
		iounmap(s->sram);
	if (s->infra)
		iounmap(s->infra);
	kfree(s);
	pr_err(DRV ": probe failed %d\n", ret);
	return ret;
}

static int sco_remove(struct platform_device *pdev)
{
	struct sco *s = platform_get_drvdata(pdev);

	remove_proc_entry(DRV "_snap", NULL);
	remove_proc_entry(DRV, NULL);
	device_destroy(s->cls, s->devt);
	class_destroy(s->cls);
	cdev_del(&s->cdev);
	unregister_chrdev_region(s->devt, 1);
	infra_mask(s, 0);
	iounmap(s->pkv);
	iounmap(s->sram);
	iounmap(s->infra);
	g = NULL;
	vfree(s->snap);
	kfree(s);
	return 0;
}

static const struct of_device_id sco_match[] = {
	{ .compatible = "mediatek,mtk-btcvsd-snd" },
	{}
};
MODULE_DEVICE_TABLE(of, sco_match);

static struct platform_driver sco_driver = {
	.driver = { .name = DRV, .of_match_table = sco_match },
	.probe = sco_probe,
	.remove = sco_remove,
};
module_platform_driver(sco_driver);

MODULE_DESCRIPTION("Bluetooth SCO audio through the MT8512's BT-CVSD block, as /dev/rossini_sco");
MODULE_LICENSE("GPL v2");
