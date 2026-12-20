"""Extract all images from the D9-H SPI flash dump.

usage: python tools/spi_extract.py d9-h-spi.bin assets

Writes:
  assets/bin/<addr>_<bpp>bpp_<w>x<h>.bin   raw image block as stored in flash (header + pixel data)
  assets/png/<addr>_<bpp>bpp_<w>x<h>.png   decoded image (4 bpp -> greyscale alpha, 16 bpp -> RGB565)
  assets/index.csv                          address, format, size, descriptor ids and default x/y
Layout reference: docs/spi_flash.md
"""
import csv, os, struct, sys
from collections import defaultdict
from PIL import Image

TABLE_START, TABLE_END, DATA_MIN = 0x168, 0x5000, 0x5000


def be16(d, o): return (d[o] << 8) | d[o + 1]
def be24(d, o): return (d[o] << 16) | (d[o + 1] << 8) | d[o + 2]


def header(d, a):
    if a < DATA_MIN or a + 8 > len(d):
        return None
    typ, bpp, w, h = d[a], d[a + 1], be16(d, a + 2), be16(d, a + 4)
    if bpp not in (4, 16) or not (0 < w <= 4000 and 0 < h <= 4000):
        return None
    hdr = 6 if bpp == 4 else 8
    size = (w * h + 1) // 2 if bpp == 4 else w * h * 2
    return dict(type=typ, bpp=bpp, w=w, h=h, data=a + hdr, end=a + hdr + size)


def decode(d, hd):
    w, h, p = hd['w'], hd['h'], hd['data']
    if hd['bpp'] == 4:
        px = bytearray()
        for _ in range(h):
            row = d[p:p + (w + 1) // 2]
            p += (w + 1) // 2
            for b in row:
                px += bytes(((b >> 4) * 17, (b & 15) * 17))
            if w & 1:
                px.pop()
        return Image.frombytes('L', (w, h), bytes(px))
    rgb = bytearray()
    for i in range(w * h):
        v = be16(d, p + 2 * i)
        rgb += bytes((((v >> 11) & 31) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3))
    return Image.frombytes('RGB', (w, h), bytes(rgb))


def main(spi, out):
    d = open(spi, 'rb').read()
    os.makedirs(f'{out}/bin', exist_ok=True)
    os.makedirs(f'{out}/png', exist_ok=True)
    refs = defaultdict(list)
    for o in range(TABLE_START, TABLE_END - 6, 7):
        a, x, y = be24(d, o), be16(d, o + 3), be16(d, o + 5)
        if x < 320 and y < 480 and header(d, a):
            refs[a].append(((o - TABLE_START) // 7, x, y))
    with open(f'{out}/index.csv', 'w', newline='') as f:
        wr = csv.writer(f)
        wr.writerow(['addr', 'bpp', 'width', 'height', 'bytes', 'file', 'descriptor_ids', 'x_y'])
        for a in sorted(refs):
            hd = header(d, a)
            name = f'{a:06x}_{hd["bpp"]}bpp_{hd["w"]}x{hd["h"]}'
            open(f'{out}/bin/{name}.bin', 'wb').write(d[a:hd['end']])
            decode(d, hd).save(f'{out}/png/{name}.png')
            ids = ' '.join(str(i) for i, _, _ in refs[a])
            xy = ' '.join(sorted({f'{x}/{y}' for _, x, y in refs[a]}))
            wr.writerow([f'0x{a:06x}', hd['bpp'], hd['w'], hd['h'], hd['end'] - a, name, ids, xy])
    print(f'{len(refs)} images -> {out}/bin, {out}/png, {out}/index.csv')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
