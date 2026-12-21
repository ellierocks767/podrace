// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the limiter with no renderer, game sleep or display synchronization.
#include "hooks.c"

int main(void) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    ticks = frequency.QuadPart;
    pace();
    LONGLONG start = deadline - (ticks + 59) / 60;
    for (int i = 0; i < 120; ++i)
        pace();
    LONGLONG elapsed = now() - start;
    timeEndPeriod(1);
    printf("120 intervals in %.6f seconds\n", (double)elapsed / ticks);
    return elapsed < 2 * ticks;
}
