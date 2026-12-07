/**
 * add-event.gs: the Kindle Basic 2024's Calendar adds events to ONE Google calendar through this, and
 * changes and deletes its Basil events. Every event it makes is Basil; it changes or deletes only
 * Basil events that don't repeat (any made Basil, also in Google Calendar: the user's choice), never
 * another colour; the only thing it reads out is the list of Basil events' IDs (no titles), so the
 * Kindle knows which events get Edit: Google's iCal feed has no colours.
 * (The repo keeps this copy with placeholders. The filled-in copy is never committed.)
 *
 * Set it up once, in your own Google account:
 *   1. script.google.com → New project. Replace the editor's contents with this file (CALENDAR_ID
 *      and TOKEN filled in). Name the project, e.g. "Kindle: add events". Save.
 *   2. Deploy → New deployment → the gear → Web app. Execute as: Me. Who has access: Anyone. Deploy.
 *   3. Authorize access → your account → "Google hasn't verified this app" → Advanced →
 *      Go to … (unsafe) → Allow. (It is your own script. Google asks for your calendars because it
 *      has no permission for just one; the code below only ever touches CALENDAR_ID.) A brand-new
 *      project can fail here with "Error 401: invalid_client" for a few minutes: wait, try again.
 *   4. Copy the Web app URL (ends in /exec). It goes in the Kindle's config/add-event.env as URL=.
 * After changing the code: Deploy → Manage deployments → the pencil → Version: New version → Deploy
 * (the URL stays the same). Turn it off: Manage deployments → Archive (or delete the project). A new
 * TOKEN locks out the old one.
 *
 * The Kindle POSTs JSON (no Content-Type header: curl would carry it onto the redirect, and Google
 * refuses that):
 *   add:    {"token", "title", "notes", WHEN}
 *   change: {"token", "id": the event's iCalUID, "set": {any of "title", "notes", WHEN}}
 *   delete: {"token", "id", "action": "delete"} → {"ok": true, "deleted": true}
 *   basil:  {"token", "action": "basil"} → {"ok": true, "ids": [the iCalUIDs of the Basil events
 *           from 60 days ago to 400 days ahead, repeating ones left out]}
 *   WHEN:   "start" + "end" (epoch seconds), or "allday": true + "date" + "end_date" (YYYY-MM-DD,
 *           the end exclusive: a one-day event ends the next day)
 * Answer: {"ok": true, "id"} or {"ok": false, "error"}.
 */

const CALENDAR_ID = 'PASTE-CALENDAR-ID';   // Google Calendar → Settings → the calendar → Calendar ID
const TOKEN = 'PASTE-TOKEN';               // the same as TOKEN= on the Kindle (at least 32 characters)
const BASIL = '10';                        // Google Calendar's event colour 10: Basil

function doPost(e) {
  let req;
  try {
    req = JSON.parse(e.postData.contents);
  } catch (err) {
    return reply({ok: false, error: 'bad request'});
  }
  if (!req || typeof req.token !== 'string' || TOKEN.length < 32 || req.token !== TOKEN) {
    return reply({ok: false, error: 'wrong token'});
  }
  try {
    const cal = CalendarApp.getCalendarById(CALENDAR_ID);
    if (!cal) return reply({ok: false, error: 'calendar not found'});
    if (req.action === 'basil') return basilIds(cal);
    if (req.action === 'delete') return remove(cal, req);
    return req.id ? change(cal, req) : add(cal, req);
  } catch (err) {
    return reply({ok: false, error: String((err && err.message) || err).slice(0, 200)});
  }
}

function add(cal, req) {
  const title = cleanTitle(req.title);
  if (!title) return reply({ok: false, error: 'no title'});
  const when = parseWhen(cal, req);
  if (when.error) return reply({ok: false, error: when.error});
  const opts = {description: String(req.notes || '').slice(0, 5000)};
  let ev;
  if (!when.allday) ev = cal.createEvent(title, when.start, when.end, opts);
  else if (when.days === 1) ev = cal.createAllDayEvent(title, when.start, opts);
  else ev = cal.createAllDayEvent(title, when.start, when.end, opts);
  ev.setColor(BASIL);
  return reply({ok: true, id: ev.getId()});
}

function change(cal, req) {
  const ev = cal.getEventById(String(req.id));
  if (!ev || ev.getColor() !== BASIL || ev.isRecurringEvent()) {
    return reply({ok: false, error: 'only Basil events can be changed'});
  }
  const set = req.set || {};
  // everything is checked before anything changes
  let title = null, when = null;
  if ('title' in set) {
    title = cleanTitle(set.title);
    if (!title) return reply({ok: false, error: 'no title'});
  }
  if ('allday' in set || 'start' in set) {
    when = parseWhen(cal, set);
    if (when.error) return reply({ok: false, error: when.error});
  }
  if (title !== null) ev.setTitle(title);
  if ('notes' in set) ev.setDescription(String(set.notes || '').slice(0, 5000));
  if (when && !when.allday) ev.setTime(when.start, when.end);
  else if (when && when.days === 1) ev.setAllDayDate(when.start);
  else if (when) ev.setAllDayDates(when.start, when.end);
  return reply({ok: true, id: ev.getId()});
}

function remove(cal, req) {
  const ev = cal.getEventById(String(req.id || ''));
  if (!ev || ev.getColor() !== BASIL || ev.isRecurringEvent()) {
    return reply({ok: false, error: 'only Basil events can be deleted'});
  }
  ev.deleteEvent();
  return reply({ok: true, deleted: true});
}

function basilIds(cal) {
  const DAY = 86400000, now = Date.now(), ids = {};
  cal.getEvents(new Date(now - 60 * DAY), new Date(now + 400 * DAY)).forEach(function (ev) {
    if (ev.getColor() === BASIL && !ev.isRecurringEvent()) ids[ev.getId()] = true;
  });
  return reply({ok: true, ids: Object.keys(ids)});
}

function cleanTitle(t) {
  return String(t || '').trim().slice(0, 500);
}

function parseWhen(cal, r) {
  const DAY = 86400000;
  if (r.allday === true) {
    const ymd = /^\d{4}-\d{2}-\d{2}$/;
    if (!ymd.test(String(r.date)) || !ymd.test(String(r.end_date))) return {error: 'bad date'};
    const tz = cal.getTimeZone();
    const start = Utilities.parseDate(r.date, tz, 'yyyy-MM-dd');
    const end = Utilities.parseDate(r.end_date, tz, 'yyyy-MM-dd');
    const days = Math.round((end - start) / DAY);
    if (!(days >= 1 && days <= 31)) return {error: 'bad date'};
    return {allday: true, start: start, end: end, days: days};
  }
  const start = new Date(Number(r.start) * 1000), end = new Date(Number(r.end) * 1000);
  if (isNaN(start) || isNaN(end) || end <= start || end - start > 7 * DAY ||
      Math.abs(start - Date.now()) > 5 * 365 * DAY) {
    return {error: 'bad times'};
  }
  return {allday: false, start: start, end: end};
}

function reply(o) {
  return ContentService.createTextOutput(JSON.stringify(o)).setMimeType(ContentService.MimeType.JSON);
}
