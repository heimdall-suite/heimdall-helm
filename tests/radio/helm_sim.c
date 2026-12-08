/* A Helm for the radio script tests (tests/radio/run_lua.py, #76): the
   real protocol core (lib/radio_cfg) over the real settings store, on a
   RAM flash. No links: it reads request chunks on stdin and writes the
   reply chunks on stdout, so a script can be run against it on the PC.

   In:  "<link> <hex>"  link s (S.Port, 6) or c (CRSF, 58), one chunk
   Out: one line of hex per reply chunk, then "."
   In:  "q"             quit */
#include "radio_cfg.h"

#include "params.h"

#include <stdio.h>
#include <string.h>

static radio_link_t const sport = {"sport", 6U};
static radio_link_t const crsf = {"crsf", 58U};

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int main(void) {
    params_init();
    radio_cfg_init("sim", "test");
    char line[256];
    while (fgets(line, sizeof(line), stdin) != NULL) {
        if (line[0] == 'q') {
            break;
        }
        radio_link_t const *link = line[0] == 'c' ? &crsf : &sport;
        uint8_t chunk[64];
        uint8_t len = 0U;
        for (char const *p = &line[2]; len < sizeof(chunk); p += 2) {
            int const hi = hex_digit(p[0]);
            int const lo = hi < 0 ? -1 : hex_digit(p[1]);
            if (lo < 0) {
                break;
            }
            chunk[len++] = (uint8_t)(hi * 16 + lo);
        }
        radio_cfg_handle_chunk(link, chunk, len);
        uint8_t out[64];
        uint8_t n;
        while ((n = radio_cfg_take_chunk(link, out)) > 0U) {
            for (uint8_t i = 0; i < n; i++) {
                printf("%02x", out[i]);
            }
            printf("\n");
        }
        printf(".\n");
        fflush(stdout);
    }
    return 0;
}
