---
name: dates
description: Dates and days. Asking the user for a date, today's date, days until or since a day, a birthday, a countdown, an age, a streak, a month or year grid. Read this when the app asks for a date or counts days.
---
# Dates

Use Python's `datetime.date`. On the slate `datetime.date.today()` is the user's own day (local time).

```python
import datetime

today = datetime.date.today()
day = datetime.date.fromisoformat("2027-04-03")     # a kept date back as a date
kept = day.isoformat()                               # "2027-04-03": how every date is kept in a file
n = (day - today).days                               # days from today: 0 today, 5 in five days, -5 five days ago
```

- Keep a date as its text, "YYYY-MM-DD", never as a number or a date object in JSON.
- Words for a count: `0` "Today", `1` "Tomorrow" / "1 day to go", `-1` "Yesterday" / "1 day since". Write "1 day", not "1 days".
- A date for the eye: `self.app.date_label("2027-04-03")` gives the slate's own short form ("Today", "Friday",
  "Fri, Oct 31", "Apr 3, 2027"). Your own: `"%s %d, %d" % (day.strftime("%B"), day.day, day.year)` ("April 3, 2027").
  Do not use `%-d` or `%e` in strftime.
- Each year again (a birthday): the next one is `day.replace(year=today.year)`, or the year after if that is past.
  Feb 29 has no day in most years: catch `ValueError` and use Feb 28.
- Months between two dates: `(b.year - a.year) * 12 + (b.month - a.month)`, less one if `b.day < a.day`.

## Asking for a date

A month pops up over your screen; the day tapped comes back as an input of type "date".

```python
class NewDay(kit.KitScreen):
    name = "new_day"

    def enter(self) -> None:
        self.day = ""                                    # "": not picked yet

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("New day", "Save", HOT_SAVE)
        d.button(HOT_DATE, MARGIN, 300, DW - 2 * MARGIN, 90, self.app.date_label(self.day) if self.day else "Pick the date")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_DATE: self.app.datepick(self.day)   # opens at that month ("": this month)

    def other(self, e: Ev) -> None:
        if e.type == "date":                             # the month closed
            self.day = e.data["ymd"]                     # the day tapped; unchanged if the user cancelled
            self.app.redraw(RD_FAST)
```

- `self.app.datepick(ymd, allow_none=False, years=False)`. `years=True` adds « » that step a whole year: use it when
  the date may be years away (a birthday, a wedding day, an anniversary). `allow_none=True` adds "No date": then
  `e.data["ymd"]` may be `""`.
- A name AND a date for one thing: one screen with the name's editor (skill "typing") and a date button under it, or
  the name first and the date on the next screen. The keyboard covers the screen below y = 600: put the date button
  above that.
- The ONE date the whole app is about (the user's birthday, a due date) is a setting, not a screen of yours:
  `kit.Date` (skill "settings").
- A check has no user: your screen must draw with no date picked yet, and say what to do.

## A screen that shows today

It is drawn when it opens and when something asks. Left open past midnight it would show yesterday: give it
`ticks = True` and in `tick()` call `self.app.redraw(RD_FAST)` only when `datetime.date.today()` is no longer the day
it last drew.
