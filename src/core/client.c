/**
 * @file client.c
 * @brief Thread producteur : utilisateur simulé (phase 3).
 *
 * Le thread boucle : attente aléatoire (interruptible) -> tirage d'un document
 * -> soumission via la fonction `submit` injectée (le client ne connaît pas
 * le serveur : inversion de dépendance, voir client.h).
 *
 * Deux règles de concurrence à retenir :
 *  - le RNG est PRIVÉ au thread (rand() partage un état global : data race) ;
 *  - submit est appelé SANS tenir c->lock. submit peut bloquer longtemps
 *    (file pleine, backpressure) ; tenir le verrou du client pendant ce temps
 *    bloquerait aussi client_request_stop et client_get_snapshot, donc l'arrêt
 *    du serveur et le rafraîchissement de la GUI.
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

/* ========================================================================= */
/*  Fonctions internes                                                        */
/* ========================================================================= */

/**
 * Attend `delay_ms`, de façon interruptible par client_request_stop.
 * @return true si un arrêt a été demandé (le thread doit sortir).
 */
static bool wait_or_stop(client_t *c, uint32_t delay_ms)
{
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&c->lock));
    struct timespec deadline;
    time_deadline_from_now(&deadline, delay_ms);
    while (!c->stop_requested) {
        int rc = pthread_cond_timedwait(&c->wake, &c->lock, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
        if (rc != 0) {
            PQ_PANIC("pthread_cond_timedwait a échoué");
        }
    }
    bool stop = c->stop_requested;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&c->lock));
    return stop;
}

/** Tire une priorité selon les pourcentages de la config (RNG privé, sans verrou). */
static job_priority_t draw_priority(client_t *c)
{
    uint32_t r = rng_range(&c->rng, 0, 99);
    if (r < c->cfg.high_priority_pct) {
        return JOB_PRIORITY_HIGH;
    }
    if (r < c->cfg.high_priority_pct + c->cfg.low_priority_pct) {
        return JOB_PRIORITY_LOW;
    }
    return JOB_PRIORITY_NORMAL;
}

/** Boucle du thread client (passée à pthread_create). */
static void *client_thread_main(void *arg)
{
    client_t *c = arg;
    log_set_thread_name(c->cfg.name);
    rng_seed(&c->rng, c->cfg.seed);
    if (c->cfg.job_count == 0) {
        LOG_INFO("démarre (soumissions illimitées)");
    } else {
        LOG_INFO("démarre (%u job(s) à soumettre)", c->cfg.job_count);
    }

    for (uint32_t i = 0; c->cfg.job_count == 0 || i < c->cfg.job_count; ++i) {
        /* 1. Attente interruptible entre deux soumissions. */
        uint32_t delay = rng_range(&c->rng, c->cfg.min_delay_ms, c->cfg.max_delay_ms);
        if (wait_or_stop(c, delay)) {
            break;
        }

        /* 2. Tirage du document : RNG privé, aucun verrou. */
        uint32_t pages = rng_range(&c->rng, c->cfg.min_pages, c->cfg.max_pages);
        job_priority_t prio = draw_priority(c);
        char title[PQ_TITLE_MAX];
        snprintf(title, sizeof title, "%s-doc-%03u.pdf", c->cfg.name, i + 1);

        /* 3. Soumission, SANS tenir c->lock : peut bloquer (backpressure). */
        job_id_t id = JOB_ID_INVALID;
        pq_status_t st = c->submit(c->submit_ctx, c->cfg.name, title, pages, prio, &id);

        PQ_PTHREAD_CHECK(pthread_mutex_lock(&c->lock));
        if (st == PQ_OK) {
            c->submitted++;
        } else {
            c->rejected++;
        }
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&c->lock));

        if (st == PQ_ERR_QUEUE_CLOSED || st == PQ_ERR_INVALID_STATE) {
            break; /* le serveur s'arrête : inutile d'insister */
        }
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&c->lock));
    c->running = false;
    uint32_t submitted = c->submitted;
    uint32_t rejected = c->rejected;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&c->lock));
    LOG_INFO("terminé : %u soumis, %u refusé(s)", submitted, rejected);
    return NULL;
}

/* ========================================================================= */
/*  API publique                                                              */
/* ========================================================================= */

client_t *client_create(const client_config_t *config, client_submit_fn submit, void *submit_ctx)
{
    if (config == NULL || submit == NULL || config->min_delay_ms > config->max_delay_ms ||
        config->min_pages == 0 || config->min_pages > config->max_pages ||
        config->high_priority_pct + config->low_priority_pct > 100) {
        return NULL;
    }
    client_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        LOG_ERROR("client_create : mémoire insuffisante");
        return NULL;
    }
    c->cfg = *config;
    c->cfg.name[PQ_NAME_MAX - 1] = '\0'; /* garantit une chaîne terminée */
    c->submit = submit;
    c->submit_ctx = submit_ctx;

    if (pthread_mutex_init(&c->lock, NULL) != 0) {
        free(c);
        return NULL;
    }
    if (pthread_cond_init(&c->wake, NULL) != 0) {
        pthread_mutex_destroy(&c->lock);
        free(c);
        return NULL;
    }
    return c;
}

void client_destroy(client_t *client)
{
    if (client == NULL) {
        return;
    }
    if (client->thread_started) {
        PQ_PANIC("client_destroy : le thread n'a pas été joint");
    }
    pthread_cond_destroy(&client->wake);
    pthread_mutex_destroy(&client->lock);
    free(client);
}

pq_status_t client_start(client_t *client)
{
    if (client == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (client->thread_started) {
        return PQ_ERR_INVALID_STATE;
    }
    /* running = true AVANT pthread_create : sinon un client_is_running()
     * appelé juste après start pourrait voir false (le thread n'a pas encore
     * été ordonnancé) et conclure à tort que le client a fini. */
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&client->lock));
    client->running = true;
    client->stop_requested = false;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&client->lock));

    int rc = pthread_create(&client->thread, NULL, client_thread_main, client);
    if (rc != 0) {
        PQ_PTHREAD_CHECK(pthread_mutex_lock(&client->lock));
        client->running = false;
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&client->lock));
        LOG_ERROR("%s : pthread_create a échoué (code %d)", client->cfg.name, rc);
        return PQ_ERR_THREAD;
    }
    client->thread_started = true;
    return PQ_OK;
}

void client_request_stop(client_t *client)
{
    if (client == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&client->lock));
    client->stop_requested = true;
    PQ_PTHREAD_CHECK(pthread_cond_signal(&client->wake));
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&client->lock));
}

pq_status_t client_join(client_t *client)
{
    if (client == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (!client->thread_started) {
        return PQ_ERR_INVALID_STATE;
    }
    int rc = pthread_join(client->thread, NULL);
    if (rc != 0) {
        LOG_ERROR("%s : pthread_join a échoué (code %d)", client->cfg.name, rc);
        return PQ_ERR_THREAD;
    }
    client->thread_started = false;
    return PQ_OK;
}

bool client_is_running(client_t *client)
{
    if (client == NULL) {
        return false;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&client->lock));
    bool running = client->running;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&client->lock));
    return running;
}

void client_get_snapshot(client_t *client, client_snapshot_t *out)
{
    if (client == NULL || out == NULL) {
        return;
    }
    out->id = client->cfg.id; /* immuables : hors verrou */
    pq_strlcpy(out->name, sizeof out->name, client->cfg.name);
    out->job_count = client->cfg.job_count;
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&client->lock));
    out->running = client->running;
    out->submitted = client->submitted;
    out->rejected = client->rejected;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&client->lock));
}
