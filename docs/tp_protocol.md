# D9-H stock firmware: TP serial protocol (USART2, the Wi-Fi module UART)

This port gives **live readings of every sensor without changing the firmware**. The bridge uses it.

- **When it answers:** the handler runs on every pass of the UI main loop (all 42 screens), so it works during normal operation.
- **How it was recovered:** the handler (0x08009F8C) was run in an emulator against the stock firmware `D9_20190514195900_0001`. Every reply format, field order and ERR case below was produced by the real code.

## Connection
| Signal | MCU pin | LQFP64 | U11 footprint pin | Connect to |
|---|---|---|---|---|
| USART2 TX | PA2 | 16 | 5 | ESP / USB-UART **RX** |
| USART2 RX | PA3 | 17 | 6 | ESP / USB-UART **TX** |
| GND | | | 1 | GND |

3.3 V logic, **115200 8N1**, no flow control.

On the PCB this UART goes to the **HF-LPT120 Wi-Fi footprint U11** ([pinmap.md](pinmap.md#wi-fi-footprint-u11-hf-lpt120)). With a stock HF-LPT120 fitted, the module's transparent mode would carry the same `TP<c>` commands over TCP/UDP.

## Request
- Send three ASCII bytes: `T`, `P`, `<c>`. No CR/LF is needed; extra CR/LF bytes are ignored.
- The parser is a 3-state machine: `T`, then `P`, then a character from `0` to `L`. Any other byte resets it.
- Wait for the reply's `\r\n` before you send the next command: there is only one reply buffer.

## Reply
The reply is `TP<c>=<value>\r\n`. A field reads `ERR` while that sensor's fault or timeout flag is set (no data, or bad frames).

| Cmd | Reply example | Value | Source | RAM | ERR? |
|---|---|---|---|---|---|
| **TP0** | none | **POWERS THE DEVICE OFF** (backlight off, LCD off, PB12 power latch low) | | | |
| **TP1** | none | **REBOOTS** (NVIC system reset) | | | |
| TP2 | `TP2=57` | battery, % | ADC + charger logic | 0x20000062 | no |
| TP3 | `TP3=35` | PM2.5, µg/m³ (atmospheric) | PMSA003 | 0x20000074 | yes |
| TP4 | `TP4=48` | PM10, µg/m³ | PMSA003 | 0x20000076 | yes |
| TP5 | `TP5=789` | CO2, ppm | SenseAir S8 | 0x200000B0 | yes |
| TP6 | `TP6=0.12` | HCHO: printed value ÷ 10 = mg/m³; capped at `9.99` (see note) | ZE08-CH2O | 0x200000DC | yes |
| TP7 | `TP7=0.34` | TVOC: printed value ÷ 10 = mg/m³; capped at `9.99` (see note) | TGS2600 (ADC) | 0x20000102 | no |
| TP8 | `TP8=23.5` / `TP8=-5.5` | temperature, °C (signed, /10) | SHT20 | 0x2000012E | yes |
| TP9 | `TP9=45.6` | humidity, %RH (/10) | SHT20 | 0x20000130 | yes |
| TPA | `TPA=20` | PM1.0, µg/m³ | PMSA003 | 0x20000072 | yes |
| TPB | `TPB=1001` | particles > 0.3 µm per 0.1 L | PMSA003 | 0x20000078 | yes |
| TPC | | particles > 0.5 µm | PMSA003 | 0x2000007A | yes |
| TPD | | particles > 1.0 µm | PMSA003 | 0x2000007C | yes |
| TPE | | particles > 2.5 µm | PMSA003 | 0x2000007E | yes |
| TPF | | particles > 5.0 µm | PMSA003 | 0x20000080 | yes |
| TPG | | particles > 10 µm | PMSA003 | 0x20000082 | yes |
| TPK | `TPK=74` | AQI from PM2.5, China HJ 633 (35→50, 75→100, 150→200) | computed | 0x200001BE | yes (PMS) |
| TPL | `TPL=149` | AQI from PM2.5, US EPA (12→50, 35→100, 55→150) | computed | 0x200001C0 | yes (PMS) |
| TPH | `TPH=102,789,0.12,0.34,23.5,45.6` | PM2.5, CO2, HCHO, TVOC, T, RH | | | per field |
| TPI | `TPI=102,103,789,0.12,0.34,23.5,45.6` | PM2.5, PM10, CO2, HCHO, TVOC, T, RH | | | per field |
| **TPJ** | see below | **everything** | | | per field |

`TPJ` has 16 fields. There is no reply while a previous reply is still being sent.

    TPJ=PM2.5,PM10,CO2,HCHO,TVOC,T,RH,PM1.0,N0.3,N0.5,N1.0,N2.5,N5.0,N10,AQI_CN,AQI_US\r\n
    TPJ=102,103,789,0.12,0.34,23.5,45.6,101,1001,1002,1003,1004,1005,1006,74,149\r\n
    TPJ=ERR,ERR,789,0.12,0.34,23.5,45.6,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR\r\n   (PMS fault)

## Notes
- **PM values** are the PMS "atmospheric environment" set (frame words 4-6). The CF=1 set is not exported.
- **HCHO / TVOC units (checked against the screen):**
  - The stored value is in **0.001 mg/m³**. For example, the screen showed 0.080 / 0.137 mg/m³ while TP gave 0.81 / 1.37.
  - The stock TP formatter (0x08004578) prints raw ÷ 100 with 2 decimals, so **divide TP6/TP7 by 10 to get mg/m³**.
  - It also **caps raw values ≥ 1000 at `9.99`**: TP can't report anything at or above 1.000 mg/m³, although the screen shows up to 5.000 (HCHO) and 2.500 (TVOC).
- **Ways around the cap:**
  - The service port ([service_uart_protocol.md](service_uart_protocol.md)) sends the raw value without a cap.
  - The 3-decimal firmware patch ([patches.md](patches.md)) makes TP6/TP7/TPH/TPI/TPJ print mg/m³ directly (`0.081`) over the full range, up to `9.999`.
  - The bridge and `tools/d9h_read.py` detect both formats. They treat a stock `9.99` as over range (empty).
- **HCHO source:** the ZE08 receive handler stores the sensor's concentration word as-is. The firmware can also derive HCHO from the TGS2600 when the ZE08 path is turned off.
- **TVOC source:** TVOC is the firmware's own estimate from the TGS2600 resistance, computed in double precision with calibration constants.
- **Refresh rate:** readings refresh at the sensors' own rate. The PMS updates about every second, and the S8 and ZE08 are polled about every second. Polling TPJ every 2-5 s is plenty.

## Never send TP0 or TP1 from automation
`TP0` cuts power immediately and `TP1` reboots, so automation must never send either.

- **The bridge** only ever sends `TPJ` and `TP2`.
- **`tools/d9h_read.py`** does the same, for logging from a PC through a USB-UART adapter: `python tools/d9h_read.py COM5 --csv log.csv`.
  - Each poll sends `TPJ`, waits for its reply, then sends `TP2`.
  - It logs the 16 values plus `battery`.
- **`tools/fake_d9h.py`** stands in for the D9-H on the bench. It fails on any other command.
