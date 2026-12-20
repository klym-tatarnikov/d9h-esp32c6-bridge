# D9-H external SPI flash layout (4 MB)

Driver in the MCU firmware: bit-banged SPI. Commands used: 03 read, 0B fast read, 02 page program, 20 sector erase, 52/D8 block erase, C7 chip erase, 05/35 status, 06/04 WREN/WRDI, 90/9F ID, B9/AB power down/up.
All multi-byte fields are **big-endian**.

| Range | Size | Content |
|---|---|---|
| 0x000000-0x00002F | 48 B | layout parameter bytes (read as one block at boot) |
| 0x000030-0x000167 | 312 B | UI colour tables, RGB565 BE (0xFFFF, 0x0000, 0xF800, 0x03F8 ...), read in chunks of 0x60 bytes and 6-byte entries |
| 0x000168-0x0046FE | 17.8 KB | **image descriptor table**: 2545 entries x 7 bytes |
| 0x005000-0x1A1B89 | 1.6 MB | **image data**: 669 images |
| 0x1A2000-0x1FEFFF | 372 KB | free (0xFF) |
| 0x1FF000-0x1FFFFF | 4 KB | **settings**: 8-byte record, magic 0xA5, sector-erased (0x20) on rewrite. Used slots are zeroed (wear levelling); about 181 slots used on the unit examined |
| 0x200000-... | | **history log**: 32-byte slots (28 bytes used), address = 0x1FFFE0 + 32*n with n from 1; erased in 64 KB blocks (D8). Record layout and UART download (FA 0x7F + 0x15): [service_uart_protocol.md](service_uart_protocol.md#history-log-read-with-0x7f--0x15). On the unit examined the region holds only zeros, so there are no readable records |
| ...-0x3FFFFF | about 1.8 MB | free |

## Image descriptor (7 bytes, at 0x168 + 7*id)
    u24 addr   image header address (must be >= 0x5000)
    u16 x      default screen X (< 320)
    u16 y      default screen Y (< 480)

The ids form blocks: 0-796 are shared images plus Chinese, and four more blocks of about 420 entries (starting at ids 824, 1241, 1674, 2107) hold the language variants. Languages in the data: Chinese, English, Korean, Japanese, Russian. The firmware also indexes some tables directly from base addresses 0x171E, 0x22D2, 0x2EA9, 0x3A80 and 0x4673.

## Image header
    u8  type   0x10
    u8  bpp    4 or 16
    u16 width
    u16 height
    4 bpp : data follows immediately (6-byte header). Two pixels per byte, high nibble first.
            The values are intensity (anti-aliased glyphs). The 16-entry palette comes from
            the firmware at draw time (a blend from background to foreground colour), not from flash.
    16 bpp: 2 more bytes, then RGB565 big-endian (8-byte header). Only 10 images, all 54x54 icons.

Content: status words (GOOD / MODERATE / ...), labels, units, a QR code, icons, and digit/symbol
fonts stored as **vertical strips**: 12x315, 18x440, 20x483 ("0-9 A-F R : / ." set), 24x609,
38x552, 40x588, 46x604, 50x640, 56x612, 80x1894. Some strips continue past the height in their
header (the data runs on into the next gap), so the firmware must locate glyphs by a fixed cell height.

**Digit fonts:** font *n* is image id 794 + *n*. The firmware builds a font table at boot (RAM 0x200071C0, 16 bytes per font: u32 strip data address, u16 cell width at +8, u16 cell height at +10). Glyph *c* starts at strip + *c* × w × h / 2.

| Font | Cell, px |
|---|---|
| 0 | 10×12 |
| 1 | 12×15 |
| 2 | 18×21 |
| 3 | 20×23 |
| 4 | 24×29 |
| 5 | 38×46 |
| 6 | 40×49 |
| 7 | 46×55 |
| 8 | 50×59 |
| 9 | 56×68 |

- **Codes:** 0–9 digits, 10–15 A–F, 17 `.`, 18 `-`, 20 `:`, 21 space.
- **Space** is drawn as background, half a cell wide.
- **`.`** advances half a cell, and draws only glyph columns 2·(w>>3) to 2·(3w>>3)−1.
- **Drawing:** the string draw is 0x08003E1C and the single-glyph draw is 0x08003BB0.
- **Palette:** colour = bg + ((fg − bg) × i >> 4) per RGB565 channel, and i = 15 is the foreground (0x080035C2).

The overview screen uses font 1 for the clock, 5 for values, 3 for the small third decimal and 7 for temperature/humidity. [tools/screen_assets.py](../tools/screen_assets.py) extracts them for the ESP32-C6 bridge's web UI.

Extract everything: `python tools/spi_extract.py d9-h-spi.bin assets`
writes `assets/bin/*.bin` (raw blocks: header + pixels), `assets/png/*.png` and `assets/index.csv` (address, format, size, descriptor ids, default x/y).
