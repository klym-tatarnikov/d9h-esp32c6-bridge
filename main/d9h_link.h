// Polls the D9-H stock firmware over its TP UART (footprint pins 5/6).
// SAFETY: the only bytes ever transmitted are "TPJ" and "TP2". The D9-H powers off on
// "TP0" and reboots on "TP1"; there is deliberately no generic send function.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "tp_parse.h"

typedef struct {
    d9h_values_t values;
    bool have_data;          // at least one good TPJ reply since boot
    uint32_t ok, fail;       // TPJ poll counts
    uint32_t last_ok_ms;     // uptime of the last good TPJ reply
    char raw[192];           // last raw TPJ reply (or error text)
    char raw2[24];           // last raw TP2 reply
} d9h_snapshot_t;

typedef void (*d9h_listener_t)(const d9h_values_t *v);

void d9h_link_start(void);
void d9h_link_get(d9h_snapshot_t *out);
// Called from the link task after every good poll (keep it short).
void d9h_link_add_listener(d9h_listener_t cb);
// Data age in ms, or UINT32_MAX if never received.
uint32_t d9h_link_age_ms(void);
