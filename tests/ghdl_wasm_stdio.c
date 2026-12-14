/* SPDX-License-Identifier: BSD-2-Clause */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

void lincupl_stdio_putc(int, FILE *);
void lincupl_stdio_flush(FILE *);
void lincupl_stdio_close(FILE *);

int main(void)
{
    FILE *stream = tmpfile();
    assert(stream);
    lincupl_stdio_putc('x', stream);
    lincupl_stdio_putc(0, stream);
    lincupl_stdio_putc(255, stream);
    lincupl_stdio_flush(stream);
    assert(!ferror(stream));
    assert(ftell(stream) == 3);
    rewind(stream);
    assert(fgetc(stream) == 'x');
    assert(fgetc(stream) == 0);
    assert(fgetc(stream) == 255);
    assert(fgetc(stream) == EOF);
    lincupl_stdio_close(stream);
    lincupl_stdio_flush(NULL);
    puts("GHDL stdio bridge: passed");
    return 0;
}
