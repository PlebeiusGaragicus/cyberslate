/*
 * kmdns.c — answers mDNS (RFC 6762) for one name, so a host finds the slate as NAME.local
 * (e.g. cyberslate.local) instead of a changing IP address. A Kindle's sshd.sh starts it with SSH and
 * stops it with SSH (UDP 5353 is opened in the firewall only while it runs); on the Kobo kobo-startup.sh starts
 * it while SSH runs (start_kmdns: NAME is cyberslate- and the last four of the serial number unless one is set).
 *
 *   kmdns NAME [LOG]     answers A queries for NAME.local with wlan0's IPv4 address
 *
 * Only A (and ANY) questions for that one name; nothing else is ever sent. It announces itself
 * when it starts, whenever the address or link carrier changes, and on SIGUSR1 (checked every 30 s:
 * Wi-Fi may roam APs or return with another IP), and says goodbye (TTL 0) on SIGTERM. Asleep in
 * poll() otherwise: no CPU, no timers beyond the 30 s check. Queries with the RFC 6762 QU bit
 * (unicast-response requested) get a unicast reply straight to the querier as well as multicast, so
 * dual-band/mesh Wi-Fi multicast drops do not break resolution; queries from a port other than 5353
 * get a legacy unicast reply with their question.
 *
 * Build (static):
 *   zig cc -target arm-linux-musleabihf -mcpu=cortex_a9 -static -Os -s -Wall -Wextra -o sshd/kmdns sshd/kmdns.c
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PORT 5353
#define GROUP "224.0.0.251"
#define TTL 120

static char name[64];        /* NAME, lower case */
static const char *logf;
static volatile sig_atomic_t stop, rejoin;

static void note(const char *fmt, ...) {
	FILE *f = logf ? fopen(logf, "a") : stderr;
	if (!f) return;
	char ts[32];
	time_t t = time(NULL);
	strftime(ts, sizeof(ts), "%F %T", localtime(&t));
	fprintf(f, "%s kmdns: ", ts);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	if (f != stderr) fclose(f);
}

static int wlan_ip(struct in_addr *a) {   /* 1 if wlan0 has an IPv4 address */
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", getenv("KMDNS_IF") ? getenv("KMDNS_IF") : "wlan0");
	int ok = ioctl(s, SIOCGIFADDR, &ifr) == 0;
	close(s);
	if (ok) *a = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr;
	return ok;
}

/* NAME.local as DNS labels */
static size_t put_name(unsigned char *p) {
	size_t n = strlen(name), k = 0;
	p[k++] = (unsigned char)n, memcpy(p + k, name, n), k += n;
	p[k++] = 5, memcpy(p + k, "local", 5), k += 5;
	p[k++] = 0;
	return k;
}
static void put16(unsigned char *p, unsigned v) { p[0] = v >> 8 & 255, p[1] = v & 255; }

/* the question's name at OFF (labels, maybe compressed) is NAME.local; *END = after it in the packet */
static int is_ours(const unsigned char *m, size_t len, size_t off, size_t *end) {
	char got[256];
	size_t g = 0, at = off;
	int jumped = 0, hops = 0;
	*end = 0;
	while (at < len && hops < 20) {
		unsigned l = m[at];
		if (l == 0) {
			if (!jumped) *end = at + 1;
			break;
		}
		if ((l & 0xC0) == 0xC0) {   /* a pointer */
			if (at + 1 >= len) return 0;
			if (!jumped) *end = at + 2;
			jumped = 1, hops++;
			at = (l & 0x3F) << 8 | m[at + 1];
			continue;
		}
		if (at + 1 + l > len || g + l + 2 >= sizeof(got)) return 0;
		if (g) got[g++] = '.';
		for (unsigned i = 0; i < l; i++) got[g++] = (char)tolower(m[at + 1 + i]);
		at += 1 + l;
	}
	if (!*end) return 0;
	got[g] = 0;
	char want[80];
	snprintf(want, sizeof(want), "%s.local", name);
	return !strcmp(got, want);
}

/* an answer: NAME.local A ADDR (TTL; cache-flush in multicast replies); with QUESTION for a legacy unicast reply */
static size_t answer(unsigned char *o, unsigned id, struct in_addr addr, unsigned ttl, int legacy) {
	size_t k = 12;
	memset(o, 0, 12);
	put16(o, legacy ? id : 0), put16(o + 2, 0x8400);   /* response, authoritative */
	if (legacy) {
		put16(o + 4, 1);
		k += put_name(o + k), put16(o + k, 1), put16(o + k + 2, 1), k += 4;
	}
	put16(o + 6, 1);
	k += put_name(o + k);
	put16(o + k, 1), put16(o + k + 2, legacy ? 1 : 0x8001);
	o[k + 4] = ttl >> 24 & 255, o[k + 5] = ttl >> 16 & 255, o[k + 6] = ttl >> 8 & 255, o[k + 7] = ttl & 255;
	put16(o + k + 8, 4);
	memcpy(o + k + 10, &addr, 4);
	return k + 14;
}

static long carrier_changes(void) {   /* Linux sysfs link-roam counter; -1 if unavailable */
	char p[128], b[32];
	snprintf(p, sizeof(p), "/sys/class/net/%s/carrier_changes", getenv("KMDNS_IF") ? getenv("KMDNS_IF") : "wlan0");
	FILE *f = fopen(p, "r");
	if (!f) return -1;
	long v = -1;
	if (fgets(b, sizeof(b), f)) v = strtol(b, NULL, 10);
	fclose(f);
	return v;
}

static void on_term(int s) { (void)s; stop = 1; }
static void on_rejoin(int s) { (void)s; rejoin = 1; }

int main(int argc, char **argv) {
	if (argc < 2 || !argv[1][0] || strlen(argv[1]) > 60) {
		fprintf(stderr, "usage: kmdns NAME [LOG]\n");
		return 2;
	}
	for (size_t i = 0; argv[1][i]; i++) name[i] = (char)tolower((unsigned char)argv[1][i]);
	logf = argc > 2 ? argv[2] : NULL;
	signal(SIGTERM, on_term), signal(SIGINT, on_term), signal(SIGHUP, on_term), signal(SIGUSR1, on_rejoin);

	int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
	unsigned char ttl = 255, loop = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
	setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
	int port = getenv("KMDNS_PORT") ? atoi(getenv("KMDNS_PORT")) : PORT;
	if (port <= 0 || port > 65535) port = PORT;
	struct sockaddr_in me = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY)};
	if (s < 0 || bind(s, (struct sockaddr *)&me, sizeof(me)) < 0) {
		note("can't listen on UDP %d: %s", port, strerror(errno));
		return 1;
	}
	setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));   /* (mDNS: 255) */
	setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
	struct sockaddr_in group = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
	inet_pton(AF_INET, GROUP, &group.sin_addr);

	struct in_addr ip = {0}, now;
	int joined = 0, announce = 0;
	long last_cc = -1;
	time_t next_announce = 0, last_igmp = 0;
	unsigned char m[1500], o[512];
	note("%s.local: started", name);
	while (!stop) {
		/* Track wlan0's address and carrier changes: re-join 224.0.0.251 after IP changes, BSSID roams
		 * (carrier_changes or SIGUSR1), or every 60 s so IGMP-snooping mesh APs keep forwarding queries. */
		int up = wlan_ip(&now);
		long cc = up ? carrier_changes() : -1;
		int want_rejoin = rejoin || (up && joined && cc >= 0 && last_cc >= 0 && cc != last_cc);
		time_t tnow = time(NULL);
		if (!up && ip.s_addr) {
			struct ip_mreq mr = {.imr_multiaddr = group.sin_addr, .imr_interface = ip};
			if (joined) setsockopt(s, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mr, sizeof(mr));
			ip.s_addr = 0, joined = 0, announce = 0, rejoin = 0, last_cc = -1;
			note("%s.local: address lost", name);
		} else if (up && (!joined || now.s_addr != ip.s_addr || want_rejoin)) {
			struct ip_mreq mr = {.imr_multiaddr = group.sin_addr, .imr_interface = ip};
			if (joined) setsockopt(s, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mr, sizeof(mr));
			int changed = !joined || now.s_addr != ip.s_addr;
			ip = now, mr.imr_interface = ip, rejoin = 0, last_cc = cc, last_igmp = tnow;
			joined = setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) == 0 || errno == EADDRINUSE;
			setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &ip, sizeof(ip));
			char a[INET_ADDRSTRLEN];
			note("%s.local %s %s%s", name, changed ? "is" : "refreshed", inet_ntop(AF_INET, &ip, a, sizeof(a)),
			     joined ? "" : " (couldn't join the group)");
			announce = 3, next_announce = 0;
		} else if (up && joined && tnow - last_igmp >= 60) {
			/* Quietly refresh IGMP group membership without logging so mesh APs keep multicast open */
			struct ip_mreq mr = {.imr_multiaddr = group.sin_addr, .imr_interface = ip};
			setsockopt(s, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mr, sizeof(mr));
			joined = setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) == 0 || errno == EADDRINUSE;
			last_igmp = tnow;
		}
		if (announce && ip.s_addr && tnow >= next_announce) {
			size_t n = answer(o, 0, ip, TTL, 0);
			sendto(s, o, n, 0, (struct sockaddr *)&group, sizeof(group));
			announce--, next_announce = tnow + 1;
		}
		struct pollfd p = {s, POLLIN, 0};
		int r = poll(&p, 1, announce ? 1000 : !ip.s_addr ? 2000 : 30000);
		if (r <= 0) continue;   /* (the 30 s check, a signal) */
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		ssize_t len = recvfrom(s, m, sizeof(m), 0, (struct sockaddr *)&from, &fl);
		if (len < 12 || (m[2] & 0x80) || !ip.s_addr) continue;   /* (not a query, or no address to give) */
		unsigned qd = (unsigned)m[4] << 8 | m[5];
		size_t at = 12;
		int legacy = ntohs(from.sin_port) != port;
		for (unsigned q = 0; q < qd && at < (size_t)len; q++) {
			size_t end;
			int ours = is_ours(m, (size_t)len, at, &end);
			if (!end || end + 4 > (size_t)len) break;
			unsigned type = (unsigned)m[end] << 8 | m[end + 1];
			unsigned cls = (unsigned)m[end + 2] << 8 | m[end + 3];
			at = end + 4;
			if (!ours || (type != 1 && type != 255)) continue;
			int qu = !legacy && (cls & 0x8000);
			size_t n = answer(o, (unsigned)m[0] << 8 | m[1], ip, legacy ? 10 : TTL, legacy);
			if (legacy || qu) sendto(s, o, n, 0, (struct sockaddr *)&from, fl);
			if (!legacy) sendto(s, o, n, 0, (struct sockaddr *)&group, sizeof(group));
			break;
		}
	}
	if (ip.s_addr) {   /* goodbye: caches drop the name at once */
		size_t n = answer(o, 0, ip, 0, 0);
		sendto(s, o, n, 0, (struct sockaddr *)&group, sizeof(group));
	}
	note("%s.local: stopped", name);
	close(s);
	return 0;
}
