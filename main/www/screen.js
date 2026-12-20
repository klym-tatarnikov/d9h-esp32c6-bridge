// Draws the D9-H "Air Quality" overview screen (320x480) the way the stock firmware does,
// from the images, fonts, thresholds and colours in screen_data.js (tools/screen_assets.py).
// Layout, number formats and alert levels follow the stock code: screen init 0x0800FEAC,
// rows 0x0800F974 (PM2.5 + PM10), 0x0800FB5A (CO2), 0x0800FC48 (HCHO), 0x0800FDBC (TVOC),
// temperature/humidity 0x08006F92, clock 0x08004CF0, battery 0x08005010.
//
// D9Screen.render(rgba, s) fills a 320*480*4 RGBA buffer. s = {pm25, pm10, co2 (integers),
// hcho, tvoc (mg/m3), temperature, humidity, battery (%), time (Date or null)}; null = no data.
(function (g) {
  'use strict';
  const W = 320, H = 480, WHITE = 0xFFFF, BLACK = 0x0000;
  const SP = 21, DOT = 17, MINUS = 18, COLON = 20, E = 14;
  let D, px;

  function init() {
    if (px) return;
    D = g.D9S_DATA;
    const b = atob(D.blob);
    px = new Uint8Array(b.length);
    for (let i = 0; i < b.length; i++) px[i] = b.charCodeAt(i);
  }

  // 16-entry palette from background (0) to foreground (15), as the firmware builds it
  // (0x080035C2): each RGB565 channel steps by (fg - bg) * i / 16, rounded down.
  function palette(fg, bg) {
    const ch = (c) => [c >> 11, (c >> 5) & 63, c & 31];
    const f = ch(fg), b = ch(bg), out = [];
    for (let i = 0; i < 16; i++) {
      const c = i === 15 ? f : b.map((v, k) => v + (((f[k] - v) * i) >> 4));
      out.push([(c[0] << 3) | (c[0] >> 2), (c[1] << 2) | (c[1] >> 4), (c[2] << 3) | (c[2] >> 2)]);
    }
    return out;
  }

  function put(buf, x, y, rgb) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    const o = (y * W + x) * 4;
    buf[o] = rgb[0]; buf[o + 1] = rgb[1]; buf[o + 2] = rgb[2]; buf[o + 3] = 255;
  }

  // Columns c0..c1-1 of a w-wide 4 bpp bitmap at byte offset off, drawn at x, y.
  function blit(buf, off, w, h, c0, c1, x, y, pal) {
    for (let r = 0; r < h; r++)
      for (let c = c0; c < c1; c++) {
        const n = r * w + c, v = (px[off + (n >> 1)] >> (n & 1 ? 0 : 4)) & 15;
        put(buf, x + c - c0, y + r, pal[v]);
      }
  }

  function img(buf, id, pal) {
    const [x, y, w, h, off] = D.img[id];
    blit(buf, off, w, h, 0, w, x, y, pal);
  }

  // String of glyph codes (0x08003E1C): '.' and space advance half a cell, the rest a full one.
  function text(buf, x, y, codes, font, pal) {
    const [w, h, gl] = D.font[font];
    for (const c of codes) {
      if (c === SP) {                       // background block
        for (let r = 0; r < h; r++) for (let k = 0; k < w >> 1; k++) put(buf, x + k, y + r, pal[0]);
        x += w >> 1;
      } else if (c === DOT) {               // only the middle columns of the '.' cell
        blit(buf, gl[c], w, h, 2 * (w >> 3), 2 * ((3 * w) >> 3), x, y, pal);
        x += w >> 1;
      } else {
        blit(buf, gl[c], w, h, 0, w, x, y, pal);
        x += w;
      }
    }
  }

  const d = (v, p) => Math.floor(v / p) % 10;
  // Integer, centred in a 7-cell field (0x08003680); 9999 above range.
  function fmtInt(v) {
    if (v < 10) return [SP, SP, SP, v, SP, SP, SP];
    if (v < 100) return [SP, SP, d(v, 10), d(v, 1), SP, SP];
    if (v < 1000) return [SP, d(v, 100), d(v, 10), d(v, 1), SP];
    if (v < 10000) return [d(v, 1000), d(v, 100), d(v, 10), d(v, 1)];
    return [9, 9, 9, 9];
  }
  // HCHO/TVOC in 0.001 mg/m3: "d.dd" from raw/10 (0x08003940), last digit drawn small.
  function fmtMg(raw) {
    const v = Math.floor(raw / 10);
    if (v < 10) return [0, DOT, 0, v];
    if (v < 100) return [0, DOT, d(v, 10), d(v, 1)];
    if (v < 1000) return [d(v, 100), DOT, d(v, 10), d(v, 1)];
    return [9, DOT, 9, 9];
  }
  // Whole degrees, truncated toward zero (0x08003764).
  function fmtTemp(t) {
    if (t < 0) return -t < 10 ? [MINUS, -t] : [MINUS, 9];
    if (t < 10) return [SP, t, SP];
    if (t < 100) return [d(t, 10), d(t, 1)];
    return [9, 9];
  }
  // Whole percent (0x08003730).
  function fmtRh(h) {
    if (h < 10) return [SP, h, SP];
    if (h < 100) return [d(h, 10), d(h, 1)];
    return [9, 9];
  }

  // Level = first threshold the value does not exceed (0x0800E2EC and friends).
  function level(k, v) {
    const t = D.levels[k].thr;
    let i = 0;
    while (i < t.length && v > t[i]) i++;
    return i;
  }

  function badge(buf, row, lv, colour) {
    const [cap1, word, , cap2] = D.badges[row], pal = palette(WHITE, colour);
    img(buf, cap1, pal); img(buf, word + lv, pal); img(buf, cap2, pal);
  }

  const ok = (v) => v !== null && v !== undefined && !Number.isNaN(v);
  const pad2 = (v) => [d(v, 10), d(v, 1)];

  function render(buf, s) {
    init();
    const ink = palette(BLACK, WHITE);
    for (let i = 0; i < W * H; i++) { buf[i * 4] = buf[i * 4 + 1] = buf[i * 4 + 2] = buf[i * 4 + 3] = 255; }

    // Clock (RTC on the device; here the bridge's NTP time).
    const t = s.time;
    const clock = t ? [d(t.getFullYear(), 1000), d(t.getFullYear(), 100), ...pad2(t.getFullYear()), MINUS,
      ...pad2(t.getMonth() + 1), MINUS, ...pad2(t.getDate()), SP, SP,
      ...pad2(t.getHours()), COLON, ...pad2(t.getMinutes()), COLON, ...pad2(t.getSeconds())]
      : [0, 0, 0, 0, MINUS, 0, 0, MINUS, 0, 0, SP, SP, 0, 0, COLON, 0, 0, COLON, 0, 0];
    text(buf, 8, 12, clock, 1, ink);

    // Battery: 1-4 bars over 2/10/40/70 %. At <= 2 % the device shows a full-screen warning
    // instead; here the 1-bar icon turns red.
    if (ok(s.battery)) {
      const b = s.battery, lv = b > 70 ? 4 : b > 40 ? 3 : b > 10 ? 2 : b > 2 ? 1 : 0;
      img(buf, D.battery[Math.max(lv, 1)], lv ? ink : palette(0xF800, WHITE));
    }

    for (const id of D.static) img(buf, id, ink);

    // Rows. The stock overview colours the PM10 badge by the PM2.5 level.
    const rows = [['pm25', 85, s.pm25, 'pm', s.pm25], ['pm10', 150, s.pm10, 'pm', s.pm25],
      ['co2', 215, s.co2, 'co2', s.co2]];
    for (const [row, y, v, k, lvv] of rows) {
      if (!ok(v)) continue;
      text(buf, 142, y, fmtInt(Math.max(0, Math.round(v))), 5, ink);
      if (ok(lvv)) { const lv = level(k, Math.round(lvv)); badge(buf, row, lv, D.levels[k].col[lv]); }
    }
    for (const [row, y, v] of [['hcho', 280, s.hcho], ['tvoc', 345, s.tvoc]]) {
      if (!ok(v)) continue;
      const raw = Math.max(0, Math.round(v * 1000));
      text(buf, 142, y, fmtMg(raw), 5, ink);
      text(buf, 275, y + 23, [raw % 10], 3, ink);
      const lv = level(row, raw);
      badge(buf, row, lv, D.levels[row].col[lv]);
    }

    // Temperature / humidity: "E1" when the sensor has no reading, as on the device.
    text(buf, 40, 410, ok(s.temperature) ? fmtTemp(Math.trunc(Math.round(s.temperature * 10) / 10)) : [E, 1], 7, ink);
    text(buf, 200, 410, ok(s.humidity) ? fmtRh(Math.trunc(Math.round(s.humidity * 10) / 10)) : [E, 1], 7, ink);
  }

  g.D9Screen = { W, H, render };
})(typeof window !== 'undefined' ? window : globalThis);
