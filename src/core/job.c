/**
 * @file job.c
 * @brief Cycle de vie d'un job (À IMPLÉMENTER).
 *
 * Indications :
 *  - compteur global : `static atomic_uint_fast64_t g_next_id = 1;`
 *    puis `job->id = atomic_fetch_add(&g_next_id, 1);`
 *    (montrer à l'exposé la version `g_next_id++` non atomique et pourquoi deux
 *    threads peuvent obtenir le même id : lecture-modification-écriture) ;
 *  - calloc + pq_strlcpy pour owner/title ;
 *  - atomic_init(&job->cancel_requested, false) ;
 *  - printer_id = -1, state = JOB_STATE_CREATED, created_at_ms = time_now_ms().
 */
#include "core/job.h"

#include <stdlib.h>

#include "util/log.h"
#include "util/time_utils.h"

job_t *job_create(const char *owner, const char *title, uint32_t pages, job_priority_t priority)
{
    PQ_UNUSED(owner);
    PQ_UNUSED(title);
    PQ_UNUSED(pages);
    PQ_UNUSED(priority);
    /* TODO: valider les arguments, calloc, id atomique, copier les chaînes. */
    return NULL;
}

void job_destroy(job_t *job)
{
    /* TODO: free(job) : vérifier en debug que job->next == NULL. */
    PQ_UNUSED(job);
}

void job_request_cancel(job_t *job)
{
    /* TODO: atomic_store(&job->cancel_requested, true). */
    PQ_UNUSED(job);
}

bool job_is_cancel_requested(const job_t *job)
{
    /* TODO: atomic_load(&job->cancel_requested). */
    PQ_UNUSED(job);
    return false;
}

void job_to_snapshot(const job_t *job, job_snapshot_t *out)
{
    /* TODO: copier champ par champ (cancel_requested via atomic_load). */
    PQ_UNUSED(job);
    PQ_UNUSED(out);
}

bool job_state_is_terminal(job_state_t state)
{
    /* TODO */
    PQ_UNUSED(state);
    return false;
}

const char *job_state_str(job_state_t state)
{
    /* TODO: table de libellés : "créé", "en attente", "impression", "terminé"... */
    PQ_UNUSED(state);
    return "?";
}

const char *job_priority_str(job_priority_t priority)
{
    /* TODO: "haute", "normale", "basse". */
    PQ_UNUSED(priority);
    return "?";
}

uint64_t job_snapshot_wait_ms(const job_snapshot_t *snap, uint64_t now_ms)
{
    /* TODO: (started_at_ms ? started_at_ms : now_ms) - enqueued_at_ms, 0 si pas en file. */
    PQ_UNUSED(snap);
    PQ_UNUSED(now_ms);
    return 0;
}
