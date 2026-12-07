/*
 * ical.c — see ical.h. One pass over the (unfolded) file collects the
 * VTIMEZONEs and the raw VEVENTs as pointers into the buffer; then overrides
 * (RECURRENCE-ID) are indexed, and every event is expanded into the window.
 *
 * Times are handled as "wall" seconds (days since 1970-01-01 * 86400 + time of
 * day) in the event's own zone, so recurrence steps over calendar days and the
 * wall time stays put across DST; each instance is converted to an epoch only
 * at the end, with its zone's rules (VTIMEZONE), UTC, or the local zone (mktime).
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ical.h"

/* ---- calendar arithmetic (proleptic Gregorian, days since 1970-01-01) --------------- */
static long days_from_civil(int y, int m, int d) {
	y -= m <= 2;
	long era = (y >= 0 ? y : y - 399) / 400;
	long yoe = y - era * 400;
	long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}
static void civil_from_days(long z, int *y, int *m, int *d) {
	z += 719468;
	long era = (z >= 0 ? z : z - 146096) / 146097;
	long doe = z - era * 146097;
	long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	long mp = (5 * doy + 2) / 153;
	*d = (int)(doy - (153 * mp + 2) / 5 + 1);
	*m = (int)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int)(yoe + era * 400 + (*m <= 2));
}
static int wday(long days) { long w = (days + 4) % 7; return (int)(w < 0 ? w + 7 : w); }   /* 0 = Sunday */
static int month_len(int y, int m) {
	static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : n[m - 1];
}
static long fdiv(long a, long b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* the day of the nth (1..5, or -1..-5 from the end) weekday WD in month Y-M; -1 if none */
static long nth_wday(int y, int m, int n, int wd) {
	long first = days_from_civil(y, m, 1);
	int len = month_len(y, m);
	if (n > 0) {
		long d = first + ((wd - wday(first) + 7) % 7) + 7 * (n - 1);
		return d < first + len ? d : -1;
	}
	long last = first + len - 1;
	long d = last - ((wday(last) - wd + 7) % 7) + 7 * (n + 1);
	return d >= first ? d : -1;
}

/* local wall time → epoch, with the env TZ (what the Kindle shows) */
static int64_t local_epoch(long days, int secs) {
	int y, m, d;
	civil_from_days(days, &y, &m, &d);
	struct tm tm = {0};
	tm.tm_year = y - 1900, tm.tm_mon = m - 1, tm.tm_mday = d;
	tm.tm_hour = secs / 3600, tm.tm_min = secs / 60 % 60, tm.tm_sec = secs % 60;
	tm.tm_isdst = -1;
	return (int64_t)mktime(&tm);
}
int64_t ical_day_start(int64_t t, int ndays) {
	time_t tt = (time_t)t;
	struct tm tm;
	localtime_r(&tt, &tm);
	return local_epoch(days_from_civil(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) + ndays, 0);
}

/* ---- time zones from VTIMEZONE -------------------------------------------------------------------- */
typedef struct { int month, n, wd, secs; } Rule;   /* the nth weekday of a month, at a wall time */
typedef struct {
	char id[64];
	int std, dst, has_dst;   /* UTC offsets, seconds east */
	Rule to_dst, to_std;
	/* while parsing: the newest STANDARD / DAYLIGHT definitions (DTSTART day) and
	 * whether each has a yearly rule that is still in force */
	long std_since, dst_since;
	int std_rule, dst_rule;
} Zone;

static long rule_day(const Rule *r, int y) { return nth_wday(y, r->month, r->n, r->wd); }
static int64_t zone_epoch(const Zone *z, long days, int secs) {
	int64_t wall = (int64_t)days * 86400 + secs;
	if (!z->has_dst) return wall - z->std;
	int y, m, d;
	civil_from_days(days, &y, &m, &d);
	int64_t on = (int64_t)rule_day(&z->to_dst, y) * 86400 + z->to_dst.secs;   /* wall, before: standard */
	int64_t off = (int64_t)rule_day(&z->to_std, y) * 86400 + z->to_std.secs;  /* wall, before: daylight */
	int in_dst = on < off ? wall >= on && wall < off : wall >= on || wall < off;
	return wall - (in_dst ? z->dst : z->std);
}

/* ---- the raw file -------------------------------------------------------------------------------- */
typedef struct { const char *v, *tzid; int date; } Val;
typedef struct {
	const char *uid, *summary, *location, *desc, *rrule, *status, *duration;
	Val start, end, rid;
	int ex0, nex;   /* EXDATE values: ex[ex0 .. ex0+nex) */
} Raw;

typedef struct {
	Raw *ev;
	int nev, cap;
	Val *ex;
	int nex, excap;
	Zone *zones;
	int nz;
} File;

static void *grow(void *p, int *cap, int need, size_t sz) {
	if (need <= *cap) return p;
	int c = *cap ? *cap * 2 : 64;
	while (c < need) c *= 2;
	void *q = realloc(p, (size_t)c * sz);
	if (!q) return NULL;
	*cap = c;
	return q;
}

/* unfold continuation lines and normalise CRLF, in place; lines end in '\0' afterwards */
static char *unfold(char *s) {
	char *w = s;
	for (char *r = s; *r;) {
		if (r[0] == '\r' && r[1] == '\n') { r++; continue; }
		if (r[0] == '\n' && (r[1] == ' ' || r[1] == '\t')) { r += 2; continue; }
		*w++ = *r++;
	}
	*w = 0;
	return w;
}

/* "NAME;P=V;P2="x:y":VALUE": split in place; returns the value, sets params */
static char *split_prop(char *line, char **params) {
	*params = NULL;
	int q = 0;
	for (char *p = line; *p; p++) {
		if (*p == '"') q = !q;
		else if (!q && *p == ';' && !*params) { *p = 0; *params = p + 1; }
		else if (!q && *p == ':') { *p = 0; return p + 1; }
	}
	return NULL;
}
static void param(const char *params, const char *name, char *out, size_t n) {
	out[0] = 0;
	size_t nl = strlen(name);
	for (const char *p = params; p && *p;) {
		if (!strncasecmp(p, name, nl) && p[nl] == '=') {
			const char *v = p + nl + 1;
			if (*v == '"') {
				v++;
				size_t len = strcspn(v, "\"");
				snprintf(out, n, "%.*s", (int)len, v);
			} else snprintf(out, n, "%.*s", (int)strcspn(v, ";"), v);
			return;
		}
		int q = 0;
		while (*p && (q || *p != ';')) q ^= *p++ == '"';
		if (*p) p++;
	}
}

/* a DTSTART/DTEND/EXDATE/RECURRENCE-ID value; its TZID is cut out of the
 * parameter text in place, so it can be pointed to */
static Val val_of(char *params, const char *v) {
	Val r = {v, NULL, 0};
	char t[64];
	param(params, "VALUE", t, sizeof(t));
	r.date = !strcasecmp(t, "DATE") || (strlen(v) == 8 && !strchr(v, 'T'));
	for (char *p = params; p && *p;) {
		if (!strncasecmp(p, "TZID=", 5)) {
			char *id = p + 5;
			if (*id == '"') id++;
			id[strcspn(id, "\";")] = 0;
			r.tzid = id;
			break;
		}
		int q = 0;
		while (*p && (q || *p != ';')) q ^= *p++ == '"';
		if (*p) p++;
	}
	return r;
}

/* ---- date-times --------------------------------------------------------------------------------------- */
enum { K_LOCAL, K_UTC, K_ZONE };
typedef struct { long days; int secs, date, kind; const Zone *z; } DT;

static const Zone *find_zone(File *f, const char *id) {
	if (!id) return NULL;
	for (int i = 0; i < f->nz; i++)
		if (!strcmp(f->zones[i].id, id)) return &f->zones[i];
	return NULL;
}
static int parse_dt(const char *s, DT *t) {
	int y, mo, d, h = 0, mi = 0, se = 0;
	if (!s || sscanf(s, "%4d%2d%2d", &y, &mo, &d) != 3) return -1;
	t->days = days_from_civil(y, mo, d);
	t->date = 1, t->kind = K_LOCAL, t->z = NULL, t->secs = 0;
	if (s[8] == 'T') {
		if (sscanf(s + 9, "%2d%2d%2d", &h, &mi, &se) < 2) return -1;
		t->date = 0;
		t->secs = h * 3600 + mi * 60 + se;
		if (s[15] == 'Z') t->kind = K_UTC;
	}
	return 0;
}
/* a value with its TZID (local zone if the zone is unknown) */
static int dt_of(File *f, const Val *v, const char *s, DT *t) {
	if (parse_dt(s ? s : v->v, t) < 0) return -1;
	if (v->date) t->date = 1, t->secs = 0;
	if (!t->date && t->kind != K_UTC && v->tzid) {
		const Zone *z = find_zone(f, v->tzid);
		if (z) t->kind = K_ZONE, t->z = z;
	}
	return 0;
}
static int64_t dt_epoch(const DT *t) {
	if (t->date || t->kind == K_LOCAL) return local_epoch(t->days, t->secs);
	if (t->kind == K_UTC) return (int64_t)t->days * 86400 + t->secs;
	return zone_epoch(t->z, t->days, t->secs);
}

static long parse_duration(const char *s) {   /* P1DT2H, -PT15M, P2W */
	long sign = 1, total = 0, n = 0;
	if (*s == '-') sign = -1, s++;
	else if (*s == '+') s++;
	for (; *s; s++) {
		if (isdigit((unsigned char)*s)) { n = n * 10 + (*s - '0'); continue; }
		switch (*s) {
		case 'W': total += n * 604800; break;
		case 'D': total += n * 86400; break;
		case 'H': total += n * 3600; break;
		case 'M': total += n * 60; break;
		case 'S': total += n; break;
		}
		n = 0;
	}
	return sign * total;
}

/* ---- text -------------------------------------------------------------------------------------------- */
static char *unescape(const char *s) {
	if (!s) return strdup("");
	char *o = malloc(strlen(s) + 1), *w = o;
	if (!o) return NULL;
	for (; *s; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			*w++ = *s == 'n' || *s == 'N' ? '\n' : *s;
		} else *w++ = *s;
	}
	*w = 0;
	return o;
}
/* Google puts HTML in descriptions: <br> → newline, other tags dropped, a few entities */
static char *strip_html(char *s) {
	char *w = s;
	for (char *r = s; *r;) {
		if (*r == '<') {
			char *e = strchr(r, '>');
			if (e) {
				if (!strncasecmp(r, "<br", 3) || !strncasecmp(r, "</p", 3) || !strncasecmp(r, "<li", 3) ||
				    !strncasecmp(r, "</div", 5))
					*w++ = '\n';
				r = e + 1;
				continue;
			}
		}
		if (*r == '&') {
			static const struct { const char *e, *c; } ents[] = {
				{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&nbsp;", " "},
			};
			int done = 0;
			for (size_t i = 0; i < sizeof(ents) / sizeof(ents[0]); i++) {
				size_t l = strlen(ents[i].e);
				if (!strncmp(r, ents[i].e, l)) {
					*w++ = ents[i].c[0];
					r += l, done = 1;
					break;
				}
			}
			if (done) continue;
		}
		*w++ = *r++;
	}
	*w = 0;
	/* trim trailing blank lines/space */
	while (w > s && isspace((unsigned char)w[-1])) *--w = 0;
	return s;
}

/* ---- RRULE --------------------------------------------------------------------------------------- */
enum { F_NONE, F_DAILY, F_WEEKLY, F_MONTHLY, F_YEARLY };
typedef struct {
	int freq, interval, count, wkst;
	int has_until, until_date;
	DT until;
	int nday, day_n[32], day_wd[32];   /* BYDAY: nth (0 = every) + weekday */
	int nmday, mday[32];
	int nmon, mon[12];
} RRule;

static int wd_of(const char *s) {
	static const char *n[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
	for (int i = 0; i < 7; i++)
		if (!strncasecmp(s, n[i], 2)) return i;
	return -1;
}
static int parse_rrule(const char *s, RRule *r) {
	memset(r, 0, sizeof(*r));
	r->interval = 1, r->wkst = 1;
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", s);
	for (char *save = NULL, *kv = strtok_r(buf, ";", &save); kv; kv = strtok_r(NULL, ";", &save)) {
		char *eq = strchr(kv, '=');
		if (!eq) continue;
		*eq = 0;
		char *v = eq + 1;
		if (!strcasecmp(kv, "FREQ")) {
			r->freq = !strcasecmp(v, "DAILY") ? F_DAILY : !strcasecmp(v, "WEEKLY") ? F_WEEKLY
				: !strcasecmp(v, "MONTHLY") ? F_MONTHLY : !strcasecmp(v, "YEARLY") ? F_YEARLY : F_NONE;
		} else if (!strcasecmp(kv, "INTERVAL")) {
			r->interval = atoi(v) > 0 ? atoi(v) : 1;
		} else if (!strcasecmp(kv, "COUNT")) {
			r->count = atoi(v);
		} else if (!strcasecmp(kv, "UNTIL")) {
			if (parse_dt(v, &r->until) == 0) r->has_until = 1, r->until_date = r->until.date;
		} else if (!strcasecmp(kv, "WKST")) {
			r->wkst = wd_of(v) >= 0 ? wd_of(v) : 1;
		} else if (!strcasecmp(kv, "BYDAY")) {
			for (char *s2 = NULL, *t = strtok_r(v, ",", &s2); t && r->nday < 32; t = strtok_r(NULL, ",", &s2)) {
				int n = (int)strtol(t, &t, 10), w = wd_of(t);
				if (w >= 0) r->day_n[r->nday] = n, r->day_wd[r->nday++] = w;
			}
		} else if (!strcasecmp(kv, "BYMONTHDAY")) {
			for (char *s2 = NULL, *t = strtok_r(v, ",", &s2); t && r->nmday < 32; t = strtok_r(NULL, ",", &s2))
				r->mday[r->nmday++] = atoi(t);
		} else if (!strcasecmp(kv, "BYMONTH")) {
			for (char *s2 = NULL, *t = strtok_r(v, ",", &s2); t && r->nmon < 12; t = strtok_r(NULL, ",", &s2))
				r->mon[r->nmon++] = atoi(t);
		}
	}
	return r->freq == F_NONE ? -1 : 0;
}

static int has_mon(const RRule *r, int m) {
	if (!r->nmon) return 1;
	for (int i = 0; i < r->nmon; i++)
		if (r->mon[i] == m) return 1;
	return 0;
}
static int cmp_long(const void *a, const void *b) {
	long x = *(const long *)a, y = *(const long *)b;
	return x < y ? -1 : x > y;
}
/* the candidate days of one month (MONTHLY, or one month of a YEARLY rule), sorted */
static int month_days(const RRule *r, int y, int m, int dflt_mday, long *out, int max) {
	int n = 0, len = month_len(y, m);
	long first = days_from_civil(y, m, 1);
	if (r->nmday) {
		for (int i = 0; i < r->nmday && n < max; i++) {
			int md = r->mday[i] > 0 ? r->mday[i] : len + 1 + r->mday[i];
			if (md >= 1 && md <= len) out[n++] = first + md - 1;
		}
		/* BYDAY with BYMONTHDAY: both must match */
		if (r->nday) {
			int k = 0;
			for (int i = 0; i < n; i++)
				for (int j = 0; j < r->nday; j++)
					if (wday(out[i]) == r->day_wd[j]) { out[k++] = out[i]; break; }
			n = k;
		}
	} else if (r->nday) {
		for (int j = 0; j < r->nday; j++) {
			if (r->day_n[j]) {
				long d = nth_wday(y, m, r->day_n[j], r->day_wd[j]);
				if (d >= 0 && n < max) out[n++] = d;
			} else
				for (long d = first + (r->day_wd[j] - wday(first) + 7) % 7; d < first + len && n < max; d += 7)
					out[n++] = d;
		}
	} else if (dflt_mday <= len) out[n++] = first + dflt_mday - 1;
	qsort(out, n, sizeof(long), cmp_long);
	int k = 0;   /* dedupe */
	for (int i = 0; i < n; i++)
		if (!k || out[k - 1] != out[i]) out[k++] = out[i];
	return k;
}

/* ---- expansion -------------------------------------------------------------------------------------- */
typedef struct {
	File *f;
	IcList *out;
	int cal;
	int64_t from, to;
} Ctx;

static int add_event(Ctx *c, const Raw *e, int64_t s, int64_t en, int allday) {
	if (en < s) en = s;
	if (!(en > c->from && s < c->to) && !(en == s && s >= c->from && s < c->to)) return 0;
	IcList *l = c->out;
	IcEvent *v = grow(l->v, &l->cap, l->n + 1, sizeof(IcEvent));
	if (!v) return -1;
	l->v = v;
	IcEvent *x = &l->v[l->n++];
	x->start = s, x->end = en, x->allday = allday, x->cal = c->cal;
	x->title = unescape(e->summary && *e->summary ? e->summary : "(No title)");
	x->loc = unescape(e->location);
	x->desc = strip_html(unescape(e->desc));
	x->uid = strdup(e->uid ? e->uid : "");
	return 1;
}

/* is (uid, instance start) replaced by a RECURRENCE-ID event? */
static int overridden(File *f, const Raw *m, const DT *inst, int64_t ep) {
	for (int i = 0; i < f->nev; i++) {
		const Raw *o = &f->ev[i];
		if (!o->rid.v || !o->uid || !m->uid || strcmp(o->uid, m->uid) != 0) continue;
		DT r;
		if (dt_of(f, &o->rid, NULL, &r) < 0) continue;
		if (inst->date ? r.days == inst->days : dt_epoch(&r) == ep) return 1;
	}
	return 0;
}
static int excluded(File *f, const Raw *m, const DT *inst, int64_t ep) {
	for (int i = 0; i < m->nex; i++) {
		const Val *v = &f->ex[m->ex0 + i];
		for (const char *p = v->v; p && *p;) {
			DT x;
			if (dt_of(f, v, p, &x) == 0 && (inst->date || x.date ? x.days == inst->days : dt_epoch(&x) == ep))
				return 1;
			p = strchr(p, ',');
			if (p) p++;
		}
	}
	return 0;
}

static int64_t inst_end(const DT *inst, int64_t ep, long dur, long wdur, long durdays) {
	if (inst->date) return local_epoch(inst->days + durdays, 0);
	if (wdur < 0) return ep + dur;
	DT e = *inst;
	long s = inst->secs + wdur;
	e.days += fdiv(s, 86400), e.secs = (int)(s - fdiv(s, 86400) * 86400);
	return dt_epoch(&e);
}

static void expand(Ctx *c, const Raw *e) {
	File *f = c->f;
	DT st, en;
	if (dt_of(f, &e->start, NULL, &st) < 0) return;
	int64_t s0 = dt_epoch(&st);
	/* duration: wall-clock seconds for timed events, days for all-day */
	long dur, wdur = -1;   /* wdur: in wall time, when DTEND is in DTSTART's zone */
	if (e->end.v && dt_of(f, &e->end, NULL, &en) == 0) {
		dur = st.date ? (en.days - st.days) * 86400 : (long)(dt_epoch(&en) - s0);
		if (!st.date && en.kind == st.kind && en.z == st.z) wdur = (en.days - st.days) * 86400 + en.secs - st.secs;
	} else if (e->duration) dur = parse_duration(e->duration);
	else dur = st.date ? 86400 : 0;
	if (dur < 0) dur = 0;
	long durdays = st.date ? dur / 86400 : 0;

	RRule r;
	if (!e->rrule || e->rid.v || parse_rrule(e->rrule, &r) < 0) {
		int64_t e0 = st.date ? local_epoch(st.days + durdays, 0) : s0 + dur;
		add_event(c, e, s0, e0, st.date);
		return;
	}

	int64_t until_ep = 0;
	if (r.has_until && !r.until_date) {
		DT u = r.until;
		if (u.kind == K_LOCAL && st.kind == K_ZONE) u.kind = K_ZONE, u.z = st.z;
		until_ep = dt_epoch(&u);
	}
	int y0, m0, d0;
	civil_from_days(st.days, &y0, &m0, &d0);
	long span = dur / 86400 + 2;   /* instances starting this many days before the window may reach into it */
	long from_day = (long)fdiv(c->from, 86400) - span - 1;
	/* DTSTART is an instance even when it doesn't fit the rule (then it isn't
	 * counted for COUNT, like python-dateutil), but not past UNTIL */
	int count = 0;
	long cand[64];
	DT inst = st;
	if (r.has_until && (r.until_date ? st.days > r.until.days : s0 > until_ep)) return;
	if (st.days >= from_day && !excluded(f, e, &st, s0) && !overridden(f, e, &st, s0))
		add_event(c, e, s0, inst_end(&st, s0, dur, wdur, durdays), st.date);

	for (long k = 0, iter = 0; iter < 20000; k++, iter++) {
		int n = 0;
		if (r.freq == F_DAILY) {
			if (!r.count && k == 0 && from_day > st.days) k = (from_day - st.days) / r.interval;
			long d = st.days + k * r.interval;
			int y, m, dd;
			civil_from_days(d, &y, &m, &dd);
			int ok = has_mon(&r, m);
			if (ok && r.nday) {
				ok = 0;
				for (int j = 0; j < r.nday; j++) ok |= wday(d) == r.day_wd[j];
			}
			if (ok && r.nmday) {
				ok = 0;
				for (int j = 0; j < r.nmday; j++)
					ok |= r.mday[j] > 0 ? r.mday[j] == dd : month_len(y, m) + 1 + r.mday[j] == dd;
			}
			if (ok) cand[n++] = d;
		} else if (r.freq == F_WEEKLY) {
			long wk0 = st.days - (wday(st.days) - r.wkst + 7) % 7;   /* the first day of DTSTART's week */
			if (!r.count && k == 0 && from_day > wk0) k = (from_day - wk0) / 7 / r.interval;
			long ws = wk0 + k * 7 * r.interval;
			if (r.nday) {
				for (int j = 0; j < r.nday && n < 64; j++) cand[n++] = ws + (r.day_wd[j] - r.wkst + 7) % 7;
				qsort(cand, n, sizeof(long), cmp_long);
			} else cand[n++] = ws + (wday(st.days) - r.wkst + 7) % 7;
			if (r.nmon) {
				int kk = 0;
				for (int i = 0; i < n; i++) {
					int y, m, dd;
					civil_from_days(cand[i], &y, &m, &dd);
					if (has_mon(&r, m)) cand[kk++] = cand[i];
				}
				n = kk;
			}
		} else if (r.freq == F_MONTHLY) {
			long mi = (long)(m0 - 1) + k * r.interval;
			int y = y0 + (int)(mi / 12), m = (int)(mi % 12) + 1;
			if (has_mon(&r, m)) n = month_days(&r, y, m, d0, cand, 64);
		} else {   /* YEARLY */
			int y = y0 + (int)(k * r.interval);
			if (r.nmon) {
				for (int i = 0; i < r.nmon && n < 60; i++) {
					n += month_days(&r, y, r.mon[i], d0, cand + n, 64 - n);
				}
				qsort(cand, n, sizeof(long), cmp_long);
			} else if (r.nday && !r.nmday) {   /* nth weekday of the year (rare) */
				long first = days_from_civil(y, 1, 1), last = days_from_civil(y, 12, 31);
				for (int j = 0; j < r.nday && n < 64; j++) {
					int nn = r.day_n[j], wd = r.day_wd[j];
					if (nn > 0) cand[n++] = first + (wd - wday(first) + 7) % 7 + 7 * (nn - 1);
					else if (nn < 0) cand[n++] = last - (wday(last) - wd + 7) % 7 + 7 * (nn + 1);
				}
				qsort(cand, n, sizeof(long), cmp_long);
			} else {
				n = month_days(&r, y, m0, d0, cand, 64);
			}
		}

		int past_end = 0;
		for (int i = 0; i < n; i++) {
			if (cand[i] < st.days) continue;
			if (cand[i] == st.days) { count++; continue; }   /* DTSTART, done above */
			inst.days = cand[i];
			int64_t ep = dt_epoch(&inst);
			if (r.has_until) {
				if (r.until_date ? inst.days > r.until.days : ep > until_ep) { past_end = 1; break; }
			}
			if (r.count && count >= r.count) { past_end = 1; break; }
			count++;
			if (ep >= c->to) { past_end = 1; break; }
			if (cand[i] < from_day) continue;
			if (excluded(f, e, &inst, ep) || overridden(f, e, &inst, ep)) continue;
			add_event(c, e, ep, inst_end(&inst, ep, dur, wdur, durdays), st.date);
		}
		if (past_end) break;
		/* a monthly/yearly rule that never matches (e.g. Feb 30) mustn't spin forever */
		if (r.freq >= F_MONTHLY && y0 + (k * r.interval) / (r.freq == F_MONTHLY ? 12 : 1) > 2200) break;
	}
}

/* ---- VTIMEZONE → Zone ------------------------------------------------------------------------------------- */
static int parse_offset(const char *s) {   /* -0800, +0530, +053000 */
	int sign = *s == '-' ? -1 : 1;
	if (*s == '-' || *s == '+') s++;
	int h = 0, m = 0, sec = 0;
	sscanf(s, "%2d%2d%2d", &h, &m, &sec);
	return sign * (h * 3600 + m * 60 + sec);
}
typedef struct { int is_dst, off; const char *dtstart, *rrule; } ZComp;
static void zone_add_comp(Zone *z, const ZComp *c) {
	DT t;
	if (!c->dtstart || parse_dt(c->dtstart, &t) < 0) return;
	long *since = c->is_dst ? &z->dst_since : &z->std_since;
	if (t.days < *since) return;   /* an older definition */
	*since = t.days;
	int y, m, d;
	civil_from_days(t.days, &y, &m, &d);
	Rule rl = {m, 0, 0, t.secs};
	int ok = 0;
	RRule r;
	if (c->rrule && parse_rrule(c->rrule, &r) == 0 && r.freq == F_YEARLY && r.nday) {
		if (r.nmon) rl.month = r.mon[0];
		rl.n = r.day_n[0] ? r.day_n[0] : 1, rl.wd = r.day_wd[0];
		/* a rule that ended (UNTIL in the past) is history, not now */
		ok = !(r.has_until && r.until.days < (long)(time(NULL) / 86400));
	}
	if (c->is_dst) z->dst = c->off, z->to_dst = rl, z->dst_rule = ok;
	else z->std = c->off, z->to_std = rl, z->std_rule = ok;
}
/* in force now: DST rules on both sides, unless a newer fixed STANDARD ended DST */
static void zone_finish(Zone *z) {
	z->has_dst = z->std_rule && z->dst_rule && z->dst_since > -1000000;
	if (!z->std_rule && z->std_since >= z->dst_since) z->has_dst = 0;
	if (z->std_since <= -1000000) z->std = z->dst;   /* DAYLIGHT only: odd, use it */
}

/* a line of a VTIMEZONE (BEGIN:VTIMEZONE starts one): its zones go into F */
typedef struct { int in_tz, in_zc; ZComp zc; Zone z; } TzScan;
static void tz_line(TzScan *s, File *f, const char *name, const char *v) {
	if (!strcmp(name, "BEGIN")) {
		if (!strcmp(v, "VTIMEZONE")) { s->in_tz = 1; memset(&s->z, 0, sizeof(s->z)); s->z.std_since = s->z.dst_since = -1000000; }
		else if (s->in_tz && (!strcmp(v, "STANDARD") || !strcmp(v, "DAYLIGHT"))) {
			s->in_zc = 1;
			memset(&s->zc, 0, sizeof(s->zc));
			s->zc.is_dst = !strcmp(v, "DAYLIGHT");
		}
	} else if (!strcmp(name, "END")) {
		if (s->in_zc) {
			zone_add_comp(&s->z, &s->zc);
			s->in_zc = 0;
		} else if (s->in_tz && !strcmp(v, "VTIMEZONE")) {
			s->in_tz = 0;
			zone_finish(&s->z);
			if (s->z.id[0]) {
				Zone *z = realloc(f->zones, (size_t)(f->nz + 1) * sizeof(Zone));
				if (z) f->zones = z, f->zones[f->nz++] = s->z;
			}
		}
	} else if (s->in_zc) {
		if (!strcmp(name, "TZOFFSETTO")) s->zc.off = parse_offset(v);
		else if (!strcmp(name, "DTSTART")) s->zc.dtstart = v;
		else if (!strcmp(name, "RRULE")) s->zc.rrule = v;
	} else if (s->in_tz) {
		if (!strcmp(name, "TZID")) snprintf(s->z.id, sizeof(s->z.id), "%s", v);
	}
}
static int is_vcalendar(const char *buf) {   /* (a UTF-8 BOM before it is fine) */
	return buf && (!strncmp(buf, "BEGIN:VCALENDAR", 15) || !strncmp(buf, "\xEF\xBB\xBF" "BEGIN:VCALENDAR", 18));
}

/* ---- the parse ---------------------------------------------------------------------------------------- */
int ical_parse(char *buf, int cal, int64_t from, int64_t to, IcList *out) {
	if (!is_vcalendar(buf)) return -1;
	char *end = unfold(buf);
	File f = {0};
	int in_ev = 0, depth_other = 0;
	Raw cur;
	TzScan tz = {0};

	for (char *line = buf; line < end;) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = 0;
		char *next = nl ? nl + 1 : end;
		char *params, *v = split_prop(line, &params);
		if (!v) { line = next; continue; }

		if (!strcmp(line, "BEGIN")) {
			if (in_ev || tz.in_zc) depth_other++;   /* VALARM inside an event */
			else if (!strcmp(v, "VEVENT")) { in_ev = 1; memset(&cur, 0, sizeof(cur)); cur.ex0 = f.nex; }
			else tz_line(&tz, &f, line, v);
		} else if (!strcmp(line, "END")) {
			if (depth_other) depth_other--;
			else if (in_ev && !strcmp(v, "VEVENT")) {
				in_ev = 0;
				Raw *ev = grow(f.ev, &f.cap, f.nev + 1, sizeof(Raw));
				if (ev) f.ev = ev, f.ev[f.nev++] = cur;
			} else tz_line(&tz, &f, line, v);
		} else if (depth_other) {
			/* inside VALARM: ignore */
		} else if (in_ev) {
			if (!strcmp(line, "UID")) cur.uid = v;
			else if (!strcmp(line, "SUMMARY")) cur.summary = v;
			else if (!strcmp(line, "LOCATION")) cur.location = v;
			else if (!strcmp(line, "DESCRIPTION")) cur.desc = v;
			else if (!strcmp(line, "RRULE")) cur.rrule = v;
			else if (!strcmp(line, "STATUS")) cur.status = v;
			else if (!strcmp(line, "DURATION")) cur.duration = v;
			else if (!strcmp(line, "DTSTART")) { cur.start = val_of(params, v); }
			else if (!strcmp(line, "DTEND")) { cur.end = val_of(params, v); }
			else if (!strcmp(line, "RECURRENCE-ID")) { cur.rid = val_of(params, v); }
			else if (!strcmp(line, "EXDATE")) {
				Val *ex = grow(f.ex, &f.excap, f.nex + 1, sizeof(Val));
				if (ex) {
					f.ex = ex;
					f.ex[f.nex++] = val_of(params, v);
					cur.nex++;
				}
			}
		} else tz_line(&tz, &f, line, v);
		line = next;
	}

	Ctx c = {&f, out, cal, from, to};
	int before = out->n;
	for (int i = 0; i < f.nev; i++) {
		Raw *e = &f.ev[i];
		if (!e->start.v) continue;
		if (e->status && !strcasecmp(e->status, "CANCELLED")) continue;
		expand(&c, e);
	}
	free(f.ev), free(f.ex), free(f.zones);
	return out->n - before;
}

static int cmp_ev(const void *a, const void *b) {
	const IcEvent *x = a, *y = b;
	if (x->start != y->start) return x->start < y->start ? -1 : 1;
	if (x->allday != y->allday) return y->allday - x->allday;
	if (x->end != y->end) return x->end < y->end ? -1 : 1;
	return strcmp(x->title, y->title);
}
void ical_sort(IcList *l) { qsort(l->v, l->n, sizeof(IcEvent), cmp_ev); }
void ical_free(IcList *l) {
	for (int i = 0; i < l->n; i++) free(l->v[i].title), free(l->v[i].loc), free(l->v[i].desc), free(l->v[i].uid);
	free(l->v);
	l->v = NULL, l->n = l->cap = 0;
}
