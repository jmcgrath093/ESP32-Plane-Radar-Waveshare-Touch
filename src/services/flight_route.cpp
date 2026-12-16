#include "services/flight_route.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cctype>
#include <cstring>

namespace services::route {

namespace {

constexpr char kAdsbdbCallsignUrl[] = "https://api.adsbdb.com/v0/callsign/";
constexpr size_t kCacheSize = 8;
constexpr int kConnectTimeoutMs = 4000;
constexpr int kRequestTimeoutMs = 5000;

SemaphoreHandle_t s_mutex = nullptr;
RouteInfo s_cache[kCacheSize] = {};
size_t s_cache_next = 0;

char s_pending_callsign[9] = {};
bool s_has_pending = false;

void copyStr(const JsonVariantConst& v, char* out, size_t out_len) {
  out[0] = '\0';
  if (out_len == 0 || !v.is<const char*>()) {
    return;
  }
  const char* s = v.as<const char*>();
  if (s == nullptr) {
    return;
  }
  strncpy(out, s, out_len - 1);
  out[out_len - 1] = '\0';
}

bool isValidCallsignChars(const char* cs) {
  if (cs == nullptr || cs[0] == '\0') {
    return false;
  }
  for (size_t i = 0; cs[i] != '\0'; ++i) {
    const unsigned char c = static_cast<unsigned char>(cs[i]);
    if (!std::isalnum(c) && c != '-') {
      return false;
    }
  }
  return true;
}

int findCacheLocked(const char* callsign) {
  for (size_t i = 0; i < kCacheSize; ++i) {
    if (s_cache[i].loaded && strcmp(s_cache[i].callsign, callsign) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void storeCacheLocked(const RouteInfo& info) {
  const int existing = findCacheLocked(info.callsign);
  const size_t slot = existing >= 0 ? static_cast<size_t>(existing) : s_cache_next;
  s_cache[slot] = info;
  if (existing < 0) {
    s_cache_next = (s_cache_next + 1) % kCacheSize;
  }
}

}  // namespace

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

void request(const char* callsign) {
  if (!isValidCallsignChars(callsign)) {
    return;
  }
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  if (findCacheLocked(callsign) < 0) {
    strncpy(s_pending_callsign, callsign, sizeof(s_pending_callsign) - 1);
    s_pending_callsign[sizeof(s_pending_callsign) - 1] = '\0';
    s_has_pending = true;
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}

bool hasPending() {
  bool pending = false;
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  pending = s_has_pending;
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
  return pending;
}

bool lookup(const char* callsign, RouteInfo* out) {
  if (callsign == nullptr || callsign[0] == '\0' || out == nullptr) {
    return false;
  }
  bool hit = false;
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  const int idx = findCacheLocked(callsign);
  if (idx >= 0) {
    *out = s_cache[idx];
    hit = true;
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
  return hit;
}

bool processPending() {
  char cs[9] = {};
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  if (!s_has_pending) {
    if (s_mutex != nullptr) {
      xSemaphoreGive(s_mutex);
    }
    return false;
  }
  strncpy(cs, s_pending_callsign, sizeof(cs) - 1);
  s_has_pending = false;
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }

  RouteInfo info = {};
  strncpy(info.callsign, cs, sizeof(info.callsign) - 1);
  info.loaded = true;
  info.found = false;

  String url = kAdsbdbCallsignUrl;
  url += cs;

  JsonDocument filter;
  JsonObject fr = filter["response"]["flightroute"].to<JsonObject>();
  fr["airline"]["name"] = true;
  fr["origin"]["iata_code"] = true;
  fr["origin"]["icao_code"] = true;
  fr["origin"]["municipality"] = true;
  fr["destination"]["iata_code"] = true;
  fr["destination"]["icao_code"] = true;
  fr["destination"]["municipality"] = true;

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.useHTTP10(true);
  if (http.begin(client, url)) {
    http.setConnectTimeout(kConnectTimeoutMs);
    http.setTimeout(kRequestTimeoutMs);
    http.setUserAgent("ESP32-Plane-Radar/1.0");
    const int code = http.GET();
    if (code == HTTP_CODE_OK) {
      JsonDocument doc;
      const DeserializationError err =
          deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
      if (!err) {
        JsonObject route = doc["response"]["flightroute"].as<JsonObject>();
        if (!route.isNull()) {
          copyStr(route["airline"]["name"], info.airline, sizeof(info.airline));
          copyStr(route["origin"]["iata_code"], info.origin_code, sizeof(info.origin_code));
          if (info.origin_code[0] == '\0') {
            copyStr(route["origin"]["icao_code"], info.origin_code, sizeof(info.origin_code));
          }
          copyStr(route["origin"]["municipality"], info.origin_city, sizeof(info.origin_city));

          copyStr(route["destination"]["iata_code"], info.dest_code, sizeof(info.dest_code));
          if (info.dest_code[0] == '\0') {
            copyStr(route["destination"]["icao_code"], info.dest_code, sizeof(info.dest_code));
          }
          copyStr(route["destination"]["municipality"], info.dest_city, sizeof(info.dest_city));

          info.found = (info.origin_code[0] != '\0' || info.dest_code[0] != '\0');
        }
      } else {
        Serial.printf("route: JSON error for %s: %s\n", cs, err.c_str());
      }
    } else {
      Serial.printf("route: HTTP %d for %s\n", code, cs);
    }
    http.end();
  } else {
    Serial.printf("route: http.begin failed for %s\n", cs);
  }

  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  storeCacheLocked(info);
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }

  Serial.printf("route: %s -> %s to %s (%s)\n", cs,
                info.origin_code[0] ? info.origin_code : "?",
                info.dest_code[0] ? info.dest_code : "?",
                info.found ? "ok" : "none");
  return true;
}

}  // namespace services::route
