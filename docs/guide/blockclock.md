# Bitcoin

A Block Clock: Bitcoin's newest block height, its price in dollars, how many sats a dollar buys, and the price's
past years as a black mountain filling the bottom of the screen. Opened from the **Bitcoin** tile in Apps.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## The screen

From the top down:

- **✕** closes it, back to Apps.
- A line saying when the numbers are from (**Updated 9:41 AM**; another day's has its date), or what is happening:
  **Updating…**, **Connecting to Wi-Fi…**, **Couldn't update · retrying**, **No data yet**.
- **Refresh** fetches the numbers now.
- The block height, large, in white digits with a heavy black outline.
- The price, with a small gap for the thousands instead of a comma: **$83 210**.
- How many sats one dollar buys: **1202**, the sats symbol, **/ $1**.
- The mountain: the price day by day over the last years, the price now at its right edge. No axes, no labels.

The numbers come from mempool.space over the internet. These pictures can't reach it, so the numbers in them are
invented. Before anything has been fetched, **Block Clock** shows in grey where the numbers go, and the top line says
what it is waiting for.

<img src="img/blockclock-open.png" width="268">

## What it does by itself

- It opens at once with the last numbers it fetched; the Kindle keeps them.
- When those are more than five hours old, it asks for Wi-Fi, fetches the height and price once connected, and does
  the same again every five hours it stays open. A failed fetch tries again twenty seconds later.
- The price history behind the mountain is a bigger download and comes at most once a week.

## A day's price

Hold a finger on the mountain: the big price becomes that day's, and the sats line becomes its date, with how long
ago it was under it (**2 years, 3 months ago**; **Now** at the right edge). A thin line above the mountain marks the
day. Slide to move along it; lift your finger and the price now comes back.

## How many years

<img src="img/blockclock-page.png" width="268">

Hold the **Bitcoin** tile in Apps and tap **Settings**. **PRICE CHART** sets how many years the mountain shows, 1 to 8;
four until you change it. A longer span than the Kindle has fetches the history again the next time Bitcoin opens.

## As the sleep screen

[Screensaver](screensaver.md) can show the Block Clock while the Kindle sleeps: the last numbers fetched, and when
they're from, without ✕ or **Refresh**.

<img src="img/blockclock-sleep.png" width="268">

While it's the sleep screen, the Kindle wakes when Apps › Utilities › Sync › **Updates while asleep** says
(at midnight, or at midnight, 6 AM, noon and 6 PM), joins Wi-Fi, fetches the height and the price, draws the screen
again and goes back to sleep. **Off** leaves the numbers it went to sleep with.
