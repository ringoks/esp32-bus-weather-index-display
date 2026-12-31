#pragma once
// ============================================================
// User configuration. Fill in your Wi-Fi before flashing.
// Never commit this file with real credentials to a public repo.
// ============================================================
#define WIFI_SSID "YOUR_WIFI_NAME"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// ---- Weather location (Hong Kong Observatory open data) ----
// WEATHER_LOCATION_LABEL is shown small at the bottom of page 1
// (when there is no weather warning).
// HKO_STATION_NAME must match a "place" value in the HKO current
// weather API exactly, e.g. "Hong Kong Observatory", "King's Park",
// "Sha Tin", "Tai Po", "Tuen Mun", "Sai Kung" (check the API output
// for the full list):
// https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=rhrread&lang=en
#define WEATHER_LOCATION_LABEL "Hong Kong"
#define HKO_STATION_NAME "Hong Kong Observatory"

// ---- Display orientation ----
// The CO5300 panel cannot rotate 90 degrees in hardware (its MADCTL
// register only flips axes), so the picture is rotated/mirrored in
// software before it is sent to the panel. If the text is not upright
// on your unit, change these two numbers and reflash:
//   DISPLAY_ROTATION: 0, 1, 2 or 3 = rotate clockwise 0/90/180/270 deg
//   DISPLAY_MIRROR:   0 = normal, 1 = mirror left-right (before rotation)
// Sideways text: step DISPLAY_ROTATION by 1 (wrap 3 -> 0).
// Upright but mirrored text: flip DISPLAY_MIRROR.
#define DISPLAY_ROTATION 2
#define DISPLAY_MIRROR 1

// ---- AMOLED burn-in protection ----
// Brightness is a percentage 0-100 (panel command, no backlight pin).
#define BRIGHTNESS_NORMAL_PCT 60   // normal daytime brightness
#define BRIGHTNESS_DIM_PCT    30   // after DIM_AFTER_SEC with no touch
#define BRIGHTNESS_NIGHT_PCT  15   // night wake: dim lunar page only
#define DIM_AFTER_SEC         120  // dim after 2 min idle
#define OFF_AFTER_SEC         300  // screen off after 5 min idle
// Night mode (HKT): screen stays off; tap/pick up shows the dim lunar
// page only, then auto-off after NIGHT_WAKE_SEC. Set start=end to
// disable night mode.
#define NIGHT_START_HOUR      0    // 00:00
#define NIGHT_END_HOUR        7    // 07:00
#define NIGHT_WAKE_SEC        30
// Pixel shift: the whole image moves a few pixels every interval so
// static text does not burn into the same AMOLED pixels.
#define PIXEL_SHIFT_PX        4
#define PIXEL_SHIFT_SEC       60
// Motion wake via the QMI8658 IMU: pick up / move the board to wake.
// Threshold is acceleration change in g; raise it if desk vibration
// wakes the screen, lower it if pick-up does not wake.
#define MOTION_WAKE_ENABLE    1
#define MOTION_THRESHOLD_G    0.30
