#include "bthome.h"

#include <math.h>

static int32_t clampi(float x, int32_t lo, int32_t hi)
{
    if (x != x) return lo;  // NaN
    long r = lroundf(x);
    return r < lo ? lo : r > hi ? hi : (int32_t)r;
}

static size_t put_u8(uint8_t *o, size_t n, size_t cap, uint8_t id, uint8_t v)
{
    if (n + 2 > cap) return n;
    o[n] = id;
    o[n + 1] = v;
    return n + 2;
}

static size_t put_16(uint8_t *o, size_t n, size_t cap, uint8_t id, uint16_t v)
{
    if (n + 3 > cap) return n;
    o[n] = id;
    o[n + 1] = (uint8_t)(v & 0xFF);
    o[n + 2] = (uint8_t)(v >> 8);
    return n + 3;
}

size_t bthome_objects(const d9h_values_t *v, bthome_group_t g, uint8_t *o, size_t cap)
{
    bool env = (g == BTHOME_GROUP_ALL || g == BTHOME_GROUP_ENV);
    bool air = (g == BTHOME_GROUP_ALL || g == BTHOME_GROUP_AIR);
    size_t n = 0;
    if (env && v->valid[D9H_BATTERY]) n = put_u8(o, n, cap, 0x01, (uint8_t)clampi(v->v[D9H_BATTERY], 0, 100));
    if (env && v->valid[D9H_TEMP])
        n = put_16(o, n, cap, 0x02, (uint16_t)(int16_t)clampi(v->v[D9H_TEMP] * 100.0f, -32768, 32767));
    if (env && v->valid[D9H_RH]) n = put_16(o, n, cap, 0x03, (uint16_t)clampi(v->v[D9H_RH] * 100.0f, 0, 10000));
    if (air && v->valid[D9H_PM25]) n = put_16(o, n, cap, 0x0D, (uint16_t)clampi(v->v[D9H_PM25], 0, 65535));
    if (air && v->valid[D9H_PM10]) n = put_16(o, n, cap, 0x0E, (uint16_t)clampi(v->v[D9H_PM10], 0, 65535));
    if (air && v->valid[D9H_CO2]) n = put_16(o, n, cap, 0x12, (uint16_t)clampi(v->v[D9H_CO2], 0, 65535));
    if (air && v->valid[D9H_TVOC])  // BTHome TVOC is ug/m3
        n = put_16(o, n, cap, 0x13, (uint16_t)clampi(v->v[D9H_TVOC] * 1000.0f, 0, 65535));
    if (air && v->valid[D9H_HCHO])  // no BTHome HCHO object: count (sint16) = ug/m3, 0..5000 in practice
        n = put_16(o, n, cap, 0x5A, (uint16_t)(int16_t)clampi(v->v[D9H_HCHO] * 1000.0f, 0, 32767));
    return n;
}

size_t bthome_adv(uint8_t info, const uint8_t *body, size_t body_len, uint8_t *o, size_t cap)
{
    size_t svc_len = 1 + 2 + 1 + body_len;  // AD type + UUID + info + body
    size_t total = 3 + 1 + svc_len;
    if (total > 31 || total > cap) return 0;
    size_t n = 0;
    o[n++] = 0x02; o[n++] = 0x01; o[n++] = 0x06;      // flags: LE general discoverable, no BR/EDR
    o[n++] = (uint8_t)svc_len;
    o[n++] = 0x16;                                     // service data, 16-bit UUID
    o[n++] = BTHOME_UUID_LO; o[n++] = BTHOME_UUID_HI;
    o[n++] = info;
    for (size_t i = 0; i < body_len; i++) o[n++] = body[i];
    return n;
}
