/**
 * @file job.c
 * @brief Cycle de vie d'un job (phase 1).
 *
 * Seul état partagé du module : le compteur d'identifiants `g_next_id`.
 * Plusieurs threads (clients simulés, GUI) appellent job_create en parallèle :
 * l'incrément doit être atomique.
 *
 * Point d'exposé : écrire `job->id = g_next_id++;` sur un entier ordinaire
 * produit une data race. `++` se décompose en LIRE / AJOUTER 1 / ÉCRIRE ; si
 * deux threads lisent la même valeur avant que l'un d'eux n'écrive, ils
 * obtiennent le même id. test_ids_unique_across_threads finit par l'attraper
 * (et TSan le signale à coup sûr). atomic_fetch_add fait les trois étapes en
 * une seule instruction indivisible (LOCK XADD sur x86-64).
 */
#include "core/job.h"

#include <inttypes.h>
#include <stdlib.h>

#include "util/log.h"
#include "util/time_utils.h"

/** Prochain id à attribuer. Commence à 1 : 0 est réservé à JOB_ID_INVALID. */
static atomic_uint_fast64_t g_next_id = 1;

/* Tables indexées par l'énumération : l'ordre DOIT suivre job_state_t / job_priority_t. */
static const char *const STATE_STRINGS[] = {
    [JOB_STATE_CREATED] = "créé",       [JOB_STATE_QUEUED] = "en attente",
    [JOB_STATE_PRINTING] = "impression", [JOB_STATE_DONE] = "terminé",
    [JOB_STATE_CANCELLED] = "annulé",    [JOB_STATE_FAILED] = "échec",
};

static const char *const PRIORITY_STRINGS[JOB_PRIORITY_COUNT] = {
    [JOB_PRIORITY_HIGH] = "haute",
    [JOB_PRIORITY_NORMAL] = "normale",
    [JOB_PRIORITY_LOW] = "basse",
};

/** true si `priority` est une valeur utilisable comme indice de FIFO. */
static bool priority_is_valid(job_priority_t priority)
{
    /* Cast en int : le type sous-jacent d'une enum peut être non signé selon le
     * compilateur, la comparaison `< 0` seule déclencherait un warning. */
    int p = (int)priority;
    return p >= 0 && p < (int)JOB_PRIORITY_COUNT;
}

job_t *job_create(const char *owner, const char *title, uint32_t pages, job_priority_t priority)
{
    if (owner == NULL || title == NULL || pages == 0 || !priority_is_valid(priority)) {
        LOG_DEBUG("job_create refusé : argument invalide (owner=%p, title=%p, pages=%u, prio=%d)",
                  (const void *)owner, (const void *)title, pages, (int)priority);
        return NULL;
    }

    /* calloc : tous les champs à 0 / NULL, donc next == NULL et les timestamps
     * non encore atteints valent 0, ce que les autres modules interprètent
     * comme « pas encore arrivé ». */
    job_t *job = calloc(1, sizeof *job);
    if (job == NULL) {
        LOG_ERROR("job_create : mémoire insuffisante");
        return NULL;
    }

    job->id = (job_id_t)atomic_fetch_add(&g_next_id, 1);

    if (!pq_strlcpy(job->owner, sizeof job->owner, owner)) {
        LOG_DEBUG("job #%" PRIu64 " : nom d'utilisateur tronqué", job->id);
    }
    if (!pq_strlcpy(job->title, sizeof job->title, title)) {
        LOG_DEBUG("job #%" PRIu64 " : titre tronqué", job->id);
    }

    job->pages = pages;
    job->initial_priority = priority;
    job->priority = priority;
    job->state = JOB_STATE_CREATED;
    job->printer_id = -1;
    job->created_at_ms = time_now_ms();

    /* Un atomique s'initialise avec atomic_init, pas par affectation : le
     * calloc l'a mis à 0 en mémoire, mais la norme ne garantit pas que des
     * octets nuls forment une valeur atomique valide. */
    atomic_init(&job->cancel_requested, false);

    LOG_TRACE("job #%" PRIu64 " créé : %s / \"%s\", %u page(s), priorité %s", job->id, job->owner,
              job->title, job->pages, job_priority_str(job->priority));
    return job;
}

void job_destroy(job_t *job)
{
    if (job == NULL) {
        return;
    }
#ifdef PQ_DEBUG
    /* Un job encore chaîné appartient à une file : le libérer laisserait un
     * pointeur pendant dans la FIFO (use-after-free au prochain pop). */
    if (job->next != NULL) {
        PQ_PANIC("job_destroy sur un job encore chaîné dans une file");
    }
#endif
    LOG_TRACE("job #%" PRIu64 " détruit (%s)", job->id, job_state_str(job->state));
    free(job);
}

void job_request_cancel(job_t *job)
{
    if (job == NULL) {
        return;
    }
    /* Ordre mémoire séquentiellement cohérent (défaut) : le plus simple à
     * expliquer. Le flag est ensuite relu par l'imprimante entre deux pages ;
     * le réveil de l'imprimante (signal sur sa condition) est à la charge de
     * l'appelant, voir printer_cancel_job. */
    atomic_store(&job->cancel_requested, true);
}

bool job_is_cancel_requested(const job_t *job)
{
    if (job == NULL) {
        return false;
    }
    return atomic_load(&job->cancel_requested);
}

void job_to_snapshot(const job_t *job, job_snapshot_t *out)
{
    if (job == NULL || out == NULL) {
        return;
    }
    /* Copie champ par champ (et non `*out = *job`) : les deux types diffèrent,
     * et on ne doit jamais copier un atomique ni le pointeur `next`. */
    out->id = job->id;
    pq_strlcpy(out->owner, sizeof out->owner, job->owner);
    pq_strlcpy(out->title, sizeof out->title, job->title);
    out->pages = job->pages;
    out->pages_printed = job->pages_printed;
    out->initial_priority = job->initial_priority;
    out->priority = job->priority;
    out->state = job->state;
    out->printer_id = job->printer_id;
    out->cancel_requested = job_is_cancel_requested(job);
    out->created_at_ms = job->created_at_ms;
    out->enqueued_at_ms = job->enqueued_at_ms;
    out->started_at_ms = job->started_at_ms;
    out->finished_at_ms = job->finished_at_ms;
}

bool job_state_is_terminal(job_state_t state)
{
    switch (state) {
    case JOB_STATE_DONE:
    case JOB_STATE_CANCELLED:
    case JOB_STATE_FAILED:
        return true;
    case JOB_STATE_CREATED:
    case JOB_STATE_QUEUED:
    case JOB_STATE_PRINTING:
        return false;
    }
    return false; /* valeur hors énumération */
}

const char *job_state_str(job_state_t state)
{
    int s = (int)state;
    if (s < 0 || (size_t)s >= PQ_ARRAY_LEN(STATE_STRINGS) || STATE_STRINGS[s] == NULL) {
        return "?";
    }
    return STATE_STRINGS[s];
}

const char *job_priority_str(job_priority_t priority)
{
    if (!priority_is_valid(priority)) {
        return "?";
    }
    return PRIORITY_STRINGS[priority];
}

uint64_t job_snapshot_wait_ms(const job_snapshot_t *snap, uint64_t now_ms)
{
    if (snap == NULL || snap->enqueued_at_ms == 0) {
        return 0; /* jamais entré en file */
    }
    uint64_t end = snap->started_at_ms != 0 ? snap->started_at_ms : now_ms;
    /* Garde-fou : horloge monotone, mais now_ms vient de l'appelant. */
    return end > snap->enqueued_at_ms ? end - snap->enqueued_at_ms : 0;
}
