/*
 * jedread.c - reading the fuse map of a JEDEC file (see jedread.h)
 */
#include "jedread.h"
#include "jedsum.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define JED_STX 2
#define JED_ETX 3
#define JED_CTRL_Z 0x1a
#define JED_MAX_FILE (64UL * 1024 * 1024)
#define FUSE_UNSET 2                /* no L field has listed the fuse */

/* The map while it is read: it grows with the fuses listed */
typedef struct {
    unsigned char *state;           /* 0, 1 or FUSE_UNSET */
    unsigned long size;             /* allocated states */
    unsigned long used;             /* highest fuse listed + 1 */
} fuse_list_t;

static int jed_fail(char *err, size_t err_size, const char *fmt, ...)
{
    if (err != NULL && err_size != 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_size, fmt, ap);
        va_end(ap);
    }
    return 0;
}

static int is_blank(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v' || c == 0;
}

static int upper(int c)
{
    return (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
}

/* The whole file in memory, NUL-terminated; NULL if it cannot be read */
static char *read_all(FILE *fp, size_t *len_out)
{
    size_t size = 0x4000, len = 0;
    char *text = malloc(size);
    while (text != NULL) {
        size_t got = fread(text + len, 1, size - len - 1, fp);
        len += got;
        if (got == 0) {
            break;
        }
        if (len + 1 >= size) {
            char *bigger;
            if (size >= JED_MAX_FILE) {
                free(text);
                return NULL;
            }
            size *= 2;
            bigger = realloc(text, size);
            if (bigger == NULL) {
                free(text);
                return NULL;
            }
            text = bigger;
        }
    }
    if (text != NULL) {
        if (ferror(fp)) {
            free(text);
            return NULL;
        }
        text[len] = '\0';
        *len_out = len;
    }
    return text;
}

/* Set the state of one fuse; 0 if memory runs out */
static int set_fuse(fuse_list_t *list, unsigned long fuse, int state)
{
    /* no states are allocated until the first fuse is listed */
    unsigned long allocated = list->state != NULL ? list->size : 0;
    if (fuse >= allocated) {
        unsigned long size = allocated != 0 ? allocated : 0x2000;
        unsigned char *bigger;
        while (size <= fuse) {
            size *= 2;
        }
        bigger = realloc(list->state, size);
        if (bigger == NULL) {
            return 0;
        }
        memset(bigger + allocated, FUSE_UNSET, size - allocated);
        list->state = bigger;
        list->size = size;
    }
    list->state[fuse] = (unsigned char)state;
    if (fuse >= list->used) {
        list->used = fuse + 1;
    }
    return 1;
}

/* A decimal number at *p, after blanks; -1 if there is none or it is too
 * large for a fuse number */
static long read_number(const char **p, const char *end)
{
    const char *s = *p;
    unsigned long value = 0;
    int digits = 0;
    while (s < end && is_blank((unsigned char)*s)) {
        s++;
    }
    for (; s < end && *s >= '0' && *s <= '9'; s++, digits++) {
        if (value > JED_MAX_FUSES) {
            return -1;
        }
        value = value * 10 + (unsigned long)(*s - '0');
    }
    *p = s;
    return (digits == 0 || value > JED_MAX_FUSES) ? -1 : (long)value;
}

/* The L field "<fuse> <states>" */
static int read_fuse_list(const char *p, const char *end, fuse_list_t *list, char *err, size_t err_size)
{
    long fuse = read_number(&p, end);
    if (fuse < 0) {
        return jed_fail(err, err_size, "an L field has no valid fuse number");
    }
    for (; p < end; p++) {
        if (*p == '0' || *p == '1') {
            if ((unsigned long)fuse >= JED_MAX_FUSES) {
                return jed_fail(err, err_size, "an L field lists more than %lu fuses", JED_MAX_FUSES);
            }
            if (!set_fuse(list, (unsigned long)fuse, *p - '0')) {
                return jed_fail(err, err_size, "out of memory");
            }
            fuse++;
        } else if (!is_blank((unsigned char)*p)) {
            return jed_fail(err, err_size, "invalid character '%c' in the L field at fuse %ld",
                            (*p >= 0x20 && *p < 0x7f) ? *p : '?', fuse);
        }
    }
    return 1;
}

/* Warp K records pack the lowest fuse into the high bit. A record
 * can end part way through a digit, even at an interior boundary. */
static int trim_hex(fuse_list_t *list, unsigned long limit, char *err, size_t size)
{
    if (list->used > limit + 3)
        return jed_fail(err, size, "overlapping or oversized K field");
    while (list->used > limit)
        if (list->state[--list->used])
            return jed_fail(err, size, "nonzero padding in K field");
    return 1;
}

static int read_hex(const char *p, const char *end, fuse_list_t *list,
                    unsigned long *next, char *err, size_t size)
{
    long addr = read_number(&p, end);
    if (addr < 0 || (unsigned long)addr < *next || p == end || !is_blank(*p))
        return jed_fail(err, size, "invalid or unordered K field address");
    unsigned long fuse = (unsigned long)addr;
    if (!trim_hex(list, fuse, err, size)) return 0;
    *next = fuse + 1;
    for (; p < end; p++) {
        if (is_blank((unsigned char)*p)) continue;
        int c = upper((unsigned char)*p);
        int value = c >= '0' && c <= '9' ? c-'0' : c >= 'A' && c <= 'F' ? c-'A'+10 : -1;
        if (value < 0 || fuse > JED_MAX_FUSES-4)
            return jed_fail(err, size, "invalid hexadecimal data in K field");
        for (int bit = 3; bit >= 0; bit--)
            if (!set_fuse(list, fuse++, (value >> bit) & 1))
                return jed_fail(err, size, "out of memory");
    }
    return fuse >= *next || jed_fail(err, size, "empty K field");
}

static int check_hex(jed_map_t *map, const char *start, const char *end,
                     fuse_list_t *list, char *err, size_t size)
{
    if (!map->qf || !map->has_checksum || !map->has_stx || !map->has_etx ||
        map->transmission_status == JED_TRANSMISSION_ABSENT)
        return jed_fail(err, size, "K fields require QF, C and a framed transmission checksum");
    if (!trim_hex(list, map->qf, err, size)) return 0;
    unsigned sum = 0;
    for (const char *p = start; p < end; p++) {
        if (*p == '\n' || (*p == '\r' && (p+1 == end || p[1] != '\n')))
            return jed_fail(err, size, "K fields require CRLF line endings");
        if (*p == '\r') {
            sum = (sum + 23) & 0xffff;
            p++;
        }
    }
    map->transmission_computed = sum;
    if (map->transmission_status != JED_TRANSMISSION_MALFORMED)
        map->transmission_status = sum == map->transmission_checksum ?
            JED_TRANSMISSION_VALID : JED_TRANSMISSION_MISMATCH;
    return jed_check_transmission(map, err, size);
}

unsigned jed_fuse_checksum(const unsigned char *fuses, unsigned long nfuses)
{
    jedsum_fuses_t sum;
    jedsum_fuses_init(&sum);
    for (unsigned long i = 0; i < nfuses; i++) {
        jedsum_fuses_add(&sum, fuses[i]);
    }
    jedsum_fuses_flush(&sum);
    return jedsum_fuses_value(&sum);
}

/* Keep a field the reader does not interpret: its text from `field` (the
 * first character after the blanks that follow '*') to `stop`, without
 * CRs, NULs and the blanks at its end; 0 if memory runs out */
static int keep_field(jed_map_t *map, const char *field, const char *stop)
{
    char **bigger;
    char *text;
    size_t out = 0;
    while (stop > field && is_blank((unsigned char)stop[-1])) {
        stop--;
    }
    text = malloc((size_t)(stop - field) + 1);
    if (text == NULL) {
        return 0;
    }
    for (const char *q = field; q < stop; q++) {
        if (*q != '\r' && *q != '\0') {
            text[out++] = *q;
        }
    }
    text[out] = '\0';
    bigger = realloc(map->fields, (map->nfields + 1) * sizeof(*map->fields));
    if (bigger == NULL) {
        free(text);
        return 0;
    }
    map->fields = bigger;
    map->fields[map->nfields++] = text;
    return 1;
}

static int trailer_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static void read_transmission(jed_map_t *map, const char *start,
                              const char *end, const char *file_end, int full_bytes)
{
    if (!map->has_etx) {
        return;
    }
    if (map->has_stx) {
        if (full_bytes) {
            for (const char *q = start - 1; q <= end; q++)
                map->transmission_computed = (map->transmission_computed + (unsigned char)*q) & 0xffff;
        } else {
            map->transmission_computed = jedsum_bytes(0, start - 1, (size_t)(end - start + 2));
        }
    }
    const char *p = end + 1;
    while (p < file_end && trailer_space((unsigned char)*p)) {
        p++;
    }
    if (p == file_end || (p + 1 == file_end && *p == JED_CTRL_Z)) {
        return;
    }
    map->transmission_status = JED_TRANSMISSION_MALFORMED;
    unsigned value = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (p == file_end) {
            return;
        }
        int c = upper((unsigned char)*p++);
        if (c >= '0' && c <= '9') {
            value = value * 16 + (unsigned)(c - '0');
        } else if (c >= 'A' && c <= 'F') {
            value = value * 16 + (unsigned)(c - 'A' + 10);
        } else {
            return;
        }
    }
    while (p < file_end && trailer_space((unsigned char)*p)) {
        p++;
    }
    if (p < file_end && *p == JED_CTRL_Z) {
        p++;
    }
    if (p != file_end) {
        return;
    }
    map->transmission_checksum = value;
    if (value == 0) {
        map->transmission_status = JED_TRANSMISSION_DISABLED;
    } else if (!map->has_stx) {
        map->transmission_status = JED_TRANSMISSION_UNFRAMED;
    } else {
        map->transmission_status = value == map->transmission_computed ?
                                  JED_TRANSMISSION_VALID : JED_TRANSMISSION_MISMATCH;
    }
}

int jed_check_transmission(const jed_map_t *map, char *err, size_t err_size)
{
    switch (map->transmission_status) {
    case JED_TRANSMISSION_ABSENT:
    case JED_TRANSMISSION_DISABLED:
    case JED_TRANSMISSION_VALID:
        return 1;
    case JED_TRANSMISSION_MISMATCH:
        return jed_fail(err, err_size, "the transmission checksum is %04X, but the trailer says %04X",
                        map->transmission_computed, map->transmission_checksum);
    case JED_TRANSMISSION_UNFRAMED:
        return jed_fail(err, err_size, "a nonzero transmission checksum requires STX and ETX");
    default:
        return jed_fail(err, err_size, "malformed transmission checksum: expected four hexadecimal digits after ETX");
    }
}

void jed_free(jed_map_t *map)
{
    if (map != NULL) {
        free(map->fuses);
        free(map->design);
        for (size_t i = 0; i < map->nfields; i++) {
            free(map->fields[i]);
        }
        free(map->fields);
        memset(map, 0, sizeof(*map));
    }
}

int jed_read(FILE *fp, jed_map_t *map, char *err, size_t err_size)
{
    return jed_read_ex(fp, map, JED_READ_DEFAULT, err, err_size);
}

static int strict_field(const char *p, const char *end)
{
    while (p < end && is_blank((unsigned char)end[-1])) end--;
    if (p == end) return 1;
    int tag = upper((unsigned char)*p++);
    if (tag == 'F') return end - p == 1 && (*p == '0' || *p == '1');
    if (tag == 'C') {
        if (end - p != 4) return 0;
        while (p < end) {
            int c = upper((unsigned char)*p++);
            if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F')) return 0;
        }
        return 1;
    }
    if (tag == 'Q' && p < end && (upper(*p) == 'P' || upper(*p) == 'F')) p++;
    else if (tag != 'L') return 1;
    if (p == end || *p < '0' || *p > '9') return 0;
    while (p < end && *p >= '0' && *p <= '9') p++;
    /* The list reader validates every state after the separator. */
    return tag == 'L' ? p < end && is_blank((unsigned char)*p) : p == end;
}

/* Return one bounded record and advance past its terminator, if any. */
static const char *next_field(const char **cursor, const char *end, const char **stop)
{
    const char *field = *cursor;
    const char *star = memchr(field, '*', (size_t)(end - field));
    *stop = star ? star : end;
    *cursor = star ? star + 1 : end;
    return field;
}

/* Wellon may omit leading zeroes from its fuse checksum. */
static int compat_checksum(const char *p, const char *end, unsigned *value, int min_digits)
{
    while (p < end && isspace((unsigned char)*p))
        p++;
    unsigned n = 0;
    int digits = 0;
    for (; digits < 4 && p < end && isxdigit((unsigned char)*p); digits++) {
        n = (n << 4) | (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : toupper((unsigned char)*p) - 'A' + 10);
        p++;
    }
    while (p < end && isspace((unsigned char)*p))
        p++;
    if (p != end || digits < min_digits)
        return 0;
    *value = n;
    return 1;
}

int jed_single_frame(const char *text, size_t length)
{
    const char *start = memchr(text, JED_STX, length);
    const char *end = memchr(text, JED_ETX, length);
    return start && end && start < end &&
           !memchr(start + 1, JED_STX, (size_t)(text + length - start - 1)) &&
           !memchr(end + 1, JED_ETX, (size_t)(text + length - end - 1));
}

/* The DOS policy allows empty numeric fields as zero outside strict
 * mode. Preserve that convention without narrowing an overflowing value. */
static int compat_number(const char *s, unsigned *out, char **after)
{
    while (trailer_space((unsigned char)*s)) s++;
    errno = 0;
    unsigned long n = strtoul(s, after, 10);
    if (*s == '-' || errno == ERANGE || n > UINT_MAX) return 0;
    *out = (unsigned)n;
    return 1;
}

static int compat_strict(const char *q, const char *end)
{
    if (q == end) return 1;
    if (*q == 'F' || (*q == 'Q' && end-q >= 2 && (q[1] == 'F' || q[1] == 'P')))
        return strict_field(q, end);
    if (*q != 'L') return 1;
    if (!strict_field(q, end)) return 0;
    q++;
    while (q < end && *q >= '0' && *q <= '9') q++;
    int bits = 0;
    for (; q < end; q++) {
        if (*q == '0' || *q == '1') bits = 1;
        else if (!is_blank((unsigned char)*q)) return 0;
    }
    return bits;
}

jed_compat_status_t jed_read_compat(jed_compat_t *c, const char *text,
                                    size_t length, const char *wellon)
{
    if (c->strict && !jed_single_frame(text, length)) return JED_COMPAT_FIELD;
    const char *end = text + length, *first = memchr(text, '*', length);
    const char *p = wellon ? wellon : first ? first + 1 : text;
    int listed = 0, have_count = 0;
    unsigned highest = 0;
    c->count = c->expected_fuses;
    c->has_checksum = 0;
    memset(c->fuses, 0, c->capacity);
    while (p < end) {
        const char *q, *stop;
        q = next_field(&p, end, &stop);
        while (q < stop && is_blank((unsigned char)*q)) q++;
        if (q == stop) continue;
        if (c->strict && !compat_strict(q, stop)) return JED_COMPAT_FIELD;
        c->tag = (unsigned char)*q;
        if (*q == 'N') {
            if (c->note) c->note(c->user, q, stop);
        } else if (*q == 'Q' && q+1 < stop && upper(q[1]) == 'F') {
            have_count = 1;
            if (!compat_number(q+2, &c->count, NULL) ||
                (c->accept_count && !c->accept_count(c->user, c->count))) return JED_COMPAT_QF;
        } else if (*q == 'Q' && q+1 < stop && q[1] == 'P') {
            unsigned pins;
            if (!compat_number(q+2, &pins, NULL) ||
                (c->expected_pins && pins != c->expected_pins)) return JED_COMPAT_QP;
        } else if (*q == 'C') {
            unsigned value;
            if (!compat_checksum(q+1, stop, &value, wellon ? 1 : 4) ||
                (c->has_checksum && c->checksum != value)) return JED_COMPAT_CHECKSUM;
            c->checksum = value;
            c->has_checksum = 1;
        } else if (*q == 'F') {
            if (listed) return JED_COMPAT_ORDER;
            memset(c->fuses, strtoul(q+1, NULL, 10) & 1, c->capacity);
        } else if (*q == 'L' && q+1 < stop) {
            listed = 1;
            unsigned cursor = 0;
            q++;
            if (*q >= '0' && *q <= '9') {
                char *after;
                if (!compat_number(q, &cursor, &after)) return JED_COMPAT_RANGE;
                q = after;
            }
            /* The old reader always consumes one separator. If it was
             * the terminator, the following field supplies the states. */
            if (q < end) q++;
            if (q > stop) q = next_field(&p, end, &stop);
            for (; q < stop; q++) {
                if (*q == '0' || *q == '1') {
                    if (cursor < c->capacity) c->fuses[cursor] = (unsigned char)(*q - '0');
                    if (cursor < UINT_MAX) cursor++;
                } else if (!is_blank((unsigned char)*q) && c->ignored) {
                    c->ignored(c->user, (unsigned char)*q);
                }
            }
            if (cursor > highest) highest = cursor;
            if ((have_count || c->expected_fuses) && cursor > c->count) return JED_COMPAT_RANGE;
            if (stop == end) return JED_COMPAT_EOF;
        } else if (!strchr("NQCGVXPADT\003", *q)) return JED_COMPAT_TAG;
        if (stop == end && c->tag != JED_ETX && c->tag != 'L') return JED_COMPAT_EOF;
    }
    if (highest > c->count) return JED_COMPAT_RANGE;
    if (!listed) return JED_COMPAT_NO_LIST;
    if (wellon && (highest != c->count || c->count != c->expected_fuses)) return JED_COMPAT_INCOMPLETE;
    if (c->count > c->capacity) return JED_COMPAT_LIMIT;
    if (c->has_checksum) c->computed = jed_fuse_checksum(c->fuses, c->count);
    jed_map_t frame = {0};
    const char *etx = memchr(text, JED_ETX, length);
    if (etx) {
        const char *stx = memchr(text, JED_STX, (size_t)(etx-text));
        frame.has_etx = 1;
        frame.has_stx = stx != NULL;
        read_transmission(&frame, stx ? stx+1 : text, etx, end, 1);
    }
    c->transmission = frame.transmission_status;
    c->trailer = frame.transmission_checksum;
    c->calculated = frame.transmission_computed;
    return JED_COMPAT_OK;
}

int jed_read_ex(FILE *fp, jed_map_t *map, jed_read_policy_t policy, char *err, size_t err_size)
{
    int hex = 0, binary = 0;
    unsigned long next = 0;
    int strict = policy & JED_READ_STRICT, seen_qf = 0, seen_qp = 0;
    fuse_list_t list = { NULL, 0, 0 };
    size_t len = 0;
    char *text;
    const char *start, *end, *p;
    int default_state = -1;
    unsigned file_checksum = 0;
    int first = 1;
    int ok = 1;

    memset(map, 0, sizeof(*map));
    text = read_all(fp, &len);
    if (text == NULL) {
        return jed_fail(err, err_size, "the file cannot be read");
    }
    /* the fields stand between STX and ETX; Ctrl-Z ends a file without ETX */
    start = text;
    end = text + len;
    for (p = text; p < end; p++) {
        if (*p == JED_STX) {
            start = p + 1;
            map->has_stx = 1;
            break;
        }
    }
    for (p = start; p < end; p++) {
        if (*p == JED_ETX) {
            map->has_etx = 1;
            end = p;
        } else if (*p == JED_CTRL_Z) {
            end = p;
        }
    }
    if (strict && (!map->has_stx || !map->has_etx ||
                   !jed_single_frame(text, len) ||
                   memchr(start, 0, (size_t)(end - start)))) {
        free(text);
        return jed_fail(err, err_size, "strict mode requires one STX/ETX frame without NULs");
    }
    read_transmission(map, start, end, text + len, 0);

    for (p = start; ok && p < end; ) {
        const char *stop;
        const char *field = next_field(&p, end, &stop);
        if (first) {
            /* the design specification */
            size_t n = (size_t)(stop - field);
            size_t out = 0;
            first = 0;
            map->design = malloc(n + 1);
            if (map->design == NULL) {
                ok = jed_fail(err, err_size, "out of memory");
                break;
            }
            for (size_t i = 0; i < n; i++) {
                if (field[i] != '\r' && field[i] != '\0') {
                    map->design[out++] = field[i];
                }
            }
            map->design[out] = '\0';
            continue;
        }
        while (field < stop && is_blank((unsigned char)*field)) {
            field++;
        }
        if (field == stop) {
            continue;
        }
        if (strict && (stop == end || !strict_field(field, stop))) {
            ok = jed_fail(err, err_size, "malformed %c field in strict mode", *field);
            break;
        }
        switch (upper((unsigned char)*field)) {
        case 'Q': {
            int which = field + 1 < stop ? upper((unsigned char)field[1]) : 0;
            const char *q = field + 2;
            long value;
            if (which != 'F' && which != 'P') {
                if (!keep_field(map, field, stop)) {
                    ok = jed_fail(err, err_size, "out of memory");
                }
                break;
            }
            value = read_number(&q, stop);
            if (value < 0) {
                ok = jed_fail(err, err_size, "the Q%c field has no valid number", which);
            } else if (strict && (which == 'F' ? seen_qf++ : seen_qp++)) {
                ok = jed_fail(err, err_size, "duplicate Q%c field", which);
            } else if (which == 'F') {
                map->qf = (unsigned long)value;
            } else {
                map->pins = (unsigned)value;
            }
            break;
        }
        case 'F': {
            const char *q = field + 1;
            while (q < stop && is_blank((unsigned char)*q)) {
                q++;
            }
            if (q < stop && (*q == '0' || *q == '1')) {
                if (strict && default_state >= 0)
                    ok = jed_fail(err, err_size, "duplicate F field");
                default_state = *q - '0';
            } else {
                ok = jed_fail(err, err_size, "the F field is neither 0 nor 1");
            }
            break;
        }
        case 'K':
            if (!(policy & JED_READ_WARP)) {
                if (!keep_field(map, field, stop)) ok = jed_fail(err, err_size, "out of memory");
                break;
            }
            hex = 1;
            ok = read_hex(field + 1, stop, &list, &next, err, err_size);
            break;
        case 'L':
            binary = 1;
            ok = read_fuse_list(field + 1, stop, &list, err, err_size);
            break;
        case 'C': {
            const char *q = field + 1;
            int digits = 0;
            unsigned value = 0;
            while (q < stop && is_blank((unsigned char)*q)) {
                q++;
            }
            for (; q < stop; q++, digits++) {
                int c = upper((unsigned char)*q);
                if (c >= '0' && c <= '9') {
                    value = value * 16 + (unsigned)(c - '0');
                } else if (c >= 'A' && c <= 'F') {
                    value = value * 16 + (unsigned)(c - 'A' + 10);
                } else {
                    break;
                }
            }
            if (digits == 0 || digits > 8) {
                ok = jed_fail(err, err_size, "the C field is no hexadecimal number");
            } else {
                if (strict && map->has_checksum && file_checksum != value)
                    ok = jed_fail(err, err_size, "conflicting C fields");
                file_checksum = value & 0xffff;
                map->has_checksum = 1;
            }
            break;
        }
        default:
            /* notes, security fuse, test vectors, ...: kept as text */
            if (!keep_field(map, field, stop)) {
                ok = jed_fail(err, err_size, "out of memory");
            }
            break;
        }
    }
    if (ok && hex && binary) ok = jed_fail(err, err_size, "mixed K and L fields");
    if (ok && hex) ok = check_hex(map, start, end, &list, err, err_size);
    if (ok && strict) ok = jed_check_transmission(map, err, err_size);
    free(text);

    if (ok && !map->has_etx && !map->has_checksum) {
        ok = jed_fail(err, err_size, "it ends without ETX and without a fuse checksum (C field), so it is cut short");
    }
    if (ok) {
        map->nfuses = map->qf != 0 ? map->qf : list.used;
        if (map->nfuses == 0) {
            ok = jed_fail(err, err_size, "it has no fuses (no QF and no L field)");
        } else if (list.used > map->nfuses) {
            ok = jed_fail(err, err_size, "fuse %lu is listed, but QF says there are %lu fuses", list.used - 1, map->nfuses);
        }
    }
    if (ok) {
        map->fuses = malloc(map->nfuses);
        if (map->fuses == NULL) {
            ok = jed_fail(err, err_size, "out of memory");
        }
    }
    for (unsigned long i = 0; ok && i < map->nfuses; i++) {
        int state = i < list.used ? list.state[i] : FUSE_UNSET;
        if (state == FUSE_UNSET) {
            if (default_state < 0) {
                ok = jed_fail(err, err_size, "fuse %lu has no state: no L field lists it and there is no F field", i);
                break;
            }
            state = default_state;
        }
        map->fuses[i] = (unsigned char)state;
    }
    if (ok) {
        map->checksum = jed_fuse_checksum(map->fuses, map->nfuses);
        if (map->has_checksum && map->checksum != file_checksum) {
            ok = jed_fail(err, err_size, "the fuse checksum is %04X, but the C field says %04X", map->checksum,
                          file_checksum);
        }
    }
    free(list.state);
    if (!ok) {
        jed_free(map);
    }
    return ok;
}

const char *const jed_header_labels[JED_HEADER_ITEMS] = {
    "Name", "Partno", "Revision", "Date", "Designer", "Company", "Assembly", "Location"
};

unsigned jed_header_items(const char *design, jed_header_item_t items[JED_HEADER_ITEMS])
{
    unsigned found = 0;
    memset(items, 0, JED_HEADER_ITEMS * sizeof(*items));
    for (const char *line = design; line != NULL && *line != '\0'; ) {
        const char *end = strchr(line, '\n');
        size_t len = end != NULL ? (size_t)(end - line) : strlen(line);
        for (int i = 0; i < JED_HEADER_ITEMS; i++) {
            const char *keyword = jed_header_labels[i];
            size_t klen = strlen(keyword);
            size_t k = 0;
            if (items[i].line != NULL || len <= klen || (line[klen] != ' ' && line[klen] != '\t')) {
                continue;
            }
            while (k < klen && upper((unsigned char)line[k]) == upper((unsigned char)keyword[k])) {
                k++;
            }
            if (k == klen) {
                const char *v = line + klen;
                size_t vlen = len - klen;
                while (vlen > 0 && (*v == ' ' || *v == '\t')) {
                    v++;
                    vlen--;
                }
                while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) {
                    vlen--;
                }
                items[i].line = line;
                items[i].line_length = len;
                items[i].value = v;
                items[i].value_length = vlen;
                found |= 1u << i;
            }
        }
        line = end != NULL ? end + 1 : NULL;
    }
    return found;
}
