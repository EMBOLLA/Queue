/**
 * @file time_utils.c
 * @brief Implémentation des utilitaires de temps (fournie, infra).
 */
#include "util/time_utils.h"

#include <errno.h>
#include <pthread.h> /* MinGW : expose clock_gettime / nanosleep (pthread_time.h) */
#include <stdio.h>
#include <time.h>

static uint64_t timespec_to_ms(const struct timespec *ts)
{
    return (uint64_t)ts->tv_sec * 1000u + (uint64_t)ts->tv_nsec / 1000000u;
}

uint64_t time_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return timespec_to_ms(&ts);
}

uint64_t time_now_realtime_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return timespec_to_ms(&ts);
}

void time_deadline_from_now(struct timespec *out, uint64_t delay_ms)
{
    if (out == NULL) {
        return;
    }
    clock_gettime(CLOCK_REALTIME, out);
    out->tv_sec += (time_t)(delay_ms / 1000u);
    out->tv_nsec += (long)((delay_ms % 1000u) * 1000000u);
    if (out->tv_nsec >= 1000000000L) {
        out->tv_sec += 1;
        out->tv_nsec -= 1000000000L;
    }
}

void time_sleep_ms(uint64_t ms)
{
    struct timespec req = {
        .tv_sec = (time_t)(ms / 1000u),
        .tv_nsec = (long)((ms % 1000u) * 1000000u),
    };
    struct timespec rem;
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) {
        req = rem;
    }
}

/* localtime() n'est pas thread-safe (buffer statique) : variante réentrante. */
static void local_tm(time_t t, struct tm *out)
{
#ifdef _WIN32
    localtime_s(out, &t);
#else
    localtime_r(&t, out);
#endif
}

size_t time_format_timestamp(uint64_t realtime_ms, char *buf, size_t size)
{
    if (buf == NULL || size == 0) {
        return 0;
    }
    struct tm tm;
    local_tm((time_t)(realtime_ms / 1000u), &tm);
    int n = snprintf(buf, size, "%04d-%02d-%02d %02d:%02d:%02d.%03u", tm.tm_year + 1900,
                     tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                     (unsigned)(realtime_ms % 1000u));
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return (size_t)n < size ? (size_t)n : size - 1;
}

size_t time_format_clock(uint64_t realtime_ms, char *buf, size_t size)
{
    if (buf == NULL || size == 0) {
        return 0;
    }
    struct tm tm;
    local_tm((time_t)(realtime_ms / 1000u), &tm);
    int n = snprintf(buf, size, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return (size_t)n < size ? (size_t)n : size - 1;
}

size_t time_format_duration(uint64_t duration_ms, char *buf, size_t size)
{
    if (buf == NULL || size == 0) {
        return 0;
    }
    int n;
    if (duration_ms < 1000u) {
        n = snprintf(buf, size, "%u ms", (unsigned)duration_ms);
    } else if (duration_ms < 60000u) {
        n = snprintf(buf, size, "%.1f s", (double)duration_ms / 1000.0);
    } else {
        uint64_t s = duration_ms / 1000u;
        n = snprintf(buf, size, "%u min %02u s", (unsigned)(s / 60u), (unsigned)(s % 60u));
    }
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return (size_t)n < size ? (size_t)n : size - 1;
}
