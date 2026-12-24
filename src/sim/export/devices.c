/* SPDX-License-Identifier: BSD-2-Clause */
#include "sim_export.h"
#include "../pld/model.h"
#include "../classic.h"
#include "../max5000.h"
#include "../max5lab.h"
#include "../max9000.h"
#include "../max7000.h"
#include "../flash370.h"
#include "../ultra37k.h"
#include "../isplsi.h"
#include "../xc7300.h"
#include "../coolrunner2.h"
#include "../../xc95fit/xc95_dev.h"
#include "../../lc4k/lc4k_dev.h"
#include "../../fit150x/dev.h"
#include "devdecode.h"
#include "devdecode_ecl.h"
#include "devdecode_feedback.h"
#include "devdecode_generic.h"
#include "devdecode_latch.h"
#include "devdecode_m16.h"
#include "devdecode_pal_async.h"
#include "devdecode_pal_controls.h"
#include "devdecode_pal_sequence.h"
#include "devdecode_pal_v.h"
#include "devdecode_plane.h"
#include "devdecode_plc.h"
#include "devdecode_pls.h"
#include "devdecode_v5000.h"
#include "devdecode_v8.h"
#include "devdecode_xv.h"

/* These are decoder bindings, not an inventory of all fitter targets.
 * A concrete image can still use a mode the decoder does not handle. */
void sim_export_devices(FILE *out)
{
    fputs("Device\tPins\tQF\tOperations\n", out);
#define LIST(table, length) \
    for (size_t i = 0; i < (length); i++) \
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", (table)[i].name, \
                (unsigned)(table)[i].pins, (unsigned)(table)[i].fuses)
    LIST(fusecraft_decoders, fusecraft_decoder_count);
    LIST(fusecraft_ecl_decoders, fusecraft_ecl_decoder_count);
    LIST(fusecraft_feedback_decoders, fusecraft_feedback_decoder_count);
    LIST(fusecraft_generic_decoders, fusecraft_generic_decoder_count);
    LIST(fusecraft_latch_decoders, fusecraft_latch_decoder_count);
    LIST(fusecraft_m16_decoders, fusecraft_m16_decoder_count);
    LIST(fusecraft_pal_async, fusecraft_pal_async_count);
    LIST(fusecraft_pal_controls, fusecraft_pal_control_count);
    LIST(fusecraft_pal_sequences, fusecraft_pal_sequence_count);
    LIST(fusecraft_pal_v_decoders, fusecraft_pal_v_decoder_count);
    LIST(fusecraft_plane_decoders, fusecraft_plane_decoder_count);
    LIST(fusecraft_plc_decoders, fusecraft_plc_decoder_count);
    LIST(fusecraft_pls_decoders, fusecraft_pls_decoder_count);
    LIST(fusecraft_v5000_decoders, fusecraft_v5000_decoder_count);
    LIST(fusecraft_v8_decoders, fusecraft_v8_decoder_count);
    LIST(fusecraft_xv_decoders, fusecraft_xv_decoder_count);
#undef LIST
    pld_devices(out);
    classic_devices(out);
    max5_devices(out);
    max5lab_devices(out);
    max7_devices(out);
    max9_devices(out);
    flash370_devices(out);
    ultra37k_devices(out);
    lsi_devices(out);
    xc73_devices(out);
    cr2_devices(out);
    for (int i = 0; i < xc95_n_devices; i++) {
        const Xc95Device *d = &xc95_devices[i];
        for (int k = 0; k < d->n_packages; k++)
            fprintf(out, "%s%s\t%d\t%d\tdecode,step,export\n", d->name,
                    d->packages[k].name, d->packages[k].n_pins, d->n_fuses);
    }
    for (int i = 0; i < lc4k_n_devices; i++) {
        const Lc4kDevice *d = &lc4k_devices[i];
        for (int k = 0; k < d->n_packages; k++) {
            char name[48];
            lc4k_short_name(d, &d->packages[k], name, sizeof(name));
            fprintf(out, "%s\t%d\t%ld\tdecode,step,export\n", name, d->packages[k].n_pins,
                    lc4k_n_fuses(d->die));
        }
    }
    for (int i = 0; i < 3; i++) {
        const FitDeviceDesc *d = &g_dev_descs[i];
        const FitJedecLayout *be = fit_be_jedec_layout(d->id);
        for (int k = 0; k < d->n_packages; k++) {
            const FitPackageDesc *p = &d->packages[k];
            if (p->id != FIT_PKG_CBGA132)
                fprintf(out, "f%.4s%s\t%d\t%d\tdecode,step,export\n", d->jedec->part + 3,
                        p->name, p->n_pins, d->jedec->n_fuses);
            if (be)
                fprintf(out, "atf%.4sbe%s\t%d\t%d\tdecode,step,export\n", d->jedec->part + 3,
                        p->name, p->n_pins, be->n_fuses);
        }
    }
}
