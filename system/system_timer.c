#include "system_timer.h"
#if defined(UNIX)
#include <time.h>
#else
#include <windows.h>
#endif

///////////////////////////////////////////////////////////////////////////

#if defined(UNIX)
static struct timespec ms_start;
#else
static LARGE_INTEGER n_PerformanceFreq, n_PerformanceStart;
#endif

static bool_t is_init = FALSE;

///////////////////////////////////////////////////////////////////////////

#if !defined(UNIX)
static uint64_t get_performance_counter(void)
{
    LARGE_INTEGER n_PerformanceEnd;

    if (!QueryPerformanceCounter(&n_PerformanceEnd))
    {
        fprintf(stderr, "QueryPerformanceCounter failed: %lu\n", GetLastError());
        abort();
    }

    uint64_t elapsedMicroseconds = (double)(n_PerformanceEnd.QuadPart - n_PerformanceStart.QuadPart) * 1e6 / n_PerformanceFreq.QuadPart;
    return elapsedMicroseconds;
}
#endif

bool_t system_timer_init(void)
{
    if (is_init == TRUE)
    {
        return TRUE;
    }

    #if defined(UNIX)
    if (clock_gettime(CLOCK_MONOTONIC, &ms_start) != 0)
    {
        perror("clock_gettime(CLOCK_MONOTONIC)");
        return FALSE;
    }
    #else
    if (!QueryPerformanceFrequency(&n_PerformanceFreq) ||
        !QueryPerformanceCounter(&n_PerformanceStart))
    {
        fprintf(stderr, "Performance counter initialization failed: %lu\n", GetLastError());
        return FALSE;
    }
    #endif
    is_init = TRUE;
    return TRUE;
}

uint64_t system_timer_get_us(void)
{
    if (is_init == FALSE)
    {
        return 0;
    }

    #if defined(UNIX)
    struct timespec ms_value;
    if (clock_gettime(CLOCK_MONOTONIC, &ms_value) != 0)
    {
        perror("clock_gettime(CLOCK_MONOTONIC)");
        abort();
    }

    int64_t seconds = (int64_t)ms_value.tv_sec - (int64_t)ms_start.tv_sec;
    int64_t nanoseconds = ms_value.tv_nsec - ms_start.tv_nsec;
    if (nanoseconds < 0)
    {
        seconds--;
        nanoseconds += 1000000000;
    }
    return (uint64_t)seconds * 1000000u + (uint64_t)nanoseconds / 1000u;
    #else
    return get_performance_counter();
    #endif
}

uint32_t system_timer_get_ms(void)
{
    uint32_t value_ms = (uint32_t)(system_timer_get_us() / 1000L);
    return value_ms;
}

uint64_t system_timer_deadline_after_ms(uint32_t delay_ms)
{
    return system_timer_get_us() + (uint64_t)delay_ms * 1000u;
}

bool_t system_timer_deadline_reached(uint64_t deadline_us)
{
    return deadline_us != SYSTEM_TIMER_DISARMED && system_timer_get_us() >= deadline_us;
}
