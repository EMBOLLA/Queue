/**
 * @file printer.c
 * @brief Thread consommateur (imprimante simulée) (À IMPLÉMENTER).
 *
 * Fonctions statiques à écrire :
 *
 * 1) static void *printer_thread_main(void *arg)       // passée à pthread_create
 * @code
 *   printer_t *p = arg;
 *   log_set_thread_name(p->name);
 *   LOG_INFO("démarrée (%u ms/page)", p->ms_per_page);
 *   for (;;) {
 *       // a) respecter la pause / l'arrêt AVANT de prendre un job
 *       lock(p) ; while (p->paused && !p->stop_requested) cond_wait(wake) ;
 *       stop = p->stop_requested ; if (!stop) p->state = IDLE ; unlock(p)
 *       if (stop) break;
 *       // b) prendre un job (bloquant) : le handoff le pose dans current_job
 *       st = job_queue_pop(p->queue, &job, printer_handoff, p);
 *       if (st == PQ_ERR_QUEUE_CLOSED) break;
 *       // c) imprimer
 *       print_job(p, job);
 *       // d) rendre le job : current_job = NULL SOUS verrou, PUIS callback hors verrou
 *       p->on_done(job, p->on_done_ctx);
 *   }
 *   lock ; state = STOPPED ; unlock ; LOG_INFO("arrêtée") ; return NULL;
 * @endcode
 *
 * 2) static void printer_handoff(job_t *job, void *user_data)   // sous verrou FILE
 *      lock(p) ; current_job = job ; job->state = PRINTING ; job->printer_id = p->id ;
 *      job->started_at_ms = now ; p->state = PRINTING (ou PAUSED si paused) ; unlock(p)
 *
 * 3) static void print_job(printer_t *p, job_t *job)
 *      si le job a déjà cancel_requested -> CANCELLED sans imprimer ;
 *      pour chaque page :
 *        lock(p)
 *        deadline = maintenant + ms_per_page
 *        boucle : tant que !stop && !cancel :
 *                   si paused  -> cond_wait(wake)  (et à la reprise : nouveau deadline)
 *                   sinon      -> rc = cond_timedwait(wake, deadline) ; ETIMEDOUT => page finie
 *        si cancel -> CANCELLED ; si stop -> FAILED ; sinon pages_printed++ (job et p)
 *        unlock(p) ; stats_record_page(...) hors verrou imprimante si possible
 *      état final DONE si toutes les pages ; finished_at_ms ; jobs_done++ ;
 *      current_job = NULL ; state = IDLE, tout cela SOUS lock(p).
 */
#include "core/printer.h"

#include <errno.h>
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

printer_t *printer_create(const printer_config_t *config, job_queue_t *queue, stats_t *stats,
                          printer_job_done_fn on_done, void *user_data)
{
    /* TODO: valider, calloc, copier config, mutex_init + cond_init, state = STOPPED. */
    PQ_UNUSED(config);
    PQ_UNUSED(queue);
    PQ_UNUSED(stats);
    PQ_UNUSED(on_done);
    PQ_UNUSED(user_data);
    return NULL;
}

void printer_destroy(printer_t *printer)
{
    /* TODO: assert(!thread_started || joint) ; détruire cond + mutex ; free. */
    PQ_UNUSED(printer);
}

pq_status_t printer_start(printer_t *printer)
{
    /* TODO: pthread_create(&p->thread, NULL, printer_thread_main, p).
     *       Attention : pthread_create renvoie un code d'erreur (pas -1/errno). */
    PQ_UNUSED(printer);
    return PQ_ERR_NOT_IMPLEMENTED;
}

void printer_request_stop(printer_t *printer)
{
    /* TODO: lock ; stop_requested = true ; si current_job : job_request_cancel ? NON :
     *       c'est un arrêt, pas une annulation : laisser print_job constater
     *       stop_requested et passer le job en FAILED ; signal(wake) ; unlock. */
    PQ_UNUSED(printer);
}

pq_status_t printer_join(printer_t *printer)
{
    /* TODO: pthread_join ; thread_started = false. */
    PQ_UNUSED(printer);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t printer_pause(printer_t *printer)
{
    /* TODO: lock ; paused = true ; state = PAUSED ; signal(wake) ; unlock. */
    PQ_UNUSED(printer);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t printer_resume(printer_t *printer)
{
    /* TODO: lock ; paused = false ; state = current_job ? PRINTING : IDLE ;
     *       signal(wake) ; unlock. */
    PQ_UNUSED(printer);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t printer_cancel_job(printer_t *printer, job_id_t id)
{
    /* TODO: lock ; si current_job && current_job->id == id :
     *       job_request_cancel + signal(wake) -> PQ_OK ; unlock. */
    PQ_UNUSED(printer);
    PQ_UNUSED(id);
    return PQ_ERR_NOT_IMPLEMENTED;
}

void printer_get_snapshot(printer_t *printer, printer_snapshot_t *out)
{
    /* TODO: copie sous verrou ; job_to_snapshot(current_job) si non NULL. */
    PQ_UNUSED(printer);
    PQ_UNUSED(out);
}

int printer_get_id(const printer_t *printer)
{
    /* TODO */
    PQ_UNUSED(printer);
    return -1;
}

const char *printer_state_str(printer_state_t state)
{
    /* TODO: "inactive", "impression", "pause", "arrêtée". */
    PQ_UNUSED(state);
    return "?";
}
