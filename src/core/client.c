/**
 * @file client.c
 * @brief Thread producteur (utilisateur simulé), À IMPLÉMENTER.
 *
 * Fonction statique à écrire, passée à pthread_create :
 * @code
 *   static void *client_thread_main(void *arg) {
 *       client_t *c = arg;
 *       log_set_thread_name(c->cfg.name);
 *       rng_seed(&c->rng, c->cfg.seed);
 *       for (uint32_t i = 0; c->cfg.job_count == 0 || i < c->cfg.job_count; ++i) {
 *           // 1. attente interruptible
 *           delay = rng_range(&c->rng, min_delay, max_delay);
 *           lock ; deadline = now + delay ;
 *           while (!stop_requested && cond_timedwait(wake, deadline) != ETIMEDOUT) {}
 *           stop = stop_requested ; unlock ;  if (stop) break;
 *           // 2. tirage du document (HORS verrou : RNG privé)
 *           pages = rng_range(...) ; prio = tirage selon high/low pct ;
 *           snprintf(title, ..., "%s-doc-%03u.pdf", name, i + 1);
 *           // 3. soumission (peut BLOQUER si file pleine : backpressure)
 *           st = c->submit(c->submit_ctx, name, title, pages, prio, &id);
 *           lock ; st == PQ_OK ? submitted++ : rejected++ ; unlock ;
 *           if (st == PQ_ERR_QUEUE_CLOSED) break;
 *       }
 *       lock ; running = false ; unlock ; return NULL;
 *   }
 * @endcode
 * Piège : ne JAMAIS appeler submit en tenant c->lock (submit peut bloquer
 * longtemps sur la file -> client_request_stop/get_snapshot bloqués aussi).
 */
#include "core/client.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "util/log.h"
#include "util/rng.h"
#include "util/time_utils.h"

struct client {
    /* ---- Immuables après create ---- */
    client_config_t cfg;
    client_submit_fn submit;
    void *submit_ctx;

    /* ---- Cycle de vie : uniquement le thread qui appelle start/join ---- */
    pthread_t thread;
    bool thread_started;

    /* ---- Privé au thread client (aucun verrou) ---- */
    rng_t rng;

    /* ---- Protégés par `lock` ---- */
    pthread_mutex_t lock;
    pthread_cond_t wake;   /**< Interrompt l'attente entre deux jobs. */
    bool stop_requested;
    bool running;
    uint32_t submitted;
    uint32_t rejected;
};

client_t *client_create(const client_config_t *config, client_submit_fn submit, void *submit_ctx)
{
    /* TODO: valider (submit non NULL, min <= max), calloc, copier, init mutex/cond. */
    PQ_UNUSED(config);
    PQ_UNUSED(submit);
    PQ_UNUSED(submit_ctx);
    return NULL;
}

void client_destroy(client_t *client)
{
    /* TODO */
    PQ_UNUSED(client);
}

pq_status_t client_start(client_t *client)
{
    /* TODO: running = true AVANT pthread_create (sinon client_is_running peut
     *       renvoyer false juste après start : course). */
    PQ_UNUSED(client);
    return PQ_ERR_NOT_IMPLEMENTED;
}

void client_request_stop(client_t *client)
{
    /* TODO: lock ; stop_requested = true ; signal(wake) ; unlock. */
    PQ_UNUSED(client);
}

pq_status_t client_join(client_t *client)
{
    /* TODO */
    PQ_UNUSED(client);
    return PQ_ERR_NOT_IMPLEMENTED;
}

bool client_is_running(client_t *client)
{
    /* TODO */
    PQ_UNUSED(client);
    return false;
}

void client_get_snapshot(client_t *client, client_snapshot_t *out)
{
    /* TODO */
    PQ_UNUSED(client);
    PQ_UNUSED(out);
}
