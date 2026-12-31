// ============================================================
// BUS / MINIBUS ROUTES - edit this file to use your own routes.
// No need to touch src/main.cpp. Reflash after editing.
// ============================================================
// The routes below are EXAMPLES only, for Sai Kung town centre
// (an area with no MTR station, so buses/minibuses are the main
// public transport). Replace them with routes and stops near you.
//
// Each line:
//   { "ROUTE", "Destination", OPERATOR, "routeCode", serviceOrDir,
//     stopSeq, gmbRouteId, "dir" }
//
// KMB (OP_KMB):
//   routeCode    = KMB route number, e.g. "92"
//   serviceOrDir = service type, usually 1
//   stopSeq      = sequence number of your boarding stop in that
//                  direction (1 = terminus)
//   dir          = "O" (outbound) or "I" (inbound), as used by the
//                  KMB ETA API. Which one is which depends on the
//                  route; check the route-stop list below.
//   Find your stop sequence and direction from the KMB open data:
//     https://data.etabus.gov.hk/v1/transport/kmb/route-stop/<ROUTE>/outbound/1
//     https://data.etabus.gov.hk/v1/transport/kmb/route-stop/<ROUTE>/inbound/1
//   The "seq" field in that list is stopSeq. If departures show
//   "no service" but buses are running, try flipping "O"/"I".
//
// Green minibus (OP_GMB):
//   gmbRouteId   = numeric route id from the GMB open data API:
//     https://data.etagmb.gov.hk/route/NT/<ROUTE>   (NT/KLN/HKI region)
//   serviceOrDir = route_seq direction (1 or 2) from the same API
//   stopSeq      = stop sequence in that direction
//   dir          = unused for GMB, keep "O"
//   Example shape (fill in the real id from the API first):
//     { "1A", "Diamond Hill", OP_GMB, "1A", 1, 1, <gmbRouteId>, "O" }
//
// Keep at most 5 routes (the screen fits 5 rows). The destination
// text is a label only. BUS_PAGE_TITLE is shown at the top of page 2.
#pragma once

#define BUS_PAGE_TITLE "Sai Kung Departures"

#define OP_KMB 0
#define OP_GMB 1

struct RouteDef {
  const char *label;
  const char *dest;
  int op;
  const char *routeCode;
  int serviceOrDir;
  int stopSeq;
  long gmbRouteId;
  const char *dir; // KMB only: "O" outbound / "I" inbound
};

// EXAMPLE routes from Sai Kung Bus Terminus (stopSeq 1). The dir
// values follow the KMB API convention for these routes; if a row
// shows "no service" while buses run, flip its "O"/"I".
static const RouteDef ROUTE_DEFS[] = {
  { "92",   "Diamond Hill",   OP_KMB, "92",   1, 1, 0, "O" },
  { "299X", "Sha Tin Central", OP_KMB, "299X", 1, 1, 0, "I" },
  { "99",   "Heng On",        OP_KMB, "99",   1, 1, 0, "I" },
  { "94",   "Wong Shek Pier", OP_KMB, "94",   1, 1, 0, "O" },
};
static const int ROUTE_COUNT = sizeof(ROUTE_DEFS) / sizeof(ROUTE_DEFS[0]);
