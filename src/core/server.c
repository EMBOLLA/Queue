/**
 * @file server.c
 * @brief Orchestration du serveur d'impression (À IMPLÉMENTER).
 *
 * Fonctions statiques à écrire :
 *
 *  - static pq_status_t client_submit_adapter(void *ctx, const char *owner, const char *title,
 *                                             uint32_t pages, job_priority_t prio, job_id_t *out)
 *      -> server_submit(ctx, ..., server->cfg.submit_timeout_ms, out)
 *      (c'est la fonction injectée dans chaque client_create : inversion de dépendance).
 *
 *  - static void on_job_finished(job_t *job, void *user_data)
 *      callback des imprimantes (HORS verrou imprimante) :
 *      job_to_snapshot -> history_push -> stats_record_finished -> LOG_INFO -> job_destroy.
 *
 *  - static void history_push(print_server_t *s, const job_snapshot_t *snap)
 *      lock(history) ; écrire dans le ring (écrase le plus ancien) ; unlock.
 *
 *  - static pq_status_t cancel_locked(void *ctx)
 *      exécutée via job_queue_with_lock (verrou FILE détenu) :
 *      job_queue_remove_locked(...) == PQ_OK ? -> mémoriser le job dans ctx
 *      (finalisation APRÈS libération du verrou file) ;
 *      sinon pour i croissant : printer_cancel_job(printers[i], id) == PQ_OK -> PQ_OK ;
 *      sinon PQ_ERR_NOT_FOUND.
 *
 * Noms des clients : un tableau statique de prénoms ("alice", "bob", "chloe",
 * "david"...) puis "user-%d" au-delà, plus parlant dans les logs qu'un numéro.
 * Vitesse des imprimantes : ms_per_page * (2 + i) / 2 (imprimante 0 la plus rapide).
 * Graine des clients : cfg.seed (ou time_now_realtime_ms() si 0) + id du client.
 */
#include "core/server.h"

#include <pthread.h>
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
    printer_t *printers[PQ_MAX_PRINTERS];
    size_t printer_count;
    client_t *clients[PQ_MAX_CLIENTS];
    size_t client_count;

    /* ---- Protégé par lifecycle_lock (verrou le plus externe) ---- */
    pthread_mutex_t lifecycle_lock;
    server_phase_t phase;

    /* ---- Protégé par history_lock : ring des derniers jobs terminés ---- */
    pthread_mutex_t history_lock;
    job_snapshot_t history[SERVER_HISTORY_MAX];
    size_t history_head;          /**< Indice de la prochaine écriture. */
    size_t history_count;         /**< Nombre d'entrées valides (<= SERVER_HISTORY_MAX). */
};

print_server_t *server_create(const pq_config_t *config)
{
    /* TODO: calloc ; copier cfg ; init des 2 mutex ; job_queue_create ; stats_create ;
     *       printer_create x N (avec on_job_finished, server) ;
     *       client_create x M (avec client_submit_adapter, server) ;
     *       en cas d'échec : tout défaire (goto fail) et renvoyer NULL. */
    PQ_UNUSED(config);
    return NULL;
}

void server_destroy(print_server_t *server)
{
    /* TODO: si phase RUNNING -> server_stop(cfg.shutdown_mode) ;
     *       destroy clients, printers, queue, stats ; mutex ; free. */
    PQ_UNUSED(server);
}

pq_status_t server_start(print_server_t *server)
{
    /* TODO: lock(lifecycle) ; vérifier CREATED ; printer_start x N ; client_start x M ;
     *       phase = RUNNING ; unlock. Échec partiel -> fermer la file, joindre ce qui
     *       a démarré, phase = STOPPED, PQ_ERR_THREAD. */
    PQ_UNUSED(server);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t server_stop(print_server_t *server, pq_shutdown_mode_t mode)
{
    /* TODO: séquence détaillée dans server.h. Ne PAS tenir lifecycle_lock pendant
     *       les join (un client bloqué dans server_submit lit la phase -> deadlock) :
     *       lock -> phase = STOPPING -> unlock -> arrêt + join -> lock -> STOPPED -> unlock. */
    PQ_UNUSED(server);
    PQ_UNUSED(mode);
    return PQ_ERR_NOT_IMPLEMENTED;
}

server_phase_t server_get_phase(print_server_t *server)
{
    /* TODO */
    PQ_UNUSED(server);
    return SERVER_PHASE_STOPPED;
}

pq_status_t server_submit(print_server_t *server, const char *owner, const char *title,
                          uint32_t pages, job_priority_t priority, uint32_t timeout_ms,
                          job_id_t *out_id)
{
    /* TODO: phase RUNNING ? ; job_create ; job_queue_push(timeout) ;
     *       OK -> stats_record_submitted(size) + LOG_INFO ; sinon job_destroy +
     *       stats_record_rejected + LOG_WARN. Lire l'id AVANT le push : après un
     *       push réussi le job appartient à la file et peut déjà être imprimé/libéré ! */
    PQ_UNUSED(server);
    PQ_UNUSED(owner);
    PQ_UNUSED(title);
    PQ_UNUSED(pages);
    PQ_UNUSED(priority);
    PQ_UNUSED(timeout_ms);
    PQ_UNUSED(out_id);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t server_cancel_job(print_server_t *server, job_id_t id)
{
    /* TODO: job_queue_with_lock(queue, cancel_locked, &ctx) ; si un job a été retiré
     *       de la file : state = CANCELLED, finished_at = now, on_job_finished(job). */
    PQ_UNUSED(server);
    PQ_UNUSED(id);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t server_pause_printer(print_server_t *server, size_t index)
{
    /* TODO */
    PQ_UNUSED(server);
    PQ_UNUSED(index);
    return PQ_ERR_NOT_IMPLEMENTED;
}

pq_status_t server_resume_printer(print_server_t *server, size_t index)
{
    /* TODO */
    PQ_UNUSED(server);
    PQ_UNUSED(index);
    return PQ_ERR_NOT_IMPLEMENTED;
}

server_snapshot_t *server_snapshot_alloc(void)
{
    /* TODO: calloc(1, sizeof(server_snapshot_t)). */
    return NULL;
}

void server_snapshot_free(server_snapshot_t *snapshot)
{
    /* TODO */
    PQ_UNUSED(snapshot);
}

void server_get_snapshot(print_server_t *server, server_snapshot_t *out)
{
    /* TODO: phase ; job_queue_snapshot ; printer_get_snapshot x N ;
     *       client_get_snapshot x M ; history (plus récent d'abord) ; stats_get_snapshot. */
    PQ_UNUSED(server);
    PQ_UNUSED(out);
}

pq_status_t server_wait_idle(print_server_t *server, uint32_t timeout_ms)
{
    /* TODO: boucle : snapshot ; aucun client running && queued_count == 0 &&
     *       toutes imprimantes IDLE/PAUSED sans job -> PQ_OK ; time_sleep_ms(50). */
    PQ_UNUSED(server);
    PQ_UNUSED(timeout_ms);
    return PQ_ERR_NOT_IMPLEMENTED;
}

const char *server_phase_str(server_phase_t phase)
{
    /* TODO */
    PQ_UNUSED(phase);
    return "?";
}
