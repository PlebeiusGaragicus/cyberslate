/*
 * ical.h — a small iCalendar (RFC 5545) reader for the Agenda app: the events
 * of one .ics file that overlap a time window, with repeating events expanded.
 *
 * Handles what Google Calendar's "secret address" feeds contain: folded lines,
 * escaped text, DTSTART/DTEND/DURATION as UTC, floating, TZID (from the file's
 * VTIMEZONE blocks; there is no zoneinfo on the Kindle) or all-day dates,
 * RRULE (FREQ DAILY/WEEKLY/MONTHLY/YEARLY with INTERVAL, COUNT, UNTIL, BYDAY,
 * BYMONTHDAY, BYMONTH, WKST), EXDATE, RECURRENCE-ID overrides and cancelled
 * events. Floating times and dates are in the local zone (env TZ).
 * (The To-do's VTODOs are its own since 2026-11-29: pyapps/todo/caldav.py.)
 */
#ifndef KAPPS_ICAL_H
#define KAPPS_ICAL_H
#include <stdint.h>

typedef struct {
	int64_t start, end;   /* epoch seconds; all-day: local midnights, end exclusive */
	int allday, cal;
	char *title, *loc, *desc;   /* owned; desc has HTML tags stripped */
	char *uid;                  /* owned: its UID ("" if none; the same for every instance of a series) */
} IcEvent;

typedef struct {
	IcEvent *v;
	int n, cap;
} IcList;

/* Parse BUF (NUL-terminated, modified in place) and append calendar CAL's
 * events that overlap [from, to) to OUT. Returns the number added, -1 if BUF
 * isn't an iCalendar file. */
int ical_parse(char *buf, int cal, int64_t from, int64_t to, IcList *out);
void ical_sort(IcList *l);   /* by start; all-day first on equal starts */
void ical_free(IcList *l);

/* local midnight of the day containing T, and N days later (DST-safe) */
int64_t ical_day_start(int64_t t, int ndays);

#endif
