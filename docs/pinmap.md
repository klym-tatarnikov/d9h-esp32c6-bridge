# D9-H / K6-H pin map

Recovered from the stock firmware `D9_20190514195900_0001`. The method: tracing the `GPIO_Init` calls (0x0800B69E), the BSRR/BRR writes and the peripheral setup. Board connections marked "PCB trace" were followed on the board itself.

- MCU: GD32F103RCT6 (LQFP64).
- The firmware is built with Keil and the STM32F10x Standard Peripheral Library.
- Confidence: **C** = confirmed from code, **L** = likely (role inferred from behaviour).

| Function | Pin | LQFP64 | Mode | Conf | Notes |
|---|---|---|---|---|---|
| **LCD** D0..D7 | PB0..PB7 | 26,27,28,55,56,57,58,59 | OUT_PP 50MHz | C | 8-bit 8080 bus, bit-banged, written to GPIOB->ODR low byte. PB2 = BOOT1; PB3/PB4 need JTAG off |
| LCD RS/DC | PA4 | 20 | OUT_PP | C | low = command, high = data |
| LCD RST | PA5 | 21 | OUT_PP | L | pulsed in LCD reset routine, held low when the display is off |
| LCD CS | PA6 | 22 | OUT_PP | C | |
| LCD WR | PC4 | 24 | OUT_PP | C | |
| LCD RD | PC5 | 25 | OUT_PP | L | held high |
| LCD backlight | PA7 | 23 | AF_PP, TIM3_CH2 PWM | C | PSC 4799, ARR 100, about 150 Hz |
| LCD controller | — | — | — | C | init tables for ILI9488 (F7 A9 51 2C 82, 3A 55) and ILI9341-style |
| **SPI flash** SI/MOSI | PB13 | 34 | OUT_PP | C | bit-banged SPI, 4 MB (fonts/graphics, history). Layout: [spi_flash.md](spi_flash.md) |
| SPI flash SCLK | PB14 | 35 | OUT_PP | C | |
| SPI flash CS | PB15 | 36 | OUT_PP | C | |
| SPI flash SO/MISO | PC6 | 37 | IPU | C | |
| SPI flash WP | PC7 | 38 | OUT_PP, high | C | |
| **PMSA003** (PM2.5) | USART3 TX PB10 / RX PB11 | 29 / 30 | AF_PP / IPU | C | parser: 42 4D, length 0x1C; 9600 |
| **SenseAir S8** (CO2) | UART5 TX PC12 / RX PD2 | 53 / 54 | AF_PP / IPU | C | Modbus: FE 04 ...; 9600 |
| **ZE08-CH2O** (HCHO) | UART4 TX PC10 / RX PC11 | 51 / 52 | AF_PP / IPU | C | parser: FF 17 04 ...; 9600 |
| **Service port** | USART1 TX PA9 / RX PA10 | 42 / 43 | AF_PP / IPU | C | **Wired to D+/D- of the micro-USB charging socket J1, through R16 (D+) and R11 (D−)** (PCB trace). 115200 8N1. Two binary protocols, `F5` (data read) and `FA A5` (factory/calibration/flash): [service_uart_protocol.md](service_uart_protocol.md) |
| **Wi-Fi module link** | USART2 TX PA2 / RX PA3 | 16 / 17 | AF_PP / IPU | C | **Wired to the HF-LPT120 footprint U11** (PCB trace); possibly also to the small U13 footprint (BT module?). 115200, ASCII `TP<c>`: live sensor readout (`TPJ` = all values). TP0 = power off, TP1 = reboot. [tp_protocol.md](tp_protocol.md) |
| PA0 | PA0 | 14 | IPU | C | set up together with USART2, so probably a module status line (nReady pin 9 or nLink pin 10). Not traced |
| **SHT20** SCL | PB8 | 61 | OUT_PP (soft I2C) | L | bit-banged I2C |
| SHT20 SDA | PB9 | 62 | OUT_PP (soft I2C) | L | |
| **ADC** ch10 | PC0 | 8 | AIN | C | ADC1, rank 1, DMA, TIM2 trigger |
| ADC ch12 | PC2 | 10 | AIN | C | ADC1, rank 2. PC0/PC2 = TGS2600 + battery divider, order not confirmed |
| Button | PA8 | 41 | IPU, active low | C | debounced, long press = 1000 ticks |
| Button | PC8 | 39 | IPU, active low | C | (flash init also sets PC8 as output; the button init runs later) |
| Button | PC9 | 40 | IPU, active low | C | |
| **Power latch** | PB12 | 33 | OUT_PP, high at boot | C | power-off routine (0x0800A024): backlight off, LCD off, PB12 low, then `b .` |
| **Wi-Fi/BT module power** | PC13 | 2 | OUT_PP, high at boot | C | drives **Q5**, which switches the module's 3.3 V supply (PCB trace). Set high once at boot (0x080048A8, right after the PB12 power latch) |
| Power ctl | PC3 | 11 | OUT_PP, high at boot | L | never changed later: sensor/boost enable? |
| Status in | PC1 | 9 | IN_FLOATING | L | charger status / USB detect? |
| SWD | PA13 / PA14 | 46 / 49 | — | C | firmware sets SWJ_CFG = JTAG off, SWD on. Header J3, see below |
| BOOT0 | BOOT0 | 60 | — | — | see below |
| RTC | (PC14/PC15 LSE) | 3 / 4 | — | L | RTC + RTC alarm IRQs are used |

Interrupts used: USART1/2/3, UART4/5, TIM1_UP, TIM4, TIM5, TIM6, TIM7, RTC, RTC Alarm.

## Debug header J3 (SWD) and BOOT0

This is listed so you know what these pins are. Nothing in this project needs them.

J3 is a 4-pin, 2.54 mm header next to the buttons. Seen from the **back** of the board, left to right:

| J3 | Signal |
|---|---|
| 1 | GND |
| 2 | SWDIO (PA13) |
| 3 | SWCLK (PA14) |
| 4 | 3V3 |

![SWD header J3, back side](images/swd-back.jpg)

BOOT0 is LQFP64 pin 60: the fifth pad from the left on the top row of U8, with the board oriented as in the photo. Its trace is marked in red.

![BOOT0 pin of U8](images/boot0-pin.jpg)

## Wi-Fi footprint U11 (HF-LPT120)

The module's pinout is from the Hi-Flying HF-LPT120 User Manual, Table 2. The footprint is a 1×10 header with 2 mm pitch, for a 22 × 13.5 mm module.

| Pin | Name | Type | Notes |
|---|---|---|---|
| 1 | GND | Power | |
| 2 | DVDD | Power | 3.3 V, 300 mA, switched by Q5 (PC13) |
| 3 | nReload | I/O, PU | low during boot = wireless upgrade mode; low for more than 4 s = factory reset |
| 4 | EXT_RESETn | I, PU | low for at least 10 ms resets the module |
| 5 | UART0_RX | I | module data in, connects to MCU TX (PA2) |
| 6 | UART0_TX | O, PU | module data out, connects to MCU RX (PA3) |
| 7 | UART1_TXD | I/O | module debug output |
| 8 | UART1_RXD | I/O | module debug input |
| 9 | nReady | O | 0 = boot finished |
| 10 | nLink | O | 0 = associated with an AP |

Where it connects on this board:

- **UART:** USART2 (PA2/PA3), the TP-command port, at 115200 8N1.
- **Power:** PC13 switches the module's 3.3 V supply through Q5.
  - The init routine at 0x080048A8 sets PC13 high right after the PB12 power latch, so the module is on from power-up.
  - The only other code that writes PC13 is the service-port command FA 0x6A (0x080096D8), and that setting isn't saved.
  - No key, menu, timer, battery or sleep code touches PC13. The button-shutdown routine (0x08004918) leaves it alone and just drops the PB12 latch.
  - For the ESP32-C6, Q5 is replaced with a wire jumper (see the [README](../README.md#power-q5-jumper)).
- **Status:** PA0 (input with pull-up, set up next to USART2) is probably nReady or nLink. Not traced.
- **ESP32-C6 replacement:** see the [README](../README.md#hardware). Wiring:
  - pin 1 GND → GND
  - pin 2 3.3 V → 3V3
  - pin 5 (MCU TX) → ESP RX (GPIO19)
  - pin 6 (MCU RX) ← ESP TX (GPIO18)
- **U13:** a small unpopulated footprint that may be for a BT module. Its connections aren't clear yet.

Neither the MCU flash nor the SPI flash contains any AT strings (`AT+`, `+++`, `+ok`), so the stock firmware never configures the module. The module is meant to run in transparent mode, carrying the ASCII `TP<c>` protocol to an app over TCP/UDP.

## Micro-USB socket = service UART

USART1 (PA9/PA10) goes to the **D+ / D- pins of the micro-USB charging socket J1**, through series resistors **R16 (D+)** and **R11 (D−)**. It is a plain 3.3 V UART, not USB.

On an unmodified board, you can reach it with a cable from a micro-USB plug (or breakout) to a 3.3 V USB-UART adapter:

| micro-USB pin | connect to |
|---|---|
| 1 VBUS (5 V) | optional: 5 V to keep charging. **Never** connect it to the adapter's TX/RX |
| 2 D- | adapter RX or TX |
| 3 D+ | the other one of RX/TX |
| 5 GND | adapter GND |

- **Which of D+/D- is MCU TX** hasn't been traced. If `python tools/d9h_usart1.py COMx info` gets no reply, swap the two wires; at 3.3 V either way is harmless.
- **A normal USB cable to a PC** just gives "no device"; nothing is damaged.
- **Chargers that short D+ to D-** simply loop the MCU's TX back to its RX, and the parsers ignore their own replies.

With the bridge's USB pass-through mod, R11 and R16 are removed and J1's data lines go to the ESP32-C6's USB instead ([README](../README.md#usb-pass-through-optional)).

## Verifying the "L" rows
With the stock firmware running, halt over SWD and read the GPIO registers (OpenOCD or J-Link):

    mdw 0x40010800 4   # GPIOA CRL CRH IDR ODR
    mdw 0x40010C00 4   # GPIOB
    mdw 0x40011000 4   # GPIOC
    mdw 0x40011400 4   # GPIOD

Compare IDR/ODR while you press buttons, plug in the charger, or power the device off.
