/**
 * @file stats.c
 * @brief Métriques globales (phase 3).
 *
 * Chaque fonction d'enregistrement suit le même schéma : lock, mise à jour de
 * quelques entiers, unlock. Les sections critiques sont minimales : aucun
 * calcul flottant, aucun LOG_* sous le verrou. Les moyennes et le débit sont
 * calculés dans stats_get_snapshot, HORS verrou, sur la copie.
 *
 * Pourquoi un mutex et pas des atomiques ? Pris isolément, chaque compteur
 * pourrait être atomique. Mais la moyenne d'attente = total_wait_ms / jobs_started
 * n'a de sens que si les deux valeurs sont lues au même instant : il faut une
 * section critique qui couvre les deux.
 */
#include "core/stats.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "util/log.h"
#include "util/time_utils.h"

struct stats {
    pthread_mutex_t lock;   /**< Protège `data` et `jobs_started`. */
    stats_snapshot_t data;  /**< Compteurs bruts (moyennes calculées au snapshot). */
    uint64_t jobs_started;  /**< Jobs dont l'impression a commencé (dénominateur des moyennes). */
    uint64_t started_at_ms; /**< time_now_ms() à la création. Immuable. */
};

stats_t *stats_create(void)
{
    stats_t *stats = calloc(1, sizeof *stats);
    if (stats == NULL) {
        LOG_ERROR("stats_create : mémoire insuffisante");
        return NULL;
    }
    if (pthread_mutex_init(&stats->lock, NULL) != 0) {
        LOG_ERROR("stats_create : échec de pthread_mutex_init");
        free(stats);
        return NULL;
    }
    stats->started_at_ms = time_now_ms();
    return stats;
}

void stats_destroy(stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    pthread_mutex_destroy(&stats->lock);
    free(stats);
}

void stats_record_submitted(stats_t *stats, size_t queue_size_after)
{
    if (stats == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&stats->lock));
    stats->data.jobs_submitted++;
    if (queue_size_after > stats->data.queue_peak) {
        stats->data.queue_peak = queue_size_after;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&stats->lock));
}

void stats_record_rejected(stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&stats->lock));
    stats->data.jobs_rejected++;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&stats->lock));
}

void stats_record_page(stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&stats->lock));
    stats->data.pages_printed++;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&stats->lock));
}

void stats_record_finished(stats_t *stats, const job_snapshot_t *job)
{
    if (stats == NULL || job == NULL) {
        return;
    }
    /* Durées calculées AVANT de prendre le verrou : la section critique ne
     * contient que des additions et des comparaisons. */
    bool started = job->started_at_ms != 0;
    uint64_t wait_ms = 0;
    uint64_t print_ms = 0;
    if (started) {
        if (job->enqueued_at_ms != 0 && job->started_at_ms > job->enqueued_at_ms) {
            wait_ms = job->started_at_ms - job->enqueued_at_ms;
        }
        if (job->finished_at_ms > job->started_at_ms) {
            print_ms = job->finished_at_ms - job->started_at_ms;
        }
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&stats->lock));
    switch (job->state) {
    case JOB_STATE_DONE:
        stats->data.jobs_completed++;
        break;
    case JOB_STATE_CANCELLED:
        stats->data.jobs_cancelled++;
        break;
    case JOB_STATE_FAILED:
        stats->data.jobs_failed++;
        break;
    case JOB_STATE_CREATED:
    case JOB_STATE_QUEUED:
    case JOB_STATE_PRINTING:
        break; /* pas terminal : appel erroné, ignoré (signalé après le unlock) */
    }
    if (started) {
        /* Un job annulé EN FILE n'a jamais démarré : il ne compte pas dans
         * les moyennes d'attente et d'impression. */
        stats->jobs_started++;
        stats->data.total_wait_ms += wait_ms;
        stats->data.total_print_ms += print_ms;
        if (wait_ms > stats->data.max_wait_ms) {
            stats->data.max_wait_ms = wait_ms;
        }
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&stats->lock));

    if (!job_state_is_terminal(job->state)) {
        LOG_WARN("stats_record_finished appelé sur le job #%llu dans l'état '%s'",
                 (unsigned long long)job->id, job_state_str(job->state));
    }
}

void stats_get_snapshot(stats_t *stats, stats_snapshot_t *out)
{
    if (out == NULL) {
        return;
    }
    if (stats == NULL) {
        memset(out, 0, sizeof *out);
        return;
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&stats->lock));
    *out = stats->data;
    uint64_t started = stats->jobs_started;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&stats->lock));

    /* Calculs dérivés hors verrou, sur la copie cohérente. */
    out->uptime_ms = time_now_ms() - stats->started_at_ms; /* started_at_ms : immuable */
    out->avg_wait_ms = started > 0 ? (double)out->total_wait_ms / (double)started : 0.0;
    out->avg_print_ms = started > 0 ? (double)out->total_print_ms / (double)started : 0.0;
    out->jobs_per_minute =
        out->uptime_ms > 0 ? (double)out->jobs_completed * 60000.0 / (double)out->uptime_ms : 0.0;
    /* jobs_promoted est rempli par server_get_snapshot (la file ne connaît pas les stats). */
}
