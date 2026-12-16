#pragma once

#include <cstdint>

namespace services::route {

struct RouteInfo {
  char callsign[9];
  char airline[24];
  char origin_code[6];
  char origin_city[20];
  char dest_code[6];
  char dest_city[20];
  bool loaded;
  bool found;
};

/** Initialize internal mutex and cache. Call once at boot. */
void init();

/**
 * Queue a background route lookup for `callsign` if it is not already cached.
 * Non-blocking; safe to call from the UI/main loop.
 */
void request(const char* callsign);

/** True if a background route lookup is queued. */
bool hasPending();

/**
 * Execute any queued route lookup via api.adsbdb.com.
 * Call from the background network task (never concurrently with ADS-B fetch).
 * Returns true if a lookup was processed.
 */
bool processPending();

/**
 * Look up cached route info for `callsign`.
 * Returns true if present in cache (`out` populated), false if still pending/uncached.
 */
bool lookup(const char* callsign, RouteInfo* out);

}  // namespace services::route
