/**
 * @file test_job.c
 * @brief Spécification exécutable de core/job.c.
 */
#include <pthread.h>
#include <stdlib.h>

#include "core/job.h"
#include "minitest.h"
#include "util/log.h"

static void test_create_initializes_fields(void)
{
    job_t *job = job_create("alice", "rapport.pdf", 12, JOB_PRIORITY_HIGH);
    MT_ASSERT(job != NULL);
    MT_ASSERT(job->id != JOB_ID_INVALID);
    MT_ASSERT_EQ_STR(job->owner, "alice");
    MT_ASSERT_EQ_STR(job->title, "rapport.pdf");
    MT_ASSERT_EQ_INT(job->pages, 12);
    MT_ASSERT_EQ_INT(job->priority, JOB_PRIORITY_HIGH);
    MT_ASSERT_EQ_INT(job->initial_priority, JOB_PRIORITY_HIGH);
    MT_ASSERT_EQ_INT(job->state, JOB_STATE_CREATED);
    MT_ASSERT_EQ_INT(job->printer_id, -1);
    MT_ASSERT_EQ_INT(job->pages_printed, 0);
    MT_ASSERT(job->next == NULL);
    MT_ASSERT(!job_is_cancel_requested(job));
    job_destroy(job);
}

static void test_create_rejects_invalid_arguments(void)
{
    MT_ASSERT(job_create(NULL, "x", 1, JOB_PRIORITY_NORMAL) == NULL);
    MT_ASSERT(job_create("a", NULL, 1, JOB_PRIORITY_NORMAL) == NULL);
    MT_ASSERT(job_create("a", "x", 0, JOB_PRIORITY_NORMAL) == NULL);
    MT_ASSERT(job_create("a", "x", 1, JOB_PRIORITY_COUNT) == NULL);
}

static void test_ids_are_increasing(void)
{
    job_t *a = job_create("a", "x", 1, JOB_PRIORITY_NORMAL);
    job_t *b = job_create("a", "y", 1, JOB_PRIORITY_NORMAL);
    MT_ASSERT(a != NULL && b != NULL);
    MT_ASSERT(b->id > a->id);
    job_destroy(a);
    job_destroy(b);
}

static void test_cancel_flag(void)
{
    job_t *job = job_create("a", "x", 1, JOB_PRIORITY_LOW);
    MT_ASSERT(job != NULL);
    job_request_cancel(job);
    MT_ASSERT(job_is_cancel_requested(job));
    job_snapshot_t snap;
    job_to_snapshot(job, &snap);
    MT_ASSERT(snap.cancel_requested);
    MT_ASSERT_EQ_INT(snap.id, job->id);
    job_destroy(job);
}

static void test_terminal_states(void)
{
    MT_ASSERT(!job_state_is_terminal(JOB_STATE_CREATED));
    MT_ASSERT(!job_state_is_terminal(JOB_STATE_QUEUED));
    MT_ASSERT(!job_state_is_terminal(JOB_STATE_PRINTING));
    MT_ASSERT(job_state_is_terminal(JOB_STATE_DONE));
    MT_ASSERT(job_state_is_terminal(JOB_STATE_CANCELLED));
    MT_ASSERT(job_state_is_terminal(JOB_STATE_FAILED));
}

/* ---- Unicité des ids sous concurrence ------------------------------------ */

#define ID_THREADS 8
#define ID_PER_THREAD 2000

static job_id_t g_ids[ID_THREADS * ID_PER_THREAD];

static void *create_many(void *arg)
{
    size_t base = (size_t)(uintptr_t)arg * ID_PER_THREAD;
    for (size_t i = 0; i < ID_PER_THREAD; ++i) {
        job_t *job = job_create("t", "x", 1, JOB_PRIORITY_NORMAL);
        g_ids[base + i] = job != NULL ? job->id : JOB_ID_INVALID;
        job_destroy(job);
    }
    return NULL;
}

static int cmp_id(const void *a, const void *b)
{
    job_id_t x = *(const job_id_t *)a, y = *(const job_id_t *)b;
    return (x > y) - (x < y);
}

/** Si le compteur n'est pas atomique, ce test finit par trouver des doublons. */
static void test_ids_unique_across_threads(void)
{
    pthread_t threads[ID_THREADS];
    for (uintptr_t t = 0; t < ID_THREADS; ++t) {
        MT_ASSERT(pthread_create(&threads[t], NULL, create_many, (void *)t) == 0);
    }
    for (int t = 0; t < ID_THREADS; ++t) {
        pthread_join(threads[t], NULL);
    }
    qsort(g_ids, PQ_ARRAY_LEN(g_ids), sizeof g_ids[0], cmp_id);
    MT_ASSERT(g_ids[0] != JOB_ID_INVALID);
    for (size_t i = 1; i < PQ_ARRAY_LEN(g_ids); ++i) {
        if (g_ids[i] == g_ids[i - 1]) {
            MT_FAIL("id %llu attribué deux fois", (unsigned long long)g_ids[i]);
        }
    }
}

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("core/job");
    MT_RUN(test_create_initializes_fields);
    MT_RUN(test_create_rejects_invalid_arguments);
    MT_RUN(test_ids_are_increasing);
    MT_RUN(test_cancel_flag);
    MT_RUN(test_terminal_states);
    MT_RUN(test_ids_unique_across_threads);

    log_shutdown();
    return MT_SUMMARY();
}
