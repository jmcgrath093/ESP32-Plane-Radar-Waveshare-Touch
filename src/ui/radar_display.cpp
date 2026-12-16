#include "ui/radar_display.h"

#include <Arduino.h>
#include <lgfx/v1/lgfx_fonts.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "config.h"
#include "data/world_coastline.h"
#include "hardware/display.h"
#include "hardware/display_font.h"
#include "services/adsb_client.h"
#include "services/flight_route.h"
#include "services/map_outline.h"
#include "services/radar_location.h"
#include "ui/radar_range.h"
#include "ui/radar_theme.h"
#include "ui/runway_overlay.h"

namespace ui {
namespace radar {

uint16_t kColorBackground = 0x0000;
uint16_t kColorGrid = 0x0320;
uint16_t kColorLabel = 0xFFFF;
uint16_t kColorCenter = 0xFFFF;
uint16_t kColorAircraft = 0x001F;
uint16_t kColorTrackVector = 0xFFFF;
uint16_t kColorTagType = 0x5DFF;
uint16_t kColorTagAltitude = 0xFFE0;
uint16_t kColorRunway = 0x4D5F;
uint16_t kColorRunwayLabel = 0x7DFF;
uint16_t kColorMapWater = 0x012A;
uint16_t kColorMapLand = 0x2120;
uint16_t kColorMapOutline = 0x4C95;

}  // namespace radar

namespace {

bool s_label_metrics_ready = false;
bool s_cardinal_use_vlw = false;
bool s_scale_use_vlw = false;
float s_cardinal_vlw_size = 0.56f;
float s_scale_vlw_size = 0.50f;
float s_tag_vlw_size = 0.56f;
const lgfx::GFXfont* s_cardinal_gfx = &fonts::FreeSansBold12pt7b;
const lgfx::GFXfont* s_scale_gfx = &fonts::FreeSansBold9pt7b;
const lgfx::GFXfont* s_tag_gfx = &fonts::FreeSansBold12pt7b;

bool s_tag_label_metrics_ready = false;
bool s_tag_use_vlw = false;

int s_scale_label_max_w = 0;
int s_scale_label_h = 0;

lgfx::LovyanGFX* s_draw = &tft;
LGFX_Sprite s_frame(&tft);
bool s_frame_ready = false;

class DrawScope {
 public:
  explicit DrawScope(lgfx::LovyanGFX& gfx) : prev_(s_draw) { s_draw = &gfx; }
  ~DrawScope() { s_draw = prev_; }

 private:
  lgfx::LovyanGFX* prev_;
};

int absDiff(int a, int b) { return std::abs(a - b); }

int measureGfxHeight(const lgfx::GFXfont& font) {
  tft.setFont(&font);
  tft.setTextSize(1);
  return tft.fontHeight();
}

int measureVlwHeight(float size) {
  tft.setTextSize(size);
  return tft.fontHeight();
}

float findVlwSizeForHeight(int target_px) {
  float lo = 0.25f;
  float hi = 1.2f;
  for (int i = 0; i < 16; ++i) {
    const float mid = (lo + hi) * 0.5f;
    if (measureVlwHeight(mid) < target_px) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return hi;
}

void applyScaleStyle();

const lgfx::GFXfont* pickGfxFontClosest(
    int target_px, const lgfx::GFXfont* const* candidates, size_t count) {
  const lgfx::GFXfont* best = candidates[0];
  int best_diff = absDiff(measureGfxHeight(*best), target_px);

  for (size_t i = 1; i < count; ++i) {
    const int diff = absDiff(measureGfxHeight(*candidates[i]), target_px);
    if (diff < best_diff) {
      best_diff = diff;
      best = candidates[i];
    }
  }
  return best;
}

void initLabelMetrics() {
  if (s_label_metrics_ready) {
    return;
  }

  const int cardinal_target = radar::kCardinalLabelHeightPx;

  if (displayFontIsSmooth()) {
    s_cardinal_use_vlw = true;
    s_cardinal_vlw_size = findVlwSizeForHeight(cardinal_target);
    const int cardinal_h = measureVlwHeight(s_cardinal_vlw_size);
    const int scale_target = cardinal_h - radar::kScaleBelowCardinalPx;
    s_scale_use_vlw = true;
    s_scale_vlw_size = findVlwSizeForHeight(scale_target);
  } else {
    const lgfx::GFXfont* cardinal_candidates[] = {&fonts::FreeSansBold12pt7b,
                                                  &fonts::FreeSansBold9pt7b};
    s_cardinal_gfx =
        pickGfxFontClosest(cardinal_target, cardinal_candidates, 2);
    s_cardinal_use_vlw = false;

    const int cardinal_h = measureGfxHeight(*s_cardinal_gfx);
    const int scale_target = cardinal_h - radar::kScaleBelowCardinalPx;
    const lgfx::GFXfont* scale_candidates[] = {&fonts::FreeSansBold9pt7b,
                                               &fonts::FreeSansBold12pt7b};
    s_scale_gfx = pickGfxFontClosest(scale_target, scale_candidates, 2);
    s_scale_use_vlw = false;
  }

  applyScaleStyle();
  s_scale_label_h = tft.fontHeight();
  s_scale_label_max_w = 0;
  char label[12];
  for (size_t i = 0; i < radar::kRangePresetCount; ++i) {
    for (bool miles : {false, true}) {
      radar::formatRing3Label(label, sizeof(label), radar::kRangePresets[i].ring3_km,
                              miles);
      const int w = tft.textWidth(label);
      if (w > s_scale_label_max_w) {
        s_scale_label_max_w = w;
      }
    }
  }

  s_label_metrics_ready = true;
}

void initTagLabelMetrics() {
  if (s_tag_label_metrics_ready) {
    return;
  }

  const int target = radar::kAircraftTagLabelHeightPx;
  if (displayFontIsSmooth()) {
    s_tag_use_vlw = true;
    s_tag_vlw_size = findVlwSizeForHeight(target);
  } else {
    const lgfx::GFXfont* tag_candidates[] = {&fonts::FreeSansBold12pt7b,
                                               &fonts::FreeSansBold9pt7b};
    s_tag_gfx = pickGfxFontClosest(target, tag_candidates, 2);
    s_tag_use_vlw = false;
  }

  s_tag_label_metrics_ready = true;
}

void initPalette() {
  radar::kColorBackground = tft.color565(radar::kBgR, radar::kBgG, radar::kBgB);
  radar::kColorGrid = tft.color565(radar::kGridR, radar::kGridG, radar::kGridB);
  radar::kColorLabel = tft.color565(255, 255, 255);
  radar::kColorCenter = tft.color565(255, 255, 255);
  // GC9A01 BGR panel: swap R/B in color565 so logical red renders red on screen.
  if (config::kDisplayRgbOrder) {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftB, radar::kAircraftG, radar::kAircraftR);
  } else {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftR, radar::kAircraftG, radar::kAircraftB);
  }
  radar::kColorTrackVector =
      tft.color565(radar::kTrackR, radar::kTrackG, radar::kTrackB);
  radar::kColorTagType =
      tft.color565(radar::kTagTypeR, radar::kTagTypeG, radar::kTagTypeB);
  radar::kColorTagAltitude =
      tft.color565(radar::kTagAltR, radar::kTagAltG, radar::kTagAltB);
  radar::kColorRunway =
      tft.color565(radar::kRunwayR, radar::kRunwayG, radar::kRunwayB);
  radar::kColorRunwayLabel = tft.color565(radar::kRunwayLabelR, radar::kRunwayLabelG,
                                          radar::kRunwayLabelB);
  if (config::kDisplayRgbOrder) {
    radar::kColorMapWater =
        tft.color565(radar::kMapWaterB, radar::kMapWaterG, radar::kMapWaterR);
    radar::kColorMapLand =
        tft.color565(radar::kMapLandB, radar::kMapLandG, radar::kMapLandR);
    radar::kColorMapOutline =
        tft.color565(radar::kMapB, radar::kMapG, radar::kMapR);
  } else {
    radar::kColorMapWater =
        tft.color565(radar::kMapWaterR, radar::kMapWaterG, radar::kMapWaterB);
    radar::kColorMapLand =
        tft.color565(radar::kMapLandR, radar::kMapLandG, radar::kMapLandB);
    radar::kColorMapOutline =
        tft.color565(radar::kMapR, radar::kMapG, radar::kMapB);
  }
}

constexpr float kKmPerDeg = 111.0f;
constexpr float kDegToRad = 3.14159265f / 180.0f;

void offsetKmFromCenter(float lat, float lon, float* dx_km, float* dy_km,
                        float* dist_km) {
  // Longitude degrees shrink toward the poles; scale by cos(latitude) so
  // east-west distance isn't overstated away from the equator.
  const float center_lat_rad =
      static_cast<float>(services::location::lat()) * kDegToRad;
  *dx_km = static_cast<float>(lon - services::location::lon()) * kKmPerDeg *
           cosf(center_lat_rad);
  *dy_km =
      static_cast<float>(lat - services::location::lat()) * kKmPerDeg;
  *dist_km = sqrtf((*dx_km) * (*dx_km) + (*dy_km) * (*dy_km));
}

/**
 * Dead-reckon an aircraft's position from its last-fetched fix along its ground
 * track, so it moves smoothly between ADS-B updates. Uses the same flat
 * 1° ≈ 111 km projection as offsetKmFromCenter(), so it round-trips exactly.
 */
void extrapolatedLatLon(const services::adsb::Aircraft& plane,
                        unsigned long base_ms, float* lat, float* lon) {
  *lat = plane.lat;
  *lon = plane.lon;
  if (base_ms == 0 || plane.gs_knots <= 0.0f) {
    return;
  }
  // Elapsed since the fix was measured = time since fetch + the fix's own age.
  const unsigned long elapsed_ms = (millis() - base_ms) + plane.pos_age_ms;
  const float elapsed_h = static_cast<float>(elapsed_ms) / 3600000.0f;
  const float dist_km = plane.gs_knots * 1.852f * elapsed_h;  // knots -> km
  if (dist_km <= 0.0f) {
    return;
  }
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = plane.track_deg * kDegToRad;  // track: 0 = N, 90 = E
  *lat = plane.lat + (dist_km * cosf(rad)) / kKmPerDeg;
  *lon = plane.lon + (dist_km * sinf(rad)) / kKmPerDeg;
}

float innerRingMaxKm() {
  const float outer_km = radar::rangeCurrent().outer_km;
  return outer_km * (static_cast<float>(radar::kGridOuterRadius -
                                       radar::kAircraftInsideRingInsetPx) /
                     static_cast<float>(radar::kGridOuterRadius));
}

/** Flat lat/lon as x/y: 1° ≈ 111 km, north = screen up. */
void latLonToScreen(float lat, float lon, int* out_x, int* out_y) {
  const float outer_km = radar::rangeCurrent().outer_km;
  const float px_per_km = static_cast<float>(radar::kGridOuterRadius) / outer_km;

  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);

  *out_x = radar::kCenterX + static_cast<int>(lroundf(dx_km * px_per_km));
  *out_y = radar::kCenterY - static_cast<int>(lroundf(dy_km * px_per_km));
}

bool isInsideOuterRingKm(float dist_km) { return dist_km <= innerRingMaxKm(); }

int distSqFromCenter(int x, int y) {
  const int dx = x - radar::kCenterX;
  const int dy = y - radar::kCenterY;
  return dx * dx + dy * dy;
}

bool isInsideOuterRing(int x, int y) {
  const int max_r = radar::kGridOuterRadius - radar::kAircraftInsideRingInsetPx;
  return distSqFromCenter(x, y) <= max_r * max_r;
}

/** Rim dot from true bearing; always on screen edge (even if target is 50+ km away). */
bool beyondRingEdgeDotFromLatLon(float lat, float lon, int* out_x, int* out_y) {
  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);
  if (dist_km < 0.01f) {
    return false;
  }
  if (isInsideOuterRingKm(dist_km)) {
    return false;
  }

  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int rim_r = radar::kCenterX - radar::kBeyondRingScreenMarginPx;
  const float angle_rad = atan2f(dx_km, dy_km);

  *out_x = cx + static_cast<int>(lroundf(sinf(angle_rad) * rim_r));
  *out_y = cy - static_cast<int>(lroundf(cosf(angle_rad) * rim_r));
  return true;
}

void drawBeyondRingDot(int x, int y) {
  s_draw->fillSmoothCircle(x, y, radar::kBeyondRingDotRadiusPx,
                           radar::kColorAircraft);
}

void clipPointToOuterRing(int x0, int y0, int* x1, int* y1) {
  const int max_r = radar::kGridOuterRadius;
  const int max_r_sq = max_r * max_r;
  if (distSqFromCenter(*x1, *y1) <= max_r_sq) {
    return;
  }

  const int dx = *x1 - x0;
  const int dy = *y1 - y0;
  float t = 1.0f;
  for (int step = 0; step < 20; ++step) {
    const int px = x0 + static_cast<int>(lroundf(dx * t));
    const int py = y0 + static_cast<int>(lroundf(dy * t));
    if (distSqFromCenter(px, py) <= max_r_sq) {
      *x1 = px;
      *y1 = py;
      return;
    }
    t -= 0.05f;
    if (t <= 0.0f) {
      *x1 = x0;
      *y1 = y0;
      return;
    }
  }
}

int speedLineLengthPx(float gs_knots) {
  if (gs_knots <= 0.0f) {
    return 0;
  }

  // Fixed screen scale: 60 s horizon at gs, not tied to current range zoom.
  constexpr float kKmPerKnotPerHorizon =
      1.852f * radar::kAircraftTrackHorizonSec / 3600.0f;
  const float px =
      gs_knots * kKmPerKnotPerHorizon * radar::kGridOuterRadius /
      radar::kAircraftTrackRefOuterKm * radar::kAircraftTrackLengthScale;

  const int len = static_cast<int>(px + 0.5f);
  if (len < radar::kAircraftSpeedLineMinPx) {
    return radar::kAircraftSpeedLineMinPx;
  }
  return len;
}

void noseTip(int cx, int cy, float heading_deg, int* tip_x, int* tip_y) {
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = heading_deg * kDegToRad;
  *tip_x = cx + static_cast<int>(lroundf(sinf(rad) * radar::kAircraftNoseLenPx));
  *tip_y = cy - static_cast<int>(lroundf(cosf(rad) * radar::kAircraftNoseLenPx));
}

void drawHeadingTriangle(int cx, int cy, float heading_deg, uint16_t color) {
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = heading_deg * kDegToRad;
  const float sin_h = sinf(rad);
  const float cos_h = cosf(rad);

  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, &tip_x, &tip_y);

  const int base_x =
      cx - static_cast<int>(lroundf(sin_h * static_cast<float>(radar::kAircraftTailLenPx)));
  const int base_y =
      cy + static_cast<int>(lroundf(cos_h * static_cast<float>(radar::kAircraftTailLenPx)));

  const int wing_x = static_cast<int>(lroundf(cos_h * radar::kAircraftTailHalfPx));
  const int wing_y = static_cast<int>(lroundf(sin_h * radar::kAircraftTailHalfPx));

  s_draw->fillTriangle(tip_x, tip_y, base_x + wing_x, base_y + wing_y,
                       base_x - wing_x, base_y - wing_y, color);
}

void drawSpeedVector(int cx, int cy, float heading_deg, float track_deg,
                     float gs_knots, uint16_t color) {
  const int len = speedLineLengthPx(gs_knots);
  if (len <= 0) {
    return;
  }

  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, &tip_x, &tip_y);

  constexpr float kDegToRad = 0.01745329252f;
  const float rad = track_deg * kDegToRad;
  int ex = tip_x + static_cast<int>(lroundf(sinf(rad) * len));
  int ey = tip_y - static_cast<int>(lroundf(cosf(rad) * len));
  clipPointToOuterRing(tip_x, tip_y, &ex, &ey);
  if (ex == tip_x && ey == tip_y) {
    return;
  }
  s_draw->drawWideLine(tip_x, tip_y, ex, ey, radar::kAircraftTrackLineHalfWidth,
                       color);
}

void applyTagStyle() {
  if (s_tag_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_tag_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_tag_gfx);
  }
}

int measureTagBlockWidth(const services::adsb::Aircraft& plane) {
  applyTagStyle();
  int max_w = 0;
  if (plane.callsign[0] != '\0') {
    const int w = s_draw->textWidth(plane.callsign);
    if (w > max_w) {
      max_w = w;
    }
  }
  if (plane.type[0] != '\0') {
    const int w = s_draw->textWidth(plane.type);
    if (w > max_w) {
      max_w = w;
    }
  }
  if (plane.alt[0] != '\0') {
    const int w = s_draw->textWidth(plane.alt);
    if (w > max_w) {
      max_w = w;
    }
  }
  return max_w;
}

void drawAircraftTag(int x, int y, const services::adsb::Aircraft& plane) {
  initTagLabelMetrics();
  applyTagStyle();

  const int line_h = s_draw->fontHeight();
  const int block_w = measureTagBlockWidth(plane);
  const int block_h = line_h * 3;
  int ly = y - block_h / 2;

  const int symbol_half =
      radar::kAircraftNoseLenPx + radar::kAircraftTailHalfPx;
  // West (left): tag toward center on the right; east (right): tag on the left.
  const bool tag_on_right = x < radar::kCenterX;
  int anchor_x = 0;
  if (tag_on_right) {
    anchor_x = x + symbol_half + radar::kAircraftLabelGapPx;
    anchor_x = std::min(anchor_x, radar::kSize - block_w - 1);
    s_draw->setTextDatum(textdatum_t::top_left);
  } else {
    anchor_x = x - symbol_half - radar::kAircraftLabelGapPx;
    anchor_x = std::max(anchor_x, block_w + 1);
    s_draw->setTextDatum(textdatum_t::top_right);
  }
  ly = std::max(1, std::min(ly, radar::kSize - block_h - 1));

  if (plane.callsign[0] != '\0') {
    s_draw->setTextColor(radar::kColorLabel);
    s_draw->drawString(plane.callsign, anchor_x, ly);
  }
  ly += line_h;

  if (plane.type[0] != '\0') {
    s_draw->setTextColor(radar::kColorTagType);
    s_draw->drawString(plane.type, anchor_x, ly);
  }
  ly += line_h;

  if (plane.alt[0] != '\0') {
    s_draw->setTextColor(radar::kColorTagAltitude);
    s_draw->drawString(plane.alt, anchor_x, ly);
  }
}

struct AircraftDrawItem {
  size_t index = 0;
  int x = 0;
  int y = 0;
  int dist_sq = 0;
};

struct BeyondDotDrawItem {
  int x = 0;
  int y = 0;
  int dist_sq = 0;
};

void sortDrawItemsFarFirst(AircraftDrawItem* items, size_t count) {
  for (size_t i = 1; i < count; ++i) {
    const AircraftDrawItem key = items[i];
    size_t j = i;
    while (j > 0 && items[j - 1].dist_sq < key.dist_sq) {
      items[j] = items[j - 1];
      --j;
    }
    items[j] = key;
  }
}

void sortBeyondDotsFarFirst(BeyondDotDrawItem* items, size_t count) {
  for (size_t i = 1; i < count; ++i) {
    const BeyondDotDrawItem key = items[i];
    size_t j = i;
    while (j > 0 && items[j - 1].dist_sq < key.dist_sq) {
      items[j] = items[j - 1];
      --j;
    }
    items[j] = key;
  }
}

void drawAircraft() {
  initLabelMetrics();

  // Snapshot under the adsb lock (the fetch may run on another thread).
  static services::adsb::Aircraft planes[services::adsb::kMaxAircraft];
  unsigned long base_ms = 0;
  const size_t n = services::adsb::snapshotAircraft(
      planes, services::adsb::kMaxAircraft, &base_ms);

  AircraftDrawItem items[services::adsb::kMaxAircraft];
  BeyondDotDrawItem dots[services::adsb::kMaxAircraft];
  size_t draw_count = 0;
  size_t dot_count = 0;

  for (size_t i = 0; i < n; ++i) {
    // Dead-reckoned position for smooth motion between fetches.
    float lat = 0.0f;
    float lon = 0.0f;
    extrapolatedLatLon(planes[i], base_ms, &lat, &lon);

    float dx_km = 0.0f;
    float dy_km = 0.0f;
    float dist_km = 0.0f;
    offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);

    if (isInsideOuterRingKm(dist_km)) {
      int x = 0;
      int y = 0;
      latLonToScreen(lat, lon, &x, &y);
      items[draw_count].index = i;
      items[draw_count].x = x;
      items[draw_count].y = y;
      items[draw_count].dist_sq = distSqFromCenter(x, y);
      ++draw_count;
      continue;
    }

    int dot_x = 0;
    int dot_y = 0;
    if (!beyondRingEdgeDotFromLatLon(lat, lon, &dot_x, &dot_y)) {
      continue;
    }
    dots[dot_count].x = dot_x;
    dots[dot_count].y = dot_y;
    dots[dot_count].dist_sq = distSqFromCenter(dot_x, dot_y);
    ++dot_count;
  }

  sortBeyondDotsFarFirst(dots, dot_count);
  for (size_t d = 0; d < dot_count; ++d) {
    drawBeyondRingDot(dots[d].x, dots[d].y);
  }

  sortDrawItemsFarFirst(items, draw_count);
  for (size_t d = 0; d < draw_count; ++d) {
    const size_t i = items[d].index;
    const int x = items[d].x;
    const int y = items[d].y;
    drawSpeedVector(x, y, planes[i].nose_deg, planes[i].track_deg,
                    planes[i].gs_knots, radar::kColorTrackVector);
    drawHeadingTriangle(x, y, planes[i].nose_deg, radar::kColorAircraft);
  }
  for (size_t d = 0; d < draw_count; ++d) {
    const size_t i = items[d].index;
    drawAircraftTag(items[d].x, items[d].y, planes[i]);
  }
}

void applyCardinalStyle() {
  if (s_cardinal_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_cardinal_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_cardinal_gfx);
  }
}

void applyScaleStyle() {
  if (s_scale_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_scale_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_scale_gfx);
  }
}

void drawCardinalLabel(const char* text, int x, int y, textdatum_t datum) {
  applyCardinalStyle();
  s_draw->setTextDatum(datum);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

void drawScaleLabelWithBackground(const char* text, int x, int y) {
  applyScaleStyle();
  s_draw->setTextDatum(textdatum_t::middle_right);

  const int tw = s_draw->textWidth(text);
  const int th = s_draw->fontHeight();
  constexpr int kPadX = 3;
  constexpr int kPadY = 2;

  const int left = x - tw - kPadX;
  const int top = y - th / 2 - kPadY;

  s_draw->fillRect(left, top, tw + kPadX * 2, th + kPadY * 2,
                   radar::kColorBackground);
  s_draw->setTextColor(radar::kColorGrid, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

void drawGridRing(int cx, int cy, int r, uint16_t color) {
  if (r <= 0) {
    return;
  }
  const int thickness =
      std::max(1, static_cast<int>(radar::kGridStrokeHalfWidth * 2.0f));
  for (int i = 0; i < thickness && r - i > 0; ++i) {
    s_draw->drawCircle(cx, cy, r - i, color);
  }
}

void drawRings(int cx, int cy, int outer_radius) {
  for (int i = 1; i <= radar::kRingCount; ++i) {
    const int r = (outer_radius * i) / radar::kRingCount;
    drawGridRing(cx, cy, r, radar::kColorGrid);
  }
}

void drawCrosshairs(int cx, int cy, int radius, uint16_t color) {
  s_draw->drawWideLine(cx, cy - radius, cx, cy + radius,
                       radar::kGridStrokeHalfWidth, color);
  s_draw->drawWideLine(cx - radius, cy, cx + radius, cy,
                       radar::kGridStrokeHalfWidth, color);
}

void drawCenterDot(int cx, int cy) {
  s_draw->fillSmoothCircle(cx, cy, radar::kCenterDotRadius, radar::kColorCenter);
}

void drawCardinalLabels() {
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int edge = radar::kSize - 1;

  drawCardinalLabel("N", cx, radar::kCardinalNorthOffsetY, textdatum_t::top_center);
  drawCardinalLabel("S", cx, edge + radar::kCardinalSouthOffsetY,
                    textdatum_t::bottom_center);
  drawCardinalLabel("W", 0, cy, textdatum_t::middle_left);
  drawCardinalLabel("E", edge, cy, textdatum_t::middle_right);
}

int scaleLabelAnchorX(int cx, int outer_radius) {
  return cx + outer_radius - radar::kScaleGapFromOuterRing;
}

void drawScaleLabel(int cx, int cy, int outer_radius) {
  char scale_label[12];
  radar::formatCurrentRing3Label(scale_label, sizeof(scale_label));
  drawScaleLabelWithBackground(scale_label,
                               scaleLabelAnchorX(cx, outer_radius), cy);
}

bool clipSegmentToCircle(float x0, float y0, float x1, float y1, float cx,
                         float cy, float r, int* ox0, int* oy0, int* ox1,
                         int* oy1) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float fx = x0 - cx;
  const float fy = y0 - cy;
  const float r2 = r * r;

  const bool in0 = (fx * fx + fy * fy) <= r2;
  const float ex = x1 - cx;
  const float ey = y1 - cy;
  const bool in1 = (ex * ex + ey * ey) <= r2;

  if (in0 && in1) {
    *ox0 = static_cast<int>(lroundf(x0));
    *oy0 = static_cast<int>(lroundf(y0));
    *ox1 = static_cast<int>(lroundf(x1));
    *oy1 = static_cast<int>(lroundf(y1));
    return true;
  }

  const float a = dx * dx + dy * dy;
  if (a < 1e-4f) {
    return false;
  }
  const float b = 2.0f * (fx * dx + fy * dy);
  const float c = fx * fx + fy * fy - r2;
  const float disc = b * b - 4.0f * a * c;
  if (disc < 0.0f) {
    return false;
  }

  const float sqrt_d = sqrtf(disc);
  float t0 = (-b - sqrt_d) / (2.0f * a);
  float t1 = (-b + sqrt_d) / (2.0f * a);
  if (t1 < 0.0f || t0 > 1.0f) {
    return false;
  }
  if (t0 < 0.0f) t0 = 0.0f;
  if (t1 > 1.0f) t1 = 1.0f;

  *ox0 = static_cast<int>(lroundf(x0 + t0 * dx));
  *oy0 = static_cast<int>(lroundf(y0 + t0 * dy));
  *ox1 = static_cast<int>(lroundf(x0 + t1 * dx));
  *oy1 = static_cast<int>(lroundf(y0 + t1 * dy));
  return true;
}

template <typename Gfx>
struct MapDrawCtx {
  Gfx* gfx;
  float px_per_10m;
  float cx;
  float cy;
  float clip_r;
};

template <typename Gfx>
void drawMapSegmentCb(const services::map::Segment& seg, void* raw_ctx) {
  auto* ctx = static_cast<MapDrawCtx<Gfx>*>(raw_ctx);
  const float x0 = ctx->cx + static_cast<float>(seg.dx1_10m) * ctx->px_per_10m;
  const float y0 = ctx->cy - static_cast<float>(seg.dy1_10m) * ctx->px_per_10m;
  const float x1 = ctx->cx + static_cast<float>(seg.dx2_10m) * ctx->px_per_10m;
  const float y1 = ctx->cy - static_cast<float>(seg.dy2_10m) * ctx->px_per_10m;

  int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
  if (clipSegmentToCircle(x0, y0, x1, y1, ctx->cx, ctx->cy, ctx->clip_r,
                          &ix0, &iy0, &ix1, &iy1)) {
    ctx->gfx->drawLine(ix0, iy0, ix1, iy1, radar::kColorMapOutline);
  }
}

struct ScanEdge {
  float x0;
  float y0;
  float x1;
  float y1;
};

constexpr size_t kMaxScanEdges = 256;
ScanEdge s_scan_edges[kMaxScanEdges];

template <typename Gfx>
void drawWorldCoastline(Gfx& gfx) {
  const float outer_km = radar::rangeCurrent().outer_km;
  const float px_per_km = static_cast<float>(radar::kGridOuterRadius) / outer_km;
  const double clat = services::location::lat();
  const double clon = services::location::lon();
  const float cos_lat = fmaxf(0.2f, cosf(static_cast<float>(clat) * kDegToRad));
  const float cx = static_cast<float>(radar::kCenterX);
  const float cy = static_cast<float>(radar::kCenterY);
  const int r_int = radar::kGridOuterRadius - 1;
  const float clip_r = static_cast<float>(r_int);

  // 1. Fill radar disc with ocean blue water
  gfx.fillCircle(radar::kCenterX, radar::kCenterY, r_int, radar::kColorMapWater);

  // 2. Collect all closed land polygon edges straddling the screen latitude band
  const float dlat_deg = (outer_km / kKmPerDeg) + 0.05f;
  const float dlon_deg = (outer_km / (kKmPerDeg * cos_lat)) + 0.05f;
  const int16_t min_lat = static_cast<int16_t>(floorf((clat - dlat_deg) * 100.0f));
  const int16_t max_lat = static_cast<int16_t>(ceilf((clat + dlat_deg) * 100.0f));
  const int16_t min_lon = static_cast<int16_t>(floorf((clon - dlon_deg) * 100.0f));
  const int16_t max_lon = static_cast<int16_t>(ceilf((clon + dlon_deg) * 100.0f));

  const float y_min_screen = cy - clip_r;
  const float y_max_screen = cy + clip_r;

  size_t edge_count = 0;
  for (size_t p = 0; p < data::kWorldCoastPolylineCount; ++p) {
    const data::CoastPolyline& poly = data::kWorldCoastPolylines[p];
    // Reject polygons completely outside screen lat or lon bounds
    // (closed rings wholly west of min_lon have even crossings -> 0 net parity)
    if (poly.max_lat < min_lat || poly.min_lat > max_lat ||
        poly.max_lon < min_lon || poly.min_lon > max_lon) {
      continue;
    }
    const data::CoastVertex* v = &data::kWorldCoastVertices[poly.offset];
    const uint16_t n = poly.count;
    for (uint16_t i = 0; i < n; ++i) {
      const data::CoastVertex& a = v[i];
      const data::CoastVertex& b = v[(i + 1 < n) ? (i + 1) : 0];
      if ((a.lat_cdeg < min_lat && b.lat_cdeg < min_lat) ||
          (a.lat_cdeg > max_lat && b.lat_cdeg > max_lat)) {
        continue;
      }

      const float lat0 = static_cast<float>(a.lat_cdeg) * 0.01f;
      const float lon0 = static_cast<float>(a.lon_cdeg) * 0.01f;
      const float lat1 = static_cast<float>(b.lat_cdeg) * 0.01f;
      const float lon1 = static_cast<float>(b.lon_cdeg) * 0.01f;

      float x0 = cx + static_cast<float>(lon0 - clon) * kKmPerDeg * cos_lat * px_per_km;
      float y0 = cy - static_cast<float>(lat0 - clat) * kKmPerDeg * px_per_km;
      float x1 = cx + static_cast<float>(lon1 - clon) * kKmPerDeg * cos_lat * px_per_km;
      float y1 = cy - static_cast<float>(lat1 - clat) * kKmPerDeg * px_per_km;

      if ((y0 < y_min_screen && y1 < y_min_screen) ||
          (y0 > y_max_screen && y1 > y_max_screen)) {
        continue;
      }

      if (y0 > y1) {
        std::swap(x0, x1);
        std::swap(y0, y1);
      }
      if (edge_count < kMaxScanEdges) {
        s_scan_edges[edge_count++] = {x0, y0, x1, y1};
      }
    }
  }

  // 3. Scanline even-odd fill for land polygons, clipped to radar disc
  if (edge_count > 0) {
    float xs[64];
    const int y_start = radar::kCenterY - r_int;
    const int y_end = radar::kCenterY + r_int;
    const float r2 = clip_r * clip_r;

    for (int y = y_start; y <= y_end; ++y) {
      const float yf = static_cast<float>(y) + 0.5f;
      size_t nx = 0;
      for (size_t e = 0; e < edge_count && nx < 64; ++e) {
        const ScanEdge& ed = s_scan_edges[e];
        if (ed.y0 <= yf && ed.y1 > yf) {
          const float t = (yf - ed.y0) / (ed.y1 - ed.y0);
          xs[nx++] = ed.x0 + t * (ed.x1 - ed.x0);
        }
      }
      if (nx < 2) {
        continue;
      }
      // Insertion sort X crossings
      for (size_t i = 1; i < nx; ++i) {
        const float key = xs[i];
        size_t j = i;
        while (j > 0 && xs[j - 1] > key) {
          xs[j] = xs[j - 1];
          --j;
        }
        xs[j] = key;
      }

      const float dy = static_cast<float>(y - radar::kCenterY);
      const float half_w = sqrtf(fmaxf(0.0f, r2 - dy * dy));
      const int c_left = static_cast<int>(ceilf(cx - half_w));
      const int c_right = static_cast<int>(floorf(cx + half_w));

      for (size_t i = 0; i + 1 < nx; i += 2) {
        int x0 = static_cast<int>(ceilf(xs[i]));
        int x1 = static_cast<int>(floorf(xs[i + 1]));
        if (x1 < c_left || x0 > c_right) {
          continue;
        }
        if (x0 < c_left) x0 = c_left;
        if (x1 > c_right) x1 = c_right;
        if (x1 >= x0) {
          gfx.drawFastHLine(x0, y, x1 - x0 + 1, radar::kColorMapLand);
        }
      }
    }

    // 4. Stroke crisp coastline edge on top of land fill
    for (size_t e = 0; e < edge_count; ++e) {
      const ScanEdge& ed = s_scan_edges[e];
      if ((ed.x0 < 0.0f && ed.x1 < 0.0f) ||
          (ed.x0 > static_cast<float>(radar::kSize) &&
           ed.x1 > static_cast<float>(radar::kSize))) {
        continue;
      }
      int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
      if (clipSegmentToCircle(ed.x0, ed.y0, ed.x1, ed.y1, cx, cy, clip_r,
                              &ix0, &iy0, &ix1, &iy1)) {
        gfx.drawLine(ix0, iy0, ix1, iy1, radar::kColorMapOutline);
      }
    }
  }
}

template <typename Gfx>
void drawMapOutline(Gfx& gfx) {
  if (!radar::showMapOutline()) {
    return;
  }
  // Always draw built-in worldwide coastline (instant, offline, 0 RAM).
  drawWorldCoastline(gfx);

  // Also overlay high-detail Overpass segments (coastlines/motorways) if cached.
  if (services::map::hasSegments()) {
    const float outer_km = radar::rangeCurrent().outer_km;
    MapDrawCtx<Gfx> ctx;
    ctx.gfx = &gfx;
    ctx.px_per_10m =
        (static_cast<float>(radar::kGridOuterRadius) / outer_km) * 0.01f;
    ctx.cx = static_cast<float>(radar::kCenterX);
    ctx.cy = static_cast<float>(radar::kCenterY);
    ctx.clip_r = static_cast<float>(radar::kGridOuterRadius - 1);

    services::map::forEachSegment(&drawMapSegmentCb<Gfx>, &ctx);
  }
}

template <typename Gfx>
void drawStaticGrid(Gfx& gfx) {
  initLabelMetrics();
  const DrawScope scope(gfx);
  displayFontEnsureLoaded(gfx);
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int grid_r = radar::kGridOuterRadius;

  gfx.fillScreen(radar::kColorBackground);
  initPalette();
  drawMapOutline(gfx);
  drawRings(cx, cy, grid_r);
  drawCrosshairs(cx, cy, grid_r, radar::kColorGrid);
  runway::drawLargeAirportRunways(gfx);
  drawCenterDot(cx, cy);
  drawCardinalLabels();
  drawScaleLabel(cx, cy, grid_r);
  gfx.setTextDatum(textdatum_t::top_left);
}

bool ensureFrameSprite() {
  if (s_frame_ready) {
    return true;
  }
  s_frame.setColorDepth(lgfx::color_depth_t::rgb332_1Byte);
  if (!s_frame.createSprite(radar::kSize, radar::kSize)) {
    Serial.println("radar: frame sprite alloc failed");
    return false;
  }
  s_frame_ready = true;
  return true;
}

// Double-buffered frame: composite the grid AND aircraft into the off-screen
// sprite, then blit it to the panel in a single pushSprite. Because the panel
// is updated in one pass, labels never show an erase/redraw gap — no flicker.
void renderFrame() {
  drawStaticGrid(s_frame);  // opens its own DrawScope(s_frame)
  {
    const DrawScope scope(s_frame);
    drawAircraft();
  }
  s_frame.pushSprite(0, 0);
  tft.setTextDatum(textdatum_t::top_left);
}

}  // namespace

void radarDisplayDraw() {
  initPalette();
  initLabelMetrics();

  if (ensureFrameSprite()) {
    renderFrame();
    return;
  }

  // Fallback when the sprite can't be allocated: draw straight to the panel.
  const DrawScope scope(tft);
  drawStaticGrid(tft);
  drawAircraft();
  tft.setTextDatum(textdatum_t::top_left);
}

void radarDisplayRefreshAircraft() {
  initPalette();

  if (ensureFrameSprite()) {
    renderFrame();
    return;
  }

  radarDisplayDraw();
}

bool radarDisplayHitTest(int tx, int ty, services::adsb::Aircraft* out_plane) {
  if (out_plane == nullptr) {
    return false;
  }
  static services::adsb::Aircraft planes[services::adsb::kMaxAircraft];
  unsigned long base_ms = 0;
  const size_t n = services::adsb::snapshotAircraft(
      planes, services::adsb::kMaxAircraft, &base_ms);

  const int max_d2 = radar::kTouchHitRadiusPx * radar::kTouchHitRadiusPx;
  int best_d2 = max_d2 + 1;
  int best_idx = -1;

  for (size_t i = 0; i < n; ++i) {
    float lat = 0.0f;
    float lon = 0.0f;
    extrapolatedLatLon(planes[i], base_ms, &lat, &lon);

    float dx_km = 0.0f;
    float dy_km = 0.0f;
    float dist_km = 0.0f;
    offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);
    if (!isInsideOuterRingKm(dist_km)) {
      continue;
    }

    int px = 0;
    int py = 0;
    latLonToScreen(lat, lon, &px, &py);
    const int ddx = tx - px;
    const int ddy = ty - py;
    const int d2 = ddx * ddx + ddy * ddy;
    if (d2 < best_d2) {
      best_d2 = d2;
      best_idx = static_cast<int>(i);
    }
  }

  if (best_idx < 0) {
    return false;
  }
  *out_plane = planes[best_idx];
  return true;
}

bool radarDisplayHitTestRangeLabel(int tx, int ty) {
  const int rx = scaleLabelAnchorX(radar::kCenterX, radar::kGridOuterRadius);
  return tx >= (rx - 44) && tx <= (rx + 12) &&
         std::abs(ty - radar::kCenterY) <= 24;
}

namespace {

template <typename Gfx>
void drawDetailCard(Gfx& gfx, const services::adsb::Aircraft& plane,
                    const services::route::RouteInfo* route) {
  initPalette();
  initLabelMetrics();
  initTagLabelMetrics();
  const DrawScope scope(gfx);
  displayFontEnsureLoaded(gfx);

  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;

  gfx.fillScreen(radar::kColorBackground);
  drawGridRing(cx, cy, radar::kGridOuterRadius + 6, radar::kColorGrid);

  // Header: Callsign
  gfx.setTextDatum(textdatum_t::middle_center);
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(gfx, 1.15f);
  } else {
    displayFontSetBitmap(gfx, &fonts::FreeSansBold12pt7b);
  }
  gfx.setTextColor(radar::kColorLabel, radar::kColorBackground);
  gfx.drawString(plane.callsign[0] ? plane.callsign : "UNKNOWN", cx, 44);

  // Airline (if known)
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(gfx, 0.58f);
  } else {
    displayFontSetBitmap(gfx, &fonts::FreeSansBold9pt7b);
  }
  if (route != nullptr && route->found && route->airline[0] != '\0') {
    gfx.setTextColor(radar::kColorRunwayLabel, radar::kColorBackground);
    gfx.drawString(route->airline, cx, 68);
  }

  // Divider line
  gfx.drawFastHLine(38, 82, radar::kSize - 76, radar::kColorGrid);

  // Route banner: ORG -> DST
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(gfx, 1.05f);
  } else {
    displayFontSetBitmap(gfx, &fonts::FreeSansBold12pt7b);
  }
  char route_buf[24];
  if (route == nullptr) {
    gfx.setTextColor(radar::kColorTagType, radar::kColorBackground);
    gfx.drawString("Loading route...", cx, 106);
  } else if (route->found) {
    snprintf(route_buf, sizeof(route_buf), "%s -> %s",
             route->origin_code[0] ? route->origin_code : "?",
             route->dest_code[0] ? route->dest_code : "?");
    gfx.setTextColor(radar::kColorTagType, radar::kColorBackground);
    gfx.drawString(route_buf, cx, 104);

    // City names below route codes
    if (route->origin_city[0] != '\0' || route->dest_city[0] != '\0') {
      if (displayFontIsSmooth()) {
        displayFontSetSmoothSize(gfx, 0.52f);
      } else {
        displayFontSetBitmap(gfx, &fonts::FreeSansBold9pt7b);
      }
      char cities[44];
      snprintf(cities, sizeof(cities), "%.16s - %.16s",
               route->origin_city[0] ? route->origin_city : "?",
               route->dest_city[0] ? route->dest_city : "?");
      gfx.setTextColor(radar::kColorLabel, radar::kColorBackground);
      gfx.drawString(cities, cx, 126);
    }
  } else {
    gfx.setTextColor(radar::kColorGrid, radar::kColorBackground);
    gfx.drawString("Route N/A", cx, 106);
  }

  // Divider line
  gfx.drawFastHLine(38, 140, radar::kSize - 76, radar::kColorGrid);

  // Aircraft Type & Registration
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(gfx, 0.68f);
  } else {
    displayFontSetBitmap(gfx, &fonts::FreeSansBold9pt7b);
  }
  char type_line[32];
  if (plane.type[0] != '\0' && plane.reg[0] != '\0') {
    snprintf(type_line, sizeof(type_line), "Type: %s  (%s)", plane.type, plane.reg);
  } else if (plane.type[0] != '\0') {
    snprintf(type_line, sizeof(type_line), "Type: %s", plane.type);
  } else if (plane.reg[0] != '\0') {
    snprintf(type_line, sizeof(type_line), "Reg: %s", plane.reg);
  } else {
    snprintf(type_line, sizeof(type_line), "ICAO: %s",
             plane.hex[0] ? plane.hex : "?");
  }
  gfx.setTextColor(radar::kColorTagAltitude, radar::kColorBackground);
  gfx.drawString(type_line, cx, 158);

  // Altitude & Speed & Heading
  char perf_line[36];
  snprintf(perf_line, sizeof(perf_line), "%s  %d kt  %03d deg",
           plane.alt[0] ? plane.alt : "?",
           static_cast<int>(lroundf(plane.gs_knots)),
           static_cast<int>(lroundf(plane.track_deg)) % 360);
  gfx.setTextColor(radar::kColorLabel, radar::kColorBackground);
  gfx.drawString(perf_line, cx, 180);

  // Footer hint
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(gfx, 0.50f);
  } else {
    displayFontSetBitmap(gfx, &fonts::FreeSansBold9pt7b);
  }
  gfx.setTextColor(radar::kColorGrid, radar::kColorBackground);
  gfx.drawString("Tap to close", cx, 208);
  gfx.setTextDatum(textdatum_t::top_left);
}

}  // namespace

void radarDisplayDrawAircraftDetail(const services::adsb::Aircraft& plane,
                                    const services::route::RouteInfo* route) {
  if (ensureFrameSprite()) {
    drawDetailCard(s_frame, plane, route);
    s_frame.pushSprite(0, 0);
    tft.setTextDatum(textdatum_t::top_left);
    return;
  }
  drawDetailCard(tft, plane, route);
}

}  // namespace ui
