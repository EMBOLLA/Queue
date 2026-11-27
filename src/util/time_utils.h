/**
 * @file time_utils.h
 * @brief Mesure du temps, échéances pour pthread_cond_timedwait, pauses.
 *
 * Deux horloges pour deux usages, à ne pas mélanger :
 *  - MONOTONE (time_now_ms) : mesurer des durées (attente d'un job, temps
 *    d'impression). Ne recule jamais, insensible aux changements d'heure.
 *  - MURALE / REALTIME (time_now_realtime_ms) : horodater les logs ET construire
 *    l'échéance absolue de pthread_cond_timedwait, qui utilise CLOCK_REALTIME
 *    par défaut (pthread_condattr_setclock(CLOCK_MONOTONIC) n'est pas supporté
 *    partout, notamment par winpthreads).
 */
#ifndef PQ_UTIL_TIME_UTILS_H
#define PQ_UTIL_TIME_UTILS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/** Valeur « attendre indéfiniment » pour les paramètres timeout_ms du projet. */
#define PQ_WAIT_FOREVER UINT32_MAX

/**
 * @brief Temps monotone en millisecondes (origine arbitraire).
 * Utilisation : `uint64_t t0 = time_now_ms(); ...; uint64_t dt = time_now_ms() - t0;`
 */
uint64_t time_now_ms(void);

/** @brief Heure murale en millisecondes depuis l'epoch Unix (logs, timedwait). */
uint64_t time_now_realtime_ms(void);

/**
 * @brief Calcule l'échéance ABSOLUE « maintenant + delay_ms » pour pthread_cond_timedwait.
 *
 * Utilisation typique (attente interruptible) :
 * @code
 *   struct timespec deadline;
 *   time_deadline_from_now(&deadline, 200);
 *   while (!condition) {
 *       int rc = pthread_cond_timedwait(&cond, &lock, &deadline);
 *       if (rc == ETIMEDOUT) break;
 *   }
 * @endcode
 * Le deadline est calculé UNE fois avant la boucle : les réveils intempestifs
 * (spurious wakeups) ne rallongent pas l'attente.
 */
void time_deadline_from_now(struct timespec *out, uint64_t delay_ms);

/**
 * @brief Endort le thread appelant au moins `ms` millisecondes (nanosleep, reprise sur EINTR).
 * @warning NON interruptible : ne pas l'utiliser dans un worker qui doit réagir
 *          à une pause/annulation -> utiliser pthread_cond_timedwait.
 */
void time_sleep_ms(uint64_t ms);

/**
 * @brief Formate une heure murale en "AAAA-MM-JJ HH:MM:SS.mmm" (heure locale).
 * @return nombre de caractères écrits (hors '\0').
 */
size_t time_format_timestamp(uint64_t realtime_ms, char *buf, size_t size);

/** @brief Formate une heure murale en "HH:MM:SS" (pour la GUI). */
size_t time_format_clock(uint64_t realtime_ms, char *buf, size_t size);

/**
 * @brief Formate une durée en texte court : "850 ms", "12.4 s", "3 min 05 s".
 */
size_t time_format_duration(uint64_t duration_ms, char *buf, size_t size);

#endif /* PQ_UTIL_TIME_UTILS_H */
