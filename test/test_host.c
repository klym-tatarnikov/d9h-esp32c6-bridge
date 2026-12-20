// Host unit test for tp_parse.c and bthome.c.
// build: gcc -std=c11 -Wall -Wextra -I../main test_host.c ../main/tp_parse.c ../main/bthome.c -lm -o test_host
// Prints the BTHome advertisements as hex; check_bthome.py decodes them independently.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bthome.h"
#include "tp_parse.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) CHECK(fabsf((a) - (b)) < 1e-4f)

static void hex(const char *tag, const uint8_t *b, size_t n)
{
    printf("%s ", tag);
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}

int main(void)
{
    d9h_values_t v;
    memset(&v, 0, sizeof v);

    // Patched firmware (3 decimals), CR/LF terminated
    CHECK(tp_parse_j("TPJ=102,103,789,0.081,0.137,23.5,45.6,101,1001,1002,1003,1004,1005,1006,74,149\r\n", &v));
    CHECK(v.fmt == TP_FMT_PATCHED);
    NEAR(v.v[D9H_PM25], 102); NEAR(v.v[D9H_CO2], 789);
    NEAR(v.v[D9H_HCHO], 0.081f); NEAR(v.v[D9H_TVOC], 0.137f);
    NEAR(v.v[D9H_TEMP], 23.5f); NEAR(v.v[D9H_RH], 45.6f);
    NEAR(v.v[D9H_N10], 1006); NEAR(v.v[D9H_AQI_US], 149);
    for (int i = 0; i < D9H_TPJ_FIELDS; i++) CHECK(v.valid[i]);
    CHECK(!v.valid[D9H_BATTERY]);

    CHECK(tp_parse_2("TP2=57\r\n", &v));
    CHECK(v.valid[D9H_BATTERY]); NEAR(v.v[D9H_BATTERY], 57);

    // BTHome: one plain packet with everything (23 object bytes, the maximum)
    uint8_t obj[32], adv[31];
    size_t n = bthome_objects(&v, BTHOME_GROUP_ALL, obj, sizeof obj);
    CHECK(n == 23);
    CHECK(n <= BTHOME_MAX_OBJECTS);
    size_t a = bthome_adv(BTHOME_INFO_PLAIN, obj, n, adv, sizeof adv);
    CHECK(a == 31);
    hex("ADV_ALL", adv, a);
    // Groups for the encrypted mode must each fit in 15 bytes
    n = bthome_objects(&v, BTHOME_GROUP_ENV, obj, sizeof obj);
    CHECK(n <= BTHOME_MAX_OBJECTS_ENC);
    hex("OBJ_ENV", obj, n);
    n = bthome_objects(&v, BTHOME_GROUP_AIR, obj, sizeof obj);
    CHECK(n <= BTHOME_MAX_OBJECTS_ENC);
    hex("OBJ_AIR", obj, n);

    // Stock firmware: 2 decimals = raw/100 -> divide by 10; 9.99 = over range
    d9h_values_t s;
    memset(&s, 0, sizeof s);
    CHECK(tp_parse_j("TPJ=35,48,789,0.81,9.99,-5.5,45.6,20,1,2,3,4,5,6,50,99", &s));
    CHECK(s.fmt == TP_FMT_STOCK);
    NEAR(s.v[D9H_HCHO], 0.081f);
    CHECK(!s.valid[D9H_TVOC]); CHECK(s.over_range[D9H_TVOC]);
    NEAR(s.v[D9H_TEMP], -5.5f);

    // PMS fault: ERR fields are invalid, the rest still parsed
    d9h_values_t e = v;
    CHECK(tp_parse_j("TPJ=ERR,ERR,789,0.012,0.034,23.5,45.6,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR,ERR\r\n", &e));
    CHECK(!e.valid[D9H_PM25]); CHECK(!e.valid[D9H_AQI_CN]); CHECK(e.valid[D9H_CO2]);
    n = bthome_objects(&e, BTHOME_GROUP_ALL, obj, sizeof obj);
    CHECK(n == 23 - 6);  // PM2.5 and PM10 left out
    a = bthome_adv(BTHOME_INFO_PLAIN, obj, n, adv, sizeof adv);
    hex("ADV_ERR", adv, a);

    // Malformed lines are rejected and leave the values untouched
    d9h_values_t before = v;
    CHECK(!tp_parse_j("TPJ=102,103,789", &v));                      // too few fields
    CHECK(!tp_parse_j("TPJ=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17", &v));  // too many
    CHECK(!tp_parse_j("TPJ=102,10x,789,0.081,0.137,23.5,45.6,101,1,2,3,4,5,6,74,149", &v));
    CHECK(!tp_parse_j("TPJ=102,,789,0.081,0.137,23.5,45.6,101,1,2,3,4,5,6,74,149", &v));
    CHECK(!tp_parse_j("TP2=57", &v));
    CHECK(!tp_parse_j("", &v));
    CHECK(!tp_parse_2("TP2=", &v));
    CHECK(!tp_parse_2("TPJ=57", &v));
    CHECK(memcmp(&before, &v, sizeof v) == 0);
    CHECK(tp_parse_2("TP2=ERR", &v) && !v.valid[D9H_BATTERY]);

    printf(fails ? "%d FAILED\n" : "ALL OK\n", fails);
    return fails != 0;
}
