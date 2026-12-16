#pragma once

#include <cstddef>
#include <cstdint>

namespace data {

struct CoastVertex {
  int16_t lat_cdeg;  // latitude * 100
  int16_t lon_cdeg;  // longitude * 100
};

struct CoastPolyline {
  uint32_t offset;
  uint16_t count;
  int16_t min_lat;
  int16_t max_lat;
  int16_t min_lon;
  int16_t max_lon;
};

extern const CoastVertex kWorldCoastVertices[];
extern const size_t kWorldCoastVertexCount;
extern const CoastPolyline kWorldCoastPolylines[];
extern const size_t kWorldCoastPolylineCount;

}  // namespace data
