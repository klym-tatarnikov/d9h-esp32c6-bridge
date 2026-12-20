#include "tp_parse.h"

#include <stdlib.h>
#include <string.h>

const char *const d9h_field_key[D9H_NFIELDS] = {
    "pm25", "pm10", "co2", "hcho", "tvoc", "temperature", "humidity", "pm1",
    "n0_3", "n0_5", "n1_0", "n2_5", "n5_0", "n10", "aqi_cn", "aqi_us",
    "battery",
};

const char *tp_fmt_name(tp_fmt_t f)
{
    switch (f) {
    case TP_FMT_STOCK: return "stock (2 decimals)";
    case TP_FMT_PATCHED: return "patched (3 decimals)";
    default: return "unknown";
    }
}

typedef enum { TOK_BAD, TOK_ERR, TOK_NUM } tok_kind_t;

// Strict number check: optional '-', digits, optional '.' and digits.
// Returns the number of decimals in *decimals.
static tok_kind_t parse_token(const char *s, size_t n, float *val, int *decimals)
{
    if (n == 3 && memcmp(s, "ERR", 3) == 0) return TOK_ERR;
    if (n == 0 || n > 15) return TOK_BAD;
    char buf[16];
    memcpy(buf, s, n);
    buf[n] = 0;
    size_t i = 0;
    if (buf[i] == '-') i++;
    size_t int_digits = 0, frac_digits = 0;
    while (buf[i] >= '0' && buf[i] <= '9') { i++; int_digits++; }
    if (buf[i] == '.') {
        i++;
        while (buf[i] >= '0' && buf[i] <= '9') { i++; frac_digits++; }
        if (frac_digits == 0) return TOK_BAD;
    }
    if (buf[i] != 0 || int_digits == 0) return TOK_BAD;
    *val = strtof(buf, NULL);
    *decimals = (int)frac_digits;
    return TOK_NUM;
}

// Strip "TPx=" prefix and trailing CR/LF; returns payload length or -1.
static int payload(const char *line, char cmd, const char **p)
{
    if (!line || line[0] != 'T' || line[1] != 'P' || line[2] != cmd || line[3] != '=') return -1;
    *p = line + 4;
    size_t n = strlen(*p);
    while (n && ((*p)[n - 1] == '\r' || (*p)[n - 1] == '\n' || (*p)[n - 1] == ' ')) n--;
    return (int)n;
}

bool tp_parse_j(const char *line, d9h_values_t *out)
{
    const char *p;
    int n = payload(line, 'J', &p);
    if (n <= 0) return false;

    d9h_values_t t = *out;
    tp_fmt_t fmt = TP_FMT_UNKNOWN;
    int field = 0, start = 0;
    for (int i = 0; i <= n; i++) {
        if (i < n && p[i] != ',') continue;
        if (field >= D9H_TPJ_FIELDS) return false;
        float v = 0;
        int dec = 0;
        tok_kind_t k = parse_token(p + start, (size_t)(i - start), &v, &dec);
        if (k == TOK_BAD) return false;
        t.over_range[field] = false;
        if (k == TOK_ERR) {
            t.valid[field] = false;
        } else if (field == D9H_HCHO || field == D9H_TVOC) {
            // Port of mgm3() from tools/d9h_read.py
            if (dec == 3) {
                fmt = TP_FMT_PATCHED;
                t.v[field] = v;
                t.valid[field] = true;
            } else if (dec == 2 && v > 9.985f) {   // "9.99" = stock cap, >= 1.000 mg/m3
                if (fmt == TP_FMT_UNKNOWN) fmt = TP_FMT_STOCK;
                t.valid[field] = false;
                t.over_range[field] = true;
            } else {
                if (fmt == TP_FMT_UNKNOWN) fmt = TP_FMT_STOCK;
                t.v[field] = v / 10.0f;
                t.valid[field] = true;
            }
        } else {
            t.v[field] = v;
            t.valid[field] = true;
        }
        field++;
        start = i + 1;
    }
    if (field != D9H_TPJ_FIELDS) return false;
    if (fmt != TP_FMT_UNKNOWN) t.fmt = fmt;
    *out = t;
    return true;
}

bool tp_parse_2(const char *line, d9h_values_t *out)
{
    const char *p;
    int n = payload(line, '2', &p);
    if (n <= 0) return false;
    float v;
    int dec;
    tok_kind_t k = parse_token(p, (size_t)n, &v, &dec);
    if (k == TOK_BAD) return false;
    out->over_range[D9H_BATTERY] = false;
    out->valid[D9H_BATTERY] = (k == TOK_NUM);
    if (k == TOK_NUM) out->v[D9H_BATTERY] = v;
    return true;
}
