/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Values in a form body or query string.
 */
#pragma once

#include <stddef.h>

static inline int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Decodes the value at v, up to the next & (%xx, and + for a space). Returns its
 * length, or -1 with out empty: a broken or cut %xx, a zero byte, or a value that
 * does not fit. */
static inline int form_value(const char *v, char *out, size_t len)
{
    size_t n = 0;
    for (; *v && *v != '&'; v++)
    {
        int c = *v == '+' ? ' ' : *v;
        if (*v == '%')
        {
            int high = hex_digit(v[1]), low = high < 0 ? -1 : hex_digit(v[2]);
            c = low < 0 ? 0 : high << 4 | low;
            v += 2;
        }
        if (!c || n + 1 >= len)
        {
            out[0] = 0;
            return -1;
        }
        out[n++] = (char)c;
    }
    out[n] = 0;
    return (int)n;
}
