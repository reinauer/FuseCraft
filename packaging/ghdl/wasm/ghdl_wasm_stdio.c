/* SPDX-License-Identifier: BSD-2-Clause */
#include <stdio.h>

/* Ada procedures require void return types in WebAssembly's typed calls. */
void lincupl_stdio_putc(int c, FILE *stream)
{
    (void)fputc(c, stream);
}

void lincupl_stdio_flush(FILE *stream)
{
    (void)fflush(stream);
}

void lincupl_stdio_close(FILE *stream)
{
    (void)fclose(stream);
}
