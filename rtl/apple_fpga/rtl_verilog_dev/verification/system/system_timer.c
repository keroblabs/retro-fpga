#include "types.h"
#if defined(UNIX)
//#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

#include "system_timer.h"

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

    QueryPerformanceCounter(&n_PerformanceEnd);

    uint64_t elapsedMicroseconds = (double)(n_PerformanceEnd.QuadPart - n_PerformanceStart.QuadPart) * 1e6 / n_PerformanceFreq.QuadPart;
    return elapsedMicroseconds;
}
#endif

void system_timer_init(void)
{
    if (is_init == TRUE)
    {
        return;
    }
	is_init = TRUE;

    #if defined(UNIX)
    //gettimeofday(&ms_start, NULL);    
    clock_gettime(CLOCK_MONOTONIC, &ms_start);
    #else

    QueryPerformanceFrequency(&n_PerformanceFreq);
    QueryPerformanceCounter(&n_PerformanceStart);
    #endif
}

uint64_t system_timer_get_us(void)
{
    if (is_init == FALSE)
    {
        return 0;
    }

    #if defined(UNIX)
    struct timespec ms_value;
    long int mtime, seconds, n_seconds;
    
    clock_gettime(CLOCK_MONOTONIC, &ms_value);
    
    seconds = (long int)ms_value.tv_sec - (long int)ms_start.tv_sec;
    n_seconds = (long int)ms_value.tv_nsec  - (long int)ms_start.tv_nsec ;
    mtime = (seconds * 1000000L) + n_seconds / 1000L;
    
    return (uint64_t)mtime;    
    #else
    return get_performance_counter();
    #endif
}

uint32_t system_timer_get_ms(void)
{
    uint32_t value_ms = (uint32_t)(system_timer_get_us() / 1000L);
    return value_ms;
}
