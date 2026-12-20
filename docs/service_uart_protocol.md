# D9-H stock firmware: USART1 protocols (F5 and FA A5), the micro-USB service port

> **With the USB pass-through mod** ([README](../README.md#usb-pass-through-optional)) R11 and R16 are removed, so this port is no longer reachable. The bridge doesn't use it; it is documented here for reference.

Found by static analysis of the stock firmware (`D9_20190514195900_0001`) and by running the firmware's own code in Unicorn:
- the USART1 interrupt handler (0x080071FA, vector IRQ37)
- the frame processor (0x08007474)

Every request below was fed byte by byte through the real interrupt handler and the reply was captured. None of it has been tried on hardware yet.

## Physical layer

| | |
|---|---|
| Pins | PA9 = USART1 TX (LQFP64 pin 42) → adapter RX; PA10 = USART1 RX (pin 43) ← adapter TX; GND. 3.3 V logic. **On the PCB both go to D+/D- of the micro-USB charging socket**; which is which hasn't been traced. Cable: [pinmap.md](pinmap.md#micro-usb-socket--service-uart) |
| Format | **115200 8N1** on this unit. The baud rate comes from config byte 1 (see the baud table); this unit stores 11 = 115200, which is also the factory default. |
| When it answers | Always. The frame processor runs on every main-loop pass, from the same 42 places as the TP handler on USART2. |
| Two parsers | Two state machines read every byte in parallel: one for **F5** frames, one for **FA A5** frames. |
| Errors | A frame with a bad checksum, a wrong address or an out-of-range field is dropped silently, with no reply. |

This is the **PC / factory interface**: a factory tool on a PC can use it to read data, calibrate, and reprogram the SPI flash images. The WiFi module is on USART2 (the TP protocol), not on this port.

Baud table (config byte 1): 0=300, 1=600, 2=1200, 3=2400, 4=4800, 5=9600, 6=14400, 7=19200, 8=38400, 9=56000, 10=57600, **11=115200**, 12=128000, 13=256000; any other value gives 115200.

---

## 1. F5 frames: read-only data access (recommended)

```
request : F5  addr  05  cmd  flag  [data]  sumH sumL
reply   : F5  addr  85  cmd  n     d0 … d(n-1)  sumH sumL
```
- **addr**: device address, config byte 7. Factory default and this unit: **1**. A frame with any other address gets no reply.
- **flag**: 0 means no data byte follows. 1 means one data byte follows (only commands 20 and 21 use it).
- **sum**: 16-bit sum of every byte after `F5`, up to the last data byte, sent high byte first. This rule applies to both requests and replies.
- Values are 16-bit big-endian.

| cmd | reply n | value (raw → units) |
|---|---|---|
| 1 | 2 | PM2.5 µg/m³ |
| 2 | 2 | PM10 µg/m³ |
| 3 | 2 | CO2 ppm |
| 4 | 2 | HCHO, raw ÷ 1000 = mg/m3 (no cap, unlike TP6) |
| 5 | 2 | TVOC, raw ÷ 1000 = mg/m3 (no cap, unlike TP7) |
| 6 | 2 | temperature, **signed** ÷ 10 °C |
| 7 | 2 | RH ÷ 10 % |
| 8 | 2 | PM1.0 µg/m³ |
| 9–14 | 2 | particle counts >0.3, >0.5, >1.0, >2.5, >5, >10 µm (Plantower counts per 0.1 L) |
| 15 | 2 | AQI, China method |
| 16 | 2 | AQI, US EPA method |
| 17 | 12 | PM2.5, CO2, HCHO, TVOC, T, RH |
| 18 | 14 | PM2.5, PM10, CO2, HCHO, TVOC, T, RH |
| **19** | **32** | **all 16 values, in the same order as TPJ:** PM2.5, PM10, CO2, HCHO, TVOC, T, RH, PM1.0, N0.3, N0.5, N1.0, N2.5, N5.0, N10, AQI_CN, AQI_US |
| 20 | 1 | flag=1, data `50` → backlight on at the configured brightness; data `5A` → backlight off. The reply echoes the data byte. |
| 21 | 1 | flag=1, data `50`/`5A` → echo only (link test) |
| 22 | 4 | 4 bytes from config offset 0x294. This unit: `01 00 01 00`, probably a version. |
| 23 | var | device ID string, NUL-terminated. This unit: `D9_20190514195900_0001` |

Examples, using the emulated sensor values from [tp_protocol.md](tp_protocol.md):
```
→ F5 01 05 01 00 00 07                      read PM2.5
← F5 01 85 01 02 00 66 00 EF                 = 102
→ F5 01 05 13 00 00 19                      read everything
← F5 01 85 13 20 00 66 00 67 03 15 00 0C 00 22 00 EB 01 C8 00 65 03 E9 03 EA 03 EB 03 EC 03 ED 03 EE 00 4A 00 95 0A 5B
     PM2.5=102 PM10=103 CO2=789 HCHO=0.012 TVOC=0.034 mg/m3 T=23.5 RH=45.6 PM1=101 N…=1001…1006 AQI=74/149
→ F5 01 05 17 00 00 1D                      ID string
← F5 01 85 17 17 "D9_20190514195900_0001" 00 05 7E
```

**There is no fault indication.** Unlike the TP port, which prints `ERR`, both binary protocols keep sending the last stored value when a sensor stops responding. If you need fault status, use TPJ on USART2.

---

## 2. FA A5 frames: factory, calibration and resource-update protocol

```
request : FA A5  cmd  p1 p2 p3  lenH lenL  data[len]  sumH sumL  EF        (len ≤ 256)
reply   : A5 FA  cmd+0x70  r3 r4 r5  lenH lenL  data[len]  sumH sumL  ED
```
- sum = 16-bit sum from `cmd` through the last data byte (in the reply: from `cmd+0x70` through the last data byte), sent high byte first.
- Single values come back in r4:r5 (big-endian).
- Commands that change something reply with r5 = **`50`** (accepted) or **`5A`** (rejected or out of range).
- **0x15 and 0x64 reply with raw bytes and no frame at all.**

### Read-only commands (safe)

| cmd | request | reply |
|---|---|---|
| 0x6C–0x7B | – | one value in r4:r5, in the same order as F5 1–16 (0x6C PM2.5 … 0x71 T … 0x7A AQI_CN, 0x7B AQI_US) |
| 0x7C / 0x7D / 0x7E | – | data = the same 6 / 7 / 16 values as F5 17 / 18 / 19 |
| 0x6B | – | r5 = battery % |
| 0x7F | – | r4:r5 = **number of history records** |
| 0x65 | – | 14 data bytes: timestamp of the last history record as decimal digits `Y Y Y Y M M D D h h m m s s` (the same buffer the history screen uses) |
| **0x15** | p1p2p3 = 24-bit SPI-flash address; data = 2-byte big-endian length (1–9999) | **raw flash bytes**, exactly *length* of them, no frame |
| 0x64 | – | raw 708 bytes: the whole config/calibration block (RAM 0x20006DEC, saved in MCU flash at 0x0803F800) as 354 big-endian 16-bit words |

```
→ FA A5 7E 00 00 00 00 00 00 7E EF          all 16 values
← A5 FA EE 00 00 00 00 20 <32 bytes as F5 cmd 19> 0A B0 ED
→ FA A5 15 20 00 00 00 02 00 40 00 77 EF    read 64 bytes at 0x200000
← <64 raw bytes>
```

### History log (read with 0x7F + 0x15)

Record *n* (1-based, up to 65534) sits in SPI flash at **0x1FFFE0 + 32·n**, so the first record is at 0x200000. Each 32-byte slot uses 28 bytes, little-endian:

| off | size | field |
|---|---|---|
| 0 | 1 | `A5` = valid record |
| 1, 2 | 1+1 | year ÷ 100, year % 100 |
| 3, 4 | 1+1 | month, day |
| 5, 6, 7 | 1+1+1 | hour, minute, second |
| 8 | u32 | record number n |
| 12 | u16 | PM2.5 (`FFFF` = PMS fault) |
| 14 | u16 | PM10 (`FFFF` = PMS fault) |
| 16 | u16 | CO2 (`FFFF` = S8 fault) |
| 18 | u16 | HCHO, 0.001 mg/m3 (`FFFF` = ZE08 fault) |
| 20 | u16 | TVOC, 0.001 mg/m3 |
| 22 | s16 | temperature ×10 (`FC18` = −1000 = SHT20 fault) |
| 24 | u16 | RH ×10 (`FFFF` = fault) |

The record writer is at 0x0800DA5E. After each record it erases the settings sector 0x1FF000 and rewrites an 8-byte block there, `A5 … <u32 count>`. In the SPI flash image examined, the history area and the settings sector contain only zero bytes, so there are no records to check this layout against. It was checked by running the firmware's record writer in the emulator and decoding the SPI page-program bytes it sent.

### Commands with side effects: **do not send unless you mean it**

| cmd | effect |
|---|---|
| **0x66** | **power off** (backlight off, LCD off, PB12 power latch low) |
| **0x67** | **reboot** |
| 0x68 | backlight: p3=1 on, p3=0 off |
| 0x69 | p3=0/1 is echoed back; no other effect found |
| 0x6A | **WiFi/BT module power** via PC13 (p3=1 on, 0 off). PC13 is high at boot. |
| **0x10** | SPI flash **page program**: address p1p2p3, data = up to 256 bytes |
| **0x11** | SPI flash **chip erase** (C7). Wipes all fonts and images; the UI is unusable until the flash is reprogrammed. |
| **0x12 / 0x13 / 0x14** | SPI flash erase of 4 KB (20) / 32 KB (52) / 64 KB (D8) at p1p2p3 |
| **0x82** | **clears the history log** (erases the history blocks and the settings sector) |
| **0x16–0x63** | write a config/calibration field. **Each accepted write immediately re-flashes the config page 0x0803F800 inside the MCU.** Format: p1 = array index, p2:p3 = 16-bit value, or a data payload for float and string fields. |
| 0x80, 0x81 | rejected for every input tried |

Config fields that could be identified (config offset → meaning):

| cmd | offset | meaning | this unit |
|---|---|---|---|
| 0x16 | 1 | USART1 baud index (0–13, table above). **Changing it breaks the link at the current speed.** | 11 |
| 0x18 | 3 | backlight level, used as PWM compare = value + 1 | 10 |
| 0x1C | 7 | F5 device address (1–255) | 1 |
| 0x17, 0x19–0x1B, 0x1D–0x22 | 2, 4–6, 8–13 | single-byte settings (meaning not traced) | |
| 0x23–0x55 | 0x0E–0x1CF | 16-bit calibration tables, p1 = index | |
| 0x56–0x5D | 0x1E4–0x293 | 32-bit float coefficients (4-byte data payload) | |
| 0x5E | 0x294 | 4 bytes, read back by F5 cmd 22 | `01 00 01 00` |
| 0x5F | 0x298 | ID string, 1–39 bytes, read back by F5 cmd 23 | `D9_20190514195900_0001` |
| 0x60 / 0x61 | 0x2C0 / 0x2C2 | 16-bit values (0x60 ≤ 470), used as an on-screen position | 466 / – |
| **0x63** | all | **restore factory defaults** for the whole config block | |

---

## Tool

[tools/d9h_usart1.py](../tools/d9h_usart1.py) (`pip install pyserial`). It only sends read-only commands: an allowlist refuses everything in the "side effects" table.
```
python tools/d9h_usart1.py COM6 info                         # ID, cfg 0x294, battery, record count
python tools/d9h_usart1.py COM6 live --interval 5 --csv live.csv  # 16 values (F5 19) + battery (FA 0x6B)
python tools/d9h_usart1.py COM6 history --csv history.csv    # downloads the whole log via FA 0x15
```
Options: `--baud` (default 115200) and `--addr` (default 1).

At 115200 baud a full log of 65534 records (2 MB) takes about 3 minutes; a typical log takes a few seconds.

## Firmware addresses (for reference)

| | |
|---|---|
| USART1 init | 0x08007040 (baud from config byte 1) |
| interrupt handler and both parsers | 0x080071FA. Context at 0x20000134: +1 F5 state, +2 FA state, +3 FA ready, +5 F5 cmd, +6 F5 ready |
| F5 data byte | 0x20004044 |
| FA data buffer | 0x200044F4 |
| interrupt-driven send | 0x080071DA (buffer at 0x20001934) |
| frame processor | 0x08007474 (FA part); F5 part from 0x08009616 |
| config block | 0x20006DEC, 708 bytes, persisted at 0x0803F800 |
| history writer | 0x0800DA5E |
| record count | 0x200001B4 |

## Alert thresholds and colours

The level words on the stock screens, such as GOOD and HAZARDOUS, and their colours come from the config block. Offsets below are bytes into the block (RAM 0x20006DEC, flash page 0x0803F800, little-endian u16). Word index for FA 0x64 = offset / 2.

### Thresholds and colours

A value at or below threshold *i* is level *i*; above the last threshold is the last level. Level *i* uses colour *i* (RGB565) for the label background.

| Reading | Thresholds: offset, count | This device | Firmware default | Limit | Colours: offset, count | This device |
|---|---|---|---|---|---|---|
| PM2.5 | 0x8E, 5 | 35 75 115 150 250 | same | 100 200 300 400 500 | 0xA4, 6 | 0780 F780 F3C0 F1FE F00F F000 |
| CO2 | 0xB0, 3 | 1000 2000 5000 | same | 2000 5000 10000 | 0xBE, 4 | 0780 F780 F3C0 F000 |
| HCHO (0.001 mg/m³) | 0xC6, 3 | 100 200 300 | same | 1000 2000 3000 | 0xD4, 4 | 0780 F3C0 F1FE F000 |
| TVOC (0.001 mg/m³) | 0xDC, 2 | 500 800 | same | 1000 2000 | 0xE6, 3 | 0780 F3C0 F000 |
| AQI China | 0xEC, 5 | 50 100 150 200 300 | same | 100 200 300 400 500 | | |
| AQI US | 0x10E, 5 | 50 100 150 200 300 | same | 100 200 300 400 500 | | |

- **Validation:** at boot, 0x08002D98 checks each threshold against the "Limit" column. If any one is larger, the firmware falls back to the defaults for that whole reading.
- **Level functions:**

  | Function | Reading |
  |---|---|
  | 0x0800E2EC | PM2.5 |
  | 0x0800E8BC | CO2 |
  | 0x0800EE54 | HCHO |
  | 0x0800F438 | TVOC |
  | 0x0801440C | AQI China |
  | 0x0801444E | AQI US |

- **PM10:** there are no PM10 thresholds. The overview screen colours its PM10 label by the **PM2.5** level.
- **Label images:** the English label words start at image id 848 (PM2.5), 854 (PM10), 860 (CO2), 865 (HCHO) and 869 (TVOC), plus the level index. Config byte 4 selects the language block (1 = English).
- **Battery icon:** not configurable. It has 4 bars above 70 %, 3 above 40 %, 2 above 10 % and 1 above 2 %. At 2 % or less, the device shows the full-screen low-battery warning (0x08004E6C, 0x08005010).

[tools/screen_assets.py](../tools/screen_assets.py) reads these values for the bridge's web copy of the overview screen ([README](../README.md#device-screen-on-the-status-page)).
