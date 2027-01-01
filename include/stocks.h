// ============================================================
// STOCK / INDEX QUOTES - DEFAULT symbols only (v7).
// On the device: stock page -> EDIT button -> type code -> OK.
// Codes entered on the device are saved in NVS and survive reboot;
// this file only provides the starting list on first boot.
// No need to touch src/main.cpp. Reflash after editing.
// ============================================================
// Each line: { "LABEL", "SYMBOL", decimals }
//   LABEL    = text shown on page 3 (keep it short)
//   SYMBOL   = Yahoo Finance symbol, URL-encoded as it appears in
//              a Yahoo chart URL. Indices start with ^, which must
//              be written as %5E, e.g. ^IXIC -> "%5EIXIC",
//              ^HSI (Hang Seng) -> "%5EHSI", ^GSPC (S&P 500) ->
//              "%5EGSPC". Plain tickers need no encoding, e.g.
//              "AAPL", "0700.HK", "SOXL".
//   decimals = decimal places for the price (0 for big indices,
//              2 for most stocks/ETFs)
//
// Up to 6 symbols total (device list); defaults below: 3.
// STOCK_PAGE_TITLE is shown at the top of page 3.
#pragma once

#define STOCK_PAGE_TITLE "US Index"
#define MAX_STOCKS 3

struct StockDef {
  const char *label;
  const char *symbol; // Yahoo Finance symbol, URL-encoded
  int decimals;
};

static const StockDef STOCK_DEFS[] = {
  { "NASDAQ", "%5EIXIC", 0 },
  { "SOX",    "%5ESOX",  0 },
  { "SOXL",   "SOXL",    2 },
};
static const int STOCK_COUNT = sizeof(STOCK_DEFS) / sizeof(STOCK_DEFS[0]);
