"""Build compact worldwide Natural Earth 1:10m closed land polygon Flash tables."""
import json
import sys

GEOJSON_PATH = sys.argv[1]
OUT_CPP = sys.argv[2]

MIN_STEP_DEG_SQ = 0.022 * 0.022  # ~2.4 km vertex spacing

with open(GEOJSON_PATH, "r", encoding="utf-8") as f:
    gj = json.load(f)

vertices = []
polygons = []


def add_ring(coords):
    pts = []
    prev_lat = None
    prev_lon = None
    n = len(coords)
    for i, c in enumerate(coords):
        lon, lat = float(c[0]), float(c[1])
        if prev_lat is None:
            pts.append((int(round(lat * 100)), int(round(lon * 100))))
            prev_lat, prev_lon = lat, lon
            continue
        dlat = lat - prev_lat
        dlon = lon - prev_lon
        if i == n - 1 or (dlat * dlat + dlon * dlon) >= MIN_STEP_DEG_SQ:
            pt = (int(round(lat * 100)), int(round(lon * 100)))
            if pt != pts[-1]:
                pts.append(pt)
                prev_lat, prev_lon = lat, lon

    # Remove duplicate closing point if identical to first (renderer wraps i+1 % count)
    if len(pts) > 1 and pts[-1] == pts[0]:
        pts.pop()

    if len(pts) < 3:
        return

    offset = len(vertices)
    vertices.extend(pts)
    lats = [p[0] for p in pts]
    lons = [p[1] for p in pts]
    polygons.append(
        (offset, len(pts), min(lats), max(lats), min(lons), max(lons))
    )


for feat in gj.get("features", []):
    geom = feat.get("geometry") or {}
    gtype = geom.get("type")
    coords = geom.get("coordinates") or []
    if gtype == "Polygon":
        for ring in coords:
            add_ring(ring)
    elif gtype == "MultiPolygon":
        for poly in coords:
            for ring in poly:
                add_ring(ring)

with open(OUT_CPP, "w", encoding="utf-8") as out:
    out.write('#include "data/world_coastline.h"\n\n')
    out.write("namespace data {\n\n")
    out.write("const CoastVertex kWorldCoastVertices[] = {\n")
    for i in range(0, len(vertices), 8):
        row = ", ".join(f"{{{v[0]},{v[1]}}}" for v in vertices[i : i + 8])
        out.write(f"  {row},\n")
    out.write("};\n")
    out.write(
        f"const size_t kWorldCoastVertexCount = {len(vertices)};\n\n"
    )
    out.write("const CoastPolyline kWorldCoastPolylines[] = {\n")
    for p in polygons:
        out.write(f"  {{{p[0]},{p[1]},{p[2]},{p[3]},{p[4]},{p[5]}}},\n")
    out.write("};\n")
    out.write(
        f"const size_t kWorldCoastPolylineCount = {len(polygons)};\n\n"
    )
    out.write("}  // namespace data\n")

flash_bytes = len(vertices) * 4 + len(polygons) * 16
print(
    f"Generated {len(vertices)} vertices, {len(polygons)} closed land rings (~{flash_bytes/1024:.1f} KB Flash)"
)
