/*
 * jedwrite.h - writing a JEDEC fuse map in canonical form
 *
 * The map read by jed_read (jedread.h) is written in the layout of cupl
 * (and of csim when it has added test vectors), so that a file of these
 * programs comes out unchanged:
 *
 *   STX, the design specification
 *   *QP<n>           (if the map has pins)
 *   *QF<n>
 *   *Q...            the other Q fields kept by the reader (QV)
 *   *G<n>            the first G field kept by the reader, if any
 *   *F0
 *   *L<n> <fuses>    one field per `width` fuses, the address zero-padded
 *                    to at least 5 digits (more when the fuse count needs
 *                    them); fields without a blown fuse are left out
 *                    unless `full` is set
 *   *C<hhhh>         the fuse checksum of the map
 *   *<field>         every other field kept by the reader (N, P, V, ...),
 *                    in the order read, its identifier in upper case
 *   *ETX<hhhh>       the transmission checksum
 *
 * Each field stands on a line of its own; lines end with CR LF unless
 * `lf` is set.  The transmission checksum covers the bytes written from
 * STX through ETX.  A map whose transmission checksum was 0000 (disabled)
 * keeps it when `keep_disabled` is set.
 */
#ifndef FUSECRAFT_JEDWRITE_H
#define FUSECRAFT_JEDWRITE_H

#include "jedread.h"

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned long width;        /* fuses per L field, 0: 32 */
    int full;                   /* write L fields without a blown fuse too */
    int lf;                     /* LF line ends instead of CR LF */
    int keep_disabled;          /* keep a 0000 transmission checksum */
} jed_write_opts;

/* Write `map` to fp (opened in binary mode).  The fuse checksum written
 * is computed from map->fuses; map->checksum is not used.  Returns 1 and
 * the transmission checksum written in *transmission (if not NULL), or 0
 * if writing failed. */
int jed_write(FILE *fp, const jed_map_t *map, const jed_write_opts *opts, unsigned *transmission);

/* 1 if `field` (a kept field of a map) has the identifier `id` ("G",
 * "N", "QV", ...), in any case */
int jed_field_is(const char *field, const char *id);

#ifdef __cplusplus
}
#endif

#endif /* FUSECRAFT_JEDWRITE_H */
