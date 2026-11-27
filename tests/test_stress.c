/**
 * @file test_stress.c
 * @brief Test de stress de la file : P producteurs x C consommateurs, file minuscule.
 *
 * Objectif : PROUVER l'absence de course sur la file :
 *  - aucun job perdu    : nombre de jobs consommés == nombre de jobs produits ;
 *  - aucun job dupliqué : chaque id consommé une seule fois ;
 *  - aucun interblocage : le test se termine (sinon il pend -> échec visible).
 * Une capacité de 4 avec 8 producteurs force le blocage sur not_full en
 * permanence : c'est précisément là que se cachent les bugs (if au lieu de
 * while, signal oublié, réveil perdu).
 *
 * À lancer aussi sous ThreadSanitizer / Helgrind (Linux/WSL) :
 *   make tsan        make helgrind
 */
#include <pthread.h>
#include <stdlib.h>

#include "core/job.h"
#include "core/job_queue.h"
#include "minitest.h"
#include "util/log.h"
#include "util/time_utils.h"

#define PRODUCERS 8
#define CONSUMERS 4
#define JOBS_PER_PRODUCER 2500
#define TOTAL_JOBS (PRODUCERS * JOBS_PER_PRODUCER)
#define QUEUE_CAPACITY 4

typedef struct producer_ctx {
    job_queue_t *queue;
    int index;
    int pushed;     /**< Relu après join (pas de partage pendant l'exécution). */
    int errors;
} producer_ctx_t;

typedef struct consumer_ctx {
    job_queue_t *queue;
    job_id_t *ids;  /**< Tableau privé du consommateur (taille TOTAL_JOBS). */
    int count;
} consumer_ctx_t;

static void *producer_main(void *arg)
{
    producer_ctx_t *ctx = arg;
    static const job_priority_t PRIOS[] = {JOB_PRIORITY_HIGH, JOB_PRIORITY_NORMAL,
                                           JOB_PRIORITY_LOW};
    for (int i = 0; i < JOBS_PER_PRODUCER; ++i) {
        job_t *job = job_create("stress", "doc", 1, PRIOS[(ctx->index + i) % 3]);
        if (job == NULL) {
            ctx->errors++;
            continue;
        }
        if (job_queue_push(ctx->queue, job, PQ_WAIT_FOREVER) != PQ_OK) {
            job_destroy(job);
            ctx->errors++;
            continue;
        }
        ctx->pushed++;
    }
    return NULL;
}

static void *consumer_main(void *arg)
{
    consumer_ctx_t *ctx = arg;
    job_t *job = NULL;
    while (job_queue_pop(ctx->queue, &job, NULL, NULL) == PQ_OK) {
        if (ctx->count < TOTAL_JOBS) {
            ctx->ids[ctx->count] = job->id;
        }
        ctx->count++;
        job_destroy(job);
    }
    return NULL;
}

static int cmp_id(const void *a, const void *b)
{
    job_id_t x = *(const job_id_t *)a, y = *(const job_id_t *)b;
    return (x > y) - (x < y);
}

static void test_no_lost_no_duplicate_jobs(void)
{
    job_queue_config_t cfg = {.capacity = QUEUE_CAPACITY};
    job_queue_t *q = job_queue_create(&cfg);
    MT_ASSERT(q != NULL);

    producer_ctx_t prod[PRODUCERS];
    consumer_ctx_t cons[CONSUMERS];
    pthread_t prod_th[PRODUCERS], cons_th[CONSUMERS];

    for (int i = 0; i < CONSUMERS; ++i) {
        cons[i] = (consumer_ctx_t){.queue = q, .ids = calloc(TOTAL_JOBS, sizeof(job_id_t))};
        MT_ASSERT(cons[i].ids != NULL);
        MT_ASSERT(pthread_create(&cons_th[i], NULL, consumer_main, &cons[i]) == 0);
    }
    uint64_t t0 = time_now_ms();
    for (int i = 0; i < PRODUCERS; ++i) {
        prod[i] = (producer_ctx_t){.queue = q, .index = i};
        MT_ASSERT(pthread_create(&prod_th[i], NULL, producer_main, &prod[i]) == 0);
    }

    /* Fin de production -> fermeture -> les consommateurs vident puis sortent. */
    int pushed = 0, errors = 0;
    for (int i = 0; i < PRODUCERS; ++i) {
        pthread_join(prod_th[i], NULL);
        pushed += prod[i].pushed;
        errors += prod[i].errors;
    }
    job_queue_close(q);
    int consumed = 0;
    for (int i = 0; i < CONSUMERS; ++i) {
        pthread_join(cons_th[i], NULL);
        consumed += cons[i].count;
    }
    uint64_t dt = time_now_ms() - t0;
    printf("    %d jobs, %d producteurs, %d consommateurs, capacité %d : %llu ms\n", TOTAL_JOBS,
           PRODUCERS, CONSUMERS, QUEUE_CAPACITY, (unsigned long long)dt);

    /* Fusion + tri des ids consommés pour détecter les doublons. */
    job_id_t *all = calloc(TOTAL_JOBS, sizeof(job_id_t));
    MT_ASSERT(all != NULL);
    int n = 0;
    for (int i = 0; i < CONSUMERS; ++i) {
        for (int k = 0; k < cons[i].count && n < TOTAL_JOBS; ++k) {
            all[n++] = cons[i].ids[k];
        }
        free(cons[i].ids);
    }
    job_queue_destroy(q);

    MT_ASSERT_EQ_INT(errors, 0);
    MT_ASSERT_EQ_INT(pushed, TOTAL_JOBS);
    MT_ASSERT_EQ_INT(consumed, TOTAL_JOBS);
    qsort(all, (size_t)n, sizeof(job_id_t), cmp_id);
    job_id_t duplicate = JOB_ID_INVALID;
    for (int i = 1; i < n && duplicate == JOB_ID_INVALID; ++i) {
        if (all[i] == all[i - 1]) {
            duplicate = all[i];
        }
    }
    free(all);
    if (duplicate != JOB_ID_INVALID) {
        MT_FAIL("job #%llu consommé deux fois", (unsigned long long)duplicate);
    }
}

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("stress job_queue (producteurs x consommateurs)");
    MT_RUN(test_no_lost_no_duplicate_jobs);

    log_shutdown();
    return MT_SUMMARY();
}
