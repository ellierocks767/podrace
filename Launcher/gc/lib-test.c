// SPDX-License-Identifier: GPL-2.0-or-later
// Run the mod's memory and text routines on the build machine without a disc.
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

int main(void)
{
    char s[64];
    memset(s, '!', sizeof(s));
    CHECK(memcpy(s, "abc", 4) == s && strlen(s) == 3);
    CHECK(memmove(s + 1, s, 4) == s + 1 && strcmp(s, "aabc") == 0);
    CHECK(memmove(s, s + 1, 4) == s && memcmp(s, "abc", 4) == 0);
    CHECK(memchr(s, 'b', 3) == s + 1 && memchr(s, 'b', 1) == NULL);
    CHECK(strncpy(s, "x", 3) == s && !s[2] && strncmp(s, "xx", 1) == 0);
    CHECK(snprintf(NULL, 0, "%s", "test") == 4);
    CHECK(snprintf(s, 4, "%06d", -12) == 6 && !strcmp(s, "-00"));
    snprintf(s, sizeof(s), "%i %u %x %X %% %c %-4.2s!", -2147483647 - 1, 42u, 15u, 31u, 'Z', "abc");
    CHECK(!strcmp(s, "-2147483648 42 f 1F % Z ab  !"));
    snprintf(s, sizeof(s), "%u:%02u.%03u %.0f %07.2f %.1f %.1f", 1u, 2u, 3u, 9.75, -2.25, 3.25, 3.75);
    CHECK(!strcmp(s, "1:02.003 10 -002.25 3.2 3.8"));
    snprintf(s, sizeof(s), "%f %f %f", 0.0, 0.03125, -0.125);
    CHECK(!strcmp(s, "0.000000 0.031250 -0.125000"));
    return 0;
}
