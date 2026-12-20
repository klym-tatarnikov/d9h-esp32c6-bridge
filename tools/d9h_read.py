"""Poll a stock-firmware D9-H over its USART2 TP port and print/log all sensor values plus battery.
On the PCB USART2 goes to the HF-LPT120 WiFi footprint (pin 5 = MCU TX, pin 6 = MCU RX, pin 1 = GND).

usage: python tools/d9h_read.py COM5 [--interval 5] [--csv log.csv]
needs: pip install pyserial
Each poll sends 'TPJ' (all 16 sensor values) then 'TP2' (battery %).
HCHO/TVOC are logged in mg/m3. With the stock firmware a value >= 1.000 mg/m3 comes out as '9.99'
and is logged empty; tools/patch_tp_3decimals.py removes that cap. Nothing else is ever sent
(TP0 = power off and TP1 = reboot). Protocol: docs/tp_protocol.md
"""
import argparse, csv, datetime, sys, time

FIELDS = ['pm25', 'pm10', 'co2', 'hcho_mgm3', 'tvoc_mgm3', 'temp_c', 'rh', 'pm1',
          'n0_3', 'n0_5', 'n1_0', 'n2_5', 'n5_0', 'n10', 'aqi_cn', 'aqi_us']
ALL_FIELDS = FIELDS + ['battery']
SAFE = {b'TPJ', b'TP2'}


def num(v):
    v = v.strip()
    return None if v == 'ERR' else (float(v) if '.' in v else int(v))


def mgm3(v):
    """HCHO/TVOC field -> mg/m3. Stock firmware prints raw/100 as 'd.dd' and caps at '9.99'
    (= over range, returned as None). Patched firmware (tools/patch_tp_3decimals.py) prints
    mg/m3 directly as 'd.ddd'."""
    v = v.strip()
    if v == 'ERR':
        return None
    if len(v.partition('.')[2]) == 3:
        return float(v)
    if v == '9.99':
        return None
    return round(float(v) / 10, 3)


def parse_j(line):
    if not line.startswith('TPJ='):
        return None
    vals = line[4:].strip().split(',')
    if len(vals) != len(FIELDS):
        return None
    return {k: mgm3(v) if k in ('hcho_mgm3', 'tvoc_mgm3') else num(v) for k, v in zip(FIELDS, vals)}


def parse_2(line):
    if not line.startswith('TP2='):
        return None
    try:
        return num(line[4:])
    except ValueError:
        return None


def ask(port, cmd):
    assert cmd in SAFE
    port.reset_input_buffer()
    port.write(cmd)
    return port.read_until(b'\n', 200).decode('ascii', 'replace')


def query(port):
    """-> (dict with ALL_FIELDS or None, raw text for error messages)"""
    j = ask(port, b'TPJ')          # wait for its reply first: the firmware has one reply buffer
    data = parse_j(j)
    if data is None:
        return None, j.strip()
    b = ask(port, b'TP2')
    data['battery'] = parse_2(b)   # None if TP2 didn't answer; the sensor values are still logged
    return data, (j + b).strip()


def open_csv(path):
    try:
        with open(path, newline='') as f:
            head = next(csv.reader(f), None)
    except FileNotFoundError:
        head = None
    if head is not None and head != ['time'] + ALL_FIELDS:
        sys.exit(f'{path} has a different column layout (older log?); use a new file name')
    f = open(path, 'a', newline='')
    w = csv.writer(f)
    if head is None:
        w.writerow(['time'] + ALL_FIELDS)
    return f, w


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('port')
    ap.add_argument('--interval', type=float, default=5)
    ap.add_argument('--csv')
    a = ap.parse_args()
    import serial
    port = serial.Serial(a.port, 115200, timeout=1)
    f = writer = None
    if a.csv:
        f, writer = open_csv(a.csv)
    while True:
        data, raw = query(port)
        ts = datetime.datetime.now().isoformat(timespec='seconds')
        if data is None:
            print(f'{ts} no/bad reply: {raw!r}', file=sys.stderr)
        else:
            print(ts, ' '.join(f'{k}={v}' for k, v in data.items()))
            if writer:
                writer.writerow([ts] + [data[k] for k in ALL_FIELDS])
                f.flush()
        time.sleep(a.interval)


if __name__ == '__main__':
    main()
