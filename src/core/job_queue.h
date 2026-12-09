/**
 * @file job_queue.h
 * @brief File d'attente BORNÉE, À PRIORITÉS, thread-safe : cœur de l'exposé.
 *
 * Modèle producteurs/consommateurs :
 *  - producteurs  : clients simulés + GUI  -> job_queue_push()
 *  - consommateurs: imprimantes            -> job_queue_pop()
 *
 * Synchronisation (1 mutex + 2 variables de condition) :
 *  - `lock`      : protège TOUT l'état de la file (listes, compteurs, closed) ;
 *  - `not_empty` : signalée après un push   -> réveille UN consommateur ;
 *  - `not_full`  : signalée après un pop/remove -> réveille UN producteur ;
 *  - close()     : broadcast sur les DEUX -> réveille tout le monde pour sortir.
 *
 * Structure : 3 FIFO (une par priorité) en listes chaînées INTRUSIVES
 * (job->next) : push/pop en O(1) et aucune allocation sous verrou.
 *
 * Ordre de service : on sert toujours la FIFO de plus haute priorité non vide.
 * Anti-famine (aging) : avant chaque pop, la priorité effective de chaque job
 * est recalculée : initial_priority - floor(attente / aging_threshold_ms),
 * bornée à HIGH. Un job BASSE qui a attendu 2 seuils passe donc HAUTE.
 *
 * Invariants (vrais à chaque fois que le verrou est relâché) :
 *  - I1 : size == somme des longueurs des 3 FIFO ;
 *  - I2 : 0 <= size <= capacity ;
 *  - I3 : tout job présent a state == JOB_STATE_QUEUED et priority == indice de sa FIFO ;
 *  - I4 : closed ne repasse jamais à false.
 *
 * Ordre des verrous : queue -> printer[i] -> stats -> log (docs/CONCURRENCY.md).
 */
#ifndef PQ_CORE_JOB_QUEUE_H
#define PQ_CORE_JOB_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/job.h"
#include "util/common.h"

/** Type opaque : les champs (mutex, listes) ne sont accessibles que dans job_queue.c. */
typedef struct job_queue job_queue_t;

/** @brief Paramètres de création de la file. */
typedef struct job_queue_config {
    size_t capacity;             /**< Places (>= 1). */
    uint32_t per_owner_quota;    /**< Max de jobs en file par owner (0 = illimité). */
    uint32_t aging_threshold_ms; /**< Seuil de promotion (0 = pas d'aging). */
} job_queue_config_t;

/**
 * @brief Callback de transfert de propriété, appelé par job_queue_pop()
 *        SOUS le verrou de la file, juste après le retrait du job.
 *
 * Rôle : fermer la « fenêtre de course » entre « le job sort de la file » et
 * « l'imprimante le déclare comme son job courant ». Sans ce callback, pendant
 * ce court instant le job n'est visible NULLE PART : un server_cancel_job()
 * qui tombe dans cette fenêtre répondrait « introuvable » alors que le job va
 * être imprimé. Avec le handoff, sous le verrou de la file, le job est
 * TOUJOURS soit dans la file, soit dans `printer->current_job`.
 *
 * Contraintes : rapide, non bloquant, ne prend que des verrous situés APRÈS
 * la file dans l'ordre global (printer, stats, log). Typiquement :
 * lock(printer) ; printer->current_job = job ; job->state = PRINTING ; unlock.
 */
typedef void (*job_queue_handoff_fn)(job_t *job, void *user_data);

/**
 * @brief Crée une file vide, ouverte.
 * @return la file, ou NULL (config invalide, mémoire, échec pthread_*_init).
 */
job_queue_t *job_queue_create(const job_queue_config_t *config);

/**
 * @brief Détruit la file et LIBÈRE les jobs restants (job_destroy).
 * @pre Plus aucun thread n'utilise la file (tous joints). Détruire un mutex
 *      ou une condition sur laquelle un thread attend = comportement indéfini.
 */
void job_queue_destroy(job_queue_t *queue);

/**
 * @brief Ajoute un job (PRODUCTEUR). Bloque tant que la file est pleine.
 *
 * Schéma canonique à implémenter :
 * @code
 *   lock
 *   while (size == capacity && !closed && pas expiré)   // WHILE, pas IF !
 *       cond_timedwait(not_full)                         // (ou cond_wait si FOREVER)
 *   if closed            -> unlock, return PQ_ERR_QUEUE_CLOSED
 *   if size == capacity  -> unlock, return PQ_ERR_QUEUE_FULL (timeout 0) / PQ_ERR_TIMEOUT
 *   if quota dépassé     -> unlock, return PQ_ERR_QUOTA_EXCEEDED
 *   insérer en queue de fifo[job->priority], size++, state = QUEUED, enqueued_at = now
 *   signal(not_empty)
 *   unlock
 * @endcode
 *
 * @param queue      la file.
 * @param job        job à insérer (state CREATED). En cas de SUCCÈS la file en
 *                   devient propriétaire ; en cas d'ÉCHEC l'appelant le reste.
 * @param timeout_ms 0 = essai non bloquant (obligatoire depuis le thread GTK !),
 *                   PQ_WAIT_FOREVER = attente illimitée, sinon délai max.
 * @return PQ_OK, PQ_ERR_QUEUE_FULL, PQ_ERR_TIMEOUT, PQ_ERR_QUEUE_CLOSED,
 *         PQ_ERR_QUOTA_EXCEEDED, PQ_ERR_INVALID_ARG.
 */
pq_status_t job_queue_push(job_queue_t *queue, job_t *job, uint32_t timeout_ms);

/**
 * @brief Retire le job le plus prioritaire (CONSOMMATEUR). Bloque tant que la file est vide.
 *
 * @code
 *   lock
 *   while (size == 0 && !closed)
 *       cond_wait(not_empty)
 *   if size == 0 (donc closed)  -> unlock, return PQ_ERR_QUEUE_CLOSED
 *   appliquer l'aging ; retirer la tête de la 1re FIFO non vide ; size--
 *   if handoff : handoff(job, user_data)     // toujours sous le verrou
 *   signal(not_full)
 *   unlock
 * @endcode
 * En mode fermé, pop continue à rendre les jobs restants (vidage / DRAIN) et ne
 * renvoie PQ_ERR_QUEUE_CLOSED qu'une fois la file vide.
 *
 * @param queue     la file.
 * @param out_job   reçoit le job (propriété : l'appelant / le destinataire du handoff).
 * @param handoff   callback de transfert (NULL accepté, ex. dans les tests).
 * @param user_data contexte du callback.
 * @return PQ_OK, PQ_ERR_QUEUE_CLOSED (fermée ET vide), PQ_ERR_INVALID_ARG.
 */
pq_status_t job_queue_pop(job_queue_t *queue, job_t **out_job, job_queue_handoff_fn handoff,
                          void *user_data);

/**
 * @brief Retire un job précis encore en file (annulation d'un job en attente).
 * @param out_job reçoit le job retiré (propriété : l'appelant), si trouvé.
 * @return PQ_OK, ou PQ_ERR_NOT_FOUND (déjà pris par une imprimante / inexistant).
 * @note Signale not_full (une place s'est libérée).
 */
pq_status_t job_queue_remove(job_queue_t *queue, job_id_t id, job_t **out_job);

/**
 * @brief Ferme la file : plus aucun push accepté, réveil de TOUS les threads en attente.
 *
 * Idempotent. Après close :
 *  - push -> PQ_ERR_QUEUE_CLOSED immédiatement (y compris pour ceux qui attendaient) ;
 *  - pop  -> rend les jobs restants puis PQ_ERR_QUEUE_CLOSED.
 * C'est LE mécanisme d'arrêt propre des threads (pas de pthread_cancel).
 */
void job_queue_close(job_queue_t *queue);

/** @brief true si job_queue_close a été appelé. */
bool job_queue_is_closed(job_queue_t *queue);

/**
 * @brief Retire TOUS les jobs restants d'un coup (arrêt ABORT).
 * @return tête d'une liste chaînée via job->next (propriété : l'appelant, qui
 *         doit parcourir, marquer CANCELLED/FAILED et détruire), ou NULL.
 *         Lire `next` puis le remettre à NULL AVANT job_destroy (en debug,
 *         job_destroy refuse un job encore chaîné).
 * @note Signale not_full en broadcast.
 */
job_t *job_queue_take_all(job_queue_t *queue);

/** @brief Nombre de jobs en file (valeur instantanée, peut changer juste après). */
size_t job_queue_size(job_queue_t *queue);

/** @brief Capacité configurée (immuable). */
size_t job_queue_capacity(const job_queue_t *queue);

/** @brief Nombre total de promotions par aging depuis la création (sous verrou). */
uint64_t job_queue_promotion_count(job_queue_t *queue);

/** @brief Nombre de jobs en file appartenant à `owner`. */
size_t job_queue_count_by_owner(job_queue_t *queue, const char *owner);

/**
 * @brief Copie l'état de la file, dans l'ORDRE où les jobs seront servis.
 * @param out tableau fourni par l'appelant.
 * @param max taille de `out`.
 * @return nombre de snapshots écrits (<= max).
 * @note Prend le verrou de la file, ne garde aucun pointeur : sûr pour la GUI.
 */
size_t job_queue_snapshot(job_queue_t *queue, job_snapshot_t *out, size_t max);

/**
 * @brief Exécute `fn` SOUS le verrou de la file.
 *
 * Rôle : permettre à server_cancel_job() de chercher atomiquement un job
 * « dans la file OU chez une imprimante » sans que le job puisse passer de
 * l'un à l'autre pendant la recherche (voir job_queue_handoff_fn).
 * `fn` ne doit appeler aucune fonction job_queue_* qui prend le verrou (mutex
 * non récursif -> auto-deadlock) : seules les variantes suffixées `_locked`
 * sont permises. Elle peut prendre les verrous printer/stats/log.
 * @return la valeur renvoyée par fn.
 */
pq_status_t job_queue_with_lock(job_queue_t *queue, pq_status_t (*fn)(void *ctx), void *ctx);

/**
 * @brief Variante de job_queue_remove utilisable DANS un job_queue_with_lock
 *        (suppose le verrou déjà détenu par l'appelant).
 */
pq_status_t job_queue_remove_locked(job_queue_t *queue, job_id_t id, job_t **out_job);

#endif /* PQ_CORE_JOB_QUEUE_H */
