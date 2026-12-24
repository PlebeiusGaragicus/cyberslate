/*
 * nightshift.c — Night Shift: when the night is, and what the slate does in it.
 *
 *   The hours: Off · Sunset to sunrise (for a place; NOAA sunrise equation, solar centre 0.833° below the horizon) ·
 *   Custom (from / to; 21:00 to 06:00 unless set, and Custom unless a mode is set).
 *   In them (docs/device-contract.md): the light awake is never under 1, the warmth is the night's own if one is set,
 *   and a dark standby that is moved is lit at 1. All three are cyberslate-powerd's to do: this file says when the
 *   night is and with what warmth (os_light_night; nightshift_tick, once a minute; told again every 5, and at once to
 *   a daemon started since). Dark mode is switched at the night's start and end only if its own switch is on; then a
 *   manual toggle in between holds until the next boundary (`applied`).
 *   config/nightshift.conf: mode=off|sun|time, from=MIN, to=MIN (minutes after midnight, local), loc=LAT,LON,
 *   warmth=0..10 (absent: the day's), dark=0|1, applied=0|1. Settings › Night Shift (app_nightshift.c) sets them.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "cyberslate.h"
#include "nightshift.h"

static const char *NS_ID[] = {"off", "sun", "time"};

/* ---- the settings ------------------------------------------------------------------------------------------------- */
static void conf(char *p, size_t n) { cfg_path(p, n, "nightshift.conf"); }
int ns_mode(void) {
	char p[600], v[16] = "";
	conf(p, sizeof(p)), cfg_get(p, "mode", v, sizeof(v));
	return !strcmp(v, "sun") ? NS_SUN : !strcmp(v, "off") ? NS_OFF : NS_TIME;
}
int ns_warmth(void) {   /* the night's warmth 0..10, or -1: the day's */
	char p[600], v[16] = "";
	conf(p, sizeof(p));
	if (!cfg_get(p, "warmth", v, sizeof(v)) || !v[0]) return -1;
	int w = atoi(v);
	return w >= 0 && w <= 10 ? w : -1;
}
int ns_dark(void) {
	char p[600];
	conf(p, sizeof(p));
	return cfg_int(p, "dark", 0) != 0;
}
static int ns_min(const char *k, int def) {
	char p[600], v[16] = "";
	conf(p, sizeof(p));
	if (!cfg_get(p, k, v, sizeof(v))) return def;
	int m = atoi(v);
	return m >= 0 && m < 1440 ? m : def;
}
int ns_loc(double *lat, double *lon) {   /* 1: a location is set */
	char p[600], v[64] = "";
	conf(p, sizeof(p));
	return cfg_get(p, "loc", v, sizeof(v)) && sscanf(v, "%lf,%lf", lat, lon) == 2 && fabs(*lat) <= 90 && fabs(*lon) <= 180;
}
int ns_from(void) { return ns_min("from", 21 * 60); }
int ns_to(void) { return ns_min("to", 6 * 60); }
static void ns_set(const char *k, const char *v) {
	char p[600];
	conf(p, sizeof(p)), cfg_set(p, k, v);
}

/* ---- the sun (the sunrise equation: en.wikipedia.org/wiki/Sunrise_equation) -------------------------------------- */
#define RAD (M_PI / 180)
static int sun_times(time_t t, double lat, double lon, time_t *rise, time_t *set) {   /* 1: both; 0: no sunset that day */
	double jd = t / 86400.0 + 2440587.5, n = ceil(jd - 2451545.0 + 0.0008 - 0.5);   /* (the day around T's noon) */
	double js = n - lon / 360, m = fmod(357.5291 + 0.98560028 * js, 360);
	double c = 1.9148 * sin(m * RAD) + 0.02 * sin(2 * m * RAD) + 0.0003 * sin(3 * m * RAD);
	double l = fmod(m + c + 180 + 102.9372, 360);
	double jt = 2451545.0 + js + 0.0053 * sin(m * RAD) - 0.0069 * sin(2 * l * RAD);
	double sd = sin(l * RAD) * sin(23.4397 * RAD), cd = cos(asin(sd));
	double cw = (sin(-0.833 * RAD) - sin(lat * RAD) * sd) / (cos(lat * RAD) * cd);
	if (cw < -1 || cw > 1) return 0;
	double w = acos(cw) / RAD;
	*rise = (time_t)((jt - w / 360 - 2440587.5) * 86400), *set = (time_t)((jt + w / 360 - 2440587.5) * 86400);
	return 1;
}
static time_t local_noon(time_t t) {
	struct tm tm;
	localtime_r(&t, &tm);
	tm.tm_hour = 12, tm.tm_min = 0, tm.tm_sec = 0, tm.tm_isdst = -1;
	return mktime(&tm);
}
int ns_sun(time_t now, double lat, double lon, time_t *rise, time_t *set) { return sun_times(local_noon(now), lat, lon, rise, set); }

/* is it night at NOW? -1: there are no hours (Off; Sunset without a location) */
static int want_night(time_t now) {
	int mode = ns_mode();
	if (mode == NS_OFF) return -1;
	if (mode == NS_SUN) {
		double lat, lon;
		time_t r, s;
		if (!ns_loc(&lat, &lon)) return -1;
		if (!ns_sun(now, lat, lon, &r, &s)) {   /* (polar: the sun's height at noon says) */
			double jd = now / 86400.0 + 2440587.5, d = asin(sin(23.4397 * RAD) * sin((280.46 + 0.9856474 * (jd - 2451545)) * RAD));
			return (lat > 0) != (d > 0);
		}
		return now < r || now >= s;
	}
	struct tm tm;
	localtime_r(&now, &tm);
	int m = tm.tm_hour * 60 + tm.tm_min, from = ns_from(), to = ns_to();
	return from < to ? m >= from && m < to : m >= from || m < to;
}

/* The daemon told whether it is night, and with what warmth; dark mode switched at a boundary, if its switch is on.
 * FORCE: a setting changed. Otherwise at a change, and every 5 minutes. */
static int night_told = -1, warm_told = -2;
static long told_min;
static void night_tell(int force) {
	time_t now = time(NULL);
	int w = want_night(now), on = w == 1, warm = on ? ns_warmth() : -1;
	if (force || on != night_told || warm != warm_told || now / 60 - told_min >= 5) {
		os_light_night(on, warm);
		if (on != night_told) logm("night shift: the night's hours %s", on ? "now" : "over, or none");
		night_told = on, warm_told = warm, told_min = now / 60;
	}
	if (w < 0 || !ns_dark()) return;
	char p[600], v[8] = "";
	conf(p, sizeof(p)), cfg_get(p, "applied", v, sizeof(v));
	if (v[0] && atoi(v) == w) return;
	ns_set("applied", w ? "1" : "0");
	if (ui_dark_get() == w) return;
	logm("night shift: dark mode %s", w ? "on" : "off");
	ui_dark_set(w);
}
void nightshift_tick(void) {   /* (prog_tick) once a minute */
	static long last_min = -1;
	time_t now = time(NULL);
	if (now / 60 == last_min) return;
	last_min = now / 60;
	night_tell(0);
}

/* ---- a setting changed: written, and said to the daemon at once ---------------------------------------------------- */
void nightshift_tick_now(void) { night_tell(1); }
static void again(void) { ns_set("applied", ""); }   /* (dark mode is set as the hours want it, whatever it was by hand) */
void ns_mode_set(int mode) {
	ns_set("mode", NS_ID[mode]), again();
	logm("night shift: %s", NS_ID[mode]);
	nightshift_tick_now();
}
void ns_loc_set(double lat, double lon) {
	char b[64];
	snprintf(b, sizeof(b), "%.4f,%.4f", lat, lon);
	ns_set("loc", b), again();
	nightshift_tick_now();
}
static void min_set(const char *k, int m) {
	char b[16];
	snprintf(b, sizeof(b), "%d", (m + 1440) % 1440);
	ns_set(k, b), again();
	nightshift_tick_now();
}
void ns_from_set(int m) { min_set("from", m); }
void ns_to_set(int m) { min_set("to", m); }
void ns_warmth_set(int w) {
	char b[16] = "";
	if (w > 10) w = 10;
	if (w >= 0) snprintf(b, sizeof(b), "%d", w);
	ns_set("warmth", b);
	logm("night shift: warmth at night %s", w >= 0 ? b : "as by day");
	nightshift_tick_now();
}
void ns_dark_set(int on) {
	ns_set("dark", on ? "1" : "0"), again();
	logm("night shift: dark mode at night %s", on ? "on" : "off");
	nightshift_tick_now();
}
