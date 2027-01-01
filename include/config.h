#pragma once
// ============================================================
// User configuration. Fill in your Wi-Fi before flashing.
// Never commit this file with real credentials / API keys to a
// public repo.
// ============================================================
#define WIFI_SSID "YOUR_WIFI_NAME"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// ---- Weather location (Hong Kong Observatory open data) ----
// HKO_STATION_NAME must match a "place" value in the HKO current
// weather API exactly, e.g. "Hong Kong Observatory", "King's Park",
// "Sha Tin", "Tai Po", "Tuen Mun", "Sai Kung" (check the API output
// for the full list):
// https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=rhrread&lang=en
#define HKO_STATION_NAME "Hong Kong Observatory"

// ---- Display orientation (v3) ----
// The CO5300 panel cannot rotate 90 degrees in hardware (its MADCTL
// register only flips axes), so v3 rotates/mirrors the picture in
// software before sending it to the panel. Change these two numbers
// and reflash if the text is not upright on your unit:
//   DISPLAY_ROTATION: 0, 1, 2 or 3 = rotate clockwise 0/90/180/270 deg
//   DISPLAY_MIRROR:   0 = normal, 1 = mirror left-right (before rotation)
// Default ROTATION 2 / MIRROR 1 is confirmed upright on the
// reference unit. If text is upright but mirrored,
// flip DISPLAY_MIRROR.
// If text is sideways, step DISPLAY_ROTATION by 1 (wrap 3 -> 0).
#define DISPLAY_ROTATION 2
#define DISPLAY_MIRROR 1

// ---- AMOLED burn-in protection (v5) ----
// Brightness is a percentage 0-100 (panel command, no backlight pin).
#define BRIGHTNESS_NORMAL_PCT 60   // normal daytime brightness
#define BRIGHTNESS_DIM_PCT    30   // after DIM_AFTER_SEC with no touch
#define BRIGHTNESS_NIGHT_PCT  15   // night wake: dim lunar page only
#define DIM_AFTER_SEC         120  // dim after 2 min idle
#define OFF_AFTER_SEC         300  // screen off after 5 min idle
// Night mode (HKT): screen stays off; tap/pick up shows dim lunar
// page only, then auto off after NIGHT_WAKE_SEC. Set start=end to
// disable night mode.
#define NIGHT_START_HOUR      0    // 00:00
#define NIGHT_END_HOUR        7    // 07:00
#define NIGHT_WAKE_SEC        30
// Pixel shift: whole image moves a few pixels every interval so
// static text does not burn into the same AMOLED pixels.
#define PIXEL_SHIFT_PX        4
#define PIXEL_SHIFT_SEC       60
// Motion wake via QMI8658 IMU: pick up / move the board to wake.
// Threshold is acceleration change in g; raise it if desk vibration
// wakes the screen, lower it if pick-up does not wake.
#define MOTION_WAKE_ENABLE    1
#define MOTION_THRESHOLD_G    0.30

// ---- Finnhub real-time overlay (v7, optional, OFF by default) ----
// US symbols only. Get a free key at finnhub.io, paste it below and
// set FINNHUB_ENABLE 1. The key stays in this local file: do not
// share/commit config.h after filling it in. With the key empty the
// feature is fully inactive and Yahoo polling is used as before.
#define FINNHUB_ENABLE 0
#define FINNHUB_API_KEY ""

// ---- Refresh intervals / battery (v7.1) ----
// Weather: HKO updates temperature/humidity hourly (published
// ~HH:02) and forecast/icon ~HH:45, so page 1 fetches only at
// HH:03 and HH:46 while it is on screen (max 2/hour). Entering
// page 1 fetches once if data is older than the last slot.
// Adjust the two minutes if HKO timing changes.
#define WEATHER_FETCH_MIN_1 3
#define WEATHER_FETCH_MIN_2 46
#define WEATHER_FALLBACK_MIN 15 // TTL if wall clock not synced yet
#define BUS_REFRESH_SEC     60  // bus page, only while visible
#define STOCK_REFRESH_SEC   20  // stock page, only while visible
// Wi-Fi modem sleep between fetches: 1 = on (battery), 0 = off
// (set 0 if your router drops the connection while sleeping).
#define WIFI_MODEM_SLEEP    1

// ---- Power saving (v7.2) ----
// Battery lasted ~2 days: screen off did not mean CPU asleep.
// Set either switch to 0 to restore v7.1 behaviour if unstable.
// Light sleep: screen off -> esp_light_sleep, wake on touch INT
// (GPIO11, active low) or timer every POWER_SAVE_WAKE_MS to poll
// IMU motion + check night-mode end. Timer wake guarantees the
// board can never sleep forever even if touch wake misbehaves.
#define POWER_SAVE_LIGHT_SLEEP 1
#define POWER_SAVE_WAKE_MS     500  // timer wake interval, screen off
#define POWER_SAVE_BOOT_GRACE_SEC 30 // no light sleep after boot (flashing/monitor)
// Downclock CPU to 80MHz (Wi-Fi minimum) while screen dim/off,
// restore full speed on wake.
#define POWER_SAVE_DOWNCLOCK   1
// IMU motion poll interval while screen on (screen off uses
// POWER_SAVE_WAKE_MS). Touch I2C is read on INT, during a touch,
// or at this fallback interval in case INT is missed.
#define IMU_POLL_MS            200
#define TOUCH_FALLBACK_POLL_MS 100

// ---- Physical page button (v7.3) ----
// Short-press the KEY button (the custom-function button, GPIO18,
// active low, pulled up) to change page 1 -> 2 -> 3 -> 1. Touch
// no longer changes page; it only operates EDIT/chips/keypad and
// wakes the screen. Screen off: first press wakes only, second
// press changes page. Keypad open: press cancels the keypad.
// Do NOT use PWR (long press powers the board off) or BOOT (held
// at power-on = download mode). If your board revision has no KEY
// button, PAGE_BUTTON_GPIO 0 (BOOT) works at runtime after boot,
// but never hold it while powering on / resetting.
// Set PAGE_BUTTON_ENABLE 0 to disable (page then only auto-returns
// from bus page; not recommended).
#define PAGE_BUTTON_ENABLE 1
#define PAGE_BUTTON_GPIO 18
#define PAGE_BUTTON_ACTIVE_LOW 1
#define PAGE_BUTTON_DEBOUNCE_MS 30
