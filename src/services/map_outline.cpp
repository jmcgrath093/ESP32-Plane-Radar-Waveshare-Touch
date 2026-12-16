#include "services/map_outline.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFiClientSecure.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cmath>
#include <cstdio>
#include <cstring>

namespace services::map {

namespace {

constexpr char kCachePath[] = "/map_cache.bin";
constexpr uint32_t kCacheMagic = 0x504D4132UL;  // "PMA2"
constexpr char kOverpassPrimary[] = "https://overpass-api.de/api/interpreter";

// Fetch bounding box half-span (~22 km radius, fast and compact).
constexpr double kBboxHalfDegLat = 0.20;
// Trigger a refetch if user location shifts more than ~2 km from cached center.
constexpr double kLocationDriftDeg = 0.02;
// Decimate vertices closer than ~0.5 km (50 * 10m).
constexpr int32_t kMinStep10mSq = 50 * 50;
// Retry backoff after a failed Overpass request (ms).
constexpr unsigned long kRetryBackoffMs = 45000UL;

constexpr int kConnectTimeoutMs = 6000;
constexpr int kRequestTimeoutMs = 20000;
constexpr float kKmPerDeg = 111.0f;

struct CacheHeader {
  uint32_t magic;
  float center_lat;
  float center_lon;
  uint16_t count;
  uint16_t reserved;
};

SemaphoreHandle_t s_mutex = nullptr;

// Single compact buffer (~2.4 KB total RAM).
Segment s_segments[kMaxSegments];
size_t s_segment_count = 0;
bool s_has_valid_cache = false;
double s_cached_lat = 0.0;
double s_cached_lon = 0.0;
unsigned long s_last_attempt_ms = 0;

bool coordsMatch(double lat1, double lon1, double lat2, double lon2) {
  return fabs(lat1 - lat2) <= kLocationDriftDeg &&
         fabs(lon1 - lon2) <= kLocationDriftDeg;
}

int16_t clampInt16(float v) {
  if (v > 32000.0f) return 32000;
  if (v < -32000.0f) return -32000;
  return static_cast<int16_t>(lroundf(v));
}

bool loadFromFlashLocked(double center_lat, double center_lon) {
  if (!LittleFS.begin(true)) {
    return false;
  }
  bool ok = false;
  if (LittleFS.exists(kCachePath)) {
    File f = LittleFS.open(kCachePath, "r");
    if (f) {
      CacheHeader hdr = {};
      if (f.read(reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr)) == sizeof(hdr) &&
          hdr.magic == kCacheMagic && hdr.count <= kMaxSegments &&
          coordsMatch(hdr.center_lat, hdr.center_lon, center_lat, center_lon)) {
        const size_t bytes = static_cast<size_t>(hdr.count) * sizeof(Segment);
        if (bytes == 0 ||
            f.read(reinterpret_cast<uint8_t*>(s_segments), bytes) == bytes) {
          s_segment_count = hdr.count;
          s_cached_lat = hdr.center_lat;
          s_cached_lon = hdr.center_lon;
          s_has_valid_cache = true;
          ok = true;
        }
      }
      f.close();
    }
  }
  // Unmount immediately to free ~10 KB of LittleFS RAM for TLS/JSON.
  LittleFS.end();
  if (ok) {
    Serial.printf("map: loaded %u cached segments for (%.4f, %.4f)\n",
                  static_cast<unsigned>(s_segment_count), s_cached_lat,
                  s_cached_lon);
  }
  return ok;
}

void saveToFlashLocked(double center_lat, double center_lon,
                       const Segment* segs, size_t count) {
  if (!LittleFS.begin(true)) {
    return;
  }
  File f = LittleFS.open(kCachePath, "w");
  if (f) {
    CacheHeader hdr = {};
    hdr.magic = kCacheMagic;
    hdr.center_lat = static_cast<float>(center_lat);
    hdr.center_lon = static_cast<float>(center_lon);
    hdr.count = static_cast<uint16_t>(count);
    hdr.reserved = 0;

    f.write(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
    if (count > 0) {
      f.write(reinterpret_cast<const uint8_t*>(segs), count * sizeof(Segment));
    }
    f.close();
  } else {
    Serial.println("map: failed to open cache for write");
  }
  LittleFS.end();
}

bool tryOverpassUrl(const char* url, const char* query, double center_lat,
                    double center_lon, double cos_lat) {
  JsonDocument filter;
  JsonObject el = filter["elements"].add<JsonObject>();
  JsonObject pt = el["geometry"].add<JsonObject>();
  pt["lat"] = true;
  pt["lon"] = true;

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.useHTTP10(true);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(client, url)) {
    Serial.printf("map: http.begin failed (%s)\n", url);
    return false;
  }
  http.setConnectTimeout(kConnectTimeoutMs);
  http.setTimeout(kRequestTimeoutMs);
  http.setUserAgent("ESP32-Plane-Radar/1.0");
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  const int code = http.POST(query);
  if (code != HTTP_CODE_OK) {
    Serial.printf("map: Overpass HTTP %d (%s)\n", code, url);
    http.end();
    return false;
  }

  JsonDocument doc;
  const DeserializationError err =
      deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();

  if (err) {
    Serial.printf("map: JSON parse error: %s\n", err.c_str());
    return false;
  }

  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }

  size_t seg_count = 0;
  JsonArray elements = doc["elements"].as<JsonArray>();
  if (!elements.isNull()) {
    for (JsonObject way : elements) {
      if (seg_count >= kMaxSegments) {
        break;
      }
      JsonArray geom = way["geometry"].as<JsonArray>();
      if (geom.isNull() || geom.size() < 2) {
        continue;
      }

      bool has_prev = false;
      int16_t prev_x = 0;
      int16_t prev_y = 0;
      const size_t n_pts = geom.size();

      for (size_t i = 0; i < n_pts && seg_count < kMaxSegments; ++i) {
        JsonObject p = geom[i];
        if (!p["lat"].is<float>() || !p["lon"].is<float>()) {
          continue;
        }
        const float dx_km =
            static_cast<float>(p["lon"].as<double>() - center_lon) * kKmPerDeg *
            static_cast<float>(cos_lat);
        const float dy_km =
            static_cast<float>(p["lat"].as<double>() - center_lat) * kKmPerDeg;
        const int16_t x_10m = clampInt16(dx_km * 100.0f);
        const int16_t y_10m = clampInt16(dy_km * 100.0f);

        if (!has_prev) {
          prev_x = x_10m;
          prev_y = y_10m;
          has_prev = true;
          continue;
        }

        const int32_t ddx = static_cast<int32_t>(x_10m) - prev_x;
        const int32_t ddy = static_cast<int32_t>(y_10m) - prev_y;
        const bool is_last = (i == n_pts - 1);
        if (!is_last && (ddx * ddx + ddy * ddy) < kMinStep10mSq) {
          continue;
        }

        s_segments[seg_count].dx1_10m = prev_x;
        s_segments[seg_count].dy1_10m = prev_y;
        s_segments[seg_count].dx2_10m = x_10m;
        s_segments[seg_count].dy2_10m = y_10m;
        ++seg_count;

        prev_x = x_10m;
        prev_y = y_10m;
      }
    }
  }

  if (seg_count == 0) {
    if (s_mutex != nullptr) {
      xSemaphoreGive(s_mutex);
    }
    Serial.println("map: Overpass returned 0 segments (will retry later)");
    return false;
  }

  s_segment_count = seg_count;
  s_cached_lat = center_lat;
  s_cached_lon = center_lon;
  s_has_valid_cache = true;
  saveToFlashLocked(center_lat, center_lon, s_segments, s_segment_count);

  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }

  Serial.printf("map: cached %u vector segments\n",
                static_cast<unsigned>(seg_count));
  return true;
}

}  // namespace

void init(double center_lat, double center_lon) {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  loadFromFlashLocked(center_lat, center_lon);
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}

void invalidate() {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  s_has_valid_cache = false;
  s_segment_count = 0;
  s_last_attempt_ms = 0;
  if (LittleFS.begin(true)) {
    if (LittleFS.exists(kCachePath)) {
      LittleFS.remove(kCachePath);
    }
    LittleFS.end();
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
  Serial.println("map: cache invalidated");
}

bool needsFetch(double center_lat, double center_lon) {
  bool needed = false;
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  const bool valid =
      s_has_valid_cache &&
      coordsMatch(s_cached_lat, s_cached_lon, center_lat, center_lon);
  if (!valid) {
    const unsigned long now = millis();
    if (s_last_attempt_ms == 0 || (now - s_last_attempt_ms) >= kRetryBackoffMs) {
      needed = true;
    }
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
  return needed;
}

bool fetchForLocation(double center_lat, double center_lon) {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  s_last_attempt_ms = millis();
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }

  const double cos_lat =
      fmax(0.2, cos(center_lat * 3.14159265358979323846 / 180.0));
  const double dlon = kBboxHalfDegLat / cos_lat;

  const double south = center_lat - kBboxHalfDegLat;
  const double north = center_lat + kBboxHalfDegLat;
  const double west = center_lon - dlon;
  const double east = center_lon + dlon;

  char query[320];
  snprintf(query, sizeof(query),
           "data=[out:json][timeout:12];("
           "way[\"natural\"=\"coastline\"](%.4f,%.4f,%.4f,%.4f);"
           "way[\"highway\"=\"motorway\"](%.4f,%.4f,%.4f,%.4f);"
           ");out geom(%.4f,%.4f,%.4f,%.4f) qt 40;",
           south, west, north, east, south, west, north, east, south, west,
           north, east);

  Serial.printf("map: fetching Overpass outline for (%.4f, %.4f) heap=%u...\n",
                center_lat, center_lon, ESP.getFreeHeap());

  return tryOverpassUrl(kOverpassPrimary, query, center_lat, center_lon,
                        cos_lat);
}

bool hasSegments() { return s_segment_count > 0; }

void forEachSegment(SegmentCallback cb, void* ctx) {
  if (cb == nullptr) {
    return;
  }
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  for (size_t i = 0; i < s_segment_count; ++i) {
    cb(s_segments[i], ctx);
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}

}  // namespace services::map
