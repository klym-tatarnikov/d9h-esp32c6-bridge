# Optional stock-firmware patches

> **Disclaimer.** These patches are **only for people who already have a full dump of their own device's MCU firmware** and the means to write it back. This project does not cover how to obtain one.
>
> - Patching and flashing are at your own risk: a bad flash can leave the device unusable.
> - Keep your original dump.
> - The bridge works without any patch. The only thing it loses without one is HCHO/TVOC resolution.

Both scripts work on a binary image of the 256 KB MCU flash, based at 0x08000000. They were made for firmware `D9_20190514195900_0001`.

Each script checks the exact original instructions at every site, plus their surroundings. If anything differs (another firmware version, an already modified image), it stops without writing. Both print the number of changed bytes and the SHA-256 of the result. Both can be applied to an image that already has the other patch.

```
python tools/patch_tp_3decimals.py   d9-h-flash.bin         d9-h-flash_tp3dec.bin
python tools/patch_boot_overview.py  d9-h-flash_tp3dec.bin  d9-h-flash_tp3dec_overview.bin
```

## 1. HCHO / TVOC with 3 decimals on the TP port: `tools/patch_tp_3decimals.py`

**Stock behaviour:** the TP handler formats HCHO and TVOC with a "d.dd" routine (0x08004578). It prints raw ÷ 100, where raw is in 0.001 mg/m³. So `0.81` means 0.081 mg/m³, and any value of 1.000 mg/m³ or more shows as `9.99` ([tp_protocol.md](tp_protocol.md#notes)).

**What the patch does:** the firmware already contains a "d.ddd" routine (0x080045D8), which handles raw values up to 9999. The patch redirects the 8 `BL` calls in the TP handler to that routine:

| Command | Call sites patched |
|---|---|
| TP6 | 1 |
| TP7 | 1 |
| TPH | 2 |
| TPI | 2 |
| TPJ | 2 |

That changes 12 bytes. Every other reply is unchanged, which was checked in emulation.

**Result:** `TPJ=…,0.081,0.137,…` in mg/m³ over the full range, up to `9.999`. The bridge detects this format automatically.

## 2. Start on the overview screen: `tools/patch_boot_overview.py`

**Stock behaviour:** the device starts on the big PM2.5 screen (screen 1). The start screen comes from the saved settings: `settings[0x0E]` in the config page at 0x0803F800, which is entry 0 of the button's "next screen" table.

**What the patch does:** it replaces the load of that byte at 0x0800E2AE with a constant. `ldrb r0,[r0,#14]` becomes `movs r0,#5`, so the device starts on screen 5, the "Air Quality" overview with all main readings. That changes 2 bytes.

- Saved settings and button navigation stay as they are.
- `--screen N` picks another start screen (1..41). Screen 4, for example, is TVOC.
