/**
 * @file client.h
 * @brief Utilisateur simulé = thread PRODUCTEUR de jobs.
 *
 * Chaque client_t possède un thread qui, `job_count` fois (ou indéfiniment) :
 *   attend un délai aléatoire (interruptible) -> tire un document aléatoire
 *   (pages, priorité) -> le soumet via la fonction `submit` injectée.
 *
 * Inversion de dépendance : le client ne connaît PAS le serveur. Il reçoit un
 * pointeur de fonction `client_submit_fn` + un contexte. Le serveur possède les
 * clients ET les clients appellent le serveur : sans cette indirection on
 * aurait une dépendance circulaire server.h <-> client.h. Bonus : les tests
 * peuvent brancher un faux `submit` qui compte les appels.
 *
 * Concurrence : `lock` + `wake` permettent d'interrompre l'attente entre deux
 * soumissions (client_request_stop). Le RNG est privé au thread : pas de verrou.
 */
#ifndef PQ_CORE_CLIENT_H
#define PQ_CORE_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#include "core/job.h"
#include "util/common.h"

typedef struct client client_t;

/**
 * @brief Fonction de soumission injectée (implémentée par le serveur).
 * @param ctx      contexte opaque (le serveur).
 * @param owner    nom du client.
 * @param title    nom du document.
 * @param pages    nombre de pages.
 * @param priority priorité tirée.
 * @param out_id   reçoit l'id attribué (peut être NULL).
 * @return PQ_OK, ou l'erreur de job_queue_push (QUEUE_FULL, QUOTA, CLOSED...).
 *         PQ_ERR_QUEUE_CLOSED signifie « le serveur s'arrête » : le client doit sortir.
 */
typedef pq_status_t (*client_submit_fn)(void *ctx, const char *owner, const char *title,
                                        uint32_t pages, job_priority_t priority,
                                        job_id_t *out_id);

/** @brief Paramètres d'un client simulé. */
typedef struct client_config {
    int id;                    /**< Indice 0..M-1. */
    char name[PQ_NAME_MAX];    /**< Nom utilisateur ("alice", "bob"... ou "user-3"). */
    uint32_t job_count;        /**< Nombre de jobs à soumettre (0 = infini). */
    uint32_t min_delay_ms;     /**< Délai min entre deux soumissions. */
    uint32_t max_delay_ms;     /**< Délai max. */
    uint32_t min_pages;        /**< Pages min. */
    uint32_t max_pages;        /**< Pages max. */
    uint32_t high_priority_pct;/**< % de jobs HAUTE. */
    uint32_t low_priority_pct; /**< % de jobs BASSE (le reste : NORMALE). */
    uint64_t seed;             /**< Graine du RNG privé du thread. */
} client_config_t;

/** @brief Copie de l'état d'un client. */
typedef struct client_snapshot {
    int id;
    char name[PQ_NAME_MAX];
    bool running;        /**< Thread actif (pas encore terminé). */
    uint32_t job_count;  /**< Objectif (0 = infini). */
    uint32_t submitted;  /**< Soumissions acceptées. */
    uint32_t rejected;   /**< Soumissions refusées. */
} client_snapshot_t;

/**
 * @brief Crée un client (thread NON démarré).
 * @param config     paramètres (copiés).
 * @param submit     fonction de soumission (non NULL).
 * @param submit_ctx contexte passé à submit.
 * @return le client, ou NULL.
 */
client_t *client_create(const client_config_t *config, client_submit_fn submit, void *submit_ctx);

/** @brief Libère. @pre thread joint ou jamais démarré. */
void client_destroy(client_t *client);

/** @brief Lance le thread producteur. PQ_OK / PQ_ERR_INVALID_STATE / PQ_ERR_THREAD. */
pq_status_t client_start(client_t *client);

/**
 * @brief Demande l'arrêt : interrompt l'attente en cours (signal sur `wake`).
 * @note Si le client est bloqué DANS submit (file pleine, attente illimitée),
 *       seul job_queue_close() peut le débloquer : le serveur ferme donc la
 *       file avant de joindre les clients.
 */
void client_request_stop(client_t *client);

/** @brief pthread_join. Bloquant. */
pq_status_t client_join(client_t *client);

/** @brief true tant que le thread n'a pas fini sa boucle. */
bool client_is_running(client_t *client);

/** @brief Copie cohérente de l'état. */
void client_get_snapshot(client_t *client, client_snapshot_t *out);

#endif /* PQ_CORE_CLIENT_H */
