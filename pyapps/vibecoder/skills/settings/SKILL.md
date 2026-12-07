---
name: settings
description: Giving the app settings the user can change (a choice of a few values, an on/off switch, a number, a date such as a birthday, a line of text such as a name). Read this when the app needs options, preferences or modes that are kept.
---
# Settings

Declare them; write no settings screen. The slate draws an app's settings on the app's page (the user holds the app's
tile on the home screen) and keeps their values.

```python
import kit

class ClockSettings(kit.Settings):
    hours: int = kit.Choice("Clock", [12, 24], default=12, names=["12-hour", "24-hour"], heading="Time")
    seconds: bool = kit.Switch("Show seconds", default=False)

    def changed(self, key: str, value) -> None:    # optional: the user changed one while the app is open
        self.app.redraw()

class Clock(kit.App):
    id = "clock"
    home = Home
    settings = ClockSettings       # then, in any screen: self.app.settings.hours (an int), self.app.settings.seconds (a bool)
```

- `kit.Choice(label, values, default=…, names=None, heading="", note="")`: one of a few values (2 to 5), drawn as a
  pill. `values` are numbers or texts; `names` are what the pill shows for them.
- `kit.Switch(label, default=False, heading="", note="")`: on or off.
- `kit.Number(label, default, lo, hi, step=1, heading="", note="")`: a number from lo to hi, drawn as − value +,
  each tap one step. An int when all four numbers are ints. For a few dozen steps at most (an age, a goal, a count).
- `kit.Date(label, default="", heading="", note="")`: a date, kept as "YYYY-MM-DD" text; `""` until the user sets it.
  Its row opens a month to pick the day from, with a year at a step, so a birthday is quick. In code:
  `datetime.date.fromisoformat(self.app.settings.born)` once it isn't `""`.
- `kit.Text(label, default="", heading="", note="")`: one line the user types (a name, a town). `note` is shown under
  its row and over the field: say there what to type.
- A setting with no value yet (`""`): the app must still draw. Show what it can and one plain line that says where to
  set it: "Hold this app's tile on the home screen and set your birthday."
- Read a value: `self.app.settings.NAME`. Set one from code: `self.app.settings.NAME = value` (kept at once).
- Tell the user where they are in your final answer: "Hold the app's tile for its settings."
- A value the user changes often while using the app (which page, which mode right now) is NOT a setting: put a
  control on the screen for it (`d.segmented_pill`) and keep it in a file in `self.app.data`.

A full example: /examples/blockclock/main.py (class BitcoinSettings).
