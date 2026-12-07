/* SPDX-License-Identifier: MPL-2.0 */
/* K-GLITCH for MPC: the two C23 entry points glibc 2.38's headers send strtoul and sscanf to (from C++ and the
 * static libstdc++), answered here, in the plugin, by the C99 ones: the .so then runs on an older glibc. Built as
 * C99 (no _GNU_SOURCE), so the calls below are the classic ones. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define HIDDEN __attribute__((visibility("hidden")))

HIDDEN unsigned long __isoc23_strtoul(const char *s, char **end, int base) { return strtoul(s, end, base); }
HIDDEN long __isoc23_strtol(const char *s, char **end, int base) { return strtol(s, end, base); }
HIDDEN unsigned long long __isoc23_strtoull(const char *s, char **end, int base) { return strtoull(s, end, base); }
HIDDEN long long __isoc23_strtoll(const char *s, char **end, int base) { return strtoll(s, end, base); }

HIDDEN int __isoc23_sscanf(const char *s, const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    int r = vsscanf(s, fmt, a);
    va_end(a);
    return r;
}

HIDDEN int __isoc23_vsscanf(const char *s, const char *fmt, va_list a) { return vsscanf(s, fmt, a); }
