/* SPDX-License-Identifier: BSD-2-Clause */
#include "xc95_bdd.h"
#include "xc95_cfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

int main(void)
{
    /* The return value counts every variable, even with a short buffer. */
    xbdd_init(1024);
    XBdd f = xbdd_xor(xbdd_var(7), xbdd_var(300));
    int vars[] = { -1, -1, -1 };
    CHECK(xbdd_support(f, NULL, 0) == 2);
    CHECK(xbdd_support(f, vars, 0) == 2 && vars[0] == -1);
    CHECK(xbdd_support(f, vars, 1) == 2 && vars[0] == 7 && vars[1] == -1);
    CHECK(xbdd_support(f, vars, 2) == 2 && vars[0] == 7 && vars[1] == 300 && vars[2] == -1);
    xbdd_done();

    /* Use a private descriptor to exercise a width the generator rejects. */
    static Xc95Config cfg;
    char err[128];
    CHECK(xc95_cfg_init(&cfg, "xc9536xl", err, sizeof(err)));
    Xc95Device device = *cfg.device;
    Xc95Imux imux[XC95_MAX_IMUX];
    memcpy(imux, device.imux, sizeof(imux));
    device.imux = imux;
    cfg.device = &device;
    uint8_t *fuses = malloc((size_t)device.n_fuses);
    CHECK(fuses);
    CHECK(xc95_cfg_encode(&cfg, fuses, err, sizeof(err)));
    imux[0].n_bits = 15;
    CHECK(!xc95_cfg_encode(&cfg, fuses, err, sizeof(err)));
    CHECK(strstr(err, "invalid selector width"));
    free(fuses);
    return 0;
}
