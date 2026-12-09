/**
 * @file printer.c
 * @brief Thread consommateur : imprimante simulée (phase 3).
 *
 * Trois fonctions statiques portent toute la logique :
 *  - printer_thread_main : la boucle du thread (pause -> pop -> imprimer -> rendre) ;
 *  - printer_handoff     : transfert de propriété, appelé par job_queue_pop SOUS
 *                          le verrou de la file (ordre queue -> printer respecté) ;
 *  - print_job           : impression page par page, avec attente INTERRUPTIBLE.
 *
 * Pourquoi pthread_cond_timedwait et pas sleep() pour simuler une page ?
 * Un sleep() rendrait l'imprimante sourde pendant toute la page : pause,
 * annulation et arrêt attendraient la fin du sommeil. Avec timedwait sur la
 * condition `wake`, printer_pause / printer_cancel_job / printer_request_stop
 * réveillent le thread immédiatement ; s'il n'est pas réveillé, l'échéance
 * (ETIMEDOUT) signifie « page terminée ».
 *
 * Choix assumé : une page interrompue par une pause est RECOMMENCÉE à la
 * reprise (le compteur pages_printed ne compte que les pages complètes).
 */
#include "core/printer.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdlib.h>

#include "util/log.h"
#include "util/time_utils.h"

struct printer {
    /* ---- Immuables après create ---- */
    int id;
    char name[PQ_NAME_MAX];
    uint32_t ms_per_page;
    job_queue_t *queue;            /**< Non possédée. */
    stats_t *stats;                /**< Non possédée (peut être NULL). */
    printer_job_done_fn on_done;   /**< Callback de fin de job. */
    void *on_done_ctx;             /**< Contexte du callback. */

    /* ---- Cycle de vie du thread : touché uniquement par le thread qui
     *      appelle start/join (le serveur), jamais par le worker ---- */
    pthread_t thread;
    bool thread_started;

    /* ---- Protégés par `lock` ---- */
    pthread_mutex_t lock;
    pthread_cond_t wake;           /**< Pause/reprise/annulation/arrêt. */
    printer_state_t state;
    bool paused;
    bool stop_requested;
    job_t *current_job;            /**< Job en cours (propriété de l'imprimante) ou NULL. */
    uint64_t jobs_done;
    uint64_t pages_printed;
};

/* ========================================================================= */
/*  Fonctions internes                                                        */
/* ========================================================================= */

/**
 * Transfert de propriété file -> imprimante. Appelée par job_queue_pop SOUS
 * le verrou de la file : prend ensuite le verrou de l'imprimante, ce qui
 * respecte l'ordre global queue -> printer. Courte et non bloquante.
 */
static void printer_handoff(job_t *job, void *user_data)
{
    printer_t *p = user_data;
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&p->lock));
    p->current_job = job;
    job->state = JOB_STATE_PRINTING;
    job->printer_id = p->id;
    job->started_at_ms = time_now_ms();
    p->state = p->paused ? PRINTER_STATE_PAUSED : PRINTER_STATE_PRINTING;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&p->lock));
}

/**
 * Attend la durée d'UNE page, de façon interruptible. Suppose p->lock détenu.
 * @return true si la page est terminée (échéance atteinte), false si
 *         l'attente a été interrompue (arrêt, pause ou annulation).
 */
static bool wait_one_page_locked(printer_t *p, const job_t *job)
{
    struct timespec deadline;
    time_deadline_from_now(&deadline, p->ms_per_page); /* calculée UNE fois */
    while (!p->stop_requested && !p->paused && !job_is_cancel_requested(job)) {
        int rc = pthread_cond_timedwait(&p->wake, &p->lock, &deadline);
        if (rc == ETIMEDOUT) {
            return true;
        }
        if (rc != 0) {
            PQ_PANIC("pthread_cond_timedwait a échoué");
        }
        /* rc == 0 : réveil (signal ou intempestif), on re-teste le prédicat. */
    }
    return false;
}

/**
 * Imprime `job` page par page et le passe dans un état terminal.
 * En sortie : current_job == NULL (sous verrou), le job n'est plus visible
 * par printer_cancel_job et peut être rendu au serveur.
 */
static void print_job(printer_t *p, job_t *job)
{
    LOG_INFO("impression du job #%" PRIu64 " (%s, \"%s\", %u page(s), priorité %s)", job->id,
             job->owner, job->title, job->pages, job_priority_str(job->priority));

    job_state_t final_state = JOB_STATE_DONE;

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&p->lock));
    while (job->pages_printed < job->pages) {
        if (p->stop_requested) {
            final_state = JOB_STATE_FAILED; /* arrêt ABORT : ce n'est pas une annulation */
            break;
        }
        if (job_is_cancel_requested(job)) {
            final_state = JOB_STATE_CANCELLED;
            break;
        }
        if (p->paused) {
            p->state = PRINTER_STATE_PAUSED;
            PQ_PTHREAD_CHECK(pthread_cond_wait(&p->wake, &p->lock));
            continue; /* re-tester arrêt / annulation / pause */
        }
        p->state = PRINTER_STATE_PRINTING;
        if (!wait_one_page_locked(p, job)) {
            continue; /* interrompu : la page en cours sera recommencée */
        }
        job->pages_printed++;
        p->pages_printed++;

        /* Stats HORS du verrou de l'imprimante : section critique minimale.
         * (stats après printer serait aussi autorisé par l'ordre global.) */
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&p->lock));
        stats_record_page(p->stats);
        PQ_PTHREAD_CHECK(pthread_mutex_lock(&p->lock));
    }

    job->state = final_state;
    job->finished_at_ms = time_now_ms();
    p->jobs_done++;
    p->current_job = NULL; /* à partir d'ici, plus personne ne peut annuler ce job */
    p->state = p->paused ? PRINTER_STATE_PAUSED : PRINTER_STATE_IDLE;
    uint32_t printed = job->pages_printed;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&p->lock));

    LOG_INFO("job #%" PRIu64 " %s (%u/%u page(s))", job->id, job_state_str(final_state), printed,
             job->pages);
}

/** Boucle du thread imprimante (passée à pthread_create). */
static void *printer_thread_main(void *arg)
{
    printer_t *p = arg;
    log_set_thread_name(p->name);
    LOG_INFO("démarrée (%u ms/page)", p->ms_per_page);

    for (;;) {
        /* a) Respecter la pause et l'arrêt AVANT de prendre un job. */
        PQ_PTHREAD_CHECK(pthread_mutex_lock(&p->lock));
        while (p->paused && !p->stop_requested) {
            p->state = PRINTER_STATE_PAUSED;
            PQ_PTHREAD_CHECK(pthread_cond_wait(&p->wake, &p->lock));
        }
        bool stop = p->stop_requested;
        if (!stop) {
            p->state = PRINTER_STATE_IDLE;
        }
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&p->lock));
        if (stop) {
            break;
        }

        /* b) Prendre un job. Bloquant, SANS tenir le verrou de l'imprimante :
         *    sinon pause/snapshot/cancel resteraient bloqués pendant l'attente. */
        job_t *job = NULL;
        pq_status_t st = job_queue_pop(p->queue, &job, printer_handoff, p);
        if (st != PQ_OK) {
            break; /* PQ_ERR_QUEUE_CLOSED : file fermée et vide, fin normale */
        }

        /* c) Imprimer. */
        print_job(p, job);

        /* d) Rendre le job, HORS de tout verrou (transfert de propriété). */
        p->on_done(job, p->on_done_ctx);
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&p->lock));
    p->state = PRINTER_STATE_STOPPED;
    uint64_t jobs = p->jobs_done;
    uint64_t pages = p->pages_printed;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&p->lock));
    LOG_INFO("arrêtée : %" PRIu64 " job(s), %" PRIu64 " page(s)", jobs, pages);
    return NULL;
}

/* ========================================================================= */
/*  API publique                                                              */
/* ========================================================================= */

printer_t *printer_create(const printer_config_t *config, job_queue_t *queue, stats_t *stats,
                          printer_job_done_fn on_done, void *user_data)
{
    if (config == NULL || queue == NULL || on_done == NULL || config->ms_per_page == 0) {
        return NULL;
    }
    printer_t *p = calloc(1, sizeof *p);
    if (p == NULL) {
        LOG_ERROR("printer_create : mémoire insuffisante");
        return NULL;
    }
    p->id = config->id;
    pq_strlcpy(p->name, sizeof p->name, config->name);
    p->ms_per_page = config->ms_per_page;
    p->queue = queue;
    p->stats = stats;
    p->on_done = on_done;
    p->on_done_ctx = user_data;
    p->state = PRINTER_STATE_STOPPED;

    if (pthread_mutex_init(&p->lock, NULL) != 0) {
        free(p);
        return NULL;
    }
    if (pthread_cond_init(&p->wake, NULL) != 0) {
        pthread_mutex_destroy(&p->lock);
        free(p);
        return NULL;
    }
    return p;
}

void printer_destroy(printer_t *printer)
{
    if (printer == NULL) {
        return;
    }
    if (printer->thread_started) {
        /* Libérer la structure d'un thread vivant = use-after-free garanti. */
        PQ_PANIC("printer_destroy : le thread n'a pas été joint");
    }
    pthread_cond_destroy(&printer->wake);
    pthread_mutex_destroy(&printer->lock);
    free(printer);
}

pq_status_t printer_start(printer_t *printer)
{
    if (printer == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (printer->thread_started) {
        return PQ_ERR_INVALID_STATE;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    printer->stop_requested = false;
    printer->state = printer->paused ? PRINTER_STATE_PAUSED : PRINTER_STATE_IDLE;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));

    /* pthread_create renvoie un code d'erreur (EAGAIN...), pas -1/errno. */
    int rc = pthread_create(&printer->thread, NULL, printer_thread_main, printer);
    if (rc != 0) {
        PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
        printer->state = PRINTER_STATE_STOPPED;
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
        LOG_ERROR("%s : pthread_create a échoué (code %d)", printer->name, rc);
        return PQ_ERR_THREAD;
    }
    printer->thread_started = true;
    return PQ_OK;
}

void printer_request_stop(printer_t *printer)
{
    if (printer == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    /* Arrêt, pas annulation : on ne touche pas au flag du job. print_job
     * constate stop_requested et passe le job en FAILED. */
    printer->stop_requested = true;
    PQ_PTHREAD_CHECK(pthread_cond_signal(&printer->wake));
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
}

pq_status_t printer_join(printer_t *printer)
{
    if (printer == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (!printer->thread_started) {
        return PQ_ERR_INVALID_STATE;
    }
    int rc = pthread_join(printer->thread, NULL);
    if (rc != 0) {
        LOG_ERROR("%s : pthread_join a échoué (code %d)", printer->name, rc);
        return PQ_ERR_THREAD;
    }
    printer->thread_started = false;
    return PQ_OK;
}

pq_status_t printer_pause(printer_t *printer)
{
    if (printer == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    printer->paused = true;
    if (printer->state != PRINTER_STATE_STOPPED) {
        printer->state = PRINTER_STATE_PAUSED;
    }
    /* Réveille une attente de page en cours : elle s'interrompt et passe en pause. */
    PQ_PTHREAD_CHECK(pthread_cond_signal(&printer->wake));
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
    LOG_INFO("%s mise en pause", printer->name);
    return PQ_OK;
}

pq_status_t printer_resume(printer_t *printer)
{
    if (printer == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    printer->paused = false;
    if (printer->state == PRINTER_STATE_PAUSED) {
        printer->state =
            printer->current_job != NULL ? PRINTER_STATE_PRINTING : PRINTER_STATE_IDLE;
    }
    PQ_PTHREAD_CHECK(pthread_cond_signal(&printer->wake));
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
    LOG_INFO("%s reprend", printer->name);
    return PQ_OK;
}

pq_status_t printer_cancel_job(printer_t *printer, job_id_t id)
{
    if (printer == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    pq_status_t status = PQ_ERR_NOT_FOUND;
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    if (printer->current_job != NULL && printer->current_job->id == id) {
        /* Flag posé ET signal émis sous le verrou de l'imprimante : le thread
         * teste le flag sous ce même verrou, aucun réveil ne peut être perdu. */
        job_request_cancel(printer->current_job);
        PQ_PTHREAD_CHECK(pthread_cond_signal(&printer->wake));
        status = PQ_OK;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
    return status;
}

void printer_get_snapshot(printer_t *printer, printer_snapshot_t *out)
{
    if (printer == NULL || out == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&printer->lock));
    out->id = printer->id;
    pq_strlcpy(out->name, sizeof out->name, printer->name);
    out->state = printer->state;
    out->ms_per_page = printer->ms_per_page;
    out->has_job = printer->current_job != NULL;
    if (out->has_job) {
        /* Les champs mutables du job sont protégés par CE verrou : copie cohérente. */
        job_to_snapshot(printer->current_job, &out->job);
    }
    out->jobs_done = printer->jobs_done;
    out->pages_printed = printer->pages_printed;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&printer->lock));
}

int printer_get_id(const printer_t *printer)
{
    return printer != NULL ? printer->id : -1; /* immuable : pas de verrou */
}

const char *printer_state_str(printer_state_t state)
{
    switch (state) {
    case PRINTER_STATE_IDLE:
        return "inactive";
    case PRINTER_STATE_PRINTING:
        return "impression";
    case PRINTER_STATE_PAUSED:
        return "pause";
    case PRINTER_STATE_STOPPED:
        return "arrêtée";
    }
    return "?";
}
