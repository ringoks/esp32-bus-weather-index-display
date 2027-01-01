# ESP32 Bus / Weather / Index Display

**Device: Waveshare ESP32-S3-Touch-AMOLED-2.16** — 480×480 AMOLED
touch display (ESP32-S3R8, CO5300 QSPI panel, CST9220 capacitive
touch, QMI8658 IMU, 8MB PSRAM).

A three-page desk display for this board: Chinese lunar calendar +
weather, Hong Kong bus/minibus departures, and stock/index quotes.
Built with Muse.

**Version 7.3.1.** Short-press the physical **KEY button** (the
custom-function button, GPIO18) to change page 1 → 2 → 3 → 1.
Touch never changes page — on a 2.16-inch screen fingers miss small
targets, so touch is only for in-page functions (stock EDIT/chips/
keypad) and waking the screen. Do not use PWR (long press powers
off) or BOOT (held at power-on = download mode) for page change.
Dots at the bottom show the current page; the bus page returns to
page 1 after 60 seconds idle (the stock page stays).

![Page 1: Chinese lunar calendar and weather](docs/page1-preview.svg)

*Page 1 preview (sample weather values).*

- **Page 1 (default) — Chinese lunar page with clock:** weekday +
  ganzhi year (e.g. 丙午年）, Gregorian date + HH:MM clock, big lunar
  date (e.g. 農曆冬月廿四）, and a reserved line that only shows
  今日節日 (festival today, red), 今日初一/今日十五 (yellow), or
  今日/明日節氣 (solar term today/tomorrow) — blank on ordinary
  days, so the layout never jumps. Hong Kong Observatory weather:
  Chinese condition text above a drawn sun/cloud/rain/thunder/fog
  icon, temperature, humidity, tomorrow's forecast, and warning
  message if any. The weather station is set in `include/config.h`
  (default: Hong Kong Observatory). Weather is fetched only at
  HH:03 and HH:46, matching HKO's hourly update times.
- **Page 2:** next KMB / green minibus departure times for up to 5
  routes, shown as **HH:MM**. Next departure big in green, following
  two smaller in white. Routes are set in `include/routes.h`.
  Refreshes every 60s while visible.
- **Page 3:** one selected stock/index with a Yahoo intraday chart
  (1-minute bars), big price and % change vs previous close. Tap
  **EDIT** to type a code on the on-device keypad (letters, digits,
  `.` `^` `-` `=`); up to 6 codes are saved on the device (NVS,
  survive reboot) and switched by tapping the chips at the bottom.
  `include/stocks.h` only provides first-boot defaults. Polls Yahoo
  every 20s while visible. Optional Finnhub real-time overlay for
  plain US tickers (green **RT** marker): set `FINNHUB_ENABLE 1`
  and paste your own free key in `include/config.h` — off by
  default, and the key must never be committed/shared. Indices
  (^IXIC, ^SOX) and HK symbols use Yahoo.

Only the page on screen runs: inactive pages do no network fetches
and no redraws. Page data is cached and fetched in a background
task, so page changes are instant and never blocked by the network.
While the screen is off nothing fetches, the CPU light-sleeps
(waking on touch, KEY button, motion poll or timer) and runs at
80MHz when dim/off — see power settings in `include/config.h`,
each switchable off if your router/board misbehaves.

## Example routes

The shipped `include/routes.h` contains **example routes for Sai Kung
town centre** (92, 299X, 99, 94 from Sai Kung Bus Terminus) — an area
with no MTR station, where buses are the main public transport.
Replace them with your own routes and boarding stop; the file explains
how to find the stop sequence, direction and green-minibus route id
from the Hong Kong open-data APIs.

## Lunar calendar, solar terms and Chinese font

Lunar conversion is done offline on-device with the standard
1900–2100 lunar table (verified e.g. 2026-12-31 = 農曆十一月廿三，
2027-02-06 = 正月初一）. Solar terms （節氣） use the standard
approximate formula (verified 冬至 2026-12-22, 小寒 2027-01-05);
in rare years a solar term can be off by one day.

Chinese glyphs are a subset bitmap font in `include/cn_font.h`
(subset at 32px/48px, generated from Noto Sans CJK Bold
HK) — only the characters page 1 uses, to keep the firmware
small. If you add new Chinese text to page 1, the font must be
regenerated to include the new characters, otherwise they will
not render.

## Hardware

- **Waveshare ESP32-S3-Touch-AMOLED-2.16** (ESP32-S3R8, 480×480
  CO5300 QSPI AMOLED, CST9220 capacitive touch, QMI8658 IMU,
  8MB PSRAM)
- USB-C data cable
- 2.4GHz Wi-Fi

Note: some units report 8MB flash, so `platformio.ini` is set to
8MB / `default_8MB.csv`. The firmware is about 1.3MB, so this is
plenty either way.

## Configure

1. `include/config.h` — fill in `WIFI_SSID` / `WIFI_PASSWORD`.
   **Never commit real credentials to a public repository.**
   Also set `HKO_STATION_NAME` (must match a `place` value in the
   HKO current weather API exactly).
2. `include/routes.h` — your bus/minibus routes (see the comments in
   that file), plus `BUS_PAGE_TITLE` for the top of page 2.
3. `include/stocks.h` — first-boot default symbols only; codes
   entered on the device (EDIT keypad) are saved in NVS and take
   over. Symbols are Yahoo Finance symbols; indices start with `^`
   (typed as-is on the keypad). Optional: Finnhub real-time overlay
   in `include/config.h` (`FINNHUB_ENABLE`, `FINNHUB_API_KEY`).

### Display orientation

The CO5300 panel cannot rotate 90° in hardware, so the picture is
rotated/mirrored in software. If the text is not upright on your
unit, change two numbers in `include/config.h` and reflash:

- `DISPLAY_ROTATION` 0–3 = rotate clockwise 0/90/180/270°.
  Sideways text: step it by 1 (wrap 3 → 0).
- `DISPLAY_MIRROR` 0/1 = mirror left-right.
  Upright but mirrored text: flip this.

## AMOLED burn-in protection

Static bright text can burn into an AMOLED over months, so the
firmware includes, all adjustable in `include/config.h`:

| Setting | Default | Meaning |
|---|---|---|
| `BRIGHTNESS_NORMAL_PCT` | 60 | normal brightness % |
| `BRIGHTNESS_DIM_PCT` | 30 | dimmed brightness % |
| `BRIGHTNESS_NIGHT_PCT` | 15 | night wake brightness % |
| `DIM_AFTER_SEC` | 120 | dim after 2 min no touch |
| `OFF_AFTER_SEC` | 300 | screen off after 5 min idle |
| `NIGHT_START_HOUR` / `NIGHT_END_HOUR` | 0 / 7 | night mode 00:00–07:00 HKT (start=end disables) |
| `NIGHT_WAKE_SEC` | 30 | night wake auto-off after 30s |
| `PIXEL_SHIFT_PX` / `PIXEL_SHIFT_SEC` | 4 / 60 | image shifts a few px every 60s |
| `MOTION_WAKE_ENABLE` | 1 | pick-up wake via QMI8658 IMU |
| `MOTION_THRESHOLD_G` | 0.30 | motion sensitivity (raise if desk vibration wakes it) |

Wake behaviour:

- Screen dim/off: **tap** or **KEY button** wakes. The first tap /
  press only wakes; it does not change page.
- **Pick up / move** the board wakes it too (IMU). If the IMU fails
  to start, it logs to serial and falls back to touch only.
- **Night (00:00–07:00):** screen stays off. Tap/pick-up shows the
  dim lunar page only, then auto-off after 30s.
- While off: no redraws and no network fetches; the CPU
  light-sleeps between 500ms timer wakes (motion/night-end check)
  and downclocks to 80MHz when dim/off. On wake, the page shows
  cached data instantly and refreshes if stale.

## Build and flash

Install [PlatformIO](https://platformio.org/), plug in the board, then:

```bash
cd esp32-bus-weather-index-display
pio run -t upload
```

Add `--upload-port <PORT>` if PlatformIO picks the wrong port
(e.g. `--upload-port /dev/cu.usbmodem21201` on macOS). The first build
downloads the ESP32 toolchain and libraries and can take several
minutes. If upload fails to connect: hold BOOT, tap RESET, release
BOOT, and run the command again.

Serial monitor (optional):

```bash
pio device monitor --baud 115200
```

## Data sources

- Hong Kong Observatory open data (`data.weather.gov.hk`)
- KMB ETA API (`data.etabus.gov.hk`)
- Green minibus ETA API (`data.etagmb.gov.hk`)
- Yahoo Finance chart API for stock/index prices and intraday chart
  (can be delayed; does not move when the market is closed)
- Optional Finnhub WebSocket real-time trades for plain US tickers
  (your own free API key, off by default)

"no service" means no upcoming ETA was returned for that route.
Page 1 is in Traditional Chinese; pages 2–3 use English/ASCII.

## License

MIT — see [LICENSE](LICENSE).

Built with Muse.
