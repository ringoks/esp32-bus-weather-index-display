// ESP32 Bus / Weather / Index Display (v6)
// 3 swipeable pages for Waveshare ESP32-S3-Touch-AMOLED-2.16.
// Page 1 (default): Chinese lunar calendar page (no clock) - lunar
//   date with 初一/十五 highlighted, festival today, current/next
//   solar term, plus Hong Kong Observatory weather (station set in
//   config.h) with a drawn sun/cloud/rain/thunder/fog icon, Chinese
//   condition text, temperature, humidity, tomorrow forecast and
//   warning if any. Lunar conversion is offline on-device
//   (1900-2100 table); solar terms use the standard approximate
//   formula (rare years can be off by one day). Chinese glyphs are
//   a subset bitmap font (include/cn_font.h, only the characters
//   page 1 uses).
// Page 2: KMB / green minibus departures (routes set in routes.h)
// Page 3: stock / index quotes (symbols set in stocks.h)
// Burn-in protection (auto dim/off, touch+motion wake, pixel shift,
// night mode; settings in config.h). Night wake shows the dim lunar
// page. Time is used internally for night mode and the date, it is
// just not displayed on page 1.
// Software rotation+mirror (CO5300 MADCTL cannot rotate 90 deg):
// pages render into a canvas, then a mirror/rotate transform
// (DISPLAY_ROTATION / DISPLAY_MIRROR in config.h) is applied while
// blitting to the panel. Smooth U8g2 fonts.
// Touch: CST9220 via SensorLib (SDA15 SCL14 RST40 INT11, Waveshare docs).
// Swipe left/right or tap left/right half to change page; auto-return
// to page 1 after 60s idle.
// Each page's data is cached for 60s. Switching page redraws instantly
// from cache; a stale page fetches in a background FreeRTOS task
// (core 0) so touch polling is never blocked by HTTPS.
// Inactive pages stay suspended: no fetches until switched to.
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <U8g2lib.h>
#include <esp_heap_caps.h>
#include <Wire.h>
#include <TouchDrv.hpp>
#include <SensorQMI8658.hpp>
#include <time.h>
#include "config.h"
#include "routes.h"
#include "stocks.h"
#include "cn_font.h"

#define LCD_SDIO0 4
#define LCD_SDIO1 5
#define LCD_SDIO2 6
#define LCD_SDIO3 7
#define LCD_SCLK 38
#define LCD_CS 12
#define LCD_RESET 39
#define IIC_SDA 15
#define IIC_SCL 14
#define TP_RST 40
#define TP_INT 11

Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *gfx = new Arduino_CO5300(bus, LCD_RESET, 0, 480, 480, 0, 0, 0, 0);
Arduino_Canvas *canvas = new Arduino_Canvas(480, 480, gfx);
Arduino_GFX *d = gfx; // draw target: canvas if allocated, else panel direct
bool canvasOk = false;
uint16_t *rotBuf = nullptr;
int page = 0; // 0 weather, 1 bus, 2 index
TouchDrvCST92xx touch;
bool touchOk = false;
SensorQMI8658 imu;
bool imuOk = false;
uint16_t *shiftBuf = nullptr;

// ---- burn-in protection state (v5, settings in config.h) ----
enum ScreenState { SCR_ON, SCR_DIM, SCR_OFF };
ScreenState screenState = SCR_ON;
unsigned long lastActivityMs = 0; // last touch / motion wake
bool wakeSwallowTouch = false;    // first tap wakes only, no page change
int shiftStep = 0;
unsigned long lastShiftMs = 0;
float imuBase[3] = {0, 0, 0};
bool imuBaseSet = false;
unsigned long lastImuMs = 0, lastMotionMs = 0;

bool isNight() {
  if (NIGHT_START_HOUR == NIGHT_END_HOUR) return false;
  struct tm t;
  if (!getLocalTime(&t, 10)) return false;
  int h = t.tm_hour;
  if (NIGHT_START_HOUR < NIGHT_END_HOUR)
    return h >= NIGHT_START_HOUR && h < NIGHT_END_HOUR;
  return h >= NIGHT_START_HOUR || h < NIGHT_END_HOUR;
}
void setBrightnessPct(int pct) {
  if (pct < 0) pct = 0; if (pct > 100) pct = 100;
  gfx->setBrightness((uint8_t)(pct * 255 / 100)); // CO5300 cmd 0x51
}
void screenOff() {
  if (screenState == SCR_OFF) return;
  screenState = SCR_OFF;
  gfx->displayOff();
  Serial.println("Screen off (burn-in protection)");
}
void draw(); // fwd
void requestFetchIfStale(int pg); // fwd
void wakeScreen(const char *why) {
  lastActivityMs = millis();
  bool wasOff = screenState == SCR_OFF;
  if (isNight()) {
    page = 0; // night wake: dim lunar page only
    screenState = SCR_DIM;
    if (wasOff) gfx->displayOn();
    setBrightnessPct(BRIGHTNESS_NIGHT_PCT);
  } else {
    screenState = SCR_ON;
    if (wasOff) gfx->displayOn();
    setBrightnessPct(BRIGHTNESS_NORMAL_PCT);
  }
  Serial.printf("Screen wake (%s)%s\n", why, isNight() ? " night" : "");
  draw();
  requestFetchIfStale(page);
}


unsigned long lastTouchMs = 0;
String statusMsg = "Starting...";

// ---- cached page data (60s cache, background fetch) ----
#define CACHE_MS 60000UL
struct WeatherData {
  float temp = -999; int hum = -1; int icon = 0;
  String warn = ""; int fcIcon = 0; int fcMin = 0, fcMax = 0; bool fcOk = false; bool ok = false;
};
WeatherData wx;
char routeTimes[5][3][6]; bool routeOk[5] = {false,false,false,false,false};
float idxPrice[3] = {0,0,0}, idxPct[3] = {0,0,0};
bool idxOk[3] = {false,false,false};
unsigned long pageFetchedAt[3] = {0,0,0}; // last fetch attempt, millis
bool pageHasData[3] = {false,false,false};
bool pageFetching[3] = {false,false,false};
String pageUpdated[3] = {"--:--", "--:--", "--:--"};
SemaphoreHandle_t dataMutex = nullptr;
TaskHandle_t fetchTaskHandle = nullptr;
volatile int requestedPage = -1;
volatile int fetchDonePage = -1;
volatile bool fetchDoneDirty = false;
// Page 3 symbols come from include/stocks.h (label/symbol/decimals).

String httpGet(const char *url) {
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http; http.setTimeout(8000);
  http.begin(client, url);
  http.addHeader("User-Agent", "Mozilla/5.0");
  String body;
  if (http.GET() == 200) body = http.getString();
  http.end();
  return body;
}

const char *iconText(int icon) { // HKO weather icon codes, main ones
  switch (icon) {
    case 50: return "Sunny"; case 51: return "Sunny periods";
    case 52: return "Sunny intervals"; case 53: return "Sunny periods, showers";
    case 54: return "Sunny intervals, showers"; case 60: return "Cloudy";
    case 61: return "Overcast"; case 62: return "Light rain";
    case 63: return "Rain"; case 64: return "Heavy rain";
    case 65: return "Thunderstorms"; case 70: return "Fine";
    case 71: return "Fine"; case 72: return "Fine";
    case 73: return "Fine"; case 74: return "Fine, showers";
    case 75: return "Fine, showers"; case 76: return "Mainly cloudy, showers";
    case 77: return "Mainly fine"; case 80: return "Windy";
    case 81: return "Dry"; case 82: return "Humid";
    case 83: return "Fog"; case 84: return "Mist";
    case 85: return "Haze"; case 90: return "Hot";
    case 91: return "Warm"; case 92: return "Cool";
    case 93: return "Cold";
    default: return "Weather";
  }
}

bool fetchWeather(WeatherData &out) {
  bool ok = false;
  String body = httpGet("https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=rhrread&lang=en");
  if (!body.isEmpty()) {
    JsonDocument doc;
    if (!deserializeJson(doc, body)) {
      for (JsonObject e : doc["temperature"]["data"].as<JsonArray>()) {
        if (strcmp(e["place"] | "", HKO_STATION_NAME) == 0) out.temp = e["value"] | -999.0f;
      }
      for (JsonObject e : doc["humidity"]["data"].as<JsonArray>()) out.hum = e["value"] | -1;
      out.icon = doc["icon"][0] | 0;
      out.warn = doc["warningMessage"] | "";
      out.ok = out.temp > -900;
      ok = out.ok;
    }
  }
  body = httpGet("https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=fnd&lang=en");
  if (!body.isEmpty()) {
    JsonDocument doc;
    if (!deserializeJson(doc, body)) {
      JsonObject f = doc["weatherForecast"][0];
      if (!f.isNull()) {
        out.fcMin = f["forecastMintemp"]["value"] | 0;
        out.fcMax = f["forecastMaxtemp"]["value"] | 0;
        out.fcIcon = f["ForecastIcon"] | 0;
        out.fcOk = true;
      }
    }
  }
  return ok;
}

int etaMinutes(const char *iso) {
  struct tm t{}; int y,mo,d,h,mi,s;
  if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y,&mo,&d,&h,&mi,&s) != 6) return -1;
  t.tm_year=y-1900; t.tm_mon=mo-1; t.tm_mday=d; t.tm_hour=h; t.tm_min=mi; t.tm_sec=s;
  long diff = (long)(mktime(&t) - time(nullptr));
  return diff < -60 ? -1 : (int)(diff / 60);
}

bool fetchRoute(int idx, char times[3][6], bool &okOut) {
  const RouteDef &r = ROUTE_DEFS[idx];
  okOut = false; times[0][0]=times[1][0]=times[2][0]=0;
  char url[128];
  if (r.op == OP_GMB) snprintf(url, sizeof(url), "https://data.etagmb.gov.hk/eta/route-stop/%ld/%d/%d", r.gmbRouteId, r.serviceOrDir, r.stopSeq);
  else snprintf(url, sizeof(url), "https://data.etabus.gov.hk/v1/transport/kmb/route-eta/%s/%d", r.routeCode, r.serviceOrDir);
  String body = httpGet(url);
  if (body.isEmpty()) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  int n = 0;
  if (r.op == OP_GMB) {
    JsonArray arr = doc["data"]["eta"].as<JsonArray>();
    for (JsonObject e : arr) if (n < 3) { int d = e["diff"] | -1; if (d < 0) continue;
      time_t tt = time(nullptr) + d * 60; struct tm tmv; localtime_r(&tt, &tmv);
      strftime(times[n++], 6, "%H:%M", &tmv); }
  } else {
    JsonArray arr = doc["data"].as<JsonArray>();
    for (JsonObject e : arr) {
      if ((e["seq"] | 0) == r.stopSeq && strcmp(e["dir"] | "", r.dir) == 0 && !e["eta"].isNull()) {
        const char *eta = e["eta"] | "";
        if (etaMinutes(eta) >= -1 && strlen(eta) >= 16 && n < 3) {
          memcpy(times[n], eta + 11, 5); times[n][5] = 0; n++;
        }
      }
    }
  }
  okOut = n > 0;
  return true;
}

bool fetchIndex(int i, float &price, float &pct) {
  char url[160];
  snprintf(url, sizeof(url),
           "https://query1.finance.yahoo.com/v8/finance/chart/%s?interval=1d&range=1d",
           STOCK_DEFS[i].symbol);
  String body = httpGet(url);
  if (body.isEmpty()) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  JsonObject meta = doc["chart"]["result"][0]["meta"];
  if (meta.isNull()) return false;
  price = meta["regularMarketPrice"] | 0.0f;
  float prev = meta["chartPreviousClose"] | 0.0f;
  pct = meta["regularMarketChangePercent"] | (prev > 0 ? (price-prev)/prev*100.0f : 0.0f);
  return price > 0;
}

// ---- drawing helpers (smooth U8g2 fonts, baseline cursor) ----
#define COL_WHITE 0xFFFF
#define COL_YELLOW 0xFFE0
#define COL_GREEN 0x07E0
#define COL_RED 0xF800
#define COL_CYAN 0x07FF
#define COL_GREY 0xC618
#define COL_DARKGREY 0x8410
#define MARGIN 28
#define RIGHT_EDGE 452

void textAt(int x, int baseline, const uint8_t *font, uint16_t color, const char *s) {
  d->setFont(font); d->setTextSize(1); d->setTextColor(color);
  d->setCursor(x, baseline); d->print(s);
}
void textRight(int rightX, int baseline, const uint8_t *font, uint16_t color, const char *s) {
  int16_t x1, y1; uint16_t w, h;
  d->setFont(font); d->setTextSize(1);
  d->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  textAt(rightX - (int)w, baseline, font, color, s);
}
void textCenter(int baseline, const uint8_t *font, uint16_t color, const char *s) {
  int16_t x1, y1; uint16_t w, h;
  d->setFont(font); d->setTextSize(1);
  d->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  textAt((480 - (int)w) / 2, baseline, font, color, s);
}

void drawDots() {
  for (int i = 0; i < 3; i++) {
    int cx = 216 + i * 24;
    if (i == page) d->fillCircle(cx, 464, 6, COL_WHITE);
    else d->drawCircle(cx, 464, 6, COL_DARKGREY);
  }
}

// ---- Chinese text (subset bitmap font, include/cn_font.h) ----
// cnAt draws UTF-8 Chinese at (x, topY); size 32 or 48. Returns width.
int cnWidth(const char *s, int size) {
  int n = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++)
    if ((*p & 0xC0) != 0x80) n++;
  return n * size;
}
int cnAt(int x, int topY, int size, uint16_t color, const char *s) {
  const CnGlyph *glyphs = size >= 48 ? CN_GLYPHS_48 : CN_GLYPHS_32;
  int count = size >= 48 ? CN_GLYPH_COUNT_48 : CN_GLYPH_COUNT_32;
  int cell = size >= 48 ? 48 : 32;
  int cx = x;
  const unsigned char *p = (const unsigned char *)s;
  while (*p) {
    uint32_t cp;
    if (*p < 0x80) { cp = *p; p += 1; }
    else if ((*p & 0xE0) == 0xC0) { cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
    else if ((*p & 0xF0) == 0xE0) { cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
    else { cp = 0; p += 4; }
    for (int i = 0; i < count; i++) {
      if (glyphs[i].cp == cp) {
        d->drawBitmap(cx, topY, glyphs[i].bits, cell, cell, color);
        break;
      }
    }
    cx += cell;
  }
  return cx - x;
}
void cnCenter(int topY, int size, uint16_t color, const char *s) {
  cnAt((480 - cnWidth(s, size)) / 2, topY, size, color, s);
}

// ---- Chinese lunar calendar (offline, 1900-2100 table) ----
// Standard lunarInfo encoding: low 4 bits = leap month (0 = none),
// bit 16 = leap month has 30 days, bits 15..4 = month 1..12 lengths
// (1 = 30 days, 0 = 29 days). Epoch: 1900-01-31 = lunar 1900-01-01.
// Verified: 2026-12-31 = 丙午年十一月廿三, 2027-02-06 = 正月初一,
// 2026-02-17 = 正月初一, 2025-07-25 = 閏六月初一.
static const uint32_t LUNAR_INFO[] = {
  0x04bd8,0x04ae0,0x0a570,0x054d5,0x0d260,0x0d950,0x16554,0x056a0,0x09ad0,0x055d2,
  0x04ae0,0x0a5b6,0x0a4d0,0x0d250,0x1d255,0x0b540,0x0d6a0,0x0ada2,0x095b0,0x14977,
  0x04970,0x0a4b0,0x0b4b5,0x06a50,0x06d40,0x1ab54,0x02b60,0x09570,0x052f2,0x04970,
  0x06566,0x0d4a0,0x0ea50,0x16a95,0x05ad0,0x02b60,0x186e3,0x092e0,0x1c8d7,0x0c950,
  0x0d4a0,0x1d8a6,0x0b550,0x056a0,0x1a5b4,0x025d0,0x092d0,0x0d2b2,0x0a950,0x0b557,
  0x06ca0,0x0b550,0x15355,0x04da0,0x0a5b0,0x14573,0x052b0,0x0a9a8,0x0e950,0x06aa0,
  0x0aea6,0x0ab50,0x04b60,0x0aae4,0x0a570,0x05260,0x0f263,0x0d950,0x05b57,0x056a0,
  0x096d0,0x04dd5,0x04ad0,0x0a4d0,0x0d4d4,0x0d250,0x0d558,0x0b540,0x0b6a0,0x195a6,
  0x095b0,0x049b0,0x0a974,0x0a4b0,0x0b27a,0x06a50,0x06d40,0x0af46,0x0ab60,0x09570,
  0x04af5,0x04970,0x064b0,0x074a3,0x0ea50,0x06b58,0x055c0,0x0ab60,0x096d5,0x092e0,
  0x0c960,0x0d954,0x0d4a0,0x0da50,0x07552,0x056a0,0x0abb7,0x025d0,0x092d0,0x0cab5,
  0x0a950,0x0b4a0,0x0baa4,0x0ad50,0x055d9,0x04ba0,0x0a5b0,0x15176,0x052b0,0x0a930,
  0x07954,0x06aa0,0x0ad50,0x05b52,0x04b60,0x0a6e6,0x0a4e0,0x0d260,0x0ea65,0x0d530,
  0x05aa0,0x076a3,0x096d0,0x04bd7,0x04ad0,0x0a4d0,0x1d0b6,0x0d250,0x0d520,0x0dd45,
  0x0b5a0,0x056d0,0x055b2,0x049b0,0x0a577,0x0a4b0,0x0aa50,0x1b255,0x06d20,0x0ada0,
  0x14b63,0x09370,0x049f8,0x04970,0x064b0,0x168a6,0x0ea50,0x06b20,0x1a6c4,0x0aae0,
  0x0a2e0,0x0d2e3,0x0c960,0x0d557,0x0d4a0,0x0da50,0x05d55,0x056a0,0x0a6d0,0x055d4,
  0x052d0,0x0a9b8,0x0a950,0x0b4a0,0x0b6a6,0x0ad50,0x055a0,0x0aba4,0x0a5b0,0x052b0,
  0x0b273,0x06930,0x07337,0x06aa0,0x0ad50,0x14b55,0x04b60,0x0a570,0x054e4,0x0d160,
  0x0e968,0x0d520,0x0daa0,0x16aa6,0x056d0,0x04ae0,0x0a9d4,0x0a2d0,0x0d150,0x0f252,
  0x0d520};
struct LunarDate { int year, month, day, monthLen; bool leap; };
int lunarLeapMonth(int y) { return LUNAR_INFO[y - 1900] & 0xF; }
int lunarLeapDays(int y) {
  return lunarLeapMonth(y) ? ((LUNAR_INFO[y - 1900] & 0x10000) ? 30 : 29) : 0;
}
int lunarMonthDays(int y, int m) {
  return (LUNAR_INFO[y - 1900] & (0x10000 >> m)) ? 30 : 29;
}
int lunarYearDays(int y) {
  int sum = 348;
  for (uint32_t i = 0x8000; i > 0x8; i >>= 1)
    if (LUNAR_INFO[y - 1900] & i) sum++;
  return sum + lunarLeapDays(y);
}
long daysFromCivil(int y, int m, int d) { // Howard Hinnant algorithm
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097L + (long)doe;
}
LunarDate toLunar(int y, int m, int d) {
  long off = daysFromCivil(y, m, d) - daysFromCivil(1900, 1, 31);
  int ly = 1900;
  while (ly < 2100 && off >= lunarYearDays(ly)) { off -= lunarYearDays(ly); ly++; }
  int leapM = lunarLeapMonth(ly);
  bool isLeap = false;
  int lm = 1, md = 29;
  while (lm <= 12) {
    if (leapM > 0 && lm == leapM + 1 && !isLeap) {
      isLeap = true; md = lunarLeapDays(ly);
    } else {
      md = lunarMonthDays(ly, lm);
    }
    if (off < md) break;
    off -= md;
    if (isLeap && lm == leapM + 1) isLeap = false;
    else lm++;
  }
  LunarDate r;
  r.year = ly;
  r.month = isLeap ? lm - 1 : lm; // leap month keeps previous month number
  r.day = (int)off + 1;
  r.monthLen = md;
  r.leap = isLeap;
  return r;
}
const char *CN_DIGIT[] = {"零","一","二","三","四","五","六","七","八","九","十"};
String lunarMonthName(const LunarDate &L) {
  static const char *names[] = {"正","二","三","四","五","六",
                                "七","八","九","十","冬","臘"};
  String s = L.leap ? "閏" : "";
  s += names[L.month - 1];
  s += "月";
  return s;
}
String lunarDayName(int day) {
  if (day <= 10) return String("初") + CN_DIGIT[day];
  if (day < 20) return String("十") + CN_DIGIT[day - 10];
  if (day == 20) return "二十";
  if (day < 30) return String("廿") + CN_DIGIT[day - 20];
  return "三十";
}
String ganzhiYear(int lunarYear) {
  static const char *gan[] = {"甲","乙","丙","丁","戊","己","庚","辛","壬","癸"};
  static const char *zhi[] = {"子","丑","寅","卯","辰","巳",
                              "午","未","申","酉","戌","亥"};
  int i = lunarYear - 4;
  return String(gan[((i % 10) + 10) % 10]) + zhi[((i % 12) + 12) % 12] + "年";
}

// ---- 24 solar terms (approximate formula, 21st-century constants) ----
// day = floor(Y*0.2422 + C) - floor((Y-1)/4), Y = year % 100.
// Verified: 冬至 2026-12-22, 小寒 2027-01-05, 清明 2026-04-05,
// 立春 2027-02-04. Rare years can be off by one day.
struct SolarTerm { const char *name; int month; float c; };
static const SolarTerm SOLAR_TERMS[24] = {
  {"小寒",1,5.4055},{"大寒",1,20.12},{"立春",2,3.87},{"雨水",2,18.73},
  {"驚蟄",3,5.63},{"春分",3,20.646},{"清明",4,4.81},{"穀雨",4,20.1},
  {"立夏",5,5.52},{"小滿",5,21.04},{"芒種",6,5.678},{"夏至",6,21.37},
  {"小暑",7,7.108},{"大暑",7,22.83},{"立秋",8,7.5},{"處暑",8,23.13},
  {"白露",9,7.646},{"秋分",9,23.042},{"寒露",10,8.318},{"霜降",10,23.438},
  {"立冬",11,7.438},{"小雪",11,22.36},{"大雪",12,7.18},{"冬至",12,21.94}};
int solarTermDay(int year, int idx) {
  int Y = year % 100;
  return (int)floorf(Y * 0.2422f + SOLAR_TERMS[idx].c) - (Y - 1) / 4;
}
// Current term (most recent) + next term with its date.
void solarTermInfo(int y, int m, int d, int &curIdx, int &nextIdx,
                   int &nextMonth, int &nextDay, bool &isTermToday) {
  long today = daysFromCivil(y, m, d);
  long bestPast = -1000000, bestFuture = 1000000;
  curIdx = 23; nextIdx = 0; nextMonth = 1; nextDay = 5; isTermToday = false;
  for (int yy = y - 1; yy <= y + 1; yy++) {
    for (int i = 0; i < 24; i++) {
      long t = daysFromCivil(yy, SOLAR_TERMS[i].month, solarTermDay(yy, i));
      if (t == today) { isTermToday = true; curIdx = i; }
      if (t <= today && t > bestPast) { bestPast = t; if (!isTermToday || t == today) curIdx = i; }
      if (t > today && t < bestFuture) {
        bestFuture = t; nextIdx = i;
        nextMonth = SOLAR_TERMS[i].month; nextDay = solarTermDay(yy, i);
      }
    }
  }
}

// Festival today, or "" if none. Lunar festivals + 清明/冬至.
String festivalToday(const LunarDate &L, int curTermIdx, bool isTermToday) {
  if (!L.leap) {
    if (L.month == 1 && L.day == 1) return "春節";
    if (L.month == 1 && L.day == 15) return "元宵";
    if (L.month == 5 && L.day == 5) return "端午";
    if (L.month == 7 && L.day == 7) return "七夕";
    if (L.month == 8 && L.day == 15) return "中秋";
    if (L.month == 9 && L.day == 9) return "重陽";
    if (L.month == 12 && L.day == 8) return "臘八";
    if (L.month == 12 && L.day == L.monthLen) return "除夕";
  }
  if (isTermToday && curTermIdx == 6) return "清明";
  if (isTermToday && curTermIdx == 23) return "冬至";
  return "";
}

const char *iconTextCn(int icon) { // HKO icon codes -> Chinese
  switch (icon) {
    case 50: return "晴天"; case 51: return "晴間多雲";
    case 52: return "晴間多雲"; case 53: return "晴有驟雨";
    case 54: return "晴有驟雨"; case 60: return "多雲";
    case 61: return "陰天"; case 62: return "微雨";
    case 63: return "有雨"; case 64: return "大雨";
    case 65: return "雷暴"; case 70: case 71: case 72: case 73:
      return "天晴";
    case 74: case 75: return "天晴有驟雨";
    case 76: return "多雲有驟雨"; case 77: return "大致天晴";
    case 80: return "大風"; case 81: return "乾燥";
    case 82: return "潮濕"; case 83: return "有霧";
    case 84: return "薄霧"; case 85: return "煙霞";
    case 90: return "炎熱"; case 91: return "溫暖";
    case 92: return "清涼"; case 93: return "寒冷";
    default: return "天氣";
  }
}

// Weather icon drawn with primitives in a ~110x90 box at (x, y).
void drawSun(int cx, int cy, int r, uint16_t col) {
  d->fillCircle(cx, cy, r, col);
  for (int i = 0; i < 8; i++) {
    float a = i * 3.14159265f / 4.0f;
    d->drawLine(cx + (int)((r + 5) * cosf(a)), cy + (int)((r + 5) * sinf(a)),
                cx + (int)((r + 15) * cosf(a)), cy + (int)((r + 15) * sinf(a)), col);
    d->drawLine(cx + 1 + (int)((r + 5) * cosf(a)), cy + (int)((r + 5) * sinf(a)),
                cx + 1 + (int)((r + 15) * cosf(a)), cy + (int)((r + 15) * sinf(a)), col);
  }
}
void drawCloud(int cx, int cy, uint16_t col) {
  d->fillCircle(cx - 26, cy + 8, 20, col);
  d->fillCircle(cx, cy - 8, 28, col);
  d->fillCircle(cx + 28, cy + 8, 20, col);
  d->fillRect(cx - 26, cy + 2, 54, 26, col);
}
void drawWeatherIcon(int icon, int x, int y) {
  int cx = x + 55, cy = y + 42;
  bool sun = icon == 50 || icon == 70 || icon == 71 || icon == 72 ||
             icon == 73 || icon == 77 || icon == 90 || icon == 91;
  bool sunCloud = icon == 51 || icon == 52;
  bool showers = icon == 53 || icon == 54 || icon == 74 || icon == 75 || icon == 76;
  bool rain = icon == 62 || icon == 63 || icon == 64;
  bool thunder = icon == 65;
  bool fog = icon == 83 || icon == 84 || icon == 85;
  if (sun) { drawSun(cx, cy, 26, icon == 90 ? COL_RED : COL_YELLOW); return; }
  if (sunCloud) { drawSun(cx - 24, cy - 18, 18, COL_YELLOW); drawCloud(cx + 8, cy + 12, COL_GREY); return; }
  if (fog) {
    drawCloud(cx, cy - 14, COL_DARKGREY);
    for (int i = 0; i < 3; i++)
      d->fillRect(cx - 42, cy + 22 + i * 13, 84, 5, COL_GREY);
    return;
  }
  drawCloud(cx, cy - (rain || thunder || showers ? 12 : 0),
            icon == 61 ? COL_DARKGREY : COL_GREY);
  if (showers) drawSun(cx - 38, cy - 30, 13, COL_YELLOW);
  if (rain || showers) {
    int n = icon == 64 ? 5 : 3;
    for (int i = 0; i < n; i++) {
      int rx = cx - 32 + i * 16;
      d->drawLine(rx, cy + 24, rx - 6, cy + 42, COL_CYAN);
      d->drawLine(rx + 1, cy + 24, rx - 5, cy + 42, COL_CYAN);
    }
  }
  if (thunder) {
    d->fillTriangle(cx + 4, cy + 14, cx - 12, cy + 44, cx + 2, cy + 44, COL_YELLOW);
    d->fillTriangle(cx + 2, cy + 36, cx - 10, cy + 60, cx + 12, cy + 34, COL_YELLOW);
  }
  if (icon == 93 || icon == 92) { // cold: snowflake under cloud
    int sx = cx, sy = cy + 38;
    d->drawLine(sx - 12, sy, sx + 12, sy, COL_CYAN);
    d->drawLine(sx, sy - 12, sx, sy + 12, COL_CYAN);
    d->drawLine(sx - 8, sy - 8, sx + 8, sy + 8, COL_CYAN);
    d->drawLine(sx - 8, sy + 8, sx + 8, sy - 8, COL_CYAN);
  }
}

void drawWeather(const WeatherData &w) {
  struct tm t; bool hasTime = getLocalTime(&t, 10);
  if (!hasTime) {
    cnCenter(200, 32, COL_GREY, "天氣");
    return;
  }
  int Y = t.tm_year + 1900, M = t.tm_mon + 1, D = t.tm_mday;
  LunarDate L = toLunar(Y, M, D);
  int curIdx, nextIdx, nextMonth, nextDay; bool termToday;
  solarTermInfo(Y, M, D, curIdx, nextIdx, nextMonth, nextDay, termToday);
  String festival = festivalToday(L, curIdx, termToday);
  static const char *weekday[] = {"日","一","二","三","四","五","六"};

  // Header: Gregorian date + weekday (Chinese), ganzhi year right.
  char buf[40];
  snprintf(buf, sizeof(buf), "%d-%02d-%02d", Y, M, D);
  textAt(MARGIN, 58, u8g2_font_helvB24_tf, COL_GREY, buf);
  String wd = String("星期") + weekday[t.tm_wday];
  cnAt(190, 28, 32, COL_WHITE, wd.c_str());
  String gz = ganzhiYear(L.year);
  cnAt(RIGHT_EDGE - cnWidth(gz.c_str(), 32), 28, 32, COL_YELLOW, gz.c_str());
  d->drawFastHLine(MARGIN, 74, RIGHT_EDGE - MARGIN, COL_DARKGREY);

  // Lunar date, big. 初一/十五 highlighted.
  String lunar = String("農曆") + lunarMonthName(L) + lunarDayName(L.day);
  bool special = L.day == 1 || L.day == 15;
  cnCenter(88, 48, special ? COL_YELLOW : COL_WHITE, lunar.c_str());
  // Days until next 初一 / 十五, or festival today.
  String line2;
  uint16_t line2Col = COL_GREY;
  if (festival.length()) {
    line2 = String("今日節日：") + festival;
    line2Col = COL_RED;
  } else if (L.day == 1) {
    line2 = "今日初一";
    line2Col = COL_YELLOW;
  } else if (L.day == 15) {
    line2 = "今日十五";
    line2Col = COL_YELLOW;
  } else if (L.day < 15) {
    line2 = String("距十五還有") + String(15 - L.day) + "日";
  } else {
    line2 = String("距初一還有") + String(L.monthLen - L.day + 1) + "日";
  }
  // line2 may mix Chinese and digits: draw Chinese parts and number.
  {
    int total = 0;
    for (size_t i = 0; i < line2.length();) {
      unsigned char c = line2[i];
      if (c < 0x80) { total += 18; i++; }
      else { total += 32; i += 3; }
    }
    int x = (480 - total) / 2;
    size_t i = 0;
    while (i < line2.length()) {
      unsigned char c = line2[i];
      if (c < 0x80) {
        char nb[8]; int n = 0;
        while (i < line2.length() && (unsigned char)line2[i] < 0x80 && n < 7)
          nb[n++] = line2[i++];
        nb[n] = 0;
        textAt(x, 176, u8g2_font_helvB24_tf, line2Col, nb);
        x += 18 * n;
      } else {
        String ch = line2.substring(i, i + 3);
        cnAt(x, 146, 32, line2Col, ch.c_str());
        x += 32; i += 3;
      }
    }
  }
  // Solar term: current + next with date.
  String termLine = String("節氣") + SOLAR_TERMS[curIdx].name +
                    " 下一個" + SOLAR_TERMS[nextIdx].name;
  int tx = MARGIN;
  tx += cnAt(tx, 190, 32, COL_CYAN, termLine.c_str());
  snprintf(buf, sizeof(buf), " %d-%d", nextMonth, nextDay);
  textAt(tx, 220, u8g2_font_helvB24_tf, COL_CYAN, buf);
  d->drawFastHLine(MARGIN, 238, RIGHT_EDGE - MARGIN, COL_DARKGREY);

  // Weather: icon + condition, temp, humidity, tomorrow forecast.
  if (w.ok) {
    drawWeatherIcon(w.icon, MARGIN, 252);
    cnAt(170, 262, 32, COL_WHITE, iconTextCn(w.icon));
    snprintf(buf, sizeof(buf), "%.0fC", w.temp);
    textAt(170, 352, u8g2_font_logisoso58_tn, COL_YELLOW, buf);
    cnAt(330, 262, 32, COL_CYAN, "濕度");
    snprintf(buf, sizeof(buf), "%d%%", w.hum);
    textAt(330, 352, u8g2_font_helvB24_tf, COL_CYAN, buf);
    if (w.fcOk) {
      int fx = MARGIN;
      fx += cnAt(fx, 372, 32, COL_GREY, "明日");
      snprintf(buf, sizeof(buf), " %d-%dC ", w.fcMin, w.fcMax);
      textAt(fx, 402, u8g2_font_helvB24_tf, COL_GREY, buf);
      fx += 18 * (int)strlen(buf);
      cnAt(fx, 372, 32, COL_GREY, iconTextCn(w.fcIcon));
    }
    if (w.warn.length()) {
      cnAt(MARGIN, 408, 32, COL_RED, "警告");
      textAt(110, 438, u8g2_font_helvB12_tf, COL_RED,
             w.warn.substring(0, 34).c_str());
    } else {
      textAt(MARGIN, 438, u8g2_font_helvB12_tf, COL_GREY,
             WEATHER_LOCATION_LABEL);
    }
  } else {
    cnAt(MARGIN, 280, 32, COL_RED, "天氣");
    textAt(110, 312, u8g2_font_helvB24_tf, COL_RED, "--");
  }
}

void drawBus(const char times[5][3][6], const bool okArr[5], const String &updated) {
  textAt(MARGIN, 42, u8g2_font_helvB24_tf, COL_WHITE, BUS_PAGE_TITLE);
  textRight(RIGHT_EDGE, 42, u8g2_font_helvB18_tf, COL_GREY, updated.c_str());
  int y = 64; // top of each 76px row block
  for (int ri = 0; ri < ROUTE_COUNT && ri < 5; ri++) { const RouteDef &r = ROUTE_DEFS[ri];
    if (ri > 0) d->drawFastHLine(MARGIN, y - 6, RIGHT_EDGE - MARGIN, 0x2104);
    textAt(MARGIN, y + 26, u8g2_font_helvB24_tf, COL_YELLOW, r.label);
    textAt(150, y + 26, u8g2_font_helvB18_tf, COL_GREY, r.dest);
    if (!okArr[ri]) {
      textAt(150, y + 62, u8g2_font_helvB24_tf, COL_RED, "no service");
    } else {
      // next departure big/green, following two smaller/white, HH:MM only
      textAt(150, y + 64, u8g2_font_logisoso32_tn, COL_GREEN, times[ri][0]);
      int x = 268;
      for (int i = 1; i < 3 && times[ri][i][0]; i++) {
        textAt(x, y + 62, u8g2_font_helvB24_tf, COL_WHITE, times[ri][i]);
        x += 96;
      }
    }
    y += 76;
  }
}

void drawIndex(const float price[3], const float pct[3], const bool okArr[3], const String &updated) {
  textAt(MARGIN, 42, u8g2_font_helvB24_tf, COL_WHITE, STOCK_PAGE_TITLE);
  char buf[24]; snprintf(buf, sizeof(buf), "%s HKT", updated.c_str());
  textRight(RIGHT_EDGE, 42, u8g2_font_helvB18_tf, COL_GREY, buf);
  int y = 72;
  for (int i = 0; i < STOCK_COUNT && i < MAX_STOCKS; i++) {
    if (i > 0) d->drawFastHLine(MARGIN, y - 10, RIGHT_EDGE - MARGIN, 0x2104);
    textAt(MARGIN, y + 28, u8g2_font_helvB24_tf, COL_YELLOW, STOCK_DEFS[i].label);
    if (okArr[i]) {
      snprintf(buf, sizeof(buf), "%.*f", STOCK_DEFS[i].decimals, price[i]);
      textAt(MARGIN, y + 92, u8g2_font_logisoso58_tn, COL_WHITE, buf);
      snprintf(buf, sizeof(buf), "%+.2f%%", pct[i]);
      textRight(RIGHT_EDGE, y + 92, u8g2_font_helvB24_tf,
                pct[i] >= 0 ? COL_GREEN : COL_RED, buf);
    } else {
      textAt(MARGIN, y + 92, u8g2_font_logisoso58_tn, COL_RED, "--");
    }
    y += 124;
  }
}

// Mirror (optional) then rotate clockwise DISPLAY_ROTATION*90 deg,
// canvas -> rotBuf -> panel. Default mirror+90CW is the inverse of
// the diagonal-reflection transform seen in the v2 photos.
void flushDisplay() {
  if (!canvasOk || !rotBuf) return;
  uint16_t *fb = canvas->getFramebuffer();
  // Transform switch hoisted out of the pixel loop; flip-only cases
  // (incl. shipped ROTATION 2 + MIRROR 1 = vertical flip) use memcpy.
  int mode = (DISPLAY_MIRROR ? 4 : 0) | (DISPLAY_ROTATION & 3);
  switch (mode) {
    case 0: memcpy(rotBuf, fb, 480 * 480 * 2); break;
    case 2: // 180: reverse all pixels
      for (int i = 0; i < 480 * 480; i++) rotBuf[i] = fb[480 * 480 - 1 - i];
      break;
    case 4: // mirror only: reverse each row
      for (int y = 0; y < 480; y++)
        for (int x = 0; x < 480; x++) rotBuf[y * 480 + x] = fb[y * 480 + (479 - x)];
      break;
    case 6: // mirror + 180 = vertical flip: copy rows in reverse order
      for (int y = 0; y < 480; y++)
        memcpy(&rotBuf[y * 480], &fb[(479 - y) * 480], 480 * 2);
      break;
    case 1: // 90 CW
      for (int y = 0; y < 480; y++)
        for (int x = 0; x < 480; x++) rotBuf[x * 480 + (479 - y)] = fb[y * 480 + x];
      break;
    case 3: // 270 CW
      for (int y = 0; y < 480; y++)
        for (int x = 0; x < 480; x++) rotBuf[(479 - x) * 480 + y] = fb[y * 480 + x];
      break;
    case 5: // mirror + 90 CW
      for (int y = 0; y < 480; y++)
        for (int x = 0; x < 480; x++) rotBuf[(479 - x) * 480 + (479 - y)] = fb[y * 480 + x];
      break;
    default: // 7: mirror + 270 CW = transpose
      for (int y = 0; y < 480; y++)
        for (int x = 0; x < 480; x++) rotBuf[x * 480 + y] = fb[y * 480 + x];
      break;
  }
  // Pixel shift: offset whole image a few px (cycle in loop()) so
  // static text does not burn the same AMOLED pixels. Margins are
  // 28px, shift is PIXEL_SHIFT_PX, so nothing is clipped.
  static const int8_t shiftCycle[8][2] = {
    {0,0},{1,0},{1,1},{0,1},{-1,0},{-1,-1},{0,-1},{1,-1}};
  int dx = shiftCycle[shiftStep & 7][0] * PIXEL_SHIFT_PX;
  int dy = shiftCycle[shiftStep & 7][1] * PIXEL_SHIFT_PX;
  if (shiftBuf && (dx || dy)) {
    memset(shiftBuf, 0, 480 * 480 * 2);
    for (int y = 0; y < 480; y++) {
      int sy = y - dy;
      if (sy < 0 || sy >= 480) continue;
      int sx0 = dx > 0 ? 0 : -dx;
      int dx0 = dx > 0 ? dx : 0;
      memcpy(&shiftBuf[y * 480 + dx0], &rotBuf[sy * 480 + sx0],
             (480 - abs(dx)) * 2);
    }
    gfx->draw16bitRGBBitmap(0, 0, shiftBuf, 480, 480);
  } else {
    gfx->draw16bitRGBBitmap(0, 0, rotBuf, 480, 480);
  }
}

void draw() {
  if (screenState == SCR_OFF) return; // panel off: no redraw work
  // Snapshot cached data under the mutex (fast copy) so the background
  // fetch task can never tear a frame; drawing itself never blocks
  // on the network.
  WeatherData wSnap; char timesSnap[5][3][6]; bool busOkSnap[5];
  float priceSnap[3], pctSnap[3]; bool idxOkSnap[3];
  String updated; bool fetching, hasData;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  wSnap = wx;
  memcpy(timesSnap, routeTimes, sizeof(timesSnap));
  memcpy(busOkSnap, routeOk, sizeof(busOkSnap));
  memcpy(priceSnap, idxPrice, sizeof(priceSnap));
  memcpy(pctSnap, idxPct, sizeof(pctSnap));
  memcpy(idxOkSnap, idxOk, sizeof(idxOkSnap));
  updated = pageUpdated[page];
  fetching = pageFetching[page];
  hasData = pageHasData[page];
  xSemaphoreGive(dataMutex);

  d->fillScreen(0x0000);
  if (page == 0) drawWeather(wSnap);
  else if (page == 1) drawBus(timesSnap, busOkSnap, updated);
  else drawIndex(priceSnap, pctSnap, idxOkSnap, updated);
  const char *status = statusMsg.c_str();
  if (WiFi.status() != WL_CONNECTED && pageHasData[page] == false && statusMsg == "Starting...")
    status = "WiFi disconnected";
  else if (fetching && !hasData) status = "Loading...";
  else if (fetching) status = "Updating...";
  else if (hasData) status = "Updated - swipe/tap for page";
  textAt(MARGIN, 448, u8g2_font_helvB12_tf, COL_DARKGREY, status);
  drawDots();
  flushDisplay();
}

bool pageStale(int pg) {
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  bool stale = !pageHasData[pg] || (millis() - pageFetchedAt[pg] >= CACHE_MS);
  xSemaphoreGive(dataMutex);
  return stale;
}

// Ask the background task to fetch page pg, but only if its cache is
// stale (>=60s old or never fetched). Switching back within 60s
// shows cached data instantly with no fetch at all.
void requestFetchIfStale(int pg) {
  if (WiFi.status() != WL_CONNECTED || !fetchTaskHandle) return;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  bool fetching = pageFetching[pg];
  xSemaphoreGive(dataMutex);
  if (fetching || !pageStale(pg)) return;
  requestedPage = pg;
  xTaskNotifyGive(fetchTaskHandle);
}

// Runs on core 0. All blocking HTTPS happens here, never in loop(),
// so touch polling and page switches stay responsive. Only the
// requested (active) page is fetched; inactive pages are suspended.
void fetchTask(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (requestedPage >= 0) {
      int pg = requestedPage;
      requestedPage = -1;
      if (!pageStale(pg)) continue;
      xSemaphoreTake(dataMutex, portMAX_DELAY);
      pageFetching[pg] = true;
      WeatherData wTmp = wx;
      char timesTmp[5][3][6]; bool busOkTmp[5];
      memcpy(timesTmp, routeTimes, sizeof(timesTmp));
      memcpy(busOkTmp, routeOk, sizeof(busOkTmp));
      float priceTmp[3], pctTmp[3]; bool idxOkTmp[3];
      memcpy(priceTmp, idxPrice, sizeof(priceTmp));
      memcpy(pctTmp, idxPct, sizeof(pctTmp));
      memcpy(idxOkTmp, idxOk, sizeof(idxOkTmp));
      xSemaphoreGive(dataMutex);
      fetchDoneDirty = true; fetchDonePage = pg; // redraw: "Loading/Updating"

      bool anyOk = false;
      if (pg == 0) {
        anyOk = fetchWeather(wTmp);
      } else if (pg == 1) {
        for (int i = 0; i < ROUTE_COUNT && i < 5; i++) {
          char t[3][6]; bool ok = false;
          if (fetchRoute(i, t, ok)) { // parsed: commit, incl. "no service"
            memcpy(timesTmp[i], t, sizeof(t)); busOkTmp[i] = ok; anyOk = true;
          } // network/parse failure: keep previous cached times
        }
      } else {
        for (int i = 0; i < STOCK_COUNT && i < MAX_STOCKS; i++) {
          float pr, pc;
          if (fetchIndex(i, pr, pc)) {
            priceTmp[i] = pr; pctTmp[i] = pc; idxOkTmp[i] = true; anyOk = true;
          }
        }
      }

      xSemaphoreTake(dataMutex, portMAX_DELAY);
      if (anyOk) {
        if (pg == 0) wx = wTmp;
        else if (pg == 1) {
          memcpy(routeTimes, timesTmp, sizeof(routeTimes));
          memcpy(routeOk, busOkTmp, sizeof(routeOk));
        } else {
          memcpy(idxPrice, priceTmp, sizeof(idxPrice));
          memcpy(idxPct, pctTmp, sizeof(idxPct));
          memcpy(idxOk, idxOkTmp, sizeof(idxOk));
        }
        pageHasData[pg] = true;
        struct tm t;
        if (getLocalTime(&t, 10)) {
          char buf[8]; strftime(buf, sizeof(buf), "%H:%M", &t);
          pageUpdated[pg] = buf;
        }
      }
      pageFetchedAt[pg] = millis(); // throttle retries to once/60s too
      pageFetching[pg] = false;
      xSemaphoreGive(dataMutex);
      fetchDonePage = pg; fetchDoneDirty = true;
    }
  }
}

void setup() {
  Serial.begin(115200);
  dataMutex = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(fetchTask, "fetch", 12288, nullptr, 1,
                          &fetchTaskHandle, 0);
  gfx->begin();
  // Keep the exact MADCTL value v2 used (setRotation(1) wrote X-flip
  // 0x02) so the panel scan direction is unchanged; orientation is
  // corrected in software by flushDisplay() using DISPLAY_ROTATION /
  // DISPLAY_MIRROR from config.h. CO5300 MADCTL cannot rotate 90 deg.
  bus->beginWrite(); bus->writeC8D8(0x36, 0x02); bus->endWrite();
  setBrightnessPct(BRIGHTNESS_NORMAL_PCT);
  rotBuf = (uint16_t *)heap_caps_malloc(480 * 480 * 2, MALLOC_CAP_SPIRAM);
  shiftBuf = (uint16_t *)heap_caps_malloc(480 * 480 * 2, MALLOC_CAP_SPIRAM);
  if (!shiftBuf) Serial.println("Shift buffer alloc failed, no pixel shift");
  canvasOk = rotBuf && canvas->begin(GFX_SKIP_OUTPUT_BEGIN);
  if (canvasOk) d = canvas;
  else Serial.println("Canvas alloc failed, drawing direct (no rotation)");
  touch.setPins(TP_RST, TP_INT);
  touchOk = touch.begin(Wire, CST92XX_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  if (touchOk) {
    touch.setMaxCoordinates(480, 480);
    touch.setSwapXY(true);
    touch.setMirrorXY(true, false);
  } else Serial.println("Touch init failed");
#if MOTION_WAKE_ENABLE
  // QMI8658 IMU shares the I2C bus (SDA15/SCL14). Try both addresses.
  imuOk = imu.begin(Wire, QMI8658_L_SLAVE_ADDRESS, IIC_SDA, IIC_SCL) ||
          imu.begin(Wire, QMI8658_H_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  if (imuOk) {
    imu.configAccelerometer(SensorQMI8658::ACC_RANGE_4G,
                            SensorQMI8658::ACC_ODR_62_5Hz,
                            SensorQMI8658::LPF_MODE_3);
    imu.enableAccelerometer();
    Serial.println("IMU ok, motion wake enabled");
  } else Serial.println("IMU init failed, touch wake only");
#endif
  lastActivityMs = millis(); lastShiftMs = millis();
  draw();
  statusMsg = "Connecting WiFi..."; draw();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 30000) delay(250);
  if (WiFi.status() != WL_CONNECTED) { statusMsg = "WiFi failed - check config.h"; draw(); return; }
  configTime(8 * 3600, 0, "pool.ntp.org", "time.google.com");
  struct tm t; int tries = 0;
  while (!getLocalTime(&t) && tries++ < 20) delay(500);
  lastTouchMs = millis(); lastActivityMs = millis();
  if (isNight()) screenOff(); // boot at night: stay off until wake
  requestFetchIfStale(page);
}

void loop() {
  static int16_t startX = -1, lastX = -1;
  static int lastDrawnMinute = -1;
  unsigned long now = millis();

  // ---- burn-in protection: idle dim/off, night mode ----
  unsigned long idleMs = now - lastActivityMs;
  if (screenState != SCR_OFF) {
    if (isNight()) {
      if (idleMs >= (unsigned long)NIGHT_WAKE_SEC * 1000UL) screenOff();
    } else if (idleMs >= (unsigned long)OFF_AFTER_SEC * 1000UL) {
      screenOff();
    } else if (idleMs >= (unsigned long)DIM_AFTER_SEC * 1000UL &&
               screenState == SCR_ON) {
      screenState = SCR_DIM;
      setBrightnessPct(BRIGHTNESS_DIM_PCT);
      Serial.println("Screen dim (idle)");
    }
  }
  // Pixel shift every PIXEL_SHIFT_SEC while screen is on/dim.
  if (screenState != SCR_OFF &&
      now - lastShiftMs >= (unsigned long)PIXEL_SHIFT_SEC * 1000UL) {
    lastShiftMs = now;
    shiftStep = (shiftStep + 1) & 7;
    draw();
  }
  // Motion wake: poll IMU 5x/s; wake on acceleration change vs a
  // slow baseline (pick up / move), ignore desk-level vibration
  // below MOTION_THRESHOLD_G.
  if (imuOk && now - lastImuMs >= 200) {
    lastImuMs = now;
    float ax, ay, az;
    if (imu.getAccelerometer(ax, ay, az)) {
      if (!imuBaseSet) {
        imuBase[0] = ax; imuBase[1] = ay; imuBase[2] = az;
        imuBaseSet = true;
      } else {
        float ddx = ax - imuBase[0], ddy = ay - imuBase[1],
              ddz = az - imuBase[2];
        float delta = sqrtf(ddx*ddx + ddy*ddy + ddz*ddz);
        if (delta > MOTION_THRESHOLD_G &&
            now - lastMotionMs > 2000) {
          lastMotionMs = now;
          imuBase[0] = ax; imuBase[1] = ay; imuBase[2] = az;
          if (screenState != SCR_ON || isNight()) wakeScreen("motion");
          else lastActivityMs = now;
        } else if (delta <= MOTION_THRESHOLD_G) {
          // slow baseline tracking while still
          imuBase[0] += ddx * 0.02f;
          imuBase[1] += ddy * 0.02f;
          imuBase[2] += ddz * 0.02f;
        }
      }
    }
  }

  // Background fetch finished (or started): redraw only if it is
  // the page currently on screen.
  if (fetchDoneDirty) {
    fetchDoneDirty = false;
    if (fetchDonePage == page) draw();
  }
  // Active page only: fetch in background once cache is 60s old.
  // Inactive pages never fetch; nothing fetches while screen off.
  if (screenState != SCR_OFF) requestFetchIfStale(page);
  // Lunar page: no clock shown; redraw when the date changes.
  if (page == 0 && screenState != SCR_OFF) {
    struct tm t;
    if (getLocalTime(&t, 10) && t.tm_mday != lastDrawnMinute) {
      lastDrawnMinute = t.tm_mday;
      draw();
    }
  }
  if (page != 0 && screenState != SCR_OFF && millis() - lastTouchMs >= 60000) {
    page = 0; lastTouchMs = millis(); lastDrawnMinute = -1;
    draw();                    // instant, from cache
    requestFetchIfStale(page); // background only if stale
  }
  if (touchOk) {
    int16_t x[2], y[2];
    uint8_t n = touch.getPoint(x, y, touch.getSupportTouchPoint());
    if (n > 0) {
      if (screenState == SCR_OFF) {
        // First tap wakes only; swallow the rest of this touch so
        // it does not also change page.
        wakeSwallowTouch = true;
        wakeScreen("touch");
      } else if (isNight()) {
        // Night: dim lunar page only. Tap just resets the 30s timer,
        // page does not change.
        wakeSwallowTouch = true;
        lastActivityMs = millis();
      } else if (screenState == SCR_DIM) {
        wakeScreen("touch"); // undim; gesture still counts below
      }
      lastActivityMs = millis();
      if (startX < 0) startX = x[0];
      lastX = x[0];
    } else if (startX >= 0) {
      if (wakeSwallowTouch) {
        wakeSwallowTouch = false;
        startX = -1;
        delay(10);
        return;
      }
      int dx = lastX - startX;
      if (dx < -60) page = (page + 1) % 3;        // swipe left -> next
      else if (dx > 60) page = (page + 2) % 3;    // swipe right -> prev
      else page = (startX < 240) ? (page + 2) % 3 : (page + 1) % 3; // tap half
      startX = -1; lastTouchMs = millis(); lastActivityMs = millis(); lastDrawnMinute = -1;
      draw();                    // instant, from cache (no network)
      requestFetchIfStale(page); // background only if cache >=60s old
    }
  }
  delay(10);
}
