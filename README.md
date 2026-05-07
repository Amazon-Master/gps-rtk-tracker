# GPS RTK Tracker — Firmware

EE 2185 Circuits Design Project — University of Vermont

This firmware turns a Heltec WiFi LoRa 32 V4 and a Quectel/Waveshare LG290P RTK
GNSS receiver into a field GPS tracker. It reads high-rate NMEA from the GNSS
module, streams NTRIP/RTCM corrections over WiFi, displays live fix status on
the OLED and RGB LED, serves a phone-friendly surveying dashboard, and can send
compact LoRaWAN location uplinks to The Things Network (TTN).

## Current Status

- GNSS UART, OLED, battery display, RGB fix LED, WiFi, NTRIP, dashboard, survey
  marks, CSV/JSON/GeoJSON/KML export, and TTN OTAA uplinks are implemented.
- NTRIP has been field-tested with live RTCM bytes and RTK Float. RTK Fixed is
  still placement/environment dependent; see [RTK Float vs Fixed](#rtk-float-vs-fixed).
- TTN has been field-tested on US915 FSB2 with join requests, join accepts, and
  app-port-2 uplinks received by a TTN gateway.
- The default tracked configuration contains no WiFi, NTRIP, or TTN secrets.
  Put private credentials in ignored `config_private.h` or configure them from
  the dashboard Setup tab.
- This project is released under the MIT License. See `LICENSE`.

## File Structure

| File | What it does |
|------|-------------|
| `gps_rtk_tracker.ino` | Main sketch — setup/loop, ties everything together |
| `config.h` | All pin definitions, constants, and tunable settings |
| `gnss.h / gnss.cpp` | NMEA parser (GGA/RMC/GSV/GSA), satellite details, RTCM forwarder, GNSS reset |
| `display.h / display.cpp` | OLED display using the working Heltec V4 manual init path |
| `leds.h / leds.cpp` | RGB LED color control for fix quality |
| `lora_p2p.h / lora_p2p.cpp` | Direct P2P LoRa 14-byte position packets |
| `lora_ttn.h / lora_ttn.cpp` | TTN LoRaWAN OTAA uplinks for marked points and slow breadcrumbs |
| `radio_manager.h / radio_manager.cpp` | Selects the active radio owner: off, P2P, or TTN |
| `ntrip.h / ntrip.cpp` | WiFi NTRIP client for RTK corrections |
| `tracker.h / tracker.cpp` | Movement detection + LoRa TX trigger |
| `battery.h / battery.cpp` | Battery voltage ADC reading |
| `web_dashboard.h / web_dashboard.cpp` | ESP32-hosted phone dashboard, API, route/precision export |
| `app_log.h / app_log.cpp` | Fixed-memory recent log ring for dashboard debugging |

## Known-Good Hardware / Firmware Setup

This repo is currently being used with:

- **Heltec WiFi LoRa 32 (V4)**
- **Waveshare LG290P GNSS RTK module**
- **Heltec ESP32 Dev-Boards** library
- **USB CDC On Boot: Enabled**
- **Partition Scheme: 16M Flash (3MB APP / 9.9MB FATFS)**

For this project, the V4 setup should be treated as the reference target.

## Hardware / PCB Files

The custom PCB source and reviewed fabrication files are included under
`hardware/GPS_Tracker_V1/`:

| Path | What it is |
|------|------------|
| `hardware/GPS_Tracker_V1/source/` | KiCad source, custom footprint, and BOM CSVs |
| `hardware/GPS_Tracker_V1/gerbers_v2/` | Reviewed V1 Gerber/drill package |

The first assembled V1 board works, including charging, power-up, GNSS, WiFi,
NTRIP, dashboard, battery reading after calibration, and TTN uplinks. It should
still be treated as a prototype. Known hardware caveats:

- RGB red/blue were swapped on the assembled board; firmware compensates.
- Battery voltage required board-specific ADC calibration.
- The MCP73831 charger can run hot if `R1` sets a high charge current. For a
  cooler default, use about 5 kOhm for 200 mA or 10 kOhm for 100 mA.
- The 3.3 V LDO can become hot when the tracker is switched on and powered from
  USB. Verify real enclosure temperatures before long unattended charging/runs.
- RTK Fixed still needs controlled antenna, ground-plane, multipath, receiver,
  and NTRIP mountpoint testing.

See `hardware/GPS_Tracker_V1/README.md` before ordering or modifying the PCB.

## Arduino IDE Setup

1. Board: **WiFi LoRa 32(V4)**
2. USB CDC On Boot: **Enabled**
3. Partition Scheme: **16M Flash (3MB APP/9.9MB FATFS)**
4. LoRaWan Region: **REGION_US915** for Vermont / TTN US915
5. Library: **Heltec ESP32 Dev-Boards**
6. Avoid mixing in unrelated Heltec V3 helper libraries for this project

## CLI Build

`arduino-cli` is installed in the working environment and has been used to
compile this sketch successfully. Known-good command:

```bash
arduino-cli compile \
  --fqbn Heltec-esp32:esp32:heltec_wifi_lora_32_V4:CDCOnBoot=cdc,PartitionScheme=app3M_fat9M_16MB,LORAWAN_REGION=3 \
  --build-path /tmp/gps_rtk_tracker_build \
  /Users/noahschwartz/Documents/gps_rtk_tracker
```

## Configuration

For local WiFi/NTRIP credentials, copy `config_private.example.h` to
`config_private.h` and fill in your private values. `config_private.h` is
ignored by Git.

Put these private values in `config_private.h`:
- `WIFI_SSID` / `WIFI_PASS` — your WiFi network (for NTRIP corrections)
- `NTRIP_HOST` / `NTRIP_PORT` — your NTRIP caster endpoint
- `NTRIP_MOUNT` — find a nearby mountpoint on rtk2go.com
- `NTRIP_USER` / `NTRIP_PASS` — your caster login if required

Edit `config.h` for hardware pins and non-secret tuning values:
- `MOVE_THRESHOLD_M` — meters of movement before transmitting (default 2 m)
- `MAX_TX_INTERVAL_S` — force TX every N seconds even if stationary (default 120 s)
- `LORA_TX_POWER` — 14 dBm default, up to 22 dBm for longer range
- `NTRIP_DEBUG_STATUS_MS` — how often Serial prints WiFi/NTRIP/RTCM status
- `NTRIP_GGA_SEND_MS` — how often to send rover GGA position to a VRS caster

Saved dashboard setup values take priority over `config_private.h`. Normal
operation uses station WiFi only. If the selected WiFi profile is missing or
times out, the firmware enters setup/offline mode: it scans nearby WiFi before
starting AP mode, caches those results, then broadcasts an open setup access
point named `GPS-RTK-Setup` at `192.168.4.1`. Connect your phone to that
network and open `http://192.168.4.1/setup`.

The setup/offline page is intentionally local-only. It does not load Leaflet,
map tiles, or internet assets, so it remains useful with no hotspot available.
It shows position, fix quality, satellites/HDOP, battery, precision summary,
RTK/NTRIP status, logs, cached scan results, saved WiFi profiles, and setup
forms. While setup/offline AP is active, NTRIP WiFi retries are paused so the AP
does not fight the station radio.

The setup/offline page also includes offline surveying helpers: copy current
coordinates, save survey/waypoint marks, view saved marks, see a local
no-tile track plot, toggle marks, and view a local sky chart. Manual **Rescan**
briefly drops `GPS-RTK-Setup`, scans in station-only mode, caches fresh results,
and restarts the AP without rebooting the whole tracker.

When the tracker is already connected to normal WiFi, the full dashboard Setup
tab can also scan nearby networks and switch saved profiles. That online scan
stays in station mode and does not intentionally start `GPS-RTK-Setup`.
Use this to move between home WiFi and a phone hotspot, then save/reboot or
select a saved profile.

The Setup tab also controls radio behavior:
- `Radio off` keeps the SX1262 idle.
- `P2P LoRa` uses the direct 14-byte local packet format.
- `TTN LoRaWAN` uses OTAA with dashboard-entered DevEUI, JoinEUI/AppEUI, and
  AppKey.

P2P and TTN cannot run at the same time because they share the same SX1262
radio. Pick one mode, save, and reboot.

## How It Works

1. On boot, initializes USB serial, LoRa, OLED, RGB LED, GNSS UART, battery monitor, and WiFi/NTRIP logic.
2. Parses NMEA sentences from the LG290P at 460800 bps.
3. If WiFi is configured, connects to an NTRIP caster and forwards RTCM corrections to the LG290P for RTK.
4. RGB LED shows fix quality: Red = No Fix, Blue = 3D, Cyan = SBAS, Yellow = RTK Float, Green = RTK Fixed.
5. When position changes by more than the movement threshold, the firmware sends a 14-byte LoRa packet with lat/lon/alt/fix/battery.
6. OLED shows coordinates, fix type, satellite count, HDOP, and battery voltage.
7. If WiFi is connected, a phone on the same network can open the ESP32 dashboard for live position, precision scatter, satellite details, logs, and exports.

## Web Dashboard

The firmware hosts a small dependency-free dashboard on the ESP32 using
`WiFiServer`. NTRIP still owns WiFi connection setup; the dashboard is available
whenever the board is on WiFi.

Open one of these from a phone or laptop on the same network:

- `http://gps-rtk.local/` if mDNS resolves
- `http://<board-ip>/` using the IP printed in Serial Monitor

Dashboard tabs:

- **Track**: live fix, battery, position, current map marker, route line, and
  precision radius rings
- **Track map**: online Leaflet map with street and satellite/imagery layers,
  current position marker, route line, Google Maps link, and copy-coordinate
  action. Internet is required on the phone for map tiles.
- **Precision**: stationary scatter plot with point count, RMS, CEP50-style
  median radius, approximate 95% radius, max radius, mean position, and 50%/95%
  radius circles
- **RTK**: NTRIP state, caster/mountpoint, RTCM byte counters, stream age, GGA
  send count, socket available-byte diagnostics, last RTCM sample in hex, and
  time/percent spent in each fix mode since boot. It also shows approximate
  correction-session data usage for hotspot planning.
- **Survey**: mark the current valid RTK/GNSS position as a named point, or save
  a 10/30/60 second averaged point from retained precision samples. Marked
  points show in a table and on the map, are saved in ESP32 flash, and survive
  reboot.
- **Setup**: save WiFi/NTRIP settings to ESP32 flash so changing hotspots does
  not require reflashing firmware. In setup/offline AP mode, the simplified
  local page also lists saved WiFi profiles and startup-cached scan results.
  The full dashboard Setup tab also saves radio mode, P2P TX enable, and TTN
  settings.
- **Debug**: WiFi/NTRIP/LoRa/GNSS status, recent firmware logs, satellite rows,
  export links, and bench hardware tests for LEDs, battery ADC, RTK_STAT, GNSS
  reset, and radio test TX

## RTK Float vs Fixed

RTK Float means the receiver is using RTCM corrections but has not resolved the
integer carrier-phase ambiguities tightly enough for RTK Fixed. Good WiFi alone
does not guarantee RTK Fixed; the receiver needs a stable antenna, strong sky
view, low multipath, compatible correction messages, and enough uninterrupted
time with good geometry.

Useful checks:

- Confirm the RTK tab shows increasing RTCM bytes and `last_rtcm=0s`.
- Confirm the GGA quality changes from normal 3D (`1`) to RTK Float (`5`).
- Keep the antenna still for several minutes; movement and hand contact can
  prevent ambiguity resolution.
- Move away from windows, walls, cars, metal railings, roofs, and trees.
  Multipath can look like “great sky view” while still blocking RTK Fixed.
- Use a ground plane under the antenna if the antenna type expects one.
- Verify the NTRIP mountpoint is intended for your receiver/area and emits MSM
  or otherwise compatible multi-constellation RTCM.
- If Float is stable but Fixed never appears outdoors, capture the RTK tab plus
  Serial logs and compare receiver firmware/configuration against the LG290P
  RTK manual.

API endpoints:

- `GET /api/status` — live GNSS, battery, WiFi, route, and satellite JSON
- `GET /api/debug` — heap, route/log counts, RTK pin, NTRIP, and LoRa summary
- `GET /api/logs` — recent fixed-memory firmware logs
- `GET /api/export.csv` — retained route/precision points as CSV
- `GET /api/export.json` — retained route/precision points as JSON
- `GET /api/export.geojson` — saved survey marks as GeoJSON
- `GET /api/export.kml` — saved survey marks as KML
- `POST /api/clear` — clears route/precision history

Large log/export responses are streamed in small batches so GNSS, NTRIP, LoRa,
and tracker logic keep running between chunks. `GET /api/clear` is intentionally
not destructive.

If `http://gps-rtk.local/` does not resolve on a phone hotspot, use the IP shown
on the OLED. The bottom OLED row rotates between battery status, `Web:<board-ip>`
after WiFi connects, and `AP SETUP:<setup-ip>` whenever setup AP mode is active.
Serial NTRIP status lines also show `setup_ap=active` or `setup_ap=inactive`.

The embedded map does not use the Google Maps JavaScript API and does not require
paid Google API requests. Google Maps is used only as an outbound link for the
current coordinates.

For Burlington/Vermont testing, the dashboard includes Vermont VCGI "Best of
Color Web Mercator" orthoimagery as the preferred high-detail map layer, with
OpenStreetMap and Esri imagery as fallbacks. The phone downloads map tiles from
the internet; the ESP32 only serves the dashboard and live GPS/RTK data.

Route history and precision history are now separate. Route history is still
movement-filtered so travel tracks do not fill with repeated stationary points.
Precision history samples every dashboard interval while the fix is valid, so
stationary RTK testing can collect centimeter-level scatter even when the route
does not move enough to add a new track point. CSV/JSON exports include both
sets plus survey marks with a `kind` field and are sent as browser download
attachments.

For live display, the dashboard sends a decimated view across the retained
history instead of only the newest points. Exports still stream the full
retained route, precision, and mark buffers.

The setup form sends credentials in a local POST body rather than in the URL.
The setup AP is intentionally open right now, so use it as a short-lived local
setup surface on your own bench or field hotspot, not on an untrusted shared
network.

Blank password fields on setup pages preserve existing saved WiFi/NTRIP/TTN
secrets. Type a new password/key only when you want to replace the saved value.
If network scan shows no results, type the SSID manually; some hotspots only
advertise while their setup screen is open or after compatibility mode is
enabled. The tracker does not scan while a phone or laptop is actively using
the setup AP; instead it briefly drops the AP for manual rescan, or scans before
starting `GPS-RTK-Setup` and serves the cached list for stability.

Scan results hide blank hidden SSIDs and merge duplicate SSID names by keeping
the strongest signal. Nearby WiFi Direct/printer/device networks such as
`DIRECT-*` may still appear because they are real nearby WiFi advertisers.

The precision plot and the setup/offline local track plot support pinch/scroll
zoom and drag pan. The offline plot remains tile-free on purpose, so it works
when the phone is connected only to `GPS-RTK-Setup` with no internet.

Satellite summary cards show used/visible counts by constellation, high
elevation counts, SNR, and best-effort signal/band labels when the LG290P
reports optional NMEA GSV signal IDs. `Used` means the satellite appears in the
receiver's GSA solution list. SBAS satellites can be tracked but unused, which
is normal if the receiver is not applying SBAS directly or RTK/NTRIP is the
active correction source.

## TTN LoRaWAN

TTN support is for low-rate location reporting when you are away from WiFi, not
for centimeter-rate live plotting or RTK corrections. The local dashboard over
WiFi remains the high-detail surveying view.

Recommended first setup:

1. In The Things Stack / TTN Console, create an application.
2. Register an end device manually with OTAA.
3. Use LoRaWAN 1.0.x settings with frequency plan
   **United States 902-928 MHz, FSB 2 (used by TTN)**, then generate or enter:
   - DevEUI, 16 hex characters
   - JoinEUI/AppEUI, 16 hex characters
   - AppKey, 32 hex characters
4. On the tracker dashboard Setup tab, choose `TTN LoRaWAN`, enter those values,
   choose the US915 sub-band, save, and reboot.
5. Watch TTN Console **Live Data** for join and uplink events.

Important: the Heltec board package defaults the LoRaWAN compile option to
`REGION_EU868`. For this Vermont / TTN setup, the sketch must be uploaded with
Arduino IDE **Tools > LoRaWan Region > REGION_US915** or the CLI FQBN option
`LORAWAN_REGION=3`. If the tracker is compiled for the wrong region, it will
not join TTN even when the DevEUI, JoinEUI, AppKey, and sub-band are correct.
On boot, Serial now prints the compiled TTN region and channel mask; for TTN
US915 FSB2 it should show `US915` and a mask containing `FF00` plus `0002` in
the fifth word.

The Heltec LoRaWAN stack also needs the board's chip-specific Heltec license to
be activated. If Serial prints `Please provide a correct license!`, use
Heltec's license lookup for the printed `ESP32ChipID`, send
`AT+CDKEY=<32 hex chars>` in Serial Monitor, then reboot. After activation,
TTN startup should print
`[TTN] Calling Mcu.begin()` followed by `[TTN] Mcu.begin() returned`.

If the tracker appears stuck on the OLED initialization screen immediately
after saving TTN settings, hold the Heltec **PRG/BOOT** button while pressing
reset or power-cycling. Firmware safe mode forces the radio off for that boot
and starts setup/offline mode so the dashboard can be reached again. From the
Setup tab, save `Radio off` or correct the TTN credentials, then reboot normally.

The firmware defaults to unconfirmed uplinks to avoid consuming downlink budget.
The Things Network Sandbox fair-use docs limit nodes to 30 seconds uplink
airtime per 24 hours and 10 downlinks per 24 hours, so keep payloads tiny and
breadcrumb intervals in minutes, not seconds.

Survey marks are prioritized over breadcrumbs. Manual marked-point uplinks use a
shorter minimum gap (`TTN_MARK_MIN_GAP_MS`, 15 seconds by default), while
breadcrumbs keep a longer safety floor. If the LoRaWAN MAC is busy, a pending
mark remains queued and is retried instead of being silently dropped.

TTN payload on app port 2 is 16 bytes:

| Offset | Size | Content |
|--------|------|---------|
| 0 | uint8 | kind: `1` breadcrumb, `2` marked point |
| 1 | uint8 | sequence counter |
| 2-5 | int32 BE | latitude, degrees x 1e7 |
| 6-9 | int32 BE | longitude, degrees x 1e7 |
| 10-11 | int16 BE | altitude, meters x 10 |
| 12 | uint8 | fix type |
| 13 | uint8 | battery percent |
| 14 | uint8 | HDOP x 10 |
| 15 | uint8 | satellites in use |

TTN JavaScript uplink decoder:

```js
function s32(b, i) {
  var v = (b[i] << 24) | (b[i + 1] << 16) | (b[i + 2] << 8) | b[i + 3];
  return v;
}

function s16(b, i) {
  var v = (b[i] << 8) | b[i + 1];
  return v & 0x8000 ? v - 0x10000 : v;
}

function decodeUplink(input) {
  var b = input.bytes;
  if (b.length !== 16) {
    return { data: {}, errors: ["expected 16 byte GPS RTK payload"] };
  }
  return {
    data: {
      kind: b[0] === 2 ? "mark" : "breadcrumb",
      sequence: b[1],
      latitude: s32(b, 2) / 10000000,
      longitude: s32(b, 6) / 10000000,
      altitude_m: s16(b, 10) / 10,
      fix_type: b[12],
      battery_percent: b[13],
      hdop: b[14] / 10,
      satellites: b[15]
    }
  };
}
```

## Wiring (Breadboard or PCB)

```text
Waveshare LG290P    →    Heltec V4
─────────────────────────────────────
3V3                 →    3V3
GND                 →    GND
TXD3                →    GPIO38
RXD3                →    GPIO39
PWR                 →    3V3
```

## Important Debugging History: V4 OLED Issue

A major early issue on this project was that the board would repeatedly connect and disconnect over USB whenever the OLED was initialized through the standard Heltec display path.

### Symptom

Using this path caused repeated resets on the Heltec V4:

```cpp
Heltec.begin(true, true, true, true, LORA_BAND);
```

or any equivalent setup that relied on the built-in `Heltec.display` initialization.

### Root Cause

On this hardware and library combination, the built-in display init path was not stable. The board was stable with GNSS and LoRa enabled, but the OLED path through `Heltec.begin(true, ...)` was the failing piece.

### Verified Fix

The working solution is:

1. Start Heltec with the display disabled.
2. Manually enable the OLED power rail through `Vext`.
3. Manually initialize the OLED using `SSD1306Wire`.

The main project now uses this pattern.

### Known-Good OLED Init Pattern

```cpp
#include <heltec.h>
#include "HT_SSD1306Wire.h"

SSD1306Wire oled(0x3c, 500000, SDA_OLED, SCL_OLED, GEOMETRY_128_64, RST_OLED);

static void display_power_on() {
  pinMode(Vext, OUTPUT);
  digitalWrite(Vext, LOW);
}

void setup() {
  delay(2000);

  Heltec.begin(false, true, true, true, LORA_BAND);

  display_power_on();
  delay(100);

  oled.init();
  oled.clear();
  oled.drawString(0, 0, "OLED working");
  oled.display();
}
```

### Important Note

Do **not** assume `Heltec.display` is valid in this project. The display code was rewritten to use its own dedicated `SSD1306Wire oled(...)` object instead.

## GNSS Notes

- The LG290P UART path has been verified working at **460800 baud**.
- Coordinates are stored as `double` in firmware so RTK-level centimeter
  thresholds are not lost to single-precision float rounding.
- The parser now tracks GSV/GSA satellite details for the dashboard: talker,
  PRN/SVID, elevation, azimuth, SNR, and whether a satellite is used in the
  current fix. Stale satellites and stale GSA used flags age out.
- The dashboard maps satellite talkers to constellation/country labels:
  GPS/USA, GLONASS/Russia, Galileo/EU, BeiDou/China, QZSS/Japan, and Mixed
  GNSS. The Debug tab includes a sky-view plot from azimuth/elevation data.
- Indoors, the display may show **NO FIX**, which is expected.
- If you want raw NMEA in the serial monitor, you must explicitly print it in the GNSS parser path. Parsing alone will not echo NMEA automatically.

## Serial Debugging

Open Serial Monitor at **115200 baud** with **USB CDC On Boot: Enabled**.

NTRIP debug output prints:
- WiFi state, IP address, and RSSI
- caster host, port, mountpoint, and username, but never the password
- caster response such as `ICY 200 OK` or HTTP errors
- synthetic rover GGA sentences sent upstream to VRS casters
- stream active/inactive state
- total RTCM bytes forwarded to the GNSS module
- age of the last RTCM byte received
- current GNSS fix label, validity, satellite count, HDOP, and RTK status pin

For VRS mountpoints such as `VRS_RTCM3`, the caster may not stream RTCM until
the rover sends a valid NMEA GGA position. The firmware sends GGA after the
caster accepts the connection and repeats it while streaming.

If `rtcm=0B` stays at zero after `Sent rover GGA to caster`, the board is not
receiving correction data from the caster. If RTCM bytes increase but the GNSS
fix never improves outdoors, check the LG290P RTCM UART path and mountpoint
compatibility.

Latest field evidence: the board can show `NTRIP_STREAMING`, `ICY 200 OK`, and
repeated GGA sends while `socket_available=0`, `rtcm=0B`, and
`last_rtcm=never`. One suspicious detail was synthetic GGA time `000000.00`.
Current code should prefer the LG290P's raw GGA sentence, including its real UTC
time and checksum, before falling back to synthetic GGA.

Follow-up field test: after the raw-GGA change, the dashboard showed real RTCM
traffic and RTK Float in a non-ideal location. That confirms the previous `0B`
stream issue is no longer the primary blocker. Better sky view is still needed
to confirm stable RTK Fixed.

The RTK dashboard tab exposes extra evidence for `rtcm=0B` cases: stream age,
GGA send count/age, socket available bytes, current stream bytes, and a short
hex sample of the most recent RTCM payload. RTCM is binary, so the dashboard
does not dump the full raw stream as text.

It also shows whether the last GGA sent to the caster came from the raw LG290P
NMEA stream or from the firmware's synthetic fallback. For VRS mountpoints, raw
GGA is preferred because it preserves the module's UTC time, talker ID, and
checksum.

The data usage number is an estimate of NTRIP correction traffic handled by the
firmware: RTCM bytes received plus NTRIP request/GGA bytes sent. It is useful
for hotspot planning but will not exactly match a carrier bill because WiFi,
TCP/IP, DNS, reconnects, dashboard browsing, and map tiles add overhead.

## Pin Notes

- RGB LED channels on the first assembled PCB are GPIO33 red, GPIO5 green, and
  GPIO2 blue.
  The PCB schematic should route these pins to the matching RGB LED anodes;
  avoid GPIO45/GPIO46 for LEDs because they are ESP32-S3 strapping pins.
- GPIO6 is used for external battery ADC input and GPIO37 enables the battery divider.
  The custom PCB must actually connect these to a battery divider/control
  circuit; otherwise battery voltage readings will be floating/useless. GPIO1
  is left unused to avoid conflicting with the Heltec onboard `VBAT_Read` path.
- First board bring-up measured real battery voltage at `3.814 V` while the
  ideal firmware divider math reported `3.01 V`. Firmware now keeps the
  nominal `4.9x` divider ratio and applies `VBAT_CALIBRATION_SCALE=1.26711`.
  Recheck this with a multimeter if resistor values, ADC wiring, or PCB
  revision changes.
- GPIO4 is used for the Waveshare RTK status input. The RGB LED common-cathode
  note refers to the LED package pin 4 tied to ground, not ESP32 GPIO4.
- Optional LG290P UART2 wiring matches firmware as GPIO43 RX from TXD2 and
  GPIO44 TX to RXD2.

Manual pin labels from Heltec WiFi LoRa 32 V4.2.0 to preserve:
- GPIO1 = `VBAT_Read`
- GPIO37 = `ADC Ctrl`
- GPIO40 = `GNSS_Wakeup`
- GPIO42 = `GNSS_RST`
- GPIO41 = `GNSS_PPS`
- GPIO39 = `GNSS_TX`
- GPIO38 = `GNSS_RX`
- GPIO36 = `Vext_Ctrl`
- GPIO35 = onboard `LED`
- GPIO21 = `OLED RST`
- GPIO7 = `V_FEM_Control`
- GPIO0 = `PRG Button`
- GPIO19/GPIO20 = USB D-/D+

### Low-Power Battery Divider

Use GPIO6 as the ADC sense node and GPIO37 as the active-high divider enable.
For the low-power option, use a small P-channel MOSFET to switch VBAT into the
divider and an NPN transistor, similar to the GNSS reset Q1 pattern, to pull
the MOSFET gate low when GPIO37 is HIGH.

Recommended shape:

```text
VBAT ── P-MOS source
P-MOS drain ── 390k ──+── 100k ── GND
                      |
                    GPIO6

P-MOS gate ── 1M ── VBAT
P-MOS gate ── NPN collector
NPN emitter ── GND
GPIO37 ── 10k ── NPN base
NPN base ── 100k ── GND  optional pulldown
```

Behavior:
- GPIO37 LOW: P-MOS gate is pulled up to VBAT, divider is off.
- GPIO37 HIGH: NPN pulls P-MOS gate low, divider turns on, GPIO6 reads VBAT.
- GPIO6 is `ADC1_CH5` in the Heltec manual. GPIO37 is `ADC Ctrl`.
- Avoid GPIO7 for this control signal because the Heltec pin table labels it
  `V_FEM_Control`; also leave GPIO40 available for `GNSS_Wakeup`.

### Custom PCB Power Path

The custom board has its own USB-C charger and 3.3 V supply path:

```text
USB-C VBUS -> +5V -> MCP73831 charger -> VBAT
USB-C VBUS -> +5V -> MAX40200 ideal diode -> SYS_IN
Battery JST -> VBAT -> MAX40200 ideal diode -> SYS_IN
SYS_IN -> power switch -> SYS_SW -> XC6220 3.3 V regulator -> 3V3 rails
```

Practical behavior:

- USB plugged in, switch ON: the tracker can run from USB power through the
  `+5V -> ideal diode -> SYS_IN -> switch -> regulator` path, and the battery
  can charge at the same time through the MCP73831.
- USB plugged in, switch OFF: the battery can still charge, but `SYS_SW` is
  off, so the tracker side should be off.
- Battery only, switch ON: the tracker runs from `VBAT -> ideal diode ->
  SYS_IN -> switch -> regulator`.
- Battery only, switch OFF: the battery is connected to the charger/power-path
  input but the tracker side is off except for tiny leakage through the
  charger/ideal-diode circuitry.
- Laptop connected to the Heltec board's own USB port is different from the
  custom board USB-C charger input. The custom PCB does not route its `+5V`
  net into the Heltec 5V pin, and the Heltec 5V pins are marked unconnected in
  the reviewed board file.

## LoRa Packet Format (14 bytes)

| Offset | Size | Content |
|--------|------|---------|
| 0-3 | int32 | Latitude (degrees × 1e7) |
| 4-7 | int32 | Longitude (degrees × 1e7) |
| 8-9 | uint16 | Altitude (cm) |
| 10 | uint8 | Fix quality (0-6) |
| 11 | uint8 | Battery percent (0-100) |
| 12 | uint8 | Sequence counter |
| 13 | uint8 | HDOP × 10 |

## Next Cleanup Items

A few project notes still worth cleaning up later:

- Real WiFi or NTRIP credentials should stay in ignored `config_private.h`, not
  tracked source files.
- Decide whether the MCP73831 `PROG` resistor should stay at roughly `500 mA`
  charge current or be relaxed for a smaller LiPo pack.
- RTK Fixed still needs more controlled outdoor testing and receiver/mountpoint
  tuning.

## Bring-Up Notes

Key hardware lessons from bring-up:

- Heltec V4 board is stable
- LG290P GNSS UART path is working
- OLED works through manual `Vext + SSD1306Wire` initialization
- The unstable built-in `Heltec.begin(true, ...)` display path should be avoided for this project

## PCB / Fabrication Status

The custom PCB and firmware were brought back into alignment around these final
choices:

- RGB LED channels moved off ESP32-S3 strapping pins. The first assembled PCB
  has red and blue physically swapped from the earlier schematic note, so
  firmware now targets `GPIO33` red, `GPIO5` green, and `GPIO2` blue.
- External battery monitor uses `GPIO6` for `VBAT_SENSE` and `GPIO37` for the
  active-high divider enable
- Optional LG290P UART2 matches firmware as `GPIO43` RX from `TXD2` and
  `GPIO44` TX to `RXD2`

Final low-power battery divider intent:

```text
VBAT -> P-MOS source
P-MOS drain -> 390k -> VBAT_SENSE -> 100k -> GND
VBAT_SENSE -> GPIO6
C11 0.1uF -> GND

P-MOS gate -> 1M -> VBAT
P-MOS gate -> NPN collector
NPN emitter -> GND
GPIO37 -> 10k -> NPN base
NPN base -> 100k -> GND   optional pulldown
```

As-built calibration note:

- The first assembled PCB charged and powered up cleanly.
- The measured LiPo voltage was `3.814 V` while firmware reported `3.01 V`
  before calibration.
- `config.h` now applies `VBAT_CALIBRATION_SCALE=1.26711` on top of the ideal
  `VBAT_DIVIDER_RATIO=4.9`.
- The web dashboard hardware battery test also reports ADC voltage and raw ADC
  count so future calibration can be done without guessing.

Notes from the later PCB reviews:

- The D2 RGB LED annular-ring issue was fixed by increasing the THT pad size.
- The Heltec-facing silkscreen labels were updated to match the new pin map.
- Top and bottom GND pours were added.
- The reviewed `GERBAL v2` package moved the three `3.2 mm` holes into
  `NPTH.drl` and left `Edge_Cuts` as the outer rounded rectangle only.
- Based on the final Gerber and drill pass, `GERBAL v2` was considered
  comfortable to send to JLCPCB.
- Older `FINAL GERBAL` notes about macOS `__MACOSX` archive files and internal
  circles on `Edge_Cuts` applied to that older package. The later reviewed
  `GERBAL v2` set corrected the mounting-hole/outline issue.
