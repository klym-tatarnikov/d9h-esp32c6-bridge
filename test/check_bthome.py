"""Independent BTHome v2 decoder for the advertisements printed by test_host.
usage: ./test_host | python check_bthome.py
"""
import sys

OBJ = {  # id: (name, size, signed, factor)
    0x00: ('packet_id', 1, False, 1), 0x01: ('battery', 1, False, 1),
    0x02: ('temperature', 2, True, 0.01), 0x03: ('humidity', 2, False, 0.01),
    0x0D: ('pm25', 2, False, 1), 0x0E: ('pm10', 2, False, 1),
    0x12: ('co2', 2, False, 1), 0x13: ('tvoc_ugm3', 2, False, 1),
    0x5A: ('hcho_ugm3_count', 2, True, 1),
}


def objects(b):
    out, i, last = {}, 0, -1
    while i < len(b):
        oid = b[i]
        assert oid in OBJ, f'unknown object 0x{oid:02x}'
        assert oid > last, 'objects must be in ascending id order'
        last = oid
        name, size, signed, f = OBJ[oid]
        out[name] = round(int.from_bytes(b[i + 1:i + 1 + size], 'little', signed=signed) * f, 2)
        i += 1 + size
    return out


def adv(b):
    assert len(b) <= 31, 'legacy advertisement is max 31 bytes'
    assert b[:3] == bytes([2, 1, 6]), 'flags'
    ln, typ = b[3], b[4]
    assert typ == 0x16 and b[5:7] == bytes([0xD2, 0xFC]), 'BTHome service data'
    assert ln == len(b) - 4, 'AD length'
    assert b[7] == 0x40, 'v2, plain'
    return objects(b[8:])


exp_all = {'battery': 57, 'temperature': 23.5, 'humidity': 45.6,
           'pm25': 102, 'pm10': 103, 'co2': 789, 'tvoc_ugm3': 137, 'hcho_ugm3_count': 81}
ok = True
for line in sys.stdin:
    tag, _, h = line.strip().partition(' ')
    if not tag.startswith(('ADV_', 'OBJ_')):
        print(line.rstrip())
        continue
    b = bytes.fromhex(h)
    d = adv(b) if tag.startswith('ADV_') else objects(b)
    print(tag, len(b), d)
    if tag == 'ADV_ALL' and d != exp_all:
        print('  MISMATCH, expected', exp_all)
        ok = False
    if tag == 'ADV_ERR' and ('pm25' in d or 'pm10' in d):
        print('  MISMATCH: ERR fields must be left out')
        ok = False
print('BTHOME OK' if ok else 'BTHOME FAILED')
sys.exit(0 if ok else 1)
