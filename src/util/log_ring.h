/**
 * @file log_ring.h
 * @brief Tampon circulaire borné et thread-safe de lignes de log (workers -> GUI).
 *
 * Rôle : faire passer les logs des threads workers vers le thread GTK SANS
 * jamais toucher un widget hors du thread principal. Les workers poussent
 * (via le sink log_ring_sink), le timer GTK vide (log_ring_drain).
 *
 * C'est un 2e producteur/consommateur du projet, avec une politique OPPOSÉE
 * à celle de la file de jobs (bon point de comparaison pour l'exposé) :
 *  - file de jobs pleine  -> le producteur BLOQUE (backpressure : on ne perd
 *    jamais un job) ;
 *  - ring de logs plein   -> on ÉCRASE la plus ancienne ligne et on compte la
 *    perte (on ne bloque jamais un worker à cause d'une GUI lente).
 *
 * Verrou interne : FEUILLE absolue. Aucune fonction de ce module ne logge
 * (le sink est appelé sous le verrou du logger -> ce serait un deadlock).
 */
#ifndef PQ_UTIL_LOG_RING_H
#define PQ_UTIL_LOG_RING_H

#include <stddef.h>
#include <stdint.h>

#include "util/log.h"

/** Taille max d'une ligne stockée (au-delà : tronquée). */
#define LOG_RING_LINE_MAX 256

/** Une entrée copiée (pas de pointeur vers les buffers du logger). */
typedef struct log_ring_entry {
    log_level_t level;
    char text[LOG_RING_LINE_MAX]; /**< Ligne formatée par log_format_record. */
} log_ring_entry_t;

/** Type opaque : on ne manipule le mutex qu'à travers l'API. */
typedef struct log_ring log_ring_t;

/**
 * @brief Alloue un ring de `capacity` entrées (capacity >= 1).
 * @return le ring, ou NULL (capacity nulle / mémoire / mutex).
 */
log_ring_t *log_ring_create(size_t capacity);

/**
 * @brief Libère le ring. Précondition : plus aucun producteur (retirer le sink
 *        avec log_remove_sink AVANT d'appeler cette fonction).
 */
void log_ring_destroy(log_ring_t *ring);

/** @brief Ajoute une ligne ; si plein, écrase la plus ancienne et incrémente `dropped`. */
void log_ring_push(log_ring_t *ring, log_level_t level, const char *text);

/**
 * @brief Retire jusqu'à `max` lignes, des plus anciennes aux plus récentes.
 * @param out tableau d'au moins `max` entrées (fourni par l'appelant).
 * @return nombre d'entrées copiées.
 * Utilisation (timer GTK) :
 * @code
 *   log_ring_entry_t batch[64];
 *   size_t n = log_ring_drain(app->logs, batch, PQ_ARRAY_LEN(batch));
 *   log_view_append(app->log_view, batch, n);
 * @endcode
 */
size_t log_ring_drain(log_ring_t *ring, log_ring_entry_t *out, size_t max);

/** @brief Nombre de lignes actuellement en attente. */
size_t log_ring_size(log_ring_t *ring);

/** @brief Nombre total de lignes perdues (écrasées) depuis la création. */
uint64_t log_ring_dropped(log_ring_t *ring);

/**
 * @brief Adaptateur prêt à l'emploi pour log_add_sink.
 * @code
 *   log_add_sink(log_ring_sink, ring, &sink_id);
 * @endcode
 * @param user_data doit être un `log_ring_t *`.
 */
void log_ring_sink(const log_record_t *record, void *user_data);

#endif /* PQ_UTIL_LOG_RING_H */
