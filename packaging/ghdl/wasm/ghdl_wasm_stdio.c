/* SPDX-License-Identifier: BSD-2-Clause */
#include <stdio.h>

/* Ada procedures require void return types in WebAssembly's typed calls. */
void fusecraft_stdio_putc(int c, FILE *stream)
{
    (void)fputc(c, stream);
}

void fusecraft_stdio_flush(FILE *stream)
{
    (void)fflush(stream);
}

void fusecraft_stdio_close(FILE *stream)
{
    (void)fclose(stream);
}
