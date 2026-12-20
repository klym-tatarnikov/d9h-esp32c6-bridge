# D9-H ↔ ESP32-C6 radio bridge

The OCRKJ D9-H air quality monitor is also sold as the KMOON K6-H. It contains:

- GD32F103RCT6 MCU
- ILI9488 display
- PMSA003 (particulate matter)
- SenseAir S8 (CO2)
- ZE08-CH2O (formaldehyde)
- TGS2600 (TVOC)
- SHT20 (temperature, humidity)

It has an unpopulated footprint for an HF-LPT120 Wi-Fi module. This firmware runs on an ESP32-C6 board soldered to that footprint. The stock D9-H firmware stays as it is.

![Status page of the web UI](docs/images/web-ui.png)

The C6 polls the D9-H every 2 s over the TP serial protocol ([docs/tp_protocol.md](docs/tp_protocol.md)). It then publishes every reading three ways:

- **Wi-Fi**:
  - a web UI with a status page: a copy of the D9-H's own overview screen (same fonts, colours and alert levels, with an NTP clock), all readings, and the ESP's own state
  - settings pages
  - firmware update (OTA) with rollback
  - MQTT with Home Assistant discovery, which Domoticz also reads
- **BLE**: BTHome v2 advertisements, which Home Assistant picks up automatically.
- **Zigbee**: an end device that uses standard ZCL clusters. The repo includes a Zigbee2MQTT converter and a ZHA quirk for the readings that have no standard support.

Wi-Fi, BLE and Zigbee all run at the same time and share the C6's single 2.4 GHz radio. Two exceptions at start-up:

- While the setup network is on, Wi-Fi has the radio to itself. BLE and Zigbee start once the setup network is off.
- Zigbee waits until Wi-Fi has an IP address, 60 s at most. Its channel scan otherwise makes the Wi-Fi join time out. When no Zigbee network accepts it, Zigbee retries at growing intervals (10 s, 20 s, ... up to 5 min).

ESP-IDF lists each pair as stable: Wi-Fi + BLE advertising, Wi-Fi + Zigbee end device, and Zigbee end device + BLE advertising. It doesn't document all three together. If that turns out unreliable on your setup, turn BLE or Zigbee off under **BLE / Zigbee** in the web UI.

## Documentation

| Document | Contents |
|---|---|
| [docs/pinmap.md](docs/pinmap.md) | MCU pin map recovered from the stock firmware: LCD, SPI flash, sensor UARTs, buttons, power latch, Wi-Fi footprint U11, micro-USB service port, SWD header J3 |
| [docs/tp_protocol.md](docs/tp_protocol.md) | **USART2**, the Wi-Fi module port: the ASCII `TP<c>` protocol the bridge uses |
| [docs/service_uart_protocol.md](docs/service_uart_protocol.md) | **USART1**, the micro-USB service port: the binary `F5` (data) and `FA A5` (factory/calibration/flash) protocols, the history log, and the config block with the alert thresholds |
| [docs/spi_flash.md](docs/spi_flash.md) | layout of the 4 MB SPI flash: images, fonts, settings, history |
| [docs/patches.md](docs/patches.md) | optional patches to the stock firmware: 3-decimal HCHO/TVOC on the TP port, start on the overview screen |

## Hardware

Supported boards: **ESP32-C6 SuperMini** (ESP32-C6FH4, the default) or a Seeed **XIAO ESP32C6**, both with 4 MB flash. For another C6 board, pick it with `idf.py menuconfig` → *D9-H bridge*.

### Wiring on the U11 footprint

| D9-H footprint U11 (HF-LPT120) | ESP32-C6 | Note |
|---|---|---|
| pin 1 GND | GND | |
| pin 2 DVDD 3.3 V | 3V3 pin | Feed the board's 3V3 pin directly, not its 5 V input. Bridge Q5 (see below). Adding 100–220 µF next to the board doesn't hurt. |
| pin 5 (MCU TX, PA2) | **GPIO19** = ESP RX | |
| pin 6 (MCU RX, PA3) | **GPIO18** = ESP TX | A 10 kΩ pull-up to 3.3 V keeps the line quiet while the ESP resets |

The SuperMini sits on the footprint with its GND/3V3 pins over U11 pins 1/2 and its GPIO19/18 over pins 5/6. Only those four pins are soldered.

![ESP32-C6 SuperMini on the U11 footprint](docs/images/ESP32-C6-soldering.jpg)

- **Never wire GPIO16/17 (UART0) to the D9-H.** The ESP ROM prints its boot log there. Logs from this firmware go to the board's USB (USB-Serial-JTAG).
- **The firmware only ever sends `TPJ` and `TP2`.** The D9-H powers off on `TP0` and reboots on `TP1`, so the code has no way to send anything else.
- **XIAO antenna:** the firmware drives the XIAO's RF switch (GPIO3 low = RF on, GPIO14 = antenna). To use the U.FL connector, enable *XIAO: use the external U.FL antenna* in menuconfig.

### Power: Q5 jumper

The module's 3.3 V on U11 pin 2 comes through **Q5**, switched by the MCU's PC13. An HF-LPT120 needs up to 300 mA, but the C6 draws more than that in Wi-Fi transmit peaks. Powered through Q5, the C6 started and its access point was visible, but clients could never finish joining it.

**Replace Q5 with a wire jumper** (circled). The ESP then gets 3.3 V straight from the D9-H's rail whenever the device is on, and PC13 no longer switches it. When the D9-H is shut down, that rail is off too, so the ESP doesn't drain the battery. The marked pad is U11 pin 2, "+3.3V for ESP".

![Q5 bridged with a wire; +3.3 V for the ESP at U11 pin 2](docs/images/ESP-power.jpg)

- If you still see brownouts (reset reason "brownout" on the status page), lower **Wi-Fi TX power** under System.
- The C6 adds to the D9-H's battery drain.

### USB pass-through (optional)

The D9-H's micro-USB socket J1 has its D+/D- pins wired to the MCU's service UART (USART1), through R16 (D+) and R11 (D−). The bridge doesn't use that port. You can therefore give J1's data lines to the ESP32-C6, and flash and read logs through the device's own micro-USB, with the case closed:

1. **Remove R11 and R16.**
2. Wire the resistor pads on the J1 side to the C6's native USB:
   - **J1 D+ (R16 pad) → GPIO13** (USB D+)
   - **J1 D− (R11 pad) → GPIO12** (USB D−)

Charging is unchanged, because VBUS isn't touched. The C6 shows up as a USB-Serial-JTAG device (`idf.py -p COMx flash monitor` works as usual), but only while the D9-H is on, since the C6 runs from the D9-H's 3.3 V.

- **Don't plug the SuperMini's own USB-C in at the same time:** it is wired to the same two pins.
- **After this mod the service-port protocol is no longer reachable** ([docs/service_uart_protocol.md](docs/service_uart_protocol.md)).

![R11 and R16 removed; J1 D+/D- wired to the C6 USB pins](docs/images/usb-connection.jpg)

### Debug header (for awareness)

This project doesn't need the MCU's debug pins; they are listed so you know what they are. The SWD header J3 sits next to the buttons. Seen from the back side, its pins are **GND, SWDIO (PA13), SWCLK (PA14), 3V3**. BOOT0 is LQFP64 pin 60. Photos are in [docs/pinmap.md](docs/pinmap.md#debug-header-j3-swd-and-boot0).

### Previous iteration: ESP8266 in parallel with the sensors

The first version of this project used an ESP8266 (Wemos D1 mini) on the same U11 area. It didn't use the TP port. Instead, it was wired **in parallel to each sensor**:

- It listened to the PMSA003, S8 and ZE08 serial traffic and decoded it itself.
- The TGS2600 (TVOC) output went to the ESP8266's ADC.
- It used a separate BME280 module for temperature and humidity. Sharing the SHT20's I2C bus with the MCU would have meant two masters on one bus.
- The battery wasn't monitored.

That meant a lot of wiring, and every sensor protocol and calibration had to be redone on the ESP.

The C6 bridge replaces it with four wires and the D9-H's own `TPJ` reply.

<details>
<summary>Photos of the ESP8266 build</summary>

![ESP8266 build, board overview](docs/images/previous-iteration2.jpg)
![ESP8266 build](docs/images/previous-iteration3.jpg)
![Wemos D1 mini on the U11 area](docs/images/previous-iteration4.jpg)
![ESP8266 build](docs/images/previous-iteration5.jpg)

</details>

## Build and flash

### Prebuilt binaries

Each [release](https://github.com/klym-tatarnikov/d9h-esp32c6-bridge/releases) has two files, built for the default board, the **ESP32-C6 SuperMini**. For a XIAO or another board, build the firmware yourself.

| File | Use |
|---|---|
| `d9h-bridge-<version>-factory.bin` | first flash of a new board: bootloader, partition table and app in one image, written at offset 0 |
| `d9h-bridge-<version>-ota.bin` | update over Wi-Fi: upload it on the **Firmware** page |

To write the factory image (`pip install esptool`):

```
esptool.py --chip esp32c6 -p COMx write_flash 0x0 d9h-bridge-<version>-factory.bin
```

Writing the factory image erases nothing else. To start from a clean slate, run `esptool.py --chip esp32c6 -p COMx erase_flash` first. That also clears the settings and the Zigbee pairing.

### Building

Needs ESP-IDF 5.3 or newer. Built and tested with 5.3.4. Run this in the repository root:

```
idf.py set-target esp32c6      # once
idf.py build
idf.py -p COMx flash monitor   # first flash over the board's USB port
```

`idf.py build` downloads esp-zigbee-lib, esp-zboss-lib and mdns automatically. The app is about 1.5 MB; each OTA slot is 1.875 MB (see `partitions.csv`).

After the first flash, update over Wi-Fi: open **Firmware** in the web UI and upload `build/d9h_bridge.bin`. The new firmware has to come up and either:
- reach Wi-Fi and get a reply from the D9-H, or
- run for 60 s.

If it crashes before that, the bootloader rolls back to the previous firmware.

## First setup

1. Power the D9-H.
2. The C6 opens an open Wi-Fi network **`D9H-Setup-XXXX`**. Join it, and a captive portal should open; otherwise browse to **http://192.168.4.1/**.
3. Open **Wi-Fi**:
   1. Scan and pick your network.
   2. Enter its password.
   3. Set an **admin password** for the web UI (user `admin`).
   4. Save.
4. The device joins your network. The setup network turns off once your phone or PC has left it for one minute. After that, find it at its new IP or at `http://d9h-xxxxxx.local/`.
5. To change Wi-Fi later, use the same page on your LAN. If the device can't connect for 2 minutes, it turns the setup network on again by itself.
6. To reset everything, including Wi-Fi, the passwords and Zigbee pairing, hold the **BOOT** button for 10 s.

## Web UI

| Page | Contents |
|---|---|
| Status | **the D9-H overview screen** (see below), every D9-H reading, particle counts, D9-H link (TP format, poll counts, last raw reply), ESP (firmware, uptime, reset reason, heap, chip temperature, OTA slot), Wi-Fi, MQTT, BLE and Zigbee state. Refreshes every 3 s from `/api/status` (JSON) |
| Wi-Fi | network scan, SSID and password, admin password (first time only) |
| MQTT | host, port, user, password, topic prefix, send interval, device name, discovery prefix and on/off |
| BLE / Zigbee | turn each on or off (takes effect after a reboot), BTHome interval and bind key, Zigbee leave and re-pair |
| System | device name, admin password, D9-H poll interval, Wi-Fi TX power, NTP server (default `pool.ntp.org`, empty = off), reboot, factory reset |
| Firmware | OTA upload |

### Device screen on the status page

The status page draws the D9-H's "Air Quality" overview screen (320×480) the way the stock firmware draws it:

- **Fonts and images** are the device's own. [tools/screen_assets.py](tools/screen_assets.py) cut them out of the SPI flash image ([docs/spi_flash.md](docs/spi_flash.md)), and read the thresholds and colours from the MCU config page. The result, `main/www/screen_data.js`, is included, so you don't need to run the tool to build the firmware.
- **Layout, number formats and alert levels** are ported from the stock screen code into `main/www/screen.js`, which names the firmware routine behind each part. In an emulator, the stock firmware and this renderer produced identical pixels for the same readings.
- **Clock:** the stock screen shows the D9-H's RTC. Here the time comes from the bridge's NTP sync, shown in the browser's time zone. It reads `0000-00-00 00:00:00` until the first sync.
- **The background is white**, because that is the colour the firmware sends. The real panel looks light blue.
- **Battery at 2 % or less:** the D9-H switches to a full-screen "Low battery" warning. The web copy shows a red one-bar battery instead.

## Readings: ranges, alert levels, limits

### Alert levels (stock D9-H)

The D9-H labels each reading on its overview screen with a coloured word. A value at or below a threshold belongs to that level.

| Reading | GOOD (green `#00F000`) | 2nd | 3rd | 4th | 5th | 6th |
|---|---|---|---|---|---|---|
| PM2.5, µg/m³ | ≤ 35 | ≤ 75 (yellow) | ≤ 115 (orange) | ≤ 150 (purple) | ≤ 250 (magenta) | > 250 (red) |
| PM10 | follows the **PM2.5** level: the stock overview has no PM10 thresholds | | | | | |
| CO2, ppm | ≤ 1000 | ≤ 2000 (yellow) | ≤ 5000 (orange) | > 5000 (red) | | |
| HCHO, mg/m³ | ≤ 0.100 | ≤ 0.200 (orange) | ≤ 0.300 (purple) | > 0.300 (red) | | |
| TVOC, mg/m³ | ≤ 0.500 | ≤ 0.800 (orange) | > 0.800 (red) | | | |

- **The level words come from the device's image set,** for example GOOD, MODERATE, UNHEALTHY, HAZARDOUS. Like the thresholds, they differ per row.
- **Level colours (RGB565):**
  - PM: `0780 F780 F3C0 F1FE F00F F000`
  - CO2: `0780 F780 F3C0 F000`
  - HCHO: `0780 F3C0 F1FE F000`
  - TVOC: `0780 F3C0 F000`
- **Where the levels are stored:** the thresholds and colours live in the config page at MCU flash 0x0803F800 (RAM 0x20006DEC), so a calibration tool can change them. The values above are from this device. The firmware falls back to the values above when a threshold is larger than its limit:

  | Reading | Threshold limits |
  |---|---|
  | PM2.5 | 100 / 200 / 300 / 400 / 500 |
  | CO2 | 2000 / 5000 / 10000 |
  | HCHO | 1000 / 2000 / 3000 (in 0.001 mg/m³) |
  | TVOC | 1000 / 2000 (in 0.001 mg/m³) |

  Page offsets: [docs/service_uart_protocol.md](docs/service_uart_protocol.md#alert-thresholds-and-colours).
- **The overview also has a battery icon:** 1–4 bars above 2 / 10 / 40 / 70 %. At 2 % or less, the device shows a full-screen warning instead.
- **AQI:** the AQI screens use 50 / 100 / 150 / 200 / 300 for both AQI China and AQI US.
- **The bridge doesn't raise alerts of its own.** Use the published values with your own automations, for example in Home Assistant or Domoticz.

### Display and transport limits

| Reading | Sensor (datasheet range) | D9-H screen shows | MQTT | BTHome | Zigbee |
|---|---|---|---|---|---|
| PM1 / PM2.5 / PM10 | PMSA003, 0–500 µg/m³ effective, 1000 max | 0–9999 (above: `9999`) | integer | PM2.5, PM10: uint16 | float |
| CO2 | SenseAir S8, 0–2000 ppm (common variant) | 0–9999 | integer | uint16 | fraction (float) |
| HCHO | ZE08-CH2O, 0–5000 ppb (≈ 0–6.1 mg/m³) | 0.000–9.999 mg/m³: 2 large decimals plus a small 3rd digit; above 9.999: `9.99` + last digit | µg/m³ integer | count, 0–32767 µg/m³ | uint16 µg/m³, 0–65534 |
| TVOC | TGS2600, uncalibrated | same as HCHO | µg/m³ | uint16 µg/m³ | float µg/m³ |
| Temperature | SHT20, −40 to 125 °C | whole °C, truncated toward 0, −9 to 99; `E1` = sensor error | 0.1 °C | 0.01 °C | 0.01 °C |
| Humidity | SHT20, 0–100 % | whole %, 0–99 | 0.1 % | 0.01 % | 0.01 % |
| Battery | ADC | 1–4 bars | % | % | % × 2 |

- **TP replies:** the stock D9-H prints HCHO/TVOC with 2 decimals and caps them at `9.99` (= 1 mg/m³ and more). With the optional 3-decimal patch ([docs/patches.md](docs/patches.md)), the bridge gets the full range.
- **A reading of `ERR`** is `null` in JSON and MQTT, is left out of BTHome, and is invalid in Zigbee (NaN / 0xFFFF / 0x8000).

## MQTT

Topics:
- `<prefix>/<name>/state` carries a JSON object, sent every *interval* seconds (default 30 s).
- `<prefix>/<name>/status` is `online` or `offline`; `offline` is the last will.

Example state message:

```json
{"pm1":8,"pm25":12,"pm10":15,"co2":612,"hcho":21,"tvoc":137,"temperature":23.4,"humidity":45.6,
 "battery":57,"aqi_cn":17,"aqi_us":52,"n0_3":1500,"n0_5":420,"n1_0":90,"n2_5":12,"n5_0":3,"n10":1,
 "rssi":-61,"uptime":3600,"ip":"192.168.1.50"}
```

Units:
- PM: µg/m³
- CO2: ppm
- `hcho`: **µg/m³** as an integer (mg/m³ × 1000), because Domoticz shows air-quality values only as integers
- `tvoc`: **µg/m³**, because Home Assistant's VOC device class requires it
- temperature: °C
- humidity and battery: %
- particle counts: per 0.1 L

A reading the D9-H reports as `ERR` is sent as `null`.

**Discovery:** one retained config per entity at `<discovery prefix>/sensor/d9h_<mac>/<key>/config`. All entities belong to a single device and have proper device classes. The device sends discovery again whenever Home Assistant publishes `online` on `<discovery prefix>/status`.
- **Home Assistant:** works with the MQTT integration, no configuration needed.
- **Domoticz:** add the hardware *MQTT Auto Discovery Client Gateway with LAN interface*, using the same broker and discovery prefix (`homeassistant`).

## BLE (BTHome v2)

The device sends non-connectable advertisements with the device name in the scan response. Home Assistant's BTHome integration discovers it.

| Mode | Advertisement contents |
|---|---|
| plain (no bind key) | **one packet**: battery, temperature, humidity, PM2.5, PM10, CO2, TVOC, HCHO (23 of 23 bytes) |
| encrypted (bind key set) | **two packets, alternating**: *env* = battery + temperature + humidity (8 bytes); *air* = PM2.5 + PM10 + CO2 + TVOC + HCHO (15 bytes). Encryption costs 8 bytes, so everything no longer fits in one |

- BTHome has no HCHO object, so HCHO is sent as a **count** (object 0x5A, signed 16-bit) holding µg/m³, 0..5000 in practice. Home Assistant shows it as a generic count sensor.
- No packet id is sent. It's optional, and leaving it out makes everything fit one plain packet.
- PM1 has no BTHome object and isn't sent over BLE; use MQTT or Zigbee for it.
- A reading that reads `ERR` is left out of the packet.
- With encryption, the counter keeps increasing across reboots: blocks of counter values are reserved in NVS.
- To set a key, click **Generate key** in the UI, save, and enter the same 32-character key in Home Assistant when it asks.

## Zigbee

Pairing: enable *permit join* on your coordinator. A factory-new device searches by itself. To pair again, use **Leave and re-pair**.

The device is an **end device**; a router doesn't work reliably next to Wi-Fi on one radio.

| Endpoint | Cluster | Value on the wire | Supported out of the box |
|---|---|---|---|
| 1 | Basic: manufacturer `DIY`, model `D9H-C6` | | |
| 1 | Power Configuration 0x0001 | battery % × 2 | Z2M, ZHA |
| 1 | Temperature 0x0402 | °C × 100 | Z2M, ZHA |
| 1 | Relative Humidity 0x0405 | % × 100 | Z2M, ZHA |
| 1 | CO2 0x040D | fraction of 1 (ppm × 1e‑6) | Z2M, ZHA |
| 1 | PM2.5 0x042A | µg/m³ (float) | Z2M, ZHA |
| 1 | **Manufacturer-specific 0xFC2B**, attribute 0x0000 | formaldehyde, µg/m³ (uint16, 0xFFFF = invalid) | no: converter/quirk |
| 2–3 | **Analog Input** 0x000C | AQI China, AQI US | generic values only: converter/quirk |
| 4–9 | **Analog Input** 0x000C | particle counts > 0.3, 0.5, 1.0, 2.5, 5.0, 10 µm per 0.1 L | generic values only: converter/quirk |
| 10–11 | **Analog Input** 0x000C | PM1, PM10 in µg/m³ (EngineeringUnits 219) | generic values only: converter/quirk |
| 13 | **Analog Input** 0x000C | TVOC in µg/m³ (EngineeringUnits 219) | generic values only: converter/quirk |

Each Analog Input endpoint also carries a Description string, such as "PM10". **There is no endpoint 12.** Older firmware sent formaldehyde there in mg/m³. The endpoints keep fixed numbers, so TVOC stays on 13. After updating from such firmware, re-interview the device in Z2M (or re-pair in ZHA) so the coordinator forgets endpoint 12.

HCHO, PM1, PM10 and TVOC do have ZCL concentration clusters (0x042B–0x042E). The Zigbee stack (ZBOSS) on the C6 has no handlers for them and asserts when their values are set, so they use Analog Input instead.

**Custom entities are needed** for the rows in bold. Formaldehyde is exposed once, as an integer in µg/m³ from cluster 0xFC2B. Without them, the Analog Input values still arrive, but as unnamed generic numbers:

| | File | How to install |
|---|---|---|
| Zigbee2MQTT | [zigbee/z2m/d9h-c6.mjs](zigbee/z2m/d9h-c6.mjs) | copy it to `external_converters/` and restart Z2M |
| ZHA | [zigbee/zha/d9h_c6_quirk.py](zigbee/zha/d9h_c6_quirk.py) | put it in your `custom_zha_quirks` folder, restart, then re-pair |

The Z2M converter runs on Zigbee2MQTT 2.14.4. The ZHA quirk has only been syntax-checked, so expect small fixes on first use.

## Tests

| Test | How to run | Status |
|---|---|---|
| Host unit test: TP parser (patched, stock, ERR, 9.99, malformed) and BTHome encoder | `gcc -std=c11 -I../main test_host.c ../main/tp_parse.c ../main/bthome.c -lm -o test_host && ./test_host \| python check_bthome.py` (run from `test/`) | passes |
| Bench test without the D9-H | wire a USB-UART adapter where the footprint would be and run `python tools/fake_d9h.py COMx`. It answers TPJ/TP2 and fails on any other command (TP0/TP1) or on stray bytes, for example while the C6 reboots or updates | needs hardware |

## Source map

| File | Role |
|---|---|
| `main/d9h_link.c` | UART1 poller. Only ever sends `TPJ` and `TP2` |
| `main/tp_parse.c` | TP reply parser: HCHO/TVOC unit detection, ERR, 9.99 |
| `main/bthome.c`, `main/ble_bthome.c` | BTHome encoder and NimBLE advertising, with AES-CCM when encrypted |
| `main/zigbee_ep.c` | Zigbee endpoints and clusters |
| `main/mqtt_pub.c` | MQTT state and discovery |
| `main/wifi_mgr.c`, `main/dns_server.c` | Wi-Fi STA, setup AP and captive DNS |
| `main/web.c`, `main/www/index.html`, `main/status.c`, `main/ota.c` | web UI, JSON API, OTA |
| `main/www/screen.js`, `main/www/screen_data.js` | D9-H screen renderer and its assets (generated by `tools/screen_assets.py`) |
| `main/ntp.c` | NTP clock |
| `main/settings.c` | settings stored in NVS |
| `zigbee/` | Zigbee2MQTT converter and ZHA quirk |
| `test/` | host unit tests |
| `tools/d9h_read.py` | PC logger for the TP port (USB-UART on U11); sends only `TPJ`/`TP2` |
| `tools/d9h_usart1.py` | PC reader for the service port (read-only commands only) |
| `tools/fake_d9h.py` | bench stand-in for the D9-H |
| `tools/screen_assets.py`, `tools/spi_extract.py` | extract the screen assets / all images from an SPI flash image |
| `tools/patch_tp_3decimals.py`, `tools/patch_boot_overview.py` | optional firmware patches, see [docs/patches.md](docs/patches.md) |

## License

[MIT](LICENSE). The fonts and images in `main/www/screen_data.js` are taken from the D9-H's own flash and remain the property of their original owner.
