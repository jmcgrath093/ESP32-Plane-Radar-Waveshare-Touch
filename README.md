# ESP32 Plane Radar — Waveshare 1.28″ Touch Edition

Open-source firmware and modified 3D-printable enclosure for an **ESP32-C3 Super Mini** paired with a **Waveshare 1.28″ Touch LCD** (`GC9A01` 240×240 IPS + `CST816S` capacitive touch, SKU 24155).

Based on [MatixYo/ESP32-Plane-Radar](https://github.com/MatixYo/ESP32-Plane-Radar) and its original [MakerWorld enclosure](https://makerworld.com/en/models/2872376-esp32-plane-radar-live-ads-b-on-a-round-display#profileId-3207083).

---

## What's New in This Edition

- **Waveshare 1.28″ Touch LCD Support (`CST816S`):** Native `LovyanGFX` capacitive touch driver over I2C (`GPIO 6/7/20/21`) plus optional PWM backlight control (`GPIO 5`).
- **Tap-to-Inspect Aircraft Detail Popup:** Tap any aircraft on the radar to open a detail card displaying:
  - **Callsign & Airline**
  - **Origin → Destination** airport codes and city names (fetched on-demand via [adsbdb.com](https://www.adsbdb.com/))
  - **Aircraft Type & Registration** (or ICAO hex)
  - **Altitude, Ground Speed, and Heading**
- **Aviation Chart Land & Water Background:** Embedded worldwide **Natural Earth 1:10m** closed land polygons in Flash rendered via scanline fill—**deep ocean blue** water, **muted dark slate** land, and **pale-teal** coastlines—updating automatically whenever you change your latitude/longitude, with zero extra network dependency (plus optional Overpass API overlay and a web-portal toggle).
- **Tap-to-Cycle Range:** Tap the range scale label on the east (`E`) spoke to cycle zoom presets (`5 → 10 → 15 → 25 km`) without reaching behind the case for the `BOOT` button.
- **Modified 3D-Printable Case (`case/`):** Adapted Body and Cover STLs (plus the FreeCAD `.FCStd` source) sized specifically for the Waveshare 1.28″ Touch LCD's `38.51 mm` touch-glass flange, flex chin, M2 studs, and 13-pin JST GH1.25 rear connector.

---

## Controls

### Touchscreen (`CST816S`)

| Action | Effect |
|--------|--------|
| **Tap an aircraft** | Open the aircraft detail popup (nearest aircraft within 28 px) |
| **Tap anywhere on popup** | Dismiss popup and return to radar (also auto-dismisses after 15 s) |
| **Tap the east range label** (`10km`) | Cycle range preset (`5 → 10 → 15 → 25 km`); saved to flash |

### Hardware Button (`BOOT`, GPIO 9, active LOW)

| Action | Effect |
|--------|--------|
| **Short tap** | Cycle range preset (`5 → 10 → 15 → 25 km`); saved to flash |
| **Hold 3 s** | Clear Wi‑Fi, location, and units; reboot into setup portal |

---

## Wiring (Waveshare 1.28″ Touch LCD ↔ ESP32-C3 Super Mini)

| Waveshare Pin | ESP32-C3 Super Mini | Notes |
|---------------|---------------------|-------|
| **VCC** | **3V3** | 3.3V power & logic |
| **GND** | **GND** | Common ground |
| **LCD_RST** | **GPIO 0** | Display reset |
| **LCD_CS** | **GPIO 1** | SPI chip select |
| **MOSI** | **GPIO 3** | SPI data |
| **SCLK** | **GPIO 4** | SPI clock |
| **LCD_DC** | **GPIO 10** | Data / Command |
| **LCD_BL** | **GPIO 5** *(or **3V3**)* | PWM backlight (or tie to `3V3` for always-on) |
| **TP_SDA** | **GPIO 6** | Touch I2C data (`CST816S`, addr `0x15`) |
| **TP_SCL** | **GPIO 7** | Touch I2C clock |
| **TP_INT** | **GPIO 20** (`RX`) | Touch interrupt |
| **TP_RST** | **GPIO 21** (`TX`) | Touch reset |
| **MISO** | *Unconnected* | Not required (display is write-only) |

*(Pin assignments can be customized in [`include/config.h`](include/config.h).)*

---

## 3D-Printable Case (`case/`)

The original enclosure was designed for a generic 7-pin non-touch `GC9A01` breakout. The modified files in [`case/`](case/) adapt it for the **Waveshare 1.28″ Touch LCD (SKU 24155)**:

- [`case/Plane_Radar_Body_Waveshare_1_28_Touch.stl`](case/Plane_Radar_Body_Waveshare_1_28_Touch.stl) — Widened front bezel (`36.20 mm` opening to capture the `38.51 mm` touch-glass flange behind a `0.45 mm` lip), `39.00 mm` internal pocket, and bottom flex-ribbon relief notch.
- [`case/Plane_Radar_Cover_Waveshare_1_28_Touch.stl`](case/Plane_Radar_Cover_Waveshare_1_28_Touch.stl) — Stepped hollow rear cap providing clearance for the rear M2 studs and 13-pin JST GH1.25 connector/cable, trimmed flush with the 30° stand base so the ESP32-C3 cavity remains unobstructed.
- [`case/Plane_Radar_Waveshare_Mod.FCStd`](case/Plane_Radar_Waveshare_Mod.FCStd) — FreeCAD source project for adjusting tolerances.

Both STLs are oriented flat on `Z = 0` for printing (`Body` face-down, `Cover` with the rear cap face-down).

---

## Wi‑Fi Setup Portal

**First-time setup** (no saved Wi‑Fi):

1. Connect to Wi‑Fi hotspot **`PlaneRadar-Setup`**
2. Open **`http://plane-radar.local`** or **`http://192.168.4.1`**
3. Enter your Wi‑Fi credentials, **Latitude / Longitude**, and preferences, then save

**Reconfigure anytime** (once connected to your LAN):

1. Open **`http://plane-radar.local`** or **`http://<device-ip>`**
2. Update location, units, runways, or map outline; save

| Portal Setting | Purpose |
|----------------|---------|
| **Latitude / Longitude** | Radar center, ADS-B query center, and automatic map center |
| **Display distances in miles** | Ring scale label in **mi** instead of **km** |
| **Show airport runways** | Major-airport runway overlay (`large_airport` dataset) |
| **Show map outline** | Aviation Chart land/water fill and coastline overlay |

---

## Radar Display & Data Sources

- **Live ADS-B Traffic:** Polled every 5 s from [`https://opendata.adsb.fi/api/v3/`](https://opendata.adsb.fi/) and dead-reckoned at 4 Hz for smooth motion.
- **Flight Route Lookups:** On-demand lookup via [`https://api.adsbdb.com/v0/callsign/`](https://www.adsbdb.com/) when an aircraft is tapped, with an 8-entry RAM cache. *(Commercial flights with ICAO callsigns show airline and origin/destination; private/GA flights show `Route N/A` alongside type/registration.)*
- **Worldwide Land & Water Map:** Built-in Natural Earth 1:10m closed land polygons (`src/data/world_coastline_data.cpp`), regenerate with `python scripts/build_world_coastline.py`.
- **Major Airport Runways:** Built-in OurAirports dataset (`src/data/large_airports_data.cpp`), regenerate with `python scripts/build_large_airports.py`.

---

## Project Layout

```text
case/
  Plane_Radar_Body_Waveshare_1_28_Touch.stl
  Plane_Radar_Cover_Waveshare_1_28_Touch.stl
  Plane_Radar_Waveshare_Mod.FCStd
data/
  ui_font.vlw                  — embedded smooth UI font (Noto Sans Bold)
include/
  config.h                     — pins (SPI, I2C touch, backlight), timings, defaults
  data/
    large_airports.h
    world_coastline.h          — worldwide closed land polygon tables
  hardware/
    lgfx_config.hpp            — LovyanGFX GC9A01 + CST816S + Light_PWM config
    display.h / display_font.h
  services/
    adsb_client.h              — adsb.fi live traffic client
    flight_route.h             — on-demand adsbdb.com route lookup + cache
    map_outline.h              — optional Overpass vector cache (LittleFS)
    radar_location.h           — NVS lat/lon storage
    wifi_setup.h               — WiFiManager captive & LAN portal
  ui/
    radar_display.h            — Aviation Chart scanline fill, aircraft, detail popup
    radar_range.h / radar_theme.h / runway_overlay.h / status_screens.h
scripts/
  build_large_airports.py
  build_world_coastline.py
  merge_firmware.py
src/
  main.cpp
  data/ / hardware/ / services/ / ui/
```

---

## Building & Flashing (PlatformIO)

1. Open this folder in **VS Code** with the **PlatformIO IDE** extension.
2. Connect your ESP32-C3 Super Mini via USB-C.
   *(If flashing fails to connect, hold **BOOT**, tap **RST** or replug USB, release **BOOT**, then upload.)*
3. Build & upload:

```bash
pio run -e supermini -t upload
pio device monitor
```

### Merged Web-Flashable `.bin`

To create a single `.bin` image flashable at offset `0x0` with [esptool-js](https://espressif.github.io/esptool-js/):

```bash
pio run -e supermini
pio run -e supermini -t merge
```

Output: `.pio/build/supermini/firmware-merged.bin`.

---

## Credits & License

- Original firmware & concept: [MatixYo/ESP32-Plane-Radar](https://github.com/MatixYo/ESP32-Plane-Radar)
- Libraries: [LovyanGFX](https://github.com/lovyan03/LovyanGFX), [WiFiManager](https://github.com/tzapu/WiFiManager), [ArduinoJson](https://github.com/bblanchon/ArduinoJson)
- Map data: [Natural Earth](https://www.naturalearthdata.com/) (Public Domain), [OurAirports](https://ourairports.com/)
- License: [MIT](LICENSE)
