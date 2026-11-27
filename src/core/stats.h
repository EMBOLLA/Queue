/**
 * @file stats.h
 * @brief Métriques globales du serveur (compteurs, temps d'attente, débit).
 *
 * Rôle : mesurer l'effet des paramètres (nb d'imprimantes, taille de file,
 * aging...) : c'est ce qui donne des chiffres à présenter pendant l'exposé.
 *
 * Concurrence : un mutex interne. Écrit par les imprimantes, les clients et le
 * serveur ; lu par la GUI via stats_get_snapshot(). Dans l'ordre global des
 * verrous, stats vient APRÈS queue et printer : on peut l'appeler en tenant
 * ces verrous, mais stats ne doit jamais appeler le core.
 *
 * Question d'exposé : pourquoi un mutex plutôt que des atomiques ? Chaque
 * compteur pris isolément pourrait être atomique, mais la cohérence ENTRE
 * compteurs (ex. total_wait_ms et jobs_completed pour la moyenne) exige de
 * les mettre à jour ensemble : section critique.
 */
#ifndef PQ_CORE_STATS_H
#define PQ_CORE_STATS_H

#include <stddef.h>
#include <stdint.h>

#include "core/job.h"
#include "util/common.h"

typedef struct stats stats_t;

/** @brief Copie cohérente des métriques à un instant donné. */
typedef struct stats_snapshot {
    uint64_t jobs_submitted;  /**< Push réussis. */
    uint64_t jobs_rejected;   /**< Push refusés (pleine, quota, fermée, timeout). */
    uint64_t jobs_completed;  /**< Terminés en DONE. */
    uint64_t jobs_cancelled;  /**< Terminés en CANCELLED. */
    uint64_t jobs_failed;     /**< Terminés en FAILED. */
    uint64_t jobs_promoted;   /**< Promotions par aging. Non tenu par stats_t (la file ne
                                   connaît pas les stats) : rempli par server_get_snapshot
                                   depuis job_queue_promotion_count(). */
    uint64_t pages_printed;   /**< Toutes pages confondues (y compris jobs annulés en cours). */
    uint64_t total_wait_ms;   /**< Somme des attentes en file des jobs démarrés. */
    uint64_t max_wait_ms;     /**< Pire attente observée. */
    uint64_t total_print_ms;  /**< Somme des durées d'impression. */
    double avg_wait_ms;       /**< total_wait_ms / jobs démarrés (0 si aucun). */
    double avg_print_ms;      /**< total_print_ms / jobs démarrés. */
    double jobs_per_minute;   /**< Débit depuis le démarrage. */
    size_t queue_peak;        /**< Taille max atteinte par la file. */
    uint64_t uptime_ms;       /**< Temps depuis stats_create. */
} stats_snapshot_t;

/** @brief Crée des stats à zéro (horloge de démarrage = maintenant). NULL si échec. */
stats_t *stats_create(void);

/** @brief Libère. @pre plus aucun thread ne l'utilise. */
void stats_destroy(stats_t *stats);

/** @brief Un push a réussi ; `queue_size_after` met à jour le pic. */
void stats_record_submitted(stats_t *stats, size_t queue_size_after);

/** @brief Un push a été refusé (quelle que soit la raison). */
void stats_record_rejected(stats_t *stats);

/** @brief Une page vient d'être imprimée. */
void stats_record_page(stats_t *stats);

/**
 * @brief Un job a atteint un état terminal : met à jour compteurs et temps.
 * @param job snapshot du job terminé (state terminal, timestamps remplis).
 */
void stats_record_finished(stats_t *stats, const job_snapshot_t *job);

/** @brief Copie cohérente (sous verrou) + calcul des moyennes. */
void stats_get_snapshot(stats_t *stats, stats_snapshot_t *out);

#endif /* PQ_CORE_STATS_H */
