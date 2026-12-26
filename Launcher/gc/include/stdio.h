// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stddef.h>

// %d %i %u %x %X %c %s %f and %%, with a width, a precision, `-` and `0`.
__attribute__((format(printf, 3, 4))) int snprintf(char *restrict to, size_t size, const char *restrict format, ...);
