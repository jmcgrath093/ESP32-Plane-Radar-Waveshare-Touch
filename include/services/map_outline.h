#pragma once

#include <cstddef>
#include <cstdint>

namespace services::map {

/** Compact vector segment: endpoints stored as 10-meter offsets from map center. */
struct Segment {
  int16_t dx1_10m;
  int16_t dy1_10m;
  int16_t dx2_10m;
  int16_t dy2_10m;
};

constexpr size_t kMaxSegments = 300;

/** Mount LittleFS and load any cached outline matching (lat, lon). */
void init(double center_lat, double center_lon);

/** Invalidate the in-memory & flash map cache (call when lat/lon changes). */
void invalidate();

/** True if we need to fetch a new outline from Overpass for (lat, lon). */
bool needsFetch(double center_lat, double center_lon);

/**
 * Fetch simplified vector coastlines/motorways around (lat, lon) via
 * Overpass API and cache them in LittleFS. Call from the background task.
 */
bool fetchForLocation(double center_lat, double center_lon);

/**
 * Thread-safe zero-copy render callback: invokes `cb(seg, ctx)` for every
 * cached segment while holding the map mutex.
 */
using SegmentCallback = void (*)(const Segment& seg, void* ctx);
void forEachSegment(SegmentCallback cb, void* ctx);

/** True if high-detail Overpass segments are currently cached. */
bool hasSegments();

}  // namespace services::map
