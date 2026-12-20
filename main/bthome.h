// BTHome v2 object encoder (https://bthome.io/format/). Pure C, testable on a PC.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "tp_parse.h"

#define BTHOME_UUID_LO 0xD2
#define BTHOME_UUID_HI 0xFC
#define BTHOME_INFO_PLAIN 0x40      // v2, not encrypted, regular interval
#define BTHOME_INFO_ENCRYPTED 0x41
#define BTHOME_MAX_OBJECTS 23        // 31 - flags(3) - AD hdr(2) - UUID(2) - info(1)
#define BTHOME_MAX_OBJECTS_ENC 15    // minus counter(4) + MIC(4)

typedef enum {
    BTHOME_GROUP_ALL,  // everything below: 23 bytes, exactly one plain packet
    BTHOME_GROUP_ENV,  // battery, temp, hum (8 bytes)
    BTHOME_GROUP_AIR,  // PM2.5, PM10, CO2, TVOC, HCHO as count 0x5A in ug/m3 (15 bytes)
} bthome_group_t;

// Write the objects of one group in ascending object-id order. No packet id (it is
// optional; leaving it out lets all values fit one plain packet). Invalid fields are
// left out. Returns the number of bytes written.
size_t bthome_objects(const d9h_values_t *v, bthome_group_t g, uint8_t *out, size_t cap);

// Build a full legacy advertisement: flags + service data (UUID, info byte, body).
// body = objects (plain) or ciphertext+counter+MIC (encrypted). Returns total length (<= 31) or 0.
size_t bthome_adv(uint8_t info, const uint8_t *body, size_t body_len, uint8_t *out, size_t cap);
