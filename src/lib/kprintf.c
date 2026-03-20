#include "zen/kernel.h"
#include <stdio.h>
#include <stdarg.h>

void kprintf(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "[ZEN] ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
