#pragma once

#include "services/adsb_client.h"
#include "services/flight_route.h"

namespace ui {

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();

/**
 * Find the closest on-screen aircraft within touch hit radius of (tx, ty).
 * Returns true and populates `out_plane` if one was tapped.
 */
bool radarDisplayHitTest(int tx, int ty, services::adsb::Aircraft* out_plane);

/** True if (tx, ty) tapped the range scale label on the east spoke. */
bool radarDisplayHitTestRangeLabel(int tx, int ty);

/**
 * Render the full-screen aircraft detail popup for a tapped aircraft.
 * Pass `route = nullptr` while the background adsbdb lookup is still loading.
 */
void radarDisplayDrawAircraftDetail(const services::adsb::Aircraft& plane,
                                    const services::route::RouteInfo* route);

}  // namespace ui
