# GPS RTK Tracker Digi-Key Order BOM

This is a purchase-ready BOM for the current PCB in
`/Users/noahschwartz/Documents/GPS_PCB/GPS_Tracker_V1/GPS_Tracker_V1.csv`.

It is based on the current PCB footprints first, then cross-checked against the
older design docs and current Digi-Key listings.

## Assumptions

- `J3` and `J4` are the already-owned modules:
  - Heltec WiFi LoRa 32 V4
  - Waveshare LG290P GNSS RTK module
- The PCB uses direct module footprints, so this list does **not** add extra
  female socket headers.
- `TP1` to `TP4` are bare PCB test pads and need no purchased parts.
- `Q3` should be bought as the exact `BS250P` part, even though the KiCad CSV
  still says generic `BS250`.
- The ceramic THT capacitor footprints are a little awkward:
  - `C3`, `C4`, `C8`, `C9` footprints are nominal `2.50 mm` pitch
  - `C6`, `C7`, `C11` footprints are nominal `2.00 mm` pitch
  - the best Digi-Key leaded ceramic parts found are `2.54 mm` pitch
  - this is electrically fine, but you should expect slight lead forming during
    assembly

## Buy List

| Ref | PCB Qty | Suggested Buy Qty | Exact Manufacturer Part | Digi-Key Part Number | Notes |
| --- | ---: | ---: | --- | --- | --- |
| C1, C2 | 2 | 4 | Rubycon `50YXJ4.7M5X11` | `50YXJ4.7M5X11-ND` | 4.7 uF, 50 V, radial electrolytic, 5 mm dia, 2.00 mm pitch |
| C3, C4 | 2 | 4 | KEMET `C315C105K3R5TA` | `399-9714-ND` | 1 uF, 25 V, X7R, radial ceramic, 2.54 mm lead spacing; slight lead forming needed |
| C5 | 1 | 2 | Rubycon `50PX10MEFC5X11` | `1189-1400-ND` | 10 uF, 50 V, radial electrolytic, 5 mm dia, 2.00 mm pitch |
| C6, C7 | 2 | 4 | KEMET `C324C106K3R5TA` | `399-13950-ND` | 10 uF, 25 V, X7R, radial ceramic, 2.54 mm lead spacing; tighter fit than footprint nominal |
| C8, C9, C11 | 3 | 6 | KEMET `C320C104K5R5TA` | `399-4264-ND` | 0.1 uF, 50 V, X7R, radial ceramic, 2.54 mm lead spacing |
| D1 | 1 | 2 | Kingbright `WP710A10YD` | `754-1602-ND` | 3 mm yellow THT charge LED |
| D2 | 1 | 2 | Kingbright `WP154A4SUREQBFZGC` | `754-1615-ND` | 5 mm RGB, common cathode, THT |
| J1 | 1 | 2 | GCT `USB4125-GF-A` | `2073-USB4125-GF-ACT-ND` | Exact match for current USB-C footprint |
| J2 | 1 | 2 | JST `B2B-PH-K-S` | `455-1704-ND` | Exact match for current battery connector footprint |
| J5 | 1 | 2 | Sullins `PRPC003SAAN-RC` | `S1011EC-03-ND` | 1x03, 2.54 mm vertical header |
| Q1, Q2 | 2 | 4 | Diotec `2N3904` | `5245-2N3904-ND` | Active TO-92 2N3904 source |
| Q3 | 1 | 2 | Diodes Inc. `BS250P` | `BS250P-ND` | Buy this exact part instead of generic BS250 |
| R1 | 1 | 3 | Yageo `MFR-25FBF52-2K` | `2.00KXBK-ND` | 2.0 kOhm, 1%, 1/4 W metal film |
| R2, R3 | 2 | 6 | Stackpole `CF14JT5K10` | `CF14JT5K10CT-ND` | 5.1 kOhm, 5%, 1/4 W |
| R4, R12, R14 | 3 | 8 | Stackpole `CF14JT100K` | `CF14JT100KCT-ND` | 100 kOhm, 5%, 1/4 W |
| R5 | 1 | 4 | Stackpole `CF14JT1K00` | `CF14JT1K00CT-ND` | 1 kOhm, 5%, 1/4 W |
| R6 | 1 | 4 | Stackpole `CF14JT470R` | `CF14JT470RCT-ND` | 470 Ohm, 5%, 1/4 W |
| R7 | 1 | 4 | Stackpole `CF14JT1M00` | `CF14JT1M00CT-ND` | 1 MOhm, 5%, 1/4 W |
| R8, R9, R10 | 3 | 8 | Stackpole `CF14JT220R` | `CF14JT220RCT-ND` | 220 Ohm, 5%, 1/4 W |
| R11 | 1 | 4 | Stackpole `CF14JT390K` | `CF14JT390KCT-ND` | 390 kOhm, 5%, 1/4 W |
| R13 | 1 | 4 | Stackpole `CF14JT10K0` | `CF14JT10K0CT-ND` | 10 kOhm, 5%, 1/4 W |
| SW1 | 1 | 2 | Würth Elektronik `450301014042` | `450301014042-ND` | Exact match for current `WS-SLTV` slide-switch footprint |
| U1 | 1 | 2 | Microchip `MCP73831T-2ACI/OT` | `MCP73831T-2ACI/OTCT-ND` | Exact charger IC |
| U2A1, U2B1 | 2 | 4 | Analog Devices / Maxim `MAX40200AUK+T` | `MAX40200AUK+TCT-ND` | Ideal-diode ICs |
| U3 | 1 | 2 | Torex `XC6220D331MR-G` | `893-XC6220D331MR-GCT-ND` | Exact current LDO choice |

## Do Not Buy In This Digi-Key Cart

| Ref | Reason |
| --- | --- |
| J3 | Already-owned Heltec WiFi LoRa 32 V4 module |
| J4 | Already-owned Waveshare LG290P GNSS RTK module |
| TP1 to TP4 | Bare copper test pads, no components needed |

## Optional System-Level Items Not In The PCB BOM

These are not part of the bare PCB BOM, but you may still need them for a full
working build:

- Single-cell battery with JST-PH 2.0 connector
- Quad-band active GNSS antenna for the LG290P
- 915 MHz LoRa antenna for the Heltec board

## Remaining Caveats Before Ordering

1. The order above is the best exact Digi-Key match I found for the **current**
   PCB.
2. The main non-perfect mechanical area is the leaded ceramic capacitors:
   `C3/C4/C6/C7/C8/C9/C11`. They are the right electrical parts, but some will
   need lead forming because the PCB footprints are tighter than the common
   Digi-Key radial ceramic spacing.
3. The switch should now be bought as Würth `450301014042`, not the older
   `EG1224`, because the current PCB footprint is the Würth `WS-SLTV` footprint.
4. The MOSFET should now be bought as exact `BS250P`, not generic `BS250`.
