/**
 * @file test_job_queue.c
 * @brief Spécification exécutable de core/job_queue.c (comportement mono et multi-thread).
 */
#include <pthread.h>
#include <stdlib.h>

#include "core/job.h"
#include "core/job_queue.h"
#include "minitest.h"
#include "util/log.h"
#include "util/time_utils.h"

static job_queue_t *make_queue(size_t capacity, uint32_t quota, uint32_t aging_ms)
{
    job_queue_config_t cfg = {
        .capacity = capacity,
        .per_owner_quota = quota,
        .aging_threshold_ms = aging_ms,
    };
    return job_queue_create(&cfg);
}

static job_t *make_job(const char *owner, job_priority_t prio)
{
    return job_create(owner, "doc", 1, prio);
}

/* ---- Mono-thread --------------------------------------------------------- */

static void test_create_rejects_zero_capacity(void)
{
    job_queue_config_t cfg = {.capacity = 0};
    MT_ASSERT(job_queue_create(&cfg) == NULL);
    MT_ASSERT(job_queue_create(NULL) == NULL);
}

static void test_fifo_within_same_priority(void)
{
    job_queue_t *q = make_queue(8, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    job_t *b = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a != NULL && b != NULL);
    job_id_t ida = a->id, idb = b->id;
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, b, 0), PQ_OK);
    MT_ASSERT_EQ_INT(job_queue_size(q), 2);

    job_t *out = NULL;
    MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_OK);
    MT_ASSERT_EQ_INT(out->id, ida);
    job_destroy(out);
    MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_OK);
    MT_ASSERT_EQ_INT(out->id, idb);
    job_destroy(out);
    job_queue_destroy(q);
}

static void test_higher_priority_served_first(void)
{
    job_queue_t *q = make_queue(8, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *low = make_job("u", JOB_PRIORITY_LOW);
    job_t *norm = make_job("u", JOB_PRIORITY_NORMAL);
    job_t *high = make_job("u", JOB_PRIORITY_HIGH);
    MT_ASSERT(low && norm && high);
    job_id_t ids[3] = {high->id, norm->id, low->id};
    MT_ASSERT_STATUS(job_queue_push(q, low, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, norm, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, high, 0), PQ_OK);

    for (int i = 0; i < 3; ++i) {
        job_t *out = NULL;
        MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_OK);
        MT_ASSERT_EQ_INT(out->id, ids[i]);
        job_destroy(out);
    }
    job_queue_destroy(q);
}

static void test_push_sets_queued_state(void)
{
    job_queue_t *q = make_queue(2, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a != NULL);
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    job_snapshot_t snap[2];
    MT_ASSERT_EQ_INT(job_queue_snapshot(q, snap, 2), 1);
    MT_ASSERT_EQ_INT(snap[0].state, JOB_STATE_QUEUED);
    MT_ASSERT(snap[0].enqueued_at_ms != 0);
    job_queue_destroy(q); /* libère aussi le job restant */
}

static void test_try_push_on_full_queue(void)
{
    job_queue_t *q = make_queue(1, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    job_t *b = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a && b);
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, b, 0), PQ_ERR_QUEUE_FULL);
    job_destroy(b); /* push échoué : l'appelant reste propriétaire */
    job_queue_destroy(q);
}

static void test_timed_push_on_full_queue_times_out(void)
{
    job_queue_t *q = make_queue(1, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    job_t *b = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a && b);
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    uint64_t t0 = time_now_ms();
    MT_ASSERT_STATUS(job_queue_push(q, b, 100), PQ_ERR_TIMEOUT);
    uint64_t dt = time_now_ms() - t0;
    MT_ASSERT(dt >= 80 && dt < 1000);
    job_destroy(b);
    job_queue_destroy(q);
}

static void test_close_rejects_push_and_drains_pop(void)
{
    job_queue_t *q = make_queue(4, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    job_t *b = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a && b);
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    job_queue_close(q);
    job_queue_close(q); /* idempotent */
    MT_ASSERT(job_queue_is_closed(q));
    MT_ASSERT_STATUS(job_queue_push(q, b, 0), PQ_ERR_QUEUE_CLOSED);
    job_destroy(b);

    job_t *out = NULL;
    MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_OK); /* vidage */
    job_destroy(out);
    MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_ERR_QUEUE_CLOSED);
    job_queue_destroy(q);
}

static void test_remove_by_id(void)
{
    job_queue_t *q = make_queue(4, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_LOW);
    job_t *b = make_job("u", JOB_PRIORITY_HIGH);
    MT_ASSERT(a && b);
    job_id_t ida = a->id;
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, b, 0), PQ_OK);

    job_t *out = NULL;
    MT_ASSERT_STATUS(job_queue_remove(q, ida, &out), PQ_OK);
    MT_ASSERT(out != NULL && out->id == ida);
    MT_ASSERT(out->next == NULL);
    job_destroy(out);
    MT_ASSERT_EQ_INT(job_queue_size(q), 1);
    MT_ASSERT_STATUS(job_queue_remove(q, ida, &out), PQ_ERR_NOT_FOUND);
    job_queue_destroy(q);
}

static void test_per_owner_quota(void)
{
    job_queue_t *q = make_queue(8, 2, 0);
    MT_ASSERT(q != NULL);
    job_t *a1 = make_job("alice", JOB_PRIORITY_NORMAL);
    job_t *a2 = make_job("alice", JOB_PRIORITY_NORMAL);
    job_t *a3 = make_job("alice", JOB_PRIORITY_NORMAL);
    job_t *b1 = make_job("bob", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a1 && a2 && a3 && b1);
    MT_ASSERT_STATUS(job_queue_push(q, a1, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, a2, 0), PQ_OK);
    MT_ASSERT_STATUS(job_queue_push(q, a3, 0), PQ_ERR_QUOTA_EXCEEDED);
    job_destroy(a3);
    MT_ASSERT_STATUS(job_queue_push(q, b1, 0), PQ_OK);
    MT_ASSERT_EQ_INT(job_queue_count_by_owner(q, "alice"), 2);
    job_queue_destroy(q);
}

static void test_aging_promotes_starving_job(void)
{
    job_queue_t *q = make_queue(8, 0, 50);
    MT_ASSERT(q != NULL);
    job_t *low = make_job("u", JOB_PRIORITY_LOW);
    MT_ASSERT(low != NULL);
    job_id_t idlow = low->id;
    MT_ASSERT_STATUS(job_queue_push(q, low, 0), PQ_OK);
    time_sleep_ms(120); /* > 2 seuils : LOW -> NORMAL -> HIGH possible */
    job_t *norm = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(norm != NULL);
    MT_ASSERT_STATUS(job_queue_push(q, norm, 0), PQ_OK);

    job_t *out = NULL;
    MT_ASSERT_STATUS(job_queue_pop(q, &out, NULL, NULL), PQ_OK);
    MT_ASSERT_EQ_INT(out->id, idlow); /* 120 ms / 50 ms = 2 niveaux : LOW -> HIGH */
    MT_ASSERT_EQ_INT(out->priority, JOB_PRIORITY_HIGH);
    MT_ASSERT_EQ_INT(out->initial_priority, JOB_PRIORITY_LOW);
    job_destroy(out);
    job_queue_destroy(q);
}

static int g_handoff_calls = 0;
static job_id_t g_handoff_id = 0;

static void count_handoff(job_t *job, void *user_data)
{
    PQ_UNUSED(user_data);
    g_handoff_calls++;
    g_handoff_id = job->id;
}

static void test_pop_calls_handoff(void)
{
    job_queue_t *q = make_queue(2, 0, 0);
    MT_ASSERT(q != NULL);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    MT_ASSERT(a != NULL);
    job_id_t ida = a->id;
    MT_ASSERT_STATUS(job_queue_push(q, a, 0), PQ_OK);
    g_handoff_calls = 0;
    job_t *out = NULL;
    MT_ASSERT_STATUS(job_queue_pop(q, &out, count_handoff, NULL), PQ_OK);
    MT_ASSERT_EQ_INT(g_handoff_calls, 1);
    MT_ASSERT_EQ_INT(g_handoff_id, ida);
    job_destroy(out);
    job_queue_destroy(q);
}

/* ---- Multi-thread : blocage et réveil ------------------------------------ */

typedef struct pop_result {
    job_queue_t *queue;
    pq_status_t status;
    job_t *job;
} pop_result_t;

static void *blocking_pop(void *arg)
{
    pop_result_t *r = arg;
    r->status = job_queue_pop(r->queue, &r->job, NULL, NULL);
    return NULL;
}

static void test_close_wakes_blocked_consumer(void)
{
    job_queue_t *q = make_queue(2, 0, 0);
    MT_ASSERT(q != NULL);
    pop_result_t r = {.queue = q, .status = PQ_OK, .job = NULL};
    pthread_t th;
    MT_ASSERT(pthread_create(&th, NULL, blocking_pop, &r) == 0);
    time_sleep_ms(50); /* le consommateur est (très probablement) bloqué dans pop */
    job_queue_close(q);
    pthread_join(th, NULL); /* si close ne fait pas de broadcast : blocage ici */
    MT_ASSERT_STATUS(r.status, PQ_ERR_QUEUE_CLOSED);
    job_queue_destroy(q);
}

static void test_push_wakes_blocked_consumer(void)
{
    job_queue_t *q = make_queue(2, 0, 0);
    MT_ASSERT(q != NULL);
    pop_result_t r = {.queue = q, .status = PQ_ERR_NOT_IMPLEMENTED, .job = NULL};
    pthread_t th;
    MT_ASSERT(pthread_create(&th, NULL, blocking_pop, &r) == 0);
    time_sleep_ms(50);
    job_t *a = make_job("u", JOB_PRIORITY_NORMAL);
    if (a == NULL || job_queue_push(q, a, 0) != PQ_OK) {
        job_queue_close(q); /* débloquer le thread avant d'échouer */
        pthread_join(th, NULL);
        job_destroy(a);
        job_queue_destroy(q);
        MT_FAIL("push impossible");
    }
    pthread_join(th, NULL);
    MT_ASSERT_STATUS(r.status, PQ_OK);
    MT_ASSERT(r.job != NULL);
    job_destroy(r.job);
    job_queue_destroy(q);
}

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("core/job_queue");
    MT_RUN(test_create_rejects_zero_capacity);
    MT_RUN(test_fifo_within_same_priority);
    MT_RUN(test_higher_priority_served_first);
    MT_RUN(test_push_sets_queued_state);
    MT_RUN(test_try_push_on_full_queue);
    MT_RUN(test_timed_push_on_full_queue_times_out);
    MT_RUN(test_close_rejects_push_and_drains_pop);
    MT_RUN(test_remove_by_id);
    MT_RUN(test_per_owner_quota);
    MT_RUN(test_aging_promotes_starving_job);
    MT_RUN(test_pop_calls_handoff);
    MT_RUN(test_close_wakes_blocked_consumer);
    MT_RUN(test_push_wakes_blocked_consumer);

    log_shutdown();
    return MT_SUMMARY();
}
