# JC02 Sensor + ESP32-S3 Bridge

Interface and firmware for a **JC02 laser distance sensor** connected to an **ESP32-S3**.

- Sensor product page: https://www.aliexpress.com/item/1005010430761656.html
- Firmware (`Arduino`) runs on ESP32-S3 and converts sensor UART frames into line-delimited JSON over USB serial.
- Desktop app (`Python + Tkinter`) sends commands and displays live distance measurements.

## Repository Layout

```text
JC02-1_tk_interface.py         # Desktop GUI (PC side)
requirements.txt               # Python dependencies
JC02-1-firmware/
  JC02-1-firmware.ino          # ESP32-S3 firmware
```

## JC02-1 Module Reference (from seller listing)

This section summarizes the AliExpress listing details that are most relevant for integration with this repository.

### Core Specs

- Laser: `905 nm` semiconductor laser
- Interface: `UART TTL` (`8N1`, no parity, no flow control)
- Supply voltage: `3.3 V` to `3.8 V` (**do not use 5 V directly**)
- Default baud: `9600`; optional `115200`
- Resolution: `0.1 m`
- Typical response time: `<= 200 ms` (listing also notes max measurement time up to `<= 0.9 s`)
- Claimed accuracy: `±0.6 m` (<200 m), `±0.5%` (>=200 m)

### Mechanical / Environmental (listing)

- Dimensions: `27.5 x 25 x 12.8 mm`
- Weight: `~10.5 g`
- Lens waterproof rating: `IPX7`
- Operating temperature: `0°C to +50°C`

### Wire Color Pinout (listing)

- `GND` — white
- `VCC` — light blue
- `NC` — green
- `UART TX` — yellow
- `UART RX` — black
- `Power ON` — red

### Power ON Pin Behavior

- Power ON `LOW` = module OFF
- Power ON `HIGH` (`3.3 V`) = module ON
- Recommended: control ON/OFF via `Power ON` pin instead of hard-switching `VCC`
- Ensure common ground between sensor and ESP32-S3

## Hardware

### Target MCU

- ESP32-S3

### Sensor Wiring (from firmware)

Defined in `JC02-1-firmware.ino`:

- `SENSOR_RX_PIN = D9`  (ESP RX  <- sensor TX, yellow)
- `SENSOR_TX_PIN = D8`  (ESP TX  -> sensor RX, black)

Also connect:

- Common GND between ESP32-S3 and sensor
- Sensor VCC in `3.3 V` to `3.8 V` range
- Sensor `Power ON` pin held HIGH (`3.3 V`) to enable module

> Important: If your board only has `5 V`, use a regulator (for example `AMS1117-3.3`) before the sensor VCC.

## Firmware Behavior

The firmware bridges two serial links:

- `Serial` (USB to PC): `115200` baud
- `Serial1` (ESP32-S3 to sensor): starts at `9600` baud (can switch to `115200`)

On boot, firmware emits a JSON hello message similar to:

```json
{"type":"hello","dev":"JC02_bridge","usb_baud":115200,"sensor_baud":9600,"rx_pin":9,"tx_pin":8}
```

### Supported USB Commands

Send one command per line (`\n`):

- `m` → single measurement
- `c on` → continuous measurement ON
- `c off` → continuous measurement OFF
- `baud 9600` → sensor UART = 9600
- `baud 115200` → sensor UART = 115200

### Sensor Frame Format (UART protocol)

Sensor command/response frames follow:

`AE A7 [LEN] [ADDR] [CMD] [DATA...] [CHECKSUM] BC BE`

- Header: `AE A7`
- Wrap/end: `BC BE`
- Checksum: sum over bytes from `LEN` through last data byte (low 8 bits)

The firmware parser in this repo uses this framing and validates both length and checksum.

### Sensor Commands Used by This Firmware (hex)

- Single measurement: `AE A7 04 00 05 09 BC BE`
- Continuous start: `AE A7 04 00 0E 12 BC BE`
- Continuous stop: `AE A7 04 00 0F 13 BC BE`
- Set sensor baud to 115200: `AE A7 05 00 0C 01 02 BC BE`

Optional command from listing (not currently exposed in PC GUI):

- Reset: `AE A7 05 00 0B 00 10 BC BE` (silent reset; no response expected)

### JSON Responses

Common message types:

- `{"type":"hello", ...}`
- `{"type":"ack", ...}` for command acknowledgements
- `{"type":"meas", ...}` for measurements
- `{"type":"err", ...}` for parser/protocol errors

Example successful measurement:

```json
{"type":"meas","ok":true,"m":1.2,"raw_tenths":12,"unit_code":1,"unit":"m","checksum_ok":true,"len_ok":true}
```

Note on distance fields from listing:

- Current firmware uses the crowfly distance field from MMSG.
- Other fields documented in MMSG are reserved in many module variants and may return zero.

Example failure:

```json
{"type":"meas","ok":false,"reason":"timeout"}
```

## Flashing Firmware (ESP32-S3)

1. Open `JC02-1-firmware/JC02-1-firmware.ino` in Arduino IDE.
2. Install **ESP32 board support** (Espressif) if not already installed.
3. Select your ESP32-S3 board and COM port.
4. Build and upload.
5. Open Serial Monitor at `115200` to verify JSON output.

## Desktop Interface (Python)

The GUI is in `JC02-1_tk_interface.py` and provides:

- COM port selection + connect/disconnect
- Single measure button
- Continuous ON/OFF buttons
- Live measurement display + age timer
- Device JSON log window

### Setup

```bash
python -m pip install -r requirements.txt
```

### Run

```bash
python JC02-1_tk_interface.py
```

## Quick Start

1. Wire sensor to ESP32-S3.
2. Flash firmware.
3. Connect ESP32-S3 to PC via USB.
4. Start GUI: `python JC02-1_tk_interface.py`.
5. Select COM port and click **Connect**.
6. Click **Single Measure (m)** or enable **Continuous ON**.

## Troubleshooting

- No COM port: install board USB/serial driver and click **Refresh Ports**.
- No measurements: verify TX/RX are crossed correctly and GND is shared.
- Timeout responses: sensor baud may not match; try `baud 9600` then `m`.
- Garbled serial: ensure monitor/app uses `115200` USB baud.

## Notes

- `requirements.txt` currently includes `pyserial`; Tkinter is part of standard Python distributions on most desktop installs.
- If your sensor module variant uses different frame format or commands, adjust command bytes/parsing in firmware accordingly.
- Listing claims (range/accuracy/environment) may vary by JC02-1 variant and target reflectivity; validate against your specific hardware during calibration/testing.

## Closing Note

Yeah, this repo was built with heavy LLM help. If something’s janky, fix it or fork it — don’t come at me like this was hand-carved by firmware monks.
