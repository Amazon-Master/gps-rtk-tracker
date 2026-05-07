# GPS Tracker V1 PCB

This folder contains the custom through-hole PCB source and fabrication files
used for the first assembled GPS RTK tracker board.

## Folder Contents

| Path | Contents |
| --- | --- |
| `source/` | KiCad project, schematic, PCB layout, BOM CSV, and custom Heltec V4 footprint |
| `gerbers_v2/` | Reviewed Gerber/drill fabrication package for the V1 board |

## Current Board Status

The first assembled board powers up, charges the battery, runs the Heltec and
LG290P modules, reads GNSS, connects to WiFi/NTRIP, and has reached RTK Float in
field testing. Treat the hardware as a working first prototype, not a finished
reference design.

## Known V1 Issues And Improvements

- The RGB LED red and blue channels were swapped on the assembled board. The
  current firmware compensates by mapping red to GPIO33, green to GPIO5, and
  blue to GPIO2.
- The battery ADC required calibration after assembly. The current firmware uses
  the measured calibration value for this board, but a new PCB revision should
  verify resistor values, divider enable behavior, and ADC scaling again.
- The MCP73831 charger is a linear charger in a small SOT-23-5 package. The
  original 2 kOhm PROG resistor sets about 500 mA and can run hot. For a safer
  default, use about 5 kOhm for 200 mA or 10 kOhm for 100 mA unless the board
  copper, battery, and enclosure thermal behavior have been tested.
- The XC6220 3.3 V LDO can become the dominant hot part when the tracker is on
  and the board is powered from USB. Check regulator temperature under the real
  GNSS, WiFi, OLED, and radio load before enclosing the board.
- RTK Fixed still needs controlled outdoor testing with a stable antenna setup,
  good ground plane, low multipath, and a compatible NTRIP/RTCM mountpoint.
- Review charger current, thermal copper, ground pour/stitching, silkscreen,
  and mechanical holes before using this PCB as the basis for another order.

## Fabrication Notes

`gerbers_v2/` is the preferred fabrication set. Older Gerber folders from the
working directory are intentionally not included here because they contained
earlier outline, hole, and archive-cleanliness issues.

Before ordering another board:

1. Open the KiCad PCB and run DRC.
2. Inspect `gerbers_v2/` in the PCB manufacturer viewer.
3. Confirm the three mounting holes are drilled/routed as intended.
4. Confirm charge-current resistor `R1` matches the battery and thermal target.
5. Confirm the BOM parts match the actual footprints and assembly method.
