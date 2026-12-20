"""Patch the stock D9-H MCU firmware so the TP port reports HCHO and TVOC in mg/m3
with 3 decimals and the full range: "0.081" instead of "0.81", and up to 9.999
instead of capping at "9.99".

usage: python tools/patch_tp_3decimals.py d9-h-flash_full_256k.bin d9-h-flash_tp3dec.bin

How it works: the TP handler formats HCHO and TVOC with the "d.dd" routine at
0x08004578, which caps raw values >= 1000 at "9.99". The firmware already has a
"d.ddd" routine at 0x080045D8 that handles raw values up to 9999 and returns its
length the same way. The patch redirects the 8 BL calls in the TP handler (TP6,
TP7, TPH, TPI, TPJ) to that routine; nothing else changes (12 bytes in total).
The script refuses to patch unless every site holds exactly the expected
original instruction.
"""
import hashlib, sys

BASE = 0x08000000
OLD_FN, NEW_FN = 0x08004578, 0x080045D8
SITES = [0x0800A13C, 0x0800A15A,   # TP6 (HCHO), TP7 (TVOC)
         0x0800A3D2, 0x0800A44A,   # TPH: TVOC, HCHO
         0x0800A530, 0x0800A5D4,   # TPI: TVOC, HCHO
         0x0800A704, 0x0800A998]   # TPJ: TVOC, HCHO


def bl(at, target):
    """Thumb-2 BL encoding (T1)."""
    off = target - (at + 4)
    assert -(1 << 24) <= off < (1 << 24) and off % 2 == 0
    s = (off >> 24) & 1
    i1, i2 = (off >> 23) & 1, (off >> 22) & 1
    j1, j2 = (1 - i1) ^ s, (1 - i2) ^ s
    hi = 0xF000 | (s << 10) | ((off >> 12) & 0x3FF)
    lo = 0xD000 | (j1 << 13) | (j2 << 11) | ((off >> 1) & 0x7FF)
    return hi.to_bytes(2, 'little') + lo.to_bytes(2, 'little')


def patch(fw):
    fw = bytearray(fw)
    for a in SITES:
        o = a - BASE
        if fw[o:o + 4] == bl(a, NEW_FN):
            continue                                   # already patched
        if fw[o:o + 4] != bl(a, OLD_FN):
            raise SystemExit(f'unexpected bytes at {a:#x}: {fw[o:o+4].hex()} - different firmware version?')
        fw[o:o + 4] = bl(a, NEW_FN)
    return bytes(fw)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src = open(sys.argv[1], 'rb').read()
    out = patch(src)
    open(sys.argv[2], 'wb').write(out)
    diff = sum(a != b for a, b in zip(src, out))
    print(f'{diff} bytes changed; sha256 {hashlib.sha256(out).hexdigest()}')


if __name__ == '__main__':
    main()
