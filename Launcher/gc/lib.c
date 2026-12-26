// SPDX-License-Identifier: GPL-2.0-or-later
// Freestanding C for mod.h. The linker drops each function the mod doesn't use.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void *memcpy(void *restrict to, const void *restrict from, size_t size)
{
    unsigned char *out = to;
    const unsigned char *in = from;
    while (size--)
        *out++ = *in++;
    return to;
}

void *memmove(void *to, const void *from, size_t size)
{
    unsigned char *out = to;
    const unsigned char *in = from;
    if ((uintptr_t)out < (uintptr_t)in) {
        for (size_t i = 0; i < size; ++i)
            out[i] = in[i];
    } else {
        while (size) {
            --size;
            out[size] = in[size];
        }
    }
    return to;
}

void *memset(void *to, int value, size_t size)
{
    unsigned char *out = to;
    while (size--)
        *out++ = value;
    return to;
}

int memcmp(const void *a, const void *b, size_t size)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < size; ++i)
        if (x[i] != y[i])
            return x[i] - y[i];
    return 0;
}

void *memchr(const void *in, int value, size_t size)
{
    const unsigned char *p = in;
    for (size_t i = 0; i < size; ++i)
        if (p[i] == (unsigned char)value)
            return (void *)(p + i);
    return NULL;
}

size_t strlen(const char *text)
{
    const char *end = text;
    while (*end)
        ++end;
    return end - text;
}

int strncmp(const char *a, const char *b, size_t most)
{
    for (size_t i = 0; i < most; ++i)
        if (!a[i] || a[i] != b[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
    return 0;
}

int strcmp(const char *a, const char *b)
{
    return strncmp(a, b, SIZE_MAX);
}

char *strncpy(char *restrict to, const char *restrict from, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        to[i] = *from ? *from++ : 0;
    return to;
}

typedef struct {
    char *out;
    size_t size, count;
} Buffer;

static void put(Buffer *b, char c)
{
    if (b->count + 1 < b->size)
        b->out[b->count] = c;
    ++b->count;
}

static int number(const char *restrict *p)
{
    int n = 0;
    while (**p >= '0' && **p <= '9') {
        if (n < 10000)
            n = n * 10 + **p - '0';
        ++*p;
    }
    return n;
}

// Multiply decimal digits by two or five, carrying from right to left.
static char *multiply(char *start, char *end, int factor, int carry)
{
    while (end > start) {
        int v = (*--end - '0') * factor + carry;
        *end = '0' + v % 10;
        carry = v / 10;
    }
    if (carry)
        *--start = '0' + carry;
    return start;
}

// Take the binary digits of a double, then scale the result by a power of two.
// Dividing by two means multiplying by five and moving the point one place.
static char *decimal(char *point, double value, int precision)
{
    char *end = point + 1075, *start = end;
    *--start = '0';
    int scale = 0;
    while (value >= 2) {
        value *= 0.5;
        ++scale;
    }
    while (value) {
        int bit = value >= 1;
        start = multiply(start, end, 2, bit);
        value = (value - bit) * 2;
        if (value)
            --scale;
    }
    for (int i = 0; i < scale; ++i)
        start = multiply(start, end, 2, 0);
    for (int i = 0; i > scale; --i)
        start = multiply(start, end, 5, 0);
    char *split = end + (scale < 0 ? scale : 0);
    while (start >= split)
        *--start = '0';
    int whole = split - start;
    int fraction = end - split;
    int up = 0;
    if (fraction > precision) {
        char *next = split + precision;
        up = *next > '5';
        if (*next == '5') {
            up = next[-1] & 1;
            while (++next < end)
                up |= *next != '0';
        }
        fraction = precision;
    }
    memmove(point - whole, start, whole + fraction);
    start = point - whole;
    memset(point + fraction, '0', precision - fraction);
    if (up)
        start = multiply(start, point + precision, 1, 1);
    if (precision) {
        memmove(point + 1, point, precision);
        *point = '.';
    }
    return start;
}

int snprintf(char *restrict to, size_t size, const char *restrict format, ...)
{
    Buffer b = {to, size, 0};
    va_list args;
    va_start(args, format);
    while (*format) {
        if (*format != '%') {
            put(&b, *format++);
            continue;
        }
        ++format;
        int left = 0, zero = 0;
        while (*format == '-' || *format == '0') {
            left |= *format == '-';
            zero |= *format++ == '0';
        }
        int width = number(&format), precision = -1;
        if (*format == '.') {
            ++format;
            precision = number(&format);
        }
        if (!*format)
            break;
        char type = *format++;
        char buf[1400], *point = buf + 310, *digits = point;
        const char *text = digits;
        int length = 0, negative = 0, zeros = 0, trailing = 0;
        if (type == 's') {
            text = va_arg(args, const char *);
            while (length != precision && text[length])
                ++length;
        } else if (type == 'f') {
            double value = va_arg(args, double);
            negative = __builtin_signbit(value) != 0;
            if (!__builtin_isfinite(value)) {
                text = __builtin_isnan(value) ? "nan" : "inf";
                length = 3;
                zero = 0;
            } else {
                if (precision < 0)
                    precision = 6;
                if (precision > 1074) {
                    trailing = precision - 1074;
                    precision = 1074;
                }
                text = decimal(point, __builtin_fabs(value), precision);
                length = point - text + precision + (precision != 0);
            }
        } else if (type == 'd' || type == 'i' || type == 'u' || type == 'x' || type == 'X') {
            unsigned value;
            if (type == 'd' || type == 'i') {
                int n = va_arg(args, int);
                negative = n < 0;
                value = negative ? 0u - (unsigned)n : (unsigned)n;
            } else {
                value = va_arg(args, unsigned);
            }
            unsigned base = type == 'x' || type == 'X' ? 16 : 10;
            const char *alphabet = type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            if (value || precision != 0) {
                do {
                    *--digits = alphabet[value % base];
                    value /= base;
                } while (value);
            }
            text = digits;
            length = point - digits;
            zeros = precision > length ? precision - length : 0;
            if (precision >= 0)
                zero = 0;
        } else {
            *digits = type == 'c' ? va_arg(args, int) : type;
            length = 1;
        }
        int pad = width - length - negative - zeros - trailing;
        if (!left && !zero)
            while (pad-- > 0)
                put(&b, ' ');
        if (negative)
            put(&b, '-');
        if (!left && zero)
            zeros += pad > 0 ? pad : 0;
        while (zeros-- > 0)
            put(&b, '0');
        for (int i = 0; i < length; ++i)
            put(&b, text[i]);
        while (trailing-- > 0)
            put(&b, '0');
        if (left)
            while (pad-- > 0)
                put(&b, ' ');
    }
    va_end(args);
    if (size)
        to[b.count < size ? b.count : size - 1] = 0;
    return b.count;
}
