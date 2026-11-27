/**
 * @file test_util.c
 * @brief Tests de l'infrastructure fournie (doivent passer dès le départ).
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "minitest.h"
#include "util/common.h"
#include "util/config.h"
#include "util/log.h"
#include "util/log_ring.h"
#include "util/rng.h"
#include "util/time_utils.h"

/* ------------------------------------------------------------------------- */

static void test_strlcpy_truncates_and_terminates(void)
{
    char buf[6];
    MT_ASSERT(pq_strlcpy(buf, sizeof buf, "abc"));
    MT_ASSERT_EQ_STR(buf, "abc");
    MT_ASSERT(!pq_strlcpy(buf, sizeof buf, "abcdefgh"));
    MT_ASSERT_EQ_STR(buf, "abcde");
    MT_ASSERT(pq_strlcpy(buf, sizeof buf, NULL));
    MT_ASSERT_EQ_STR(buf, "");
}

static void test_status_str_covers_all_codes(void)
{
    for (int s = 0; s < PQ_STATUS_COUNT; ++s) {
        MT_ASSERT(strcmp(pq_status_str((pq_status_t)s), "statut inconnu") != 0);
    }
    MT_ASSERT_EQ_STR(pq_status_str(PQ_STATUS_COUNT), "statut inconnu");
}

static void test_rng_range_stays_in_bounds(void)
{
    rng_t rng;
    rng_seed(&rng, 42);
    for (int i = 0; i < 100000; ++i) {
        uint32_t v = rng_range(&rng, 3, 7);
        MT_ASSERT(v >= 3 && v <= 7);
    }
    MT_ASSERT_EQ_INT(rng_range(&rng, 9, 9), 9);
    MT_ASSERT_EQ_INT(rng_range(&rng, 9, 2), 9);
}

static void test_rng_same_seed_same_sequence(void)
{
    rng_t a, b;
    rng_seed(&a, 1234);
    rng_seed(&b, 1234);
    for (int i = 0; i < 1000; ++i) {
        MT_ASSERT_EQ_INT(rng_next(&a), rng_next(&b));
    }
}

static void test_deadline_normalizes_nanoseconds(void)
{
    for (uint64_t delay = 0; delay < 3000; delay += 7) {
        struct timespec ts;
        time_deadline_from_now(&ts, delay);
        MT_ASSERT(ts.tv_nsec >= 0 && ts.tv_nsec < 1000000000L);
    }
}

static void test_monotonic_clock_advances(void)
{
    uint64_t t0 = time_now_ms();
    time_sleep_ms(30);
    uint64_t dt = time_now_ms() - t0;
    MT_ASSERT(dt >= 25); /* marge : granularité du timer Windows ~15 ms */
}

static void test_log_level_parsing(void)
{
    log_level_t lvl = LOG_LEVEL_INFO;
    MT_ASSERT(log_level_from_str("debug", &lvl));
    MT_ASSERT_EQ_INT(lvl, LOG_LEVEL_DEBUG);
    MT_ASSERT(log_level_from_str("WARN", &lvl));
    MT_ASSERT_EQ_INT(lvl, LOG_LEVEL_WARN);
    MT_ASSERT(!log_level_from_str("verbose", &lvl));
    MT_ASSERT(!log_level_from_str("warning", &lvl));
    MT_ASSERT_EQ_INT(lvl, LOG_LEVEL_WARN);
}

static void test_config_parse_and_validate(void)
{
    pq_config_t cfg;
    config_set_defaults(&cfg);
    MT_ASSERT_STATUS(config_validate(&cfg), PQ_OK);

    char *argv[] = {"printq", "--printers", "5", "-c", "2", "--shutdown", "abort",
                    "--headless", "--no-log-file", NULL};
    MT_ASSERT_STATUS(config_parse_args(&cfg, 9, argv), PQ_OK);
    MT_ASSERT_EQ_INT(cfg.printer_count, 5);
    MT_ASSERT_EQ_INT(cfg.client_count, 2);
    MT_ASSERT_EQ_INT(cfg.shutdown_mode, PQ_SHUTDOWN_ABORT);
    MT_ASSERT(cfg.headless);
    MT_ASSERT_EQ_STR(cfg.log_file, "");

    cfg.min_pages = 10;
    cfg.max_pages = 2;
    MT_ASSERT_STATUS(config_validate(&cfg), PQ_ERR_INVALID_ARG);
}

/* ---- log_ring ------------------------------------------------------------ */

static void test_log_ring_fifo_order(void)
{
    log_ring_t *ring = log_ring_create(4);
    MT_ASSERT(ring != NULL);
    log_ring_push(ring, LOG_LEVEL_INFO, "a");
    log_ring_push(ring, LOG_LEVEL_WARN, "b");
    log_ring_entry_t out[4];
    size_t n = log_ring_drain(ring, out, 4);
    MT_ASSERT_EQ_INT(n, 2);
    MT_ASSERT_EQ_STR(out[0].text, "a");
    MT_ASSERT_EQ_STR(out[1].text, "b");
    MT_ASSERT_EQ_INT(out[1].level, LOG_LEVEL_WARN);
    MT_ASSERT_EQ_INT(log_ring_size(ring), 0);
    log_ring_destroy(ring);
}

static void test_log_ring_overwrites_oldest_when_full(void)
{
    log_ring_t *ring = log_ring_create(3);
    MT_ASSERT(ring != NULL);
    const char *lines[] = {"1", "2", "3", "4", "5"};
    for (size_t i = 0; i < 5; ++i) {
        log_ring_push(ring, LOG_LEVEL_INFO, lines[i]);
    }
    MT_ASSERT_EQ_INT(log_ring_dropped(ring), 2);
    log_ring_entry_t out[3];
    MT_ASSERT_EQ_INT(log_ring_drain(ring, out, 3), 3);
    MT_ASSERT_EQ_STR(out[0].text, "3");
    MT_ASSERT_EQ_STR(out[2].text, "5");
    log_ring_destroy(ring);
}

#define RING_PRODUCERS 4
#define RING_LINES_PER_PRODUCER 20000

static void *ring_producer(void *arg)
{
    log_ring_t *ring = arg;
    for (int i = 0; i < RING_LINES_PER_PRODUCER; ++i) {
        log_ring_push(ring, LOG_LEVEL_DEBUG, "ligne");
    }
    return NULL;
}

/** Aucune ligne ne disparaît sans être comptée : drained + dropped == produced. */
static void test_log_ring_concurrent_accounting(void)
{
    log_ring_t *ring = log_ring_create(256);
    MT_ASSERT(ring != NULL);
    pthread_t threads[RING_PRODUCERS];
    for (int i = 0; i < RING_PRODUCERS; ++i) {
        MT_ASSERT(pthread_create(&threads[i], NULL, ring_producer, ring) == 0);
    }
    uint64_t drained = 0;
    log_ring_entry_t batch[64];
    for (int round = 0; round < 2000; ++round) {
        drained += log_ring_drain(ring, batch, 64);
    }
    for (int i = 0; i < RING_PRODUCERS; ++i) {
        pthread_join(threads[i], NULL);
    }
    size_t n;
    while ((n = log_ring_drain(ring, batch, 64)) > 0) {
        drained += n;
    }
    MT_ASSERT_EQ_INT(drained + log_ring_dropped(ring),
                     (uint64_t)RING_PRODUCERS * RING_LINES_PER_PRODUCER);
    log_ring_destroy(ring);
}

/* ------------------------------------------------------------------------- */

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("util (infrastructure fournie)");
    MT_RUN(test_strlcpy_truncates_and_terminates);
    MT_RUN(test_status_str_covers_all_codes);
    MT_RUN(test_rng_range_stays_in_bounds);
    MT_RUN(test_rng_same_seed_same_sequence);
    MT_RUN(test_deadline_normalizes_nanoseconds);
    MT_RUN(test_monotonic_clock_advances);
    MT_RUN(test_log_level_parsing);
    MT_RUN(test_config_parse_and_validate);
    MT_RUN(test_log_ring_fifo_order);
    MT_RUN(test_log_ring_overwrites_oldest_when_full);
    MT_RUN(test_log_ring_concurrent_accounting);

    log_shutdown();
    return MT_SUMMARY();
}
