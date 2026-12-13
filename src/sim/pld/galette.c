/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, the JED2PLD team
 */
/* GALasm syntax for the four DIP GAL families supported by galette.
 * Pin-number names avoid reserved words, invalid labels and label polarity;
 * the design's literals already describe physical electrical levels. */
#include "galette.h"

static int never_true(const struct term *t)
{
    for (int i = 0; i < t->count; i++)
        for (int j = 0; j < i; j++)
            if (t->lit[i].pin == t->lit[j].pin && t->lit[i].negated != t->lit[j].negated)
                return 1;
    return 0;
}

static void write_sum(FILE *out, const struct design *d, const struct sum *sum, const int feedback_flip[])
{
    /* Galette accepts VCC only as the entire right-hand side. */
    for (int i = 0; i < sum->count; i++) {
        const struct term *t = &d->term[sum_entry(d, sum, i)->term];
        if (!t->count) {
            fputs("VCC", out);
            return;
        }
    }
    int written = 0;
    for (int i = 0; i < sum->count; i++) {
        const struct term *t = &d->term[sum_entry(d, sum, i)->term];
        if (never_true(t))
            continue;
        if (written++)
            fputs(" + ", out);
        for (int j = 0; j < t->count; j++)
            fprintf(out, "%s%sP%d", j ? " * " : "", t->lit[j].negated ^ feedback_flip[t->lit[j].pin] ? "/" : "",
                    t->lit[j].pin);
    }
    if (!written)
        fputs("GND", out);
}

static const char *chip_name(const struct design *d)
{
    if (d->family == FAMILY_GAL_V8 && d->package_pins == 20)
        return "GAL16V8";
    if (d->family == FAMILY_GAL_V8 && d->package_pins == 24)
        return "GAL20V8";
    if (!strcmp(d->device, "GAL22V10"))
        return "GAL22V10";
    if (!strcmp(d->device, "GAL20RA10"))
        return "GAL20RA10";
    return NULL;
}

static void signature(FILE *out, const struct design *d)
{
    char text[9] = {0};
    int ended = 0, printable = d->ues && d->ues_bits == 64;
    for (int i = 0; i < 8 && printable; i++) {
        unsigned c = 0;
        for (int j = 0; j < 8; j++)
            c = c * 2 + d->ues[i * 8 + j];
        if (!c)
            ended = 1;
        else if (ended || c < 32 || c > 126)
            printable = 0;
        else
            text[i] = (char)c;
    }
    fprintf(out, "%s\n\n", printable ? text : "");
}

int galette_write(FILE *out, FILE *err, const struct design *d)
{
    const char *chip = chip_name(d);
    if (!chip) {
        fprintf(err, "The %s has no galette output support; use CUPL or OPAL.\n", d->device);
        return 0;
    }
    int registered[MAX_PINS] = {0}, combinational[MAX_PINS] = {0};
    int feedback_flip[MAX_PINS] = {0};
    int oe[MAX_PINS] = {0}, clock[MAX_PINS] = {0}, read[MAX_PINS] = {0};
    for (int i = 0; i < d->neq; i++) {
        const struct equation *e = &d->eq[i];
        registered[e->pin] |= e->kind == EQ_REGISTERED;
        /* Galette names the register before the output inverter on 22V10.
         * Our design names electrical pin levels, including that inverter. */
        if (d->family == FAMILY_V10 && e->kind == EQ_REGISTERED)
            feedback_flip[e->pin] = e->negated;
        combinational[e->pin] |= e->kind == EQ_COMBINATORIAL;
        oe[e->pin] |= e->kind == EQ_OUTPUT_ENABLE && !e->fixed;
        clock[e->pin] |= e->kind == EQ_CLOCK;
        if (e->xor_sum.count ||
            (e->gate.pin && !e->fixed &&
             !(d->family == FAMILY_PAL && e->kind == EQ_OUTPUT_ENABLE && e->gate.pin == 13 && e->gate.negated))) {
            fputs("Equation cannot be represented in galette source.\n", err);
            return 0;
        }
        for (int k = 0; k < e->sum.count; k++) {
            const struct term *t = &d->term[sum_entry(d, &e->sum, k)->term];
            for (int l = 0; l < t->count && !never_true(t); l++)
                read[t->lit[l].pin] = 1;
        }
    }
    if (d->gal_mode == GAL_MODE_SIMPLE)
        for (int p = 1; p <= d->package_pins; p++)
            if (combinational[p] && read[p]) {
                fputs("Galette cannot preserve simple-mode output feedback; use OPAL.\n", err);
                return 0;
            }
    fprintf(out, "%s\n", chip);
    signature(out, d);
    for (int p = 1; p <= d->package_pins; p++) {
        if (p == d->package_pins / 2)
            fputs("GND\n", out);
        else if (p == d->package_pins)
            fputs("VCC\n\n", out);
        else
            fprintf(out, "P%d ", p);
    }
    fputs("; Pin-number names refer to physical pins.\n", out);
    if (d->ues) {
        fputs("; Original user signature: ", out);
        for (int i = 0; i < d->ues_bits; i += 4)
            fprintf(out, "%X", d->ues[i] * 8 + d->ues[i + 1] * 4 + d->ues[i + 2] * 2 + d->ues[i + 3]);
        fputs("\n; Non-text signatures are recorded here but cannot be recompiled.\n", out);
    }
    for (int i = 0; i < d->neq; i++) {
        const struct equation *e = &d->eq[i];
        const char *suffix;
        if (e->kind == EQ_BREAK || e->fixed)
            continue;
        if (!e->pin) {
            if (e->kind != EQ_RESET && e->kind != EQ_SYNC_PRESET)
                return 0;
            fprintf(out, "%s = ", e->kind == EQ_RESET ? "AR" : "SP");
        } else {
            switch (e->kind) {
            case EQ_COMBINATORIAL:
                suffix = oe[e->pin] ? ".T" : "";
                break;
            case EQ_REGISTERED:
                suffix = ".R";
                break;
            case EQ_OUTPUT_ENABLE:
                suffix = ".E";
                break;
            case EQ_CLOCK:
                suffix = ".CLK";
                break;
            case EQ_RESET:
                suffix = ".ARST";
                break;
            case EQ_PRESET:
                suffix = ".APRST";
                break;
            default:
                fputs("Unsupported galette equation kind.\n", err);
                return 0;
            }
            /* Galette supplies the bypass clock/reset/preset configuration
             * when an asynchronous output is declared combinational. */
            if (d->family == FAMILY_PAL && combinational[e->pin] &&
                (e->kind == EQ_CLOCK || e->kind == EQ_RESET || e->kind == EQ_PRESET))
                continue;
            fprintf(out, "%sP%d%s = ", e->negated ? "/" : "", e->pin, suffix);
        }
        write_sum(out, d, &e->sum, feedback_flip);
        fputs(";\n", out);
    }
    if (d->family == FAMILY_PAL)
        for (int p = 1; p <= d->package_pins; p++)
            if (registered[p] && !clock[p])
                fprintf(out, "P%d.CLK = GND;\n", p);
    fputs("\nDESCRIPTION\nReconstructed from a JEDEC fuse map.\n", out);
    return 1;
}
