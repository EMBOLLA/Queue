/**
 * @file rng.h
 * @brief Générateur pseudo-aléatoire PAR THREAD (xorshift64*).
 *
 * Pourquoi pas rand() ? rand() partage un état global : l'appeler depuis
 * plusieurs threads est une data race (comportement indéfini en C11), et
 * rand_r() n'existe pas sous Windows. Ici chaque thread possède son propre
 * `rng_t`, initialisé avec une graine distincte -> aucune synchronisation,
 * et simulation reproductible à graine fixe (--seed).
 *
 * Utilisation :
 * @code
 *   rng_t rng;
 *   rng_seed(&rng, cfg->seed + (uint64_t)client_id);
 *   uint32_t pages = rng_range(&rng, 1, 20);
 * @endcode
 */
#ifndef PQ_UTIL_RNG_H
#define PQ_UTIL_RNG_H

#include <stdint.h>

/** État du générateur. Jamais partagé entre threads. */
typedef struct rng {
    uint64_t state; /**< Ne doit jamais valoir 0 (garanti par rng_seed). */
} rng_t;

/** @brief Initialise l'état (une graine 0 est remplacée par une constante). */
void rng_seed(rng_t *rng, uint64_t seed);

/** @brief Prochain entier 32 bits uniforme. */
uint32_t rng_next(rng_t *rng);

/** @brief Entier uniforme dans [min, max] (bornes incluses ; si min > max, renvoie min). */
uint32_t rng_range(rng_t *rng, uint32_t min, uint32_t max);

/** @brief Réel uniforme dans [0, 1). */
double rng_unit(rng_t *rng);

#endif /* PQ_UTIL_RNG_H */
