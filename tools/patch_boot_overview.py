"""Make the D9-H start on the overview screen instead of the PM2.5 screen.

usage: python tools/patch_boot_overview.py d9-h-flash_tp3dec.bin d9-h-flash_tp3dec_overview.bin
       python tools/patch_boot_overview.py IN OUT --screen N    (another start screen, 1..41)

The main loop (0x080002F4) draws the screen whose number is in the byte at
0x200001A0. Just before the loop starts, 0x0800E2AA..0x0800E2B0 sets that byte
from the saved settings (struct at 0x20006DEC, persisted in the flash page at
0x0803F800):

    ldr   r0, =0x20006D74
    adds  r0, #0x78            ; -> 0x20006DEC
    ldrb  r0, [r0, #14]        ; settings[0x0E]
    strb  r0, [r7, #4]         ; -> 0x200001A0 (current screen)

settings[0x0E + k] is the "next screen" table for the button, so entry k = 0
is the start screen. The saved value is 1, which is the big PM2.5 screen.
Screen 5 is the overview (all main metrics); screen 4 is TVOC. This was
confirmed on the device by reading 0x200001A0 over SWD. Static literal refs in
the screen functions do NOT tell you what each screen draws: the sensor shown
is picked at runtime.

This patch replaces the ldrb with `movs r0, #N` (2 bytes, N = 5 by default), which forces the
start screen. Saved settings and button navigation stay as they are, so from
the overview the next screen is still 13. Nothing else reads settings[0x0E]
(checked across the whole image). Refuses to patch unless the original
instruction and its context are found.
"""
import hashlib, sys

BASE = 0x08000000
SITE = 0x0800E2AE
ORIG = bytes.fromhex('807b')                  # ldrb r0, [r0, #14]
CTX = (0x0800E2AA, bytes.fromhex('04487830'))  # ldr r0,[pc,#16]; adds r0,#0x78
AFTER = (0x0800E2B0, bytes.fromhex('3871'))    # strb r0, [r7, #4]
OVERVIEW = 5


def movs_r0(n):
    return bytes([n, 0x20])                   # movs r0, #n  (T1 encoding 0x20nn)


def patch(fw, screen=OVERVIEW):
    if not 1 <= screen <= 41:
        raise SystemExit('screen must be 1..41')
    fw = bytearray(fw)
    for addr, want in (CTX, AFTER):
        if fw[addr - BASE:addr - BASE + len(want)] != want:
            raise SystemExit(f'unexpected code at {addr:#x} - different firmware version?')
    o = SITE - BASE
    cur = bytes(fw[o:o + 2])
    if cur != ORIG and cur[1] != 0x20:
        raise SystemExit(f'unexpected bytes at {SITE:#x}: {cur.hex()}')
    fw[o:o + 2] = movs_r0(screen)             # also re-patches an earlier start screen
    return bytes(fw)


def main():
    args = sys.argv[1:]
    screen = OVERVIEW
    if '--screen' in args:
        i = args.index('--screen')
        screen = int(args[i + 1])
        del args[i:i + 2]
    if len(args) != 2:
        sys.exit(__doc__)
    src = open(args[0], 'rb').read()
    out = patch(src, screen)
    open(args[1], 'wb').write(out)
    print(f'start screen {screen}; {sum(a != b for a, b in zip(src, out))} bytes changed; '
          f'sha256 {hashlib.sha256(out).hexdigest()}')


if __name__ == '__main__':
    main()
