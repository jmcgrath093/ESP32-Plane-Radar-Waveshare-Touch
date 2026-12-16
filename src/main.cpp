/**
 * Plane Radar — WiFi setup, then radar UI on the round GC9A01 display.
 */

#include <Arduino.h>
#include <WiFi.h>

#include "config.h"
#include "hardware/display.h"
#include "services/adsb_client.h"
#include "services/flight_route.h"
#include "services/map_outline.h"
#include "services/radar_location.h"
#include "services/wifi_setup.h"
#include "ui/radar_display.h"
#include "ui/radar_range.h"
#include "ui/status_screens.h"

namespace {

bool g_radar_visible = false;
unsigned long g_wifi_down_since = 0;
unsigned long g_last_reconnect_ms = 0;
unsigned long g_last_redraw_ms = 0;

// Touch & aircraft detail popup state
bool g_detail_active = false;
services::adsb::Aircraft g_selected_aircraft = {};
bool g_detail_route_drawn = false;
unsigned long g_detail_opened_ms = 0;
unsigned long g_last_touch_ms = 0;
bool g_touch_was_down = false;

void showRadarIfConnected() {
  if (WiFi.status() != WL_CONNECTED) {
    g_radar_visible = false;
    g_detail_active = false;
    return;
  }
  g_detail_active = false;
  ui::radarDisplayDraw();
  g_radar_visible = true;
}

void onRangeTap() {
  ui::radar::rangeNext();
  char range_label[12];
  ui::radar::formatCurrentRing3Label(range_label, sizeof(range_label));
  Serial.printf("Range: %s (outer ~%.0f km)\n", range_label,
                ui::radar::rangeCurrent().outer_km);

  if (g_radar_visible && WiFi.status() == WL_CONNECTED) {
    g_detail_active = false;
    ui::radarDisplayDraw();
  }
}

void handleBootButton() {
  bootButtonPollLongPress();
  if (bootButtonConsumeTap()) {
    onRangeTap();
  }
}

void openAircraftDetail(const services::adsb::Aircraft& plane) {
  g_selected_aircraft = plane;
  g_detail_active = true;
  g_detail_opened_ms = millis();

  services::route::RouteInfo route_info = {};
  if (services::route::lookup(plane.callsign, &route_info)) {
    g_detail_route_drawn = true;
    ui::radarDisplayDrawAircraftDetail(plane, &route_info);
  } else {
    g_detail_route_drawn = false;
    services::route::request(plane.callsign);
    ui::radarDisplayDrawAircraftDetail(plane, nullptr);
  }
}

void handleTouch() {
  if (!g_radar_visible || WiFi.status() != WL_CONNECTED) {
    return;
  }

  int32_t tx = 0;
  int32_t ty = 0;
  const bool down = tft.getTouch(&tx, &ty);
  const unsigned long now = millis();

  if (down && !g_touch_was_down &&
      (now - g_last_touch_ms) >= config::kTouchDebounceMs) {
    g_last_touch_ms = now;
    Serial.printf("Touch tap at (%ld, %ld)\n", static_cast<long>(tx),
                  static_cast<long>(ty));

    if (g_detail_active) {
      g_detail_active = false;
      ui::radarDisplayDraw();
    } else {
      services::adsb::Aircraft tapped = {};
      if (ui::radarDisplayHitTest(static_cast<int>(tx), static_cast<int>(ty),
                                  &tapped)) {
        Serial.printf("Tapped aircraft: %s\n", tapped.callsign);
        openAircraftDetail(tapped);
      } else if (ui::radarDisplayHitTestRangeLabel(static_cast<int>(tx),
                                                   static_cast<int>(ty))) {
        onRangeTap();
      }
    }
  }
  g_touch_was_down = down;
}

// Background network task: runs ADS-B polling, on-demand adsbdb route lookups,
// and one-time Overpass vector map outline fetches (re-triggered whenever
// lat/lon changes). Keeping all TLS sessions serialized in one task avoids
// exhausting ESP32-C3 RAM.
void adsbFetchTask(void*) {
  unsigned long last_adsb_ms = 0;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      const double lat = services::location::lat();
      const double lon = services::location::lon();

      // 1. Prioritize pending tap-to-inspect route lookups for snappy UI.
      if (services::route::hasPending()) {
        services::route::processPending();
      }

      // 2. Regular ADS-B traffic poll FIRST so aircraft appear immediately on boot.
      const unsigned long now = millis();
      if (last_adsb_ms == 0 ||
          (now - last_adsb_ms) >= config::kAdsbFetchIntervalMs) {
        services::adsb::fetchUpdate(lat, lon, ui::radar::fetchRadiusKm());
        last_adsb_ms = millis();
      }

      // 3. Fetch/refresh vector map outline if location changed or uncached.
      if (ui::radar::showMapOutline() && services::map::needsFetch(lat, lon)) {
        services::map::fetchForLocation(lat, lon);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("Plane Radar");

  bootButtonInit();
  displayInit();
  if (wifiShowsSetupScreenOnBoot()) {
    statusScreenPortal();
  }
  services::location::init();
  ui::radar::rangeInit();
  services::adsb::init();
  services::route::init();
  services::map::init(services::location::lat(), services::location::lon());

  if (wifiSetupConnect()) {
    showRadarIfConnected();
  }

  // Start the background network task (ADS-B + route + map outline).
  xTaskCreatePinnedToCore(adsbFetchTask, "adsb", 16384, nullptr, 1, nullptr, 0);
}

void loop() {
  handleBootButton();
  handleTouch();
  wifiLoop();

  if (WiFi.status() != WL_CONNECTED) {
    if (g_radar_visible) {
      Serial.println("WiFi lost — will reconnect");
      g_radar_visible = false;
      g_detail_active = false;
    }

    if (g_wifi_down_since == 0) {
      g_wifi_down_since = millis();
    }

    const unsigned long down_ms = millis() - g_wifi_down_since;
    if (down_ms >= config::kWifiDownGraceMs &&
        millis() - g_last_reconnect_ms >= config::kWifiReconnectIntervalMs) {
      g_last_reconnect_ms = millis();
      if (wifiReconnect()) {
        g_wifi_down_since = 0;
        showRadarIfConnected();
      }
    }
  } else {
    g_wifi_down_since = 0;
    if (!g_radar_visible) {
      showRadarIfConnected();
    } else if (g_detail_active) {
      // Refresh popup once the background route lookup arrives
      if (!g_detail_route_drawn) {
        services::route::RouteInfo route_info = {};
        if (services::route::lookup(g_selected_aircraft.callsign, &route_info)) {
          g_detail_route_drawn = true;
          ui::radarDisplayDrawAircraftDetail(g_selected_aircraft, &route_info);
        }
      }
      // Auto-dismiss popup after timeout
      if (millis() - g_detail_opened_ms >= config::kDetailPopupTimeoutMs) {
        g_detail_active = false;
        ui::radarDisplayDraw();
      }
    } else if (millis() - g_last_redraw_ms >= config::kRadarRedrawIntervalMs) {
      // Redraw at 4 Hz with dead-reckoned positions; network fetches run on
      // adsbFetchTask.
      g_last_redraw_ms = millis();
      ui::radarDisplayRefreshAircraft();
    }
  }

  delay(10);
}
