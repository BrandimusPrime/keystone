# Keystone

![Keystone, on a made-up sample tape](screenshot.png)

Keystone is a signal desk. On a cron it walks every Databento market, then every trading pair and instrument, and writes whether to go long or short, how much, when, the time horizon, and how long to hold.

The window is a glass slab. Hyprland blurs the desktop through it. The accent and the corner radius follow Omarchy.

Under the title, a band reads the whole book by asset class: up, down, split, or quiet, and the strongest name. It falls in as glyphs, then types the line. A later pass only retypes that line. The chips still filter the cards. A class in the band filters the same way as its chip. The corner of a class opens the prints that were counted, each linked to its venue. The side is the count of those prints. The stock corner also lists Nasdaq's own dollar-volume board from that pass, with Nasdaq's last sale and percent, linked to Nasdaq. That board is not a signal and does not change the side. CME does not answer from this desk, so forex and futures do not grow a second board, and no price is filled in for them. Dex names are the DexScreener book. Refresh sits at the top right. It fetches the live book and that Nasdaq board, and lets the prints fall apart into pixels, then reform. It does not draw a price that was not in the fetch.

Keystone does not send orders.

## The signal

Each instrument keeps a window of hourly closes (`ohlcv-1h` by default). With at least eight finite, contiguous close-to-close returns at the configured bar interval and nonzero sample volatility, Keystone takes the t-statistic of the mean return. Gapped or zero-variance series are skipped: missing bars are not treated as equal-time returns, and a deterministic drift is not assigned fabricated confidence. Past the entry line the side is long or short, the size is a fraction of notional scaled by recent volatility and the hold, the entry is the next bar, the horizon is the lookback, and the length is the hold. The hold is capped at three days. Each row names the product, the listing venue, the account that can trade it, and the session. The header keeps the hold, the lookback, and the long/short split. A name with no drift is listed once under the book. The row drops off when that length has passed.

The check is local. The open window wakes every minute, scores on this machine, and does not call a model. `keystone cron install` is the same check for when the window is closed.

This is a drift rule.

## Live data

Set `DATABENTO_API_KEY`. The live gateway authenticates with a CRAM challenge, so the key never goes on the wire. One pass is one market. The first pass asks for every instrument. Later passes page the names it heard, 500 at a time. The socket runs off the window: the newest bar replaces the one already queued, and a full book drops new names instead of stalling. A venue that sends nothing is skipped.

Without a key, the open window leaves listed markets empty. It does not fill in a sample price. DexScreener is fetched live, on the minute and from Refresh. The picture above is an offscreen sample, labeled as such, so the layout can be seen without a key. With a key, forex on this feed is the CME currency futures: 6EZ6 is EUR/USD, 6BZ6 is GBP/USD, 6AZ6 is AUD/USD, and 6JZ6 is JPY/USD, quoted in dollars per foreign unit. Spot FX is not on this feed. Press 4 to show only those. Futures name CME Globex and a futures account. Stocks name Nasdaq or US equities and a stock account.

DexScreener is a separate check on the same minute, with no key and no model call. It reads the public pair snapshot for tokens that are boosted or profiled. The side is the sign of the six-hour change, and the strength is that percent, not a t-statistic. The venue is the chain and the platform is the DEX. Liquidity and 24-hour volume are shown instead of a position size. A boost is paid placement, not a rank. Press 7. The rows are not turned into bars, and they are not passed through the drift rule.

Under the overview, a band reads the Federal Reserve H.6 stock of US money: the M2 level, the change over the last month, the change over the last year, and five seasonally adjusted pockets (currency, demand deposits, other liquid deposits, small time deposits, and retail money funds). Each pocket shows the month change, which the bar draws, and the change over the year. The month changes in those pockets add to the change in M2, apart from rounding. H.6 leaves IRA and Keogh accounts out of M2, so the levels do not add up to M2. The band is the stock of money. It is not a map of where a trade's dollars went, and it is absent from the offscreen sample picture. It loads when the window opens and on Refresh, then at most every six hours.

With a key, the walk is every instrument on CME Globex, Nasdaq, Nasdaq BX, the US equity feeds, and OPRA. ICE and Eurex are named when those datasets appear. The desk does not walk cash Treasuries, credit, a volatility index, spot FX, a spot crypto exchange, or stock listings outside the US. Rates futures, energies other than the named crude root, metals other than gold, and CME crypto futures show up as futures when Globex is scanned. They are not their own class. Options are in that walk and have no asset chip. Without a key, none of those listed venues are on screen.

## Desk file

`~/.config/keystone/desk.json`, or `KEYSTONE_DESK`. A missing file uses the defaults and is not created for you.

| Field | Default |
| --- | --- |
| `cron` | `*/1 * * * *` |
| `schema` | `ohlcv-1h` |
| `notional` | `10000` |
| `riskFraction` | `0.01` |
| `entryZ` | `1` |
| `horizonBars` | `48` |
| `holdBars` | `16` |
| `chunk` | `500` |
| `seriesCap` | `8192` |

Forty-eight hourly bars is a two-day lookback. Sixteen bars is a sixteen-hour hold. The hold is never longer than three days. The cron still fires every minute, on this machine.

An optional `markets` list limits the walk. Signals, the cursor, and the heard names live in `~/.local/share/keystone`. A lock file keeps two scans from running at once.

## Keys

| Key | Action |
| --- | --- |
| Space, R, Refresh | Scan now |
| 1–3 | All, Long, Short |
| 4–6 | Forex, futures, stocks |
| 7 | DexScreener |
| 0 | Clear that filter |
| Left, Right | Previous or next market |
| ? | Shortcuts |
| Q | Quit |

## Commands

`keystone` opens the desk and starts the loop. `keystone show` prints the last signals as JSON and exits 1 when that file is missing or unreadable. `keystone scan` runs one market/instrument slice. `keystone cron` prints the desk cadence. `keystone cron install` installs a user systemd timer; it wakes every minute, then the paper runner gates the scan against the configured desk cron. The timer is not installed for you.

```sh
keystone show --json
keystone cron
```

`--file` is the desk file. `--state` is the state directory. `--json` is accepted so another tool can ask for the machine-readable desk. The command always prints JSON.

The open window loops on its own. The timer is for when the window is closed. Both honor the lock.

## Research workflow

The repository runner keeps cron scans and their paper record together:

```sh
./bin/keystone-research cron --desk ~/.config/keystone/desk.json --state ~/.local/share/keystone
./bin/keystone-research scan --desk ~/.config/keystone/desk.json --state ~/.local/share/keystone
./bin/keystone-research review --state ~/.local/share/keystone
./bin/keystone-research gaps --desk ~/.config/keystone/desk.json --state ~/.local/share/keystone
```

`cron` prints a user-crontab line using the desk's five-field cadence; it does not edit your crontab. `scan` invokes the existing one-slice, read-only scanner, appends a run plus signal observations to `paper-signals.jsonl`, and updates `paper-book.json` for the scanned market only after a successful run. The book file is a local scored-signal projection, not an exchange order book. `review` summarizes UTC-day scan health, slice coverage, current unexpired rows, and strongest scores. `gaps` reads that same paper log against the desk cron and lists scheduled minutes with no successful scan in the slot. A failed run does not cover a minute. The cron clock is the local clock the scan gate already uses, or the clock of `--as-of`; it is not review's UTC day. The log records signal observations only: it does not simulate fills or calculate P&L. No orders, exchange credentials, or remote alert endpoints are used.

For the source-backed operating notes and known limits, see `docs/research-workflow.md`.

## Build

```sh
./bin/build
./bin/test
./bin/install
```
