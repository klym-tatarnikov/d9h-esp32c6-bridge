// Parser for the D9-H stock-firmware TP replies (see serial_protocol.md).
// Pure C, no ESP-IDF dependencies, so it can be unit-tested on a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Field order = TPJ reply order, then battery from TP2.
enum {
    D9H_PM25, D9H_PM10, D9H_CO2, D9H_HCHO, D9H_TVOC, D9H_TEMP, D9H_RH, D9H_PM1,
    D9H_N0_3, D9H_N0_5, D9H_N1_0, D9H_N2_5, D9H_N5_0, D9H_N10, D9H_AQI_CN, D9H_AQI_US,
    D9H_TPJ_FIELDS,
    D9H_BATTERY = D9H_TPJ_FIELDS,
    D9H_NFIELDS
};

typedef enum {
    TP_FMT_UNKNOWN = 0,
    TP_FMT_STOCK,    // HCHO/TVOC printed as raw/100 with 2 decimals, capped at 9.99
    TP_FMT_PATCHED,  // tools/patch_tp_3decimals.py: mg/m3 with 3 decimals
} tp_fmt_t;

// Units: PM ug/m3, CO2 ppm, HCHO/TVOC mg/m3, temp degC, RH %, counts per 0.1 L, battery %.
typedef struct {
    float v[D9H_NFIELDS];
    bool valid[D9H_NFIELDS];       // false for ERR, over-range or never received
    bool over_range[D9H_NFIELDS];  // stock firmware printed 9.99 (>= 1.000 mg/m3)
    tp_fmt_t fmt;                  // detected from the HCHO/TVOC fields
} d9h_values_t;

extern const char *const d9h_field_key[D9H_NFIELDS];

// Parse one "TPJ=..." reply line (CR/LF optional). On success fills the 16 TPJ
// fields of *out (battery untouched) and returns true. A malformed line returns
// false and leaves *out unchanged.
bool tp_parse_j(const char *line, d9h_values_t *out);

// Parse one "TP2=<battery>" reply line.
bool tp_parse_2(const char *line, d9h_values_t *out);

const char *tp_fmt_name(tp_fmt_t f);
