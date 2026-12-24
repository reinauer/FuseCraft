/*
 * jedread.h - reading the fuse map of a JEDEC file (JESD3)
 *
 * A JEDEC file is a design specification (free text), followed by fields
 * that each end with '*'.  The first character of a field says what it is:
 *
 *   QF<n>            number of fuses
 *   QP<n>            number of pins
 *   F<0|1>           state of the fuses no L field lists
 *   L<n> <0|1>...    states of consecutive fuses, starting with fuse n
 *   C<hhhh>          fuse checksum (jedsum.h)
 *
 * The fields stand between STX and ETX; the transmission checksum follows
 * the ETX.  A fuse state of 0 is an intact link (the input is connected),
 * 1 a blown one.
 *
 * Files of several compilers and device programmers are accepted: field
 * letters in either case, any line ends, a file without STX (it is read
 * from its start) or without ETX (read to its end), a QF field that is
 * missing or 0 (the number of fuses is then the highest fuse listed + 1)
 * and fields this reader has no use for (N notes, G security fuse, P and V
 * test vectors, QV and anything else), which are kept as text in the map
 * (fields) but not interpreted. Transmission checksum status is recorded
 * without changing admission; callers can request validation with
 * jed_check_transmission.
 *
 * What is checked: every fuse must have a state (from an L field or the F
 * field), no L field may reach beyond QF, a C field must match the fuse map,
 * and a file that has neither an ETX nor a C field is taken as cut short.
 */
#ifndef FUSECRAFT_JEDREAD_H
#define FUSECRAFT_JEDREAD_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JED_MAX_FUSES 4000000UL     /* a QF or fuse number above this is an error */

typedef enum {
    JED_TRANSMISSION_ABSENT,
    JED_TRANSMISSION_DISABLED,     /* 0000 explicitly disables checking */
    JED_TRANSMISSION_VALID,
    JED_TRANSMISSION_MISMATCH,
    JED_TRANSMISSION_MALFORMED,
    JED_TRANSMISSION_UNFRAMED      /* nonzero value without STX and ETX */
} jed_transmission_status_t;

typedef struct {
    unsigned long nfuses;       /* number of fuses */
    unsigned char *fuses;       /* nfuses states, 0 or 1 */
    unsigned long qf;           /* the QF field, 0 if the file has none */
    unsigned pins;              /* the QP field, 0 if the file has none */
    int has_stx;
    int has_etx;
    int has_checksum;           /* the file has a C field */
    unsigned checksum;          /* fuse checksum of the map */
    jed_transmission_status_t transmission_status;
    unsigned transmission_checksum; /* trailer value, if well formed */
    unsigned transmission_computed; /* raw sum, valid with STX and ETX */
    char *design;               /* the design specification in front of the
                                 * first field, line ends as "\n" */
    char **fields;              /* the fields other than QF, QP, F, L and C
                                 * in file order, without the '*', blanks
                                 * around them and CRs ("G0", "N note",
                                 * "V0001 01XX", "QV3") */
    size_t nfields;
} jed_map_t;

/* The header items cupl writes into the design specification, one
 * "Keyword   text" line each, in cupl's order */
#define JED_HEADER_ITEMS 8
extern const char *const jed_header_labels[JED_HEADER_ITEMS]; /* "Name", "Partno", ... */

typedef struct {
    const char *line;           /* start of the line in the design text;
                                 * NULL if the item is not there */
    size_t line_length;         /* without the "\n" */
    const char *value;          /* the text after the keyword, without
                                 * blanks around it */
    size_t value_length;
} jed_header_item_t;

/* Read a JEDEC file from its current position.  Returns 1 and the map in
 * *map (to be released with jed_free), or 0 and the reason as text in err. */
/* Strict callers require one framed payload, valid numeric fields and
 * matching checksums. Other users keep the original reader policy. */
typedef enum {
    JED_READ_DEFAULT = 0,
    JED_READ_STRICT = 1,
    JED_READ_WARP = 2 /* also accept Warp K records and their CRLF checksum */
} jed_read_policy_t;
int jed_read_ex(FILE *fp, jed_map_t *map, jed_read_policy_t policy, char *err, size_t err_size);
int jed_read(FILE *fp, jed_map_t *map, char *err, size_t err_size);
/* Accept absent or disabled transmission checksums. Otherwise require a
 * four-hex-digit trailer and complete framing, and verify the raw sum.
 * ASCII whitespace and one final DOS Ctrl-Z may follow the trailer;
 * whitespace may also separate it from ETX. Returns 1 on success or 0
 * with a diagnostic in err. This does not change the fuse map. */
int jed_check_transmission(const jed_map_t *map, char *err, size_t err_size);
/* XACT 5.0 MAKEJED or MAKEPRG. Requires an explicit die and package.
 * Fuses are the populated words in address order, LSB first. */
int jed_read_xepld(FILE *fp, const char *device, jed_map_t *map, char *err, size_t size);
/* As above, also returning the words at their programming addresses.
 * Missing addresses in the 64K word space have value -1. */
int jed_xepld_words(FILE *fp, const char *device, jed_map_t *map, int *words,
                    char *err, size_t size);
void jed_free(jed_map_t *map);

/* The compatibility reader accepts DOS programmer syntax and reports
 * faults in file order. The caller supplies the selected device's
 * geometry, a bounded buffer and optional note and warning callbacks.
 * Input is NUL-terminated DOS text. A non-NULL wellon points past its
 * placeholder QF record. Neither the buffer nor the text is retained. */
typedef enum {
    JED_COMPAT_OK, JED_COMPAT_FIELD, JED_COMPAT_QF, JED_COMPAT_QP,
    JED_COMPAT_CHECKSUM, JED_COMPAT_ORDER, JED_COMPAT_RANGE,
    JED_COMPAT_EOF, JED_COMPAT_TAG, JED_COMPAT_NO_LIST,
    JED_COMPAT_INCOMPLETE, JED_COMPAT_LIMIT
} jed_compat_status_t;

typedef struct {
    unsigned char *fuses;
    unsigned capacity, expected_fuses, expected_pins;
    int strict;
    void *user;
    int (*accept_count)(void *user, unsigned count);
    void (*note)(void *user, const char *start, const char *end);
    void (*ignored)(void *user, unsigned char c);
    /* Results, including the diagnostic character on JED_COMPAT_TAG. */
    unsigned count, checksum, computed;
    int has_checksum;
    unsigned char tag;
    jed_transmission_status_t transmission;
    unsigned trailer, calculated;
} jed_compat_t;

int jed_single_frame(const char *text, size_t length);
jed_compat_status_t jed_read_compat(jed_compat_t *c, const char *text,
                                    size_t length, const char *wellon);

/* Fuse checksum (C field) of nfuses states 0 or 1 */
unsigned jed_fuse_checksum(const unsigned char *fuses, unsigned long nfuses);

/* Find the header items in a design specification (line ends "\n"): a
 * line that starts with the keyword of an item, in any case, followed by a
 * blank.  The first such line of each item counts.  Returns a bit mask of
 * the items found (bit i: jed_header_labels[i]). */
unsigned jed_header_items(const char *design, jed_header_item_t items[JED_HEADER_ITEMS]);

#ifdef __cplusplus
}
#endif

#endif /* FUSECRAFT_JEDREAD_H */
