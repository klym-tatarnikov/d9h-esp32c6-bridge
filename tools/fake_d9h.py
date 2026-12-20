"""Bench stand-in for the D9-H TP port, for testing the ESP32-C6 bridge without the real device.

usage: python tools/fake_d9h.py COM7 [--format patched|stock|err|mix] [--minutes 60]
needs: pip install pyserial

Wire a 3.3 V USB-UART adapter to the C6 like the footprint: adapter TX -> C6 RX (GPIO19),
adapter RX <- C6 TX (GPIO18), GND. It parses bytes with the same T, P, <c> state machine as the
D9-H firmware and answers TPJ / TP2 with canned replies. ANY other command, above all TP0
(power off) or TP1 (reboot), is reported as a FAILURE, and so are stray bytes (noise at boot
or reset). Exit code 1 if anything other than TPJ/TP2 was received.
"""
import argparse, random, sys, time

REPLIES = {
    'patched': 'TPJ=12,15,612,0.021,0.137,23.4,45.6,8,1500,420,90,12,3,1,17,52',
    'stock': 'TPJ=12,15,612,0.21,9.99,23.4,45.6,8,1500,420,90,12,3,1,17,52',
    'err': 'TPJ=ERR,ERR,612,0.021,0.137,23.4,45.6,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR',
}
VALID_CMDS = set('0123456789ABCDEFGHIJKL')   # what the D9-H parser would accept after "TP"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('port')
    ap.add_argument('--format', choices=['patched', 'stock', 'err', 'mix'], default='patched')
    ap.add_argument('--minutes', type=float, default=0, help='stop after N minutes (0 = until Ctrl+C)')
    a = ap.parse_args()
    import serial
    port = serial.Serial(a.port, 115200, timeout=0.1)

    state, stray, bad, counts = 0, 0, [], {'TPJ': 0, 'TP2': 0}
    battery = 57
    t_end = time.time() + a.minutes * 60 if a.minutes else None
    print(f'listening on {a.port}, format={a.format}; Ctrl+C to stop')
    try:
        while t_end is None or time.time() < t_end:
            data = port.read(64)
            for b in data:
                c = chr(b)
                if state == 0:
                    if c == 'T':
                        state = 1
                    elif c not in '\r\n':
                        stray += 1
                elif state == 1:
                    state = 2 if c == 'P' else 0
                    if c != 'P':
                        stray += 1
                else:
                    state = 0
                    cmd = 'TP' + c
                    if c == 'J':
                        counts['TPJ'] += 1
                        fmt = a.format if a.format != 'mix' else random.choice(list(REPLIES))
                        port.write((REPLIES[fmt] + '\r\n').encode())
                    elif c == '2':
                        counts['TP2'] += 1
                        battery = max(0, min(100, battery + random.choice((-1, 0, 0, 1))))
                        port.write(f'TP2={battery}\r\n'.encode())
                    elif c in VALID_CMDS:
                        bad.append((time.strftime('%H:%M:%S'), cmd))
                        print(f'!!! FAILURE: received {cmd}'
                              + (' = POWER OFF' if c == '0' else ' = REBOOT' if c == '1' else ''), flush=True)
                    else:
                        stray += 1
            if data:
                print(f"\rTPJ {counts['TPJ']}  TP2 {counts['TP2']}  stray bytes {stray}  forbidden {len(bad)}   ",
                      end='', flush=True)
    except KeyboardInterrupt:
        pass
    print(f"\nresult: TPJ {counts['TPJ']}, TP2 {counts['TP2']}, stray bytes {stray}, forbidden commands {bad or 'none'}")
    ok = not bad and stray == 0
    print('PASS' if ok else 'FAIL')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
