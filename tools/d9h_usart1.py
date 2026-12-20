"""Read a stock-firmware D9-H over USART1 (PA9 = MCU TX, PA10 = MCU RX; 115200 8N1 by default).
On the PCB USART1 goes to D+/D- of the micro-USB socket: use a micro-USB plug wired to a 3.3 V USB-UART adapter (docs/pinmap.md).

usage:
  python tools/d9h_usart1.py COM6 live [--interval 5] [--csv live.csv]   # all 16 values (F5 cmd 19) + battery (FA 0x6B)
  python tools/d9h_usart1.py COM6 info                                     # ID string, version bytes, battery, record count
  python tools/d9h_usart1.py COM6 history [--csv history.csv]              # download the logged history from SPI flash
options: --baud 115200 --addr 1
needs: pip install pyserial
Only read-only commands are ever sent (see SAFE_F5 / SAFE_FA). Protocol: docs/service_uart_protocol.md
"""
import argparse, csv, datetime, struct, sys, time

SAFE_F5 = set(range(1, 20)) | {22, 23}
SAFE_FA = set(range(0x6C, 0x80)) | {0x15, 0x65, 0x6B}

FIELDS = ['pm25', 'pm10', 'co2', 'hcho_mgm3', 'tvoc_mgm3', 'temp_c', 'rh', 'pm1',
          'n0_3', 'n0_5', 'n1_0', 'n2_5', 'n5_0', 'n10', 'aqi_cn', 'aqi_us']
LIVE_FIELDS = FIELDS + ['battery']
HIST_FIELDS = ['pm25', 'pm10', 'co2', 'hcho_mgm3', 'tvoc_mgm3', 'temp_c', 'rh']
HIST_BASE = 0x1FFFE0          # record n (1-based) lives at HIST_BASE + 32*n
READ_MAX = 9999               # FA 0x15 limit per request


class ProtoError(Exception):
    pass


def scale(name, raw):
    """raw unsigned 16-bit -> engineering units (same scaling as the TP port)."""
    if name == 'temp_c':
        return (raw - 0x10000 if raw & 0x8000 else raw) / 10
    if name == 'rh':
        return raw / 10
    if name in ('hcho_mgm3', 'tvoc_mgm3'):
        return raw / 1000             # mg/m3 (stored in 0.001 mg/m3, checked against the screen)
    return raw


# ---------- frame builders / parsers (no serial dependency, testable) ----------
def f5_request(cmd, addr=1, data=None):
    if cmd not in SAFE_F5:
        raise ValueError(f'F5 cmd {cmd} is not in the read-only allowlist')
    body = [addr, 0x05, cmd] + ([1, data] if data is not None else [0])
    s = sum(body)
    return bytes([0xF5] + body + [s >> 8 & 0xFF, s & 0xFF])


def f5_parse(frame, cmd, addr=1):
    if len(frame) < 7 or frame[0] != 0xF5 or frame[1] != addr or frame[2] != 0x85 or frame[3] != cmd:
        raise ProtoError(f'bad F5 reply header: {frame.hex(" ")}')
    n = frame[4]
    if len(frame) != 7 + n:
        raise ProtoError('bad F5 reply length')
    if sum(frame[1:5 + n]) & 0xFFFF != (frame[5 + n] << 8 | frame[6 + n]):
        raise ProtoError('bad F5 reply checksum')
    return frame[5:5 + n]


def fa_request(cmd, p=(0, 0, 0), data=b''):
    if cmd not in SAFE_FA:
        raise ValueError(f'FA cmd {cmd:#x} is not in the read-only allowlist')
    body = bytes([cmd, *p, len(data) >> 8, len(data) & 0xFF]) + bytes(data)
    s = sum(body)
    return b'\xFA\xA5' + body + bytes([s >> 8 & 0xFF, s & 0xFF, 0xEF])


def fa_parse(frame, cmd):
    """-> (b3, b4, b5, data)"""
    if len(frame) < 11 or frame[:2] != b'\xA5\xFA' or frame[2] != (cmd + 0x70) & 0xFF:
        raise ProtoError(f'bad FA reply header: {frame.hex(" ")}')
    n = frame[6] << 8 | frame[7]
    if len(frame) != 11 + n or frame[-1] != 0xED:
        raise ProtoError('bad FA reply length/trailer')
    if sum(frame[2:8 + n]) & 0xFFFF != (frame[8 + n] << 8 | frame[9 + n]):
        raise ProtoError('bad FA reply checksum')
    return frame[3], frame[4], frame[5], frame[8:8 + n]


def decode_values(data, names=FIELDS):
    raw = struct.unpack(f'>{len(data) // 2}H', data)
    return {k: scale(k, v) for k, v in zip(names, raw)}


def decode_record(slot):
    """32-byte history slot -> dict, or None if the slot holds no record."""
    if len(slot) < 28 or slot[0] != 0xA5:
        return None
    try:
        ts = datetime.datetime(slot[1] * 100 + slot[2], slot[3], slot[4], slot[5], slot[6], slot[7])
    except ValueError:
        ts = None
    rec = {'n': struct.unpack_from('<I', slot, 8)[0], 'time': ts}
    raw = struct.unpack_from('<7H', slot, 12)
    for k, v in zip(HIST_FIELDS, raw):
        bad = v == 0xFFFF or (k == 'temp_c' and v == 0xFC18)   # sensor fault markers
        rec[k] = None if bad else scale(k, v)
    return rec


# ---------- transport ----------
class D9H:
    def __init__(self, port, addr=1):
        self.port, self.addr = port, addr

    def _read(self, n):
        b = self.port.read(n)
        if len(b) != n:
            raise ProtoError(f'timeout: wanted {n} bytes, got {len(b)}')
        return b

    def f5(self, cmd, data=None):
        self.port.reset_input_buffer()
        self.port.write(f5_request(cmd, self.addr, data))
        head = self._read(5)
        return f5_parse(head + self._read(head[4] + 2) if head[0] == 0xF5 else head, cmd, self.addr)

    def fa(self, cmd, p=(0, 0, 0), data=b''):
        self.port.reset_input_buffer()
        self.port.write(fa_request(cmd, p, data))
        head = self._read(8)
        return fa_parse(head + self._read((head[6] << 8 | head[7]) + 3) if head[:2] == b'\xA5\xFA' else head, cmd)

    def live(self):
        v = decode_values(self.f5(19))
        try:
            v['battery'] = self.battery()
        except ProtoError:
            v['battery'] = None       # keep the sensor values even if the battery query fails
        return v

    def ident(self):
        return self.f5(23).split(b'\0')[0].decode('ascii', 'replace')

    def version_bytes(self):
        return self.f5(22)

    def battery(self):
        return self.fa(0x6B)[2]

    def record_count(self):
        _, hi, lo, _ = self.fa(0x7F)
        return hi << 8 | lo

    def flash_read(self, addr, n):
        if not 0 < n <= READ_MAX or not 0 <= addr < 0x800000:
            raise ValueError('bad flash read range')
        self.port.reset_input_buffer()
        self.port.write(fa_request(0x15, (addr >> 16 & 0xFF, addr >> 8 & 0xFF, addr & 0xFF), bytes([n >> 8, n & 0xFF])))
        return self._read(n)          # raw bytes, no frame around them

    def history(self, progress=None):
        count = self.record_count()
        per = 256                     # records per request (8 KB)
        for first in range(1, count + 1, per):
            k = min(per, count - first + 1)
            blob = self.flash_read(HIST_BASE + 32 * first, 32 * k)
            for i in range(k):
                rec = decode_record(blob[32 * i:32 * i + 32])
                if rec:
                    yield rec
            if progress:
                progress(first + k - 1, count)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('mode', choices=['live', 'info', 'history'])
    ap.add_argument('--baud', type=int, default=115200)
    ap.add_argument('--addr', type=int, default=1)
    ap.add_argument('--interval', type=float, default=5)
    ap.add_argument('--csv')
    a = ap.parse_args()
    import serial
    dev = D9H(serial.Serial(a.port, a.baud, timeout=2), a.addr)

    if a.mode == 'info':
        print('id        ', dev.ident())
        print('cfg 0x294 ', dev.version_bytes().hex(' '))
        print('battery % ', dev.battery())
        print('records   ', dev.record_count())
        return

    if a.mode == 'history':
        cols = ['n', 'time'] + HIST_FIELDS
        out = open(a.csv, 'w', newline='') if a.csv else sys.stdout
        w = csv.writer(out)
        w.writerow(cols)
        prog = (lambda d, t: print(f'\r{d}/{t}', end='', file=sys.stderr))
        for rec in dev.history(prog):
            w.writerow([rec[c] for c in cols])
        print(file=sys.stderr)
        return

    writer = None
    if a.csv:
        try:
            with open(a.csv, newline='') as fh:
                head = next(csv.reader(fh), None)
        except FileNotFoundError:
            head = None
        if head is not None and head != ['time'] + LIVE_FIELDS:
            sys.exit(f'{a.csv} has a different column layout (older log?); use a new file name')
        f = open(a.csv, 'a', newline='')
        writer = csv.writer(f)
        if head is None:
            writer.writerow(['time'] + LIVE_FIELDS)
    while True:
        ts = datetime.datetime.now().isoformat(timespec='seconds')
        try:
            v = dev.live()
            print(ts, ' '.join(f'{k}={x}' for k, x in v.items()))
            if writer:
                writer.writerow([ts] + [v[k] for k in LIVE_FIELDS])
                f.flush()
        except ProtoError as e:
            print(ts, e, file=sys.stderr)
        time.sleep(a.interval)


if __name__ == '__main__':
    main()
