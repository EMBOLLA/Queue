/**
 * @file stats.c
 * @brief Métriques globales (À IMPLÉMENTER).
 *
 * Indications : chaque fonction = lock ; mise à jour ; unlock. Logger sous ce
 * verrou est permis (log est une feuille) mais inutile : garder les sections
 * critiques minimales (pas de calcul flottant ni de LOG_* dedans).
 */
#include "core/stats.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "util/time_utils.h"

struct stats {
    pthread_mutex_t lock;  /**< Protège `data` et `jobs_started`. */
    stats_snapshot_t data; /**< Compteurs bruts (moyennes calculées au snapshot). */
    uint64_t jobs_started; /**< Jobs dont l'impression a commencé (dénominateur des moyennes). */
    uint64_t started_at_ms; /**< time_now_ms() à la création. Immuable. */
};

stats_t *stats_create(void)
{
    /* TODO: calloc, mutex_init, started_at_ms = time_now_ms(). */
    return NULL;
}

void stats_destroy(stats_t *stats)
{
    /* TODO */
    PQ_UNUSED(stats);
}

void stats_record_submitted(stats_t *stats, size_t queue_size_after)
{
    /* TODO: jobs_submitted++, queue_peak = max(queue_peak, queue_size_after). */
    PQ_UNUSED(stats);
    PQ_UNUSED(queue_size_after);
}

void stats_record_rejected(stats_t *stats)
{
    /* TODO */
    PQ_UNUSED(stats);
}

void stats_record_page(stats_t *stats)
{
    /* TODO */
    PQ_UNUSED(stats);
}

void stats_record_finished(stats_t *stats, const job_snapshot_t *job)
{
    /* TODO: selon job->state : completed / cancelled / failed.
     *       Si started_at_ms != 0 : jobs_started++, attente = started - enqueued,
     *       impression = finished - started ; cumuls + max. */
    PQ_UNUSED(stats);
    PQ_UNUSED(job);
}

void stats_get_snapshot(stats_t *stats, stats_snapshot_t *out)
{
    /* TODO: copie sous verrou, puis calcul des moyennes et du débit
     *       (jobs_completed / (uptime en minutes)), hors verrou si possible. */
    PQ_UNUSED(stats);
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
}
