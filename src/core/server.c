/**
 * @file server.c
 * @brief Orchestration du serveur d'impression (phase 4).
 *
 * Le serveur ne contient presque aucune logique de concurrence propre : il
 * ASSEMBLE la file, les imprimantes, les clients et les stats, et garantit
 * trois choses :
 *  1. l'ordre des verrous (lifecycle -> queue -> printer -> client -> history
 *     -> stats -> log) : aucun chemin ne le viole ;
 *  2. la propriété des jobs : soumis par le serveur, possédés par la file puis
 *     par une imprimante, rendus au serveur (on_job_finished) qui les détruit ;
 *  3. un arrêt sans blocage : on ferme la file AVANT de joindre les threads,
 *     et on ne tient jamais lifecycle_lock pendant un pthread_join.
 *
 * Fonctions internes :
 *  - client_submit_adapter : fonction injectée dans chaque client (inversion de dépendance) ;
 *  - on_job_finished       : callback des imprimantes, appelé hors de tout verrou ;
 *  - history_push          : ring des derniers jobs terminés ;
 *  - cancel_locked         : recherche atomique « en file OU en impression ».
 */
#include "core/server.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/job_queue.h"
#include "util/log.h"
#include "util/time_utils.h"

struct print_server {
    /* ---- Immuables après create ---- */
    pq_config_t cfg;              /**< Copie de la configuration. */
    job_queue_t *queue;           /**< Possédée. */
    stats_t *stats;               /**< Possédée. */
    client_t *clients[PQ_MAX_CLIENTS];
    size_t client_count;

    /* ---- Tableau qui ne fait que GRANDIR (server_add_printer) ----
     * Écrit sous lifecycle_lock, lu sans verrou : on remplit la case, PUIS on
     * publie le nouveau nombre (store release). Un lecteur qui lit N (load
     * acquire, voir printer_count) voit donc N cases entièrement initialisées. */
    printer_t *printers[PQ_MAX_PRINTERS];
    atomic_size_t printer_count;

    /* ---- Protégé par lifecycle_lock (verrou le plus externe) ---- */
    pthread_mutex_t lifecycle_lock;
    server_phase_t phase;

    /* ---- Protégé par history_lock : ring des derniers jobs terminés ---- */
    pthread_mutex_t history_lock;
    job_snapshot_t history[SERVER_HISTORY_MAX];
    size_t history_head;          /**< Indice de la prochaine écriture. */
    size_t history_count;         /**< Nombre d'entrées valides (<= SERVER_HISTORY_MAX). */
};

/** Prénoms des clients simulés : plus lisibles dans les logs qu'un numéro. */
static const char *const CLIENT_NAMES[] = {
    "alice", "bob",  "chloe", "david", "emma", "farid", "gabin", "hugo",
    "ines",  "jules", "karim", "lea",  "malo", "nina",  "oscar", "paul",
};

/* ========================================================================= */
/*  Fonctions internes                                                        */
/* ========================================================================= */

/** Nombre d'imprimantes publiées : les cases [0, N[ sont lisibles sans verrou. */
static size_t printer_count(print_server_t *s)
{
    return atomic_load_explicit(&s->printer_count, memory_order_acquire);
}

/** Ajoute un job terminé à l'historique (écrase le plus ancien si plein). */
static void history_push(print_server_t *s, const job_snapshot_t *snap)
{
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&s->history_lock));
    s->history[s->history_head] = *snap;
    s->history_head = (s->history_head + 1) % SERVER_HISTORY_MAX;
    if (s->history_count < SERVER_HISTORY_MAX) {
        s->history_count++;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&s->history_lock));
}

/**
 * Fin de vie d'un job, quelle que soit son issue. Appelée HORS de tout verrou :
 *  - par une imprimante (callback on_done) ;
 *  - par server_cancel_job pour un job retiré de la file ;
 *  - par server_stop (ABORT) pour les jobs encore en file.
 * Le serveur devient propriétaire du job et le libère.
 */
static void on_job_finished(job_t *job, void *user_data)
{
    print_server_t *s = user_data;
    job_snapshot_t snap;
    job_to_snapshot(job, &snap);
    history_push(s, &snap);
    stats_record_finished(s->stats, &snap);
    LOG_DEBUG("job #%" PRIu64 " finalisé : %s, %u/%u page(s)", snap.id, job_state_str(snap.state),
              snap.pages_printed, snap.pages);
    job_destroy(job);
}

/** Fonction injectée dans chaque client : le client ne connaît pas le serveur. */
static pq_status_t client_submit_adapter(void *ctx, const char *owner, const char *title,
                                         uint32_t pages, job_priority_t priority,
                                         job_id_t *out_id)
{
    print_server_t *s = ctx;
    return server_submit(s, owner, title, pages, priority, s->cfg.submit_timeout_ms, out_id);
}

/** Contexte de cancel_locked. */
typedef struct cancel_ctx {
    print_server_t *server;
    job_id_t id;
    job_t *removed; /**< Job retiré de la file (à finaliser hors verrou), ou NULL. */
} cancel_ctx_t;

/**
 * Exécutée SOUS le verrou de la file (job_queue_with_lock). Grâce au handoff,
 * un job non terminé est soit dans la file, soit chez exactement une
 * imprimante : il ne peut pas « glisser » de l'une à l'autre pendant cette
 * recherche. Prend les verrous des imprimantes par indice croissant
 * (queue -> printer[i], ordre global respecté).
 */
static pq_status_t cancel_locked(void *ctx)
{
    cancel_ctx_t *c = ctx;
    if (job_queue_remove_locked(c->server->queue, c->id, &c->removed) == PQ_OK) {
        return PQ_OK; /* finalisé par l'appelant, une fois le verrou relâché */
    }
    size_t printers = printer_count(c->server);
    for (size_t i = 0; i < printers; ++i) {
        if (printer_cancel_job(c->server->printers[i], c->id) == PQ_OK) {
            return PQ_OK; /* l'imprimante finalisera via on_job_finished */
        }
    }
    return PQ_ERR_NOT_FOUND;
}

/** Marque CANCELLED et finalise chaque job d'une liste rendue par job_queue_take_all. */
static size_t cancel_job_list(print_server_t *s, job_t *list)
{
    size_t n = 0;
    while (list != NULL) {
        job_t *job = list;
        list = job->next;
        job->next = NULL; /* job_destroy refuse un job encore chaîné */
        job->state = JOB_STATE_CANCELLED;
        job->finished_at_ms = time_now_ms();
        on_job_finished(job, s);
        n++;
    }
    return n;
}

/** Crée (sans la lancer ni la publier) l'imprimante d'indice `index`. */
static printer_t *make_printer(print_server_t *s, size_t index, uint32_t ms_per_page)
{
    printer_config_t pc = {.id = (int)index, .ms_per_page = ms_per_page};
    snprintf(pc.name, sizeof pc.name, "printer-%zu", index + 1);
    return printer_create(&pc, s->queue, s->stats, on_job_finished, s);
}

/** Rend l'imprimante `index` visible de tous les threads (publication release). */
static void publish_printer(print_server_t *s, size_t index, printer_t *printer)
{
    s->printers[index] = printer;
    atomic_store_explicit(&s->printer_count, index + 1, memory_order_release);
}

/** Contexte de start_and_publish_locked. */
typedef struct add_printer_ctx {
    print_server_t *server;
    printer_t *printer;
    size_t index;
} add_printer_ctx_t;

/**
 * Exécutée SOUS le verrou de la file (job_queue_with_lock). Le nouveau thread
 * bloque dans job_queue_pop tant que ce verrou est tenu : quand il prend son
 * premier job, l'imprimante est déjà publiée. Lancer puis publier hors verrou
 * ouvrirait une fenêtre où un job serait chez une imprimante que
 * server_cancel_job ne connaît pas encore.
 */
static pq_status_t start_and_publish_locked(void *ctx)
{
    add_printer_ctx_t *a = ctx;
    pq_status_t st = printer_start(a->printer);
    if (st == PQ_OK) {
        publish_printer(a->server, a->index, a->printer);
    }
    return st;
}

/** Libère tout ce qui a été créé (threads déjà joints ou jamais lancés). */
static void destroy_parts(print_server_t *s)
{
    for (size_t i = 0; i < s->client_count; ++i) {
        client_destroy(s->clients[i]);
    }
    size_t printers = printer_count(s);
    for (size_t i = 0; i < printers; ++i) {
        printer_destroy(s->printers[i]);
    }
    job_queue_destroy(s->queue); /* libère les jobs éventuellement restants */
    stats_destroy(s->stats);
}

static void set_phase(print_server_t *s, server_phase_t phase)
{
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&s->lifecycle_lock));
    s->phase = phase;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&s->lifecycle_lock));
}

/* ========================================================================= */
/*  Cycle de vie                                                              */
/* ========================================================================= */

print_server_t *server_create(const pq_config_t *config)
{
    if (config == NULL || config->printer_count == 0 || config->printer_count > PQ_MAX_PRINTERS ||
        config->client_count > PQ_MAX_CLIENTS || config->queue_capacity == 0) {
        LOG_ERROR("server_create : configuration invalide");
        return NULL;
    }
    print_server_t *s = calloc(1, sizeof *s);
    if (s == NULL) {
        LOG_ERROR("server_create : mémoire insuffisante");
        return NULL;
    }
    s->cfg = *config;
    s->phase = SERVER_PHASE_CREATED;

    if (pthread_mutex_init(&s->lifecycle_lock, NULL) != 0) {
        free(s);
        return NULL;
    }
    if (pthread_mutex_init(&s->history_lock, NULL) != 0) {
        pthread_mutex_destroy(&s->lifecycle_lock);
        free(s);
        return NULL;
    }

    job_queue_config_t qcfg = {
        .capacity = config->queue_capacity,
        .per_owner_quota = config->per_user_quota,
        .aging_threshold_ms = config->aging_threshold_ms,
    };
    s->queue = job_queue_create(&qcfg);
    s->stats = stats_create();
    if (s->queue == NULL || s->stats == NULL) {
        goto fail;
    }

    for (size_t i = 0; i < config->printer_count; ++i) {
        /* Vitesses différentes pour rendre le parallélisme visible :
         * imprimante 1 = base, 2 = 1,5x plus lente, 3 = 2x... */
        printer_t *printer =
            make_printer(s, i, (uint32_t)((uint64_t)config->ms_per_page * (2 + i) / 2));
        if (printer == NULL) {
            goto fail;
        }
        publish_printer(s, i, printer);
    }

    uint64_t base_seed = config->seed != 0 ? config->seed : time_now_realtime_ms();
    for (size_t i = 0; i < config->client_count; ++i) {
        client_config_t cc = {
            .id = (int)i,
            .job_count = config->jobs_per_client,
            .min_delay_ms = config->client_min_delay_ms,
            .max_delay_ms = config->client_max_delay_ms,
            .min_pages = config->min_pages,
            .max_pages = config->max_pages,
            .high_priority_pct = config->high_priority_pct,
            .low_priority_pct = config->low_priority_pct,
            .seed = base_seed + i,
        };
        if (i < PQ_ARRAY_LEN(CLIENT_NAMES)) {
            pq_strlcpy(cc.name, sizeof cc.name, CLIENT_NAMES[i]);
        } else {
            snprintf(cc.name, sizeof cc.name, "user-%zu", i + 1);
        }
        s->clients[i] = client_create(&cc, client_submit_adapter, s);
        if (s->clients[i] == NULL) {
            goto fail;
        }
        s->client_count++;
    }

    LOG_INFO("serveur créé : %zu imprimante(s), %zu client(s), file de %zu place(s)",
             printer_count(s), s->client_count, config->queue_capacity);
    return s;

fail:
    LOG_ERROR("server_create : échec de création d'un composant");
    destroy_parts(s);
    pthread_mutex_destroy(&s->history_lock);
    pthread_mutex_destroy(&s->lifecycle_lock);
    free(s);
    return NULL;
}

void server_destroy(print_server_t *server)
{
    if (server == NULL) {
        return;
    }
    server_phase_t phase = server_get_phase(server);
    if (phase == SERVER_PHASE_RUNNING || phase == SERVER_PHASE_STOPPING) {
        server_stop(server, server->cfg.shutdown_mode);
    }
    destroy_parts(server);
    pthread_mutex_destroy(&server->history_lock);
    pthread_mutex_destroy(&server->lifecycle_lock);
    free(server);
}

pq_status_t server_start(print_server_t *server)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    /* lifecycle_lock tenu pendant tout le démarrage : aucun stop concurrent.
     * Les clients qui soumettent déjà attendent brièvement ce verrou dans
     * server_submit ; pas d'interblocage, start n'attend pas les clients. */
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&server->lifecycle_lock));
    if (server->phase != SERVER_PHASE_CREATED) {
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));
        return PQ_ERR_INVALID_STATE;
    }

    /* 1. Consommateurs d'abord : ils sont prêts quand les premiers jobs arrivent. */
    size_t printers_started = 0;
    pq_status_t status = PQ_OK;
    for (; printers_started < printer_count(server); ++printers_started) {
        status = printer_start(server->printers[printers_started]);
        if (status != PQ_OK) {
            break;
        }
    }

    /* 2. Phase RUNNING AVANT les clients : sinon leur première soumission
     *    verrait CREATED et serait refusée. */
    size_t clients_started = 0;
    if (status == PQ_OK) {
        server->phase = SERVER_PHASE_RUNNING;
        for (; clients_started < server->client_count; ++clients_started) {
            status = client_start(server->clients[clients_started]);
            if (status != PQ_OK) {
                break;
            }
        }
    }

    if (status != PQ_OK) {
        /* Échec partiel : défaire proprement ce qui a démarré. */
        server->phase = SERVER_PHASE_STOPPING;
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));
        LOG_ERROR("server_start : échec de création d'un thread, arrêt de ce qui a démarré");
        for (size_t i = 0; i < clients_started; ++i) {
            client_request_stop(server->clients[i]);
        }
        cancel_job_list(server, job_queue_take_all(server->queue));
        for (size_t i = 0; i < printers_started; ++i) {
            printer_request_stop(server->printers[i]);
        }
        job_queue_close(server->queue);
        for (size_t i = 0; i < clients_started; ++i) {
            client_join(server->clients[i]);
        }
        for (size_t i = 0; i < printers_started; ++i) {
            printer_join(server->printers[i]);
        }
        cancel_job_list(server, job_queue_take_all(server->queue));
        set_phase(server, SERVER_PHASE_STOPPED);
        return PQ_ERR_THREAD;
    }

    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));
    LOG_INFO("serveur démarré");
    return PQ_OK;
}

pq_status_t server_stop(print_server_t *server, pq_shutdown_mode_t mode)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&server->lifecycle_lock));
    server_phase_t phase = server->phase;
    if (phase == SERVER_PHASE_RUNNING) {
        server->phase = SERVER_PHASE_STOPPING;
    }
    /* Relâché AVANT les join : un client bloqué dans server_submit lit la phase
     * sous ce verrou ; le garder pendant pthread_join = interblocage. */
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));

    if (phase == SERVER_PHASE_CREATED) {
        return PQ_ERR_INVALID_STATE; /* jamais démarré */
    }
    if (phase != SERVER_PHASE_RUNNING) {
        return PQ_OK; /* déjà arrêté ou arrêt en cours ailleurs : idempotent */
    }

    /* Figé : server_add_printer exige la phase RUNNING, sous lifecycle_lock. */
    size_t printers = printer_count(server);
    LOG_INFO("arrêt du serveur (mode %s)", config_shutdown_mode_str(mode));
    uint64_t t0 = time_now_ms();

    /* 1. Plus de nouvelles soumissions des clients (interrompt leur attente). */
    for (size_t i = 0; i < server->client_count; ++i) {
        client_request_stop(server->clients[i]);
    }

    if (mode == PQ_SHUTDOWN_ABORT) {
        /* 2a. ABORT : on vide la file et on interrompt les impressions. */
        size_t n = cancel_job_list(server, job_queue_take_all(server->queue));
        if (n > 0) {
            LOG_INFO("%zu job(s) en file annulé(s)", n);
        }
        for (size_t i = 0; i < printers; ++i) {
            printer_request_stop(server->printers[i]);
        }
    } else {
        /* 2b. DRAIN : une imprimante en pause ne viderait jamais la file et
         *     son pthread_join bloquerait pour toujours : on la relance. */
        for (size_t i = 0; i < printers; ++i) {
            printer_snapshot_t ps;
            printer_get_snapshot(server->printers[i], &ps);
            if (ps.state == PRINTER_STATE_PAUSED) {
                LOG_INFO("%s relancée pour vider la file", ps.name);
                printer_resume(server->printers[i]);
            }
        }
    }

    /* 3. Fermeture : broadcast qui débloque les producteurs coincés sur file
     *    pleine ET les consommateurs en attente. En DRAIN, les imprimantes
     *    impriment ce qui reste puis sortent quand la file est vide. */
    job_queue_close(server->queue);

    /* 4. Join : producteurs puis consommateurs. */
    for (size_t i = 0; i < server->client_count; ++i) {
        client_join(server->clients[i]);
    }
    for (size_t i = 0; i < printers; ++i) {
        printer_join(server->printers[i]);
    }

    /* 5. Filet de sécurité (ABORT) : un client a pu pousser un job entre le
     *    take_all et la fermeture, et aucune imprimante ne l'a pris. */
    size_t late = cancel_job_list(server, job_queue_take_all(server->queue));
    if (late > 0) {
        LOG_DEBUG("%zu job(s) arrivé(s) pendant l'arrêt, annulé(s)", late);
    }

    set_phase(server, SERVER_PHASE_STOPPED);
    LOG_INFO("serveur arrêté en %" PRIu64 " ms", time_now_ms() - t0);
    return PQ_OK;
}

server_phase_t server_get_phase(print_server_t *server)
{
    if (server == NULL) {
        return SERVER_PHASE_STOPPED;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&server->lifecycle_lock));
    server_phase_t phase = server->phase;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));
    return phase;
}

/* ========================================================================= */
/*  Opérations                                                                */
/* ========================================================================= */

pq_status_t server_submit(print_server_t *server, const char *owner, const char *title,
                          uint32_t pages, job_priority_t priority, uint32_t timeout_ms,
                          job_id_t *out_id)
{
    if (server == NULL || owner == NULL || title == NULL || pages == 0 || (int)priority < 0 ||
        (int)priority >= (int)JOB_PRIORITY_COUNT) {
        return PQ_ERR_INVALID_ARG;
    }
    /* Lecture de la phase puis relâchement IMMÉDIAT : le push peut bloquer
     * longtemps, et server_stop a besoin de lifecycle_lock. Si un arrêt
     * survient juste après ce test, le push verra la file fermée. */
    if (server_get_phase(server) != SERVER_PHASE_RUNNING) {
        return PQ_ERR_INVALID_STATE;
    }

    job_t *job = job_create(owner, title, pages, priority);
    if (job == NULL) {
        return PQ_ERR_NO_MEMORY;
    }
    /* Lire l'id AVANT le push : après un push réussi, le job appartient à la
     * file et peut déjà avoir été imprimé et libéré par une imprimante. */
    job_id_t id = job->id;

    pq_status_t st = job_queue_push(server->queue, job, timeout_ms);
    if (st == PQ_OK) {
        stats_record_submitted(server->stats, job_queue_size(server->queue));
        if (out_id != NULL) {
            *out_id = id;
        }
        LOG_INFO("job #%" PRIu64 " soumis par %s : \"%s\", %u page(s), priorité %s", id, owner,
                 title, pages, job_priority_str(priority));
        return PQ_OK;
    }

    /* Push refusé : nous sommes toujours propriétaires du job. */
    job_destroy(job);
    stats_record_rejected(server->stats);
    if (st == PQ_ERR_QUEUE_CLOSED) {
        LOG_DEBUG("soumission de %s refusée : serveur en arrêt", owner);
    } else {
        LOG_WARN("soumission de %s refusée : %s", owner, pq_status_str(st));
    }
    return st;
}

pq_status_t server_cancel_job(print_server_t *server, job_id_t id)
{
    if (server == NULL || id == JOB_ID_INVALID) {
        return PQ_ERR_INVALID_ARG;
    }
    cancel_ctx_t ctx = {.server = server, .id = id, .removed = NULL};
    pq_status_t st = job_queue_with_lock(server->queue, cancel_locked, &ctx);

    if (ctx.removed != NULL) {
        /* Job annulé EN FILE : finalisé ici, verrou de la file relâché. */
        ctx.removed->state = JOB_STATE_CANCELLED;
        ctx.removed->finished_at_ms = time_now_ms();
        LOG_INFO("job #%" PRIu64 " annulé en file", id);
        on_job_finished(ctx.removed, server);
    } else if (st == PQ_OK) {
        LOG_INFO("annulation du job #%" PRIu64 " en cours d'impression demandée", id);
    } else {
        LOG_DEBUG("annulation du job #%" PRIu64 " : introuvable (déjà terminé ?)", id);
    }
    return st;
}

pq_status_t server_pause_printer(print_server_t *server, size_t index)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (index >= printer_count(server)) {
        return PQ_ERR_NOT_FOUND;
    }
    return printer_pause(server->printers[index]);
}

pq_status_t server_resume_printer(print_server_t *server, size_t index)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    if (index >= printer_count(server)) {
        return PQ_ERR_NOT_FOUND;
    }
    return printer_resume(server->printers[index]);
}

pq_status_t server_add_printer(print_server_t *server, uint32_t ms_per_page, size_t *out_index)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    /* lifecycle_lock tenu de bout en bout : un seul ajout à la fois, et aucun
     * arrêt entre le test de la phase et le lancement du thread (sinon
     * server_stop pourrait oublier de joindre la nouvelle imprimante). */
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&server->lifecycle_lock));
    pq_status_t st = PQ_OK;
    size_t index = printer_count(server);
    printer_t *printer = NULL;
    if (server->phase != SERVER_PHASE_RUNNING) {
        st = PQ_ERR_INVALID_STATE;
    } else if (index >= PQ_MAX_PRINTERS) {
        st = PQ_ERR_LIMIT_REACHED;
    } else {
        printer = make_printer(server, index, ms_per_page != 0 ? ms_per_page
                                                               : server->cfg.ms_per_page);
        st = printer != NULL ? PQ_OK : PQ_ERR_NO_MEMORY;
    }
    if (st == PQ_OK) {
        add_printer_ctx_t ctx = {.server = server, .printer = printer, .index = index};
        st = job_queue_with_lock(server->queue, start_and_publish_locked, &ctx);
        if (st != PQ_OK) {
            printer_destroy(printer); /* jamais publiée : personne d'autre ne la voit */
        }
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->lifecycle_lock));

    if (st != PQ_OK) {
        LOG_WARN("ajout d'une imprimante refusé : %s", pq_status_str(st));
        return st;
    }
    if (out_index != NULL) {
        *out_index = index;
    }
    LOG_INFO("printer-%zu ajoutée à chaud", index + 1);
    return PQ_OK;
}

/* ========================================================================= */
/*  Observation                                                               */
/* ========================================================================= */

server_snapshot_t *server_snapshot_alloc(void)
{
    /* ~200 Ko (jusqu'à PQ_MAX_QUEUE_CAPACITY jobs) : jamais sur la pile. */
    return calloc(1, sizeof(server_snapshot_t));
}

void server_snapshot_free(server_snapshot_t *snapshot)
{
    free(snapshot);
}

void server_get_snapshot(print_server_t *server, server_snapshot_t *out)
{
    if (server == NULL || out == NULL) {
        return;
    }
    /* Chaque section prend son propre verrou, l'un après l'autre (jamais deux
     * à la fois) : cohérence par section, pas globale. Suffisant pour afficher. */
    out->phase = server_get_phase(server);
    out->taken_at_ms = time_now_ms();

    out->queue_capacity = job_queue_capacity(server->queue);
    out->queued_count = job_queue_snapshot(server->queue, out->queued, PQ_MAX_QUEUE_CAPACITY);

    out->printer_count = printer_count(server); /* lu UNE fois : il peut grandir */
    for (size_t i = 0; i < out->printer_count; ++i) {
        printer_get_snapshot(server->printers[i], &out->printers[i]);
    }

    out->client_count = server->client_count;
    for (size_t i = 0; i < server->client_count; ++i) {
        client_get_snapshot(server->clients[i], &out->clients[i]);
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&server->history_lock));
    out->history_count = server->history_count;
    for (size_t i = 0; i < server->history_count; ++i) {
        /* Plus récent d'abord : on remonte depuis history_head - 1. */
        size_t idx = (server->history_head + SERVER_HISTORY_MAX - 1 - i) % SERVER_HISTORY_MAX;
        out->history[i] = server->history[idx];
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&server->history_lock));

    stats_get_snapshot(server->stats, &out->stats);
    out->stats.jobs_promoted = job_queue_promotion_count(server->queue);
}

/** true si plus rien ne peut produire ni consommer de travail. */
static bool is_idle(print_server_t *s)
{
    /* Ordre de lecture : clients, puis file, puis imprimantes. Un client
     * terminé a fini ses push ; un job vu absent de la file est (grâce au
     * handoff) soit chez une imprimante, soit déjà terminé. */
    for (size_t i = 0; i < s->client_count; ++i) {
        if (client_is_running(s->clients[i])) {
            return false;
        }
    }
    if (job_queue_size(s->queue) != 0) {
        return false;
    }
    size_t printers = printer_count(s);
    for (size_t i = 0; i < printers; ++i) {
        printer_snapshot_t ps;
        printer_get_snapshot(s->printers[i], &ps);
        if (ps.has_job) {
            return false;
        }
    }
    return true;
}

pq_status_t server_wait_idle(print_server_t *server, uint32_t timeout_ms)
{
    if (server == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    uint64_t deadline = time_now_ms() + timeout_ms;
    for (;;) {
        if (is_idle(server)) {
            return PQ_OK;
        }
        if (timeout_ms != PQ_WAIT_FOREVER && time_now_ms() >= deadline) {
            return PQ_ERR_TIMEOUT;
        }
        /* Sondage simple (accepté par le contrat) : 20 ms suffisent pour
         * une fin de simulation, sans coût mesurable. */
        time_sleep_ms(20);
    }
}

const char *server_phase_str(server_phase_t phase)
{
    switch (phase) {
    case SERVER_PHASE_CREATED:
        return "créé";
    case SERVER_PHASE_RUNNING:
        return "en marche";
    case SERVER_PHASE_STOPPING:
        return "arrêt en cours";
    case SERVER_PHASE_STOPPED:
        return "arrêté";
    }
    return "?";
}
