/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * jed2svf - programming files (SVF, XSVF) for JTAG players from a JEDEC
 * fuse map, and fuse maps from programming files.
 *
 *   jed2svf design.jed                  writes design.svf: erase, program,
 *                                       verify
 *   jed2svf --to-jed -o out.jed in.svf  plays in.svf (or .xsvf) through a
 *                                       model of the device and writes the
 *                                       fuses it ends with
 *   jed2svf --trace in.svf              prints the commands of a file with
 *                                       every value resolved
 *
 * Every file written is also played through the model, and the fuses the
 * model ends with must be those of the map.
 */
#include "platform.h"
#include "cli.h"
#include "jedread.h"
#include "jedwrite.h"
#include "locate.h"
#include "target.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define EXIT_DIFFER 1
#define EXIT_ERROR 2

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: jed2svf [-d DEVICE] [-o OUT] [--format svf|xsvf] [--mode MODE]\n"
            "               [--no-erase] [--no-verify] [--protect] [--any-revision] FILE.jed\n"
            "       jed2svf --to-jed [-d DEVICE] -o OUT.jed FILE.svf|FILE.xsvf\n"
            "       jed2svf --trace [--comments] FILE.svf|FILE.xsvf\n"
            "       jed2svf --list-devices\n"
            "Write a JTAG programming file (SVF or XSVF) for a JEDEC fuse map, or\n"
            "play a programming file through a model of the device and write the\n"
            "fuse map it leaves (--to-jed).\n"
            "-d names the device (default: from the fuse map or the IDCODE the file\n"
            "checks).  -o names the output (default: FILE with .svf or .xsvf; '-'\n"
            "writes to stdout); its extension or --format chooses SVF or XSVF.\n"
            "MODE: program (default: erase, program, verify), verify, erase, blank.\n"
            "--no-erase and --no-verify leave out those steps of program;\n"
            "--protect sets the read protection after the verify (as does a G1\n"
            "field in the fuse map).\n"
            "--any-revision: the IDCODE check accepts every revision of the device\n"
            "(by default only revision 2 of the XC9500, the revision of the LC4000\n"
            "ZC and ZE parts and one revision bit of the LC4256V/B/C).\n"
            "--trace prints the commands one per line, values resolved (--comments\n"
            "keeps comments).\n"
            "Exit status: 0 success, 1 the playback found differences or fuses it\n"
            "could not tell, 2 error.\n");
}

/* ------------------------------------------------------------------ */
/* Files                                                               */
/* ------------------------------------------------------------------ */

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *fp = lincupl_fopen_ci(path, "rb");
    uint8_t *data = NULL;
    size_t n = 0, cap = 0;
    if (!fp) {
        j2s_error("%s: %s", path, strerror(errno));
        return NULL;
    }
    for (;;) {
        if (n == cap) {
            cap = cap ? 2 * cap : 65536;
            data = realloc(data, cap + 1);
            if (!data) {
                j2s_error("out of memory");
                exit(EXIT_ERROR);
            }
        }
        size_t got = fread(data + n, 1, cap - n, fp);
        n += got;
        if (got == 0) break;
    }
    if (ferror(fp)) {
        j2s_error("%s: read error", path);
        fclose(fp);
        free(data);
        return NULL;
    }
    fclose(fp);
    data[n] = 0;
    *size = n;
    return data;
}

static int ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcasecmp(s + n - m, suffix) == 0;
}

/* FILE with its extension replaced */
static char *with_extension(const char *path, const char *ext)
{
    const char *slash = strrchr(path, '/'), *bslash = strrchr(path, '\\'), *dot = strrchr(path, '.');
    size_t keep = strlen(path);
    char *out;
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (dot && (!slash || dot > slash)) keep = (size_t)(dot - path);
    out = j2s_alloc(keep + strlen(ext) + 1);
    memcpy(out, path, keep);
    strcpy(out + keep, ext);
    return out;
}

/* ------------------------------------------------------------------ */
/* The device of a fuse map                                            */
/* ------------------------------------------------------------------ */

static int lookup(const char *name, unsigned long nfuses, j2s_target *t)
{
    int r = j2s_by_name(name, nfuses, t);
    if (r < 0) j2s_error("%s: the BE devices are not supported", name);
    return r;
}

/* "N DEVICE <part>", else a "Device <name>" line of the design
 * specification, else an LC4000 part named in a note, else the fuse
 * count */
static int map_device(const jed_map_t *map, const char *path, j2s_target *t)
{
    char word[48];
    for (size_t i = 0; i < map->nfields; i++)
        if (!strncmp(map->fields[i], "N DEVICE ", 9)) {
            int r = lookup(map->fields[i] + 9, map->nfuses, t);
            if (r) return r;
        }
    for (const char *line = map->design; line && *line;) {
        const char *s = line, *end = strchr(line, '\n');
        size_t n = 0;
        while (*s == ' ' || *s == '\t') s++;
        if (strncasecmp(s, "device", 6) == 0 && (s[6] == ' ' || s[6] == '\t' || s[6] == ':')) {
            for (s += 6; *s == ' ' || *s == '\t' || *s == ':'; s++) {
            }
            while (n + 1 < sizeof(word) && (isalnum((unsigned char)s[n]) || s[n] == '_' || s[n] == '-')) {
                word[n] = s[n];
                n++;
            }
            word[n] = '\0';
            if (n) {
                int r = lookup(word, map->nfuses, t);
                if (r) return r;
            }
        }
        line = end ? end + 1 : NULL;
    }
    if (lc4k_by_map(map->nfuses, map->pins, map->design, map->fields, map->nfields, t)) return 1;
    if (j2s_by_fuses(map->nfuses, t)) return 1;
    j2s_error("%s: cannot tell the device (%lu fuses); name it with -d", path, map->nfuses);
    return 0;
}

/* ------------------------------------------------------------------ */
/* The device a programming file checks                                */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_sink sink;
    unsigned ir_len;
    uint32_t ir;
    int found;
    j2s_target *t;
} detector;

static uint32_t value32(const uint8_t *v, unsigned long len)
{
    uint32_t x = 0;
    for (unsigned long i = 0; i < len && i < 32; i++) x |= (uint32_t)bit_get(v, i) << i;
    return x;
}

static int detect_put(jtag_sink *sink, const jtag_cmd *c)
{
    detector *d = (detector *)sink;
    if (c->kind == JC_SIR) {
        d->ir_len = (unsigned)c->len;
        d->ir = c->len <= 32 ? value32(c->tdi, c->len) : 0;
    } else if (c->kind == JC_SDR && c->len == 32 && c->tdo) {
        uint32_t mask = c->mask ? value32(c->mask, 32) : 0xffffffffu;
        if (j2s_by_idcode(d->ir_len, d->ir, value32(c->tdo, 32), mask, d->t)) {
            d->found = 1;
            return 0;   /* stop reading */
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Modes                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *in, *out, *device, *format;
    enum j2s_mode mode;
    int erase, verify, protect, any_revision;
    int to_jed, trace, comments, list;
} options;

/* The USERCODE of a U field: hexadecimal ("UH0000C2A5"), ASCII ("UA...")
 * or binary digits, the most significant first.  0 if it is none. */
static int usercode_field(const char *field, uint32_t *out)
{
    const char *s = field + 1;
    unsigned long long v = 0;
    int digits = 0, base = 2;
    if (*s == 'H' || *s == 'h') base = 16, s++;
    else if (*s == 'A' || *s == 'a') base = 256, s++;
    for (; *s; s++) {
        int d;
        if (base == 256) {
            d = (unsigned char)*s;
        } else if (isspace((unsigned char)*s)) {
            continue;
        } else if (base == 16 && isxdigit((unsigned char)*s)) {
            d = isdigit((unsigned char)*s) ? *s - '0' : tolower((unsigned char)*s) - 'a' + 10;
        } else if (base == 2 && (*s == '0' || *s == '1')) {
            d = *s - '0';
        } else {
            return 0;
        }
        v = v * (unsigned)base + (unsigned)d;
        if (v > 0xffffffffULL) return 0;
        digits++;
    }
    if (!digits) return 0;
    *out = (uint32_t)v;
    return 1;
}

/* Play a file (in memory) into the model of t. */
static int play(const char *name, const uint8_t *data, size_t size, int xsvf, j2s_target *t,
                uint8_t *fuses, unsigned long *unknown, unsigned long *problems,
                j2s_model_info *info)
{
    jtag_model *m = t->family->model_new(t);
    jtag_player *p = jtag_player_new(m, name);
    int ok = xsvf ? xsvf_read(name, data, size, jtag_player_sink(p))
                  : svf_read(name, (const char *)data, size, jtag_player_sink(p));
    memset(info, 0, sizeof(*info));
    if (ok) {
        t->family->model_fuses(m, fuses, unknown);
        if (t->family->model_info) t->family->model_info(m, info);
        if (jtag_player_untimed(p))
            fprintf(stderr, "jed2svf: %s: waits given in clocks without FREQUENCY were not checked\n", name);
    }
    t->family->model_free(m);
    *problems = jtag_player_mismatches(p);
    jtag_player_free(p);
    return ok;
}

static int to_jed(const options *o)
{
    size_t size;
    uint8_t *data = read_file(o->in, &size);
    j2s_target t;
    int xsvf, result = EXIT_ERROR;
    uint8_t *fuses = NULL;
    unsigned long unknown = 0, problems = 0;
    j2s_model_info info;
    if (!data) return EXIT_ERROR;
    xsvf = ends_with(o->in, ".xsvf") || (!ends_with(o->in, ".svf") && xsvf_detect(data, size));
    if (o->device) {
        if (lookup(o->device, 0, &t) <= 0) {
            if (!j2s_by_name(o->device, 0, &t)) j2s_error("unknown device %s", o->device);
            goto done;
        }
    } else {
        detector d = {{detect_put}, 0, 0, 0, &t};
        if (xsvf) xsvf_read(o->in, data, size, &d.sink);
        else svf_read(o->in, (const char *)data, size, &d.sink);
        if (!d.found) {
            j2s_error("%s: no IDCODE check of a known device; name the device with -d", o->in);
            goto done;
        }
    }
    fuses = j2s_alloc(t.nfuses);
    if (!play(o->in, data, size, xsvf, &t, fuses, &unknown, &problems, &info)) goto done;
    {
        jed_map_t map;
        jed_write_opts wo = {0, 0, 0, 0};
        char design[256], field[64], ufield[16], gfield[4] = "G1", *fields[3];
        FILE *fp;
        int ok;
        const char *base = strrchr(o->in, '/');
        base = base ? base + 1 : o->in;
        memset(&map, 0, sizeof(map));
        map.nfuses = map.qf = t.nfuses;
        map.fuses = fuses;
        map.pins = t.pins;
        snprintf(design, sizeof(design), "Fuse map of %s, played by jed2svf\nDevice   %s\n", base, t.part);
        map.design = design;
        map.fields = fields;
        if (t.family->name_field) {
            snprintf(field, sizeof(field), "N DEVICE %s", t.part);
            for (char *c = field; *c; c++) *c = (char)toupper((unsigned char)*c);
            fields[map.nfields++] = field;
        }
        /* a USERCODE other than the erased one, the read protection */
        if (info.usercode_known && info.usercode != 0xffffffffu) {
            snprintf(ufield, sizeof(ufield), "UH%08X", (unsigned)info.usercode);
            fields[map.nfields++] = ufield;
        }
        if (info.protect) fields[map.nfields++] = gfield;
        fp = strcmp(o->out, "-") ? lincupl_fopen_ci(o->out, "wb") : stdout;
        if (!fp) {
            j2s_error("%s: %s", o->out, strerror(errno));
            goto done;
        }
        ok = jed_write(fp, &map, &wo, NULL);
        if (fp != stdout) ok = fclose(fp) == 0 && ok;
        else ok = fflush(fp) == 0 && ok;
        if (!ok) {
            j2s_error("%s: write error", o->out);
            goto done;
        }
    }
    if (unknown)
        fprintf(stderr, "jed2svf: %s: %lu fuse%s neither erased, programmed nor verified "
                "(written as erased)\n", o->in, unknown, unknown == 1 ? " is" : "s are");
    result = unknown || problems ? EXIT_DIFFER : 0;
done:
    free(fuses);
    free(data);
    return result;
}

static int trace(const options *o)
{
    size_t size;
    uint8_t *data = read_file(o->in, &size);
    jtag_trace tr;
    int ok, xsvf;
    if (!data) return EXIT_ERROR;
    xsvf = ends_with(o->in, ".xsvf") || (!ends_with(o->in, ".svf") && xsvf_detect(data, size));
    jtag_trace_init(&tr, stdout, o->comments);
    ok = xsvf ? xsvf_read(o->in, data, size, &tr.sink) : svf_read(o->in, (const char *)data, size, &tr.sink);
    free(data);
    if (fflush(stdout) != 0) ok = 0;
    return ok ? 0 : EXIT_ERROR;
}

static int to_svf(const options *o)
{
    FILE *fp = lincupl_fopen_ci(o->in, "rb");
    jed_map_t map;
    char err[256];
    j2s_target t;
    j2s_options jo;
    int xsvf, ok, result = EXIT_ERROR;
    char *out = NULL;
    uint8_t *want = NULL, *got = NULL;
    jtag_model *m = NULL;
    jtag_player *p = NULL;

    memset(&map, 0, sizeof(map));
    if (!fp) {
        j2s_error("%s: %s", o->in, strerror(errno));
        return EXIT_ERROR;
    }
    ok = jed_read(fp, &map, err, sizeof(err));
    fclose(fp);
    if (ok) ok = jed_check_transmission(&map, err, sizeof(err));
    if (!ok) {
        j2s_error("%s: %s", o->in, err);
        jed_free(&map);
        return EXIT_ERROR;
    }
    if (o->device) {
        int r = lookup(o->device, map.nfuses, &t);
        if (!r) r = lookup(o->device, 0, &t);      /* a device of another size */
        if (r <= 0) {
            if (!r) j2s_error("unknown device %s", o->device);
            goto done;
        }
    } else if (!map_device(&map, o->in, &t)) {
        goto done;
    }
    if (map.nfuses != t.nfuses) {
        j2s_error("%s: %lu fuses; the %s has %lu", o->in, map.nfuses, t.name, t.nfuses);
        goto done;
    }
    if (o->any_revision) t.idmask &= 0x0fffffff;  /* the revision is the top 4 bits */

    memset(&jo, 0, sizeof(jo));
    jo.mode = o->mode;
    jo.erase = o->erase;
    jo.verify = o->verify;
    jo.protect = o->protect;
    for (size_t i = 0; i < map.nfields; i++) {
        if (jed_field_is(map.fields[i], "G") && strtoul(map.fields[i] + 1, NULL, 10) != 0) jo.protect = 1;
        if (jed_field_is(map.fields[i], "U") && t.family->usercode) {
            if (!usercode_field(map.fields[i], &jo.usercode)) {
                j2s_error("%s: the U field '%s' is not a 32-bit USERCODE", o->in, map.fields[i]);
                goto done;
            }
            jo.has_usercode = 1;
        }
    }
    {
        const char *base = strrchr(o->in, '/');
        jo.source = base ? base + 1 : o->in;
    }
    jo.checksum = jed_fuse_checksum(map.fuses, map.nfuses);

    if (o->out) out = strcpy(j2s_alloc(strlen(o->out) + 1), o->out);
    else out = with_extension(o->in, o->format && !strcasecmp(o->format, "xsvf") ? ".xsvf" : ".svf");
    if (o->format) xsvf = !strcasecmp(o->format, "xsvf");
    else xsvf = ends_with(out, ".xsvf");
    if (!strcmp(out, o->in)) {
        j2s_error("%s: the output would replace the fuse map", out);
        goto done;
    }

    /* the commands go to the file and through the model, which must end
     * with the fuses of the map */
    m = t.family->model_new(&t);
    p = jtag_player_new(m, out);
    {
        FILE *ofp = strcmp(out, "-") ? lincupl_fopen_ci(out, "wb") : stdout;
        svf_writer *sw = NULL;
        xsvf_writer *xw = NULL;
        jtag_tee tee;
        int gen_ok, close_ok;
        if (!ofp) {
            j2s_error("%s: %s", out, strerror(errno));
            goto done;
        }
        if (xsvf) xw = xsvf_writer_new(ofp, t.xsvf_repeat);
        else sw = svf_writer_new(ofp);
        jtag_tee_init(&tee, xsvf ? xsvf_writer_sink(xw) : svf_writer_sink(sw), jtag_player_sink(p));
        gen_ok = t.family->generate(&t, map.fuses, &jo, &tee.sink);
        close_ok = xsvf ? xsvf_writer_finish(xw) : svf_writer_finish(sw);
        if (ofp != stdout) close_ok = fclose(ofp) == 0 && close_ok;
        else close_ok = fflush(ofp) == 0 && close_ok;
        if (!gen_ok || !close_ok) {
            if (gen_ok) j2s_error("%s: write error", out);
            if (ofp != stdout) remove(out);
            goto done;
        }
    }
    {
        unsigned long unknown = 0, problems, differ = 0, first = 0;
        int extra = 0;
        int compare = o->mode == J2S_VERIFY || (o->mode == J2S_PROGRAM && (o->erase || o->verify));
        want = j2s_alloc(t.nfuses);
        got = j2s_alloc(t.nfuses);
        memcpy(want, map.fuses, t.nfuses);
        if (jo.protect && (o->mode == J2S_PROGRAM || o->mode == J2S_VERIFY)) t.family->protect(&t, want);
        t.family->model_fuses(m, got, &unknown);
        if (t.family->model_info) {
            /* the USERCODE and the read protection the file programs */
            j2s_model_info info;
            t.family->model_info(m, &info);
            if (o->mode == J2S_PROGRAM &&
                ((jo.has_usercode && (!info.usercode_known || info.usercode != jo.usercode)) ||
                 info.protect != jo.protect))
                extra = 1;
        }
        t.family->model_free(m);
        m = NULL;
        problems = jtag_player_mismatches(p);
        if (compare)
            for (unsigned long f = 0; f < t.nfuses; f++)
                if (got[f] != want[f]) {
                    if (!differ) first = f;
                    differ++;
                }
        if (extra) {
            j2s_error("%s: internal error: played back, the file does not program the USERCODE "
                      "or the read protection of the map", out);
            goto done;
        }
        if (problems || differ) {
            j2s_error("%s: internal error: played back, the file gives %lu different fuse%s "
                      "(first %lu) and %lu problem%s", out, differ, differ == 1 ? "" : "s", first,
                      problems, problems == 1 ? "" : "s");
            goto done;
        }
    }
    result = 0;
done:
    if (m) t.family->model_free(m);
    jtag_player_free(p);
    free(want);
    free(got);
    free(out);
    jed_free(&map);
    return result;
}

int main(int argc, char **argv)
{
    options o;
    int options_end = 0;
    lincupl_init_file_mode();
    if (cli_version_option(argc, argv, "jed2svf")) return 0;
    memset(&o, 0, sizeof(o));
    o.mode = J2S_PROGRAM;
    o.erase = o.verify = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (options_end || a[0] != '-' || !strcmp(a, "-")) {
            if (o.in) {
                usage(stderr);
                return EXIT_ERROR;
            }
            o.in = a;
        } else if (!strcmp(a, "--")) {
            options_end = 1;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else if ((!strcmp(a, "-d") || !strcmp(a, "--device")) && i + 1 < argc) {
            o.device = argv[++i];
        } else if (!strcmp(a, "-o") && i + 1 < argc) {
            o.out = argv[++i];
        } else if (!strcmp(a, "--format") && i + 1 < argc) {
            o.format = argv[++i];
            if (strcasecmp(o.format, "svf") && strcasecmp(o.format, "xsvf")) {
                j2s_error("--format: svf or xsvf");
                return EXIT_ERROR;
            }
        } else if (!strcmp(a, "--mode") && i + 1 < argc) {
            const char *m = argv[++i];
            if (!strcmp(m, "program")) o.mode = J2S_PROGRAM;
            else if (!strcmp(m, "verify")) o.mode = J2S_VERIFY;
            else if (!strcmp(m, "erase")) o.mode = J2S_ERASE;
            else if (!strcmp(m, "blank")) o.mode = J2S_BLANK;
            else {
                j2s_error("--mode: program, verify, erase or blank");
                return EXIT_ERROR;
            }
        } else if (!strcmp(a, "--no-erase")) {
            o.erase = 0;
        } else if (!strcmp(a, "--no-verify")) {
            o.verify = 0;
        } else if (!strcmp(a, "--protect")) {
            o.protect = 1;
        } else if (!strcmp(a, "--any-revision")) {
            o.any_revision = 1;
        } else if (!strcmp(a, "--to-jed")) {
            o.to_jed = 1;
        } else if (!strcmp(a, "--trace")) {
            o.trace = 1;
        } else if (!strcmp(a, "--comments")) {
            o.comments = 1;
        } else if (!strcmp(a, "--list-devices")) {
            o.list = 1;
        } else {
            j2s_error("unknown option %s", a);
            usage(stderr);
            return EXIT_ERROR;
        }
    }
    if (o.list) {
        j2s_list_devices(stdout);
        return 0;
    }
    if (!o.in || o.to_jed + o.trace > 1) {
        usage(stderr);
        return EXIT_ERROR;
    }
    if (o.trace) return trace(&o);
    if (o.to_jed) {
        if (!o.out) {
            j2s_error("--to-jed needs -o OUT.jed");
            return EXIT_ERROR;
        }
        return to_jed(&o);
    }
    return to_svf(&o);
}
