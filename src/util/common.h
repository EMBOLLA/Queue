/**
 * @file common.h
 * @brief Définitions transverses : codes de retour, constantes, macros utilitaires.
 *
 * Inclus par tous les modules. Ne dépend d'aucun autre header du projet.
 *
 * Convention d'erreur du projet :
 *  - toute fonction faillible renvoie un `pq_status_t` (PQ_OK == 0 en cas de succès) ;
 *  - les constructeurs (`xxx_create`) renvoient un pointeur, NULL en cas d'échec ;
 *  - aucune fonction de bibliothèque n'appelle `exit()` : seule `pq_panic()` peut
 *    interrompre le programme, et uniquement pour une violation d'invariant
 *    (ex. `pthread_mutex_lock` qui échoue = bug, pas une erreur récupérable).
 */
#ifndef PQ_UTIL_COMMON_H
#define PQ_UTIL_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef PQ_VERSION
#define PQ_VERSION "0.0.0-dev"
#endif

/** Longueur max (octets, '\0' inclus) d'un nom court : utilisateur, imprimante, thread. */
#define PQ_NAME_MAX 32
/** Longueur max (octets, '\0' inclus) d'un titre de document. */
#define PQ_TITLE_MAX 64

/**
 * @brief Code de retour unique pour tout le projet.
 *
 * Rôle : uniformiser la gestion d'erreur entre modules (pas d'errno global,
 * pas de -1 magique). Utilisation :
 * @code
 *   pq_status_t st = job_queue_push(q, job, 0);
 *   if (st != PQ_OK) {
 *       LOG_WARN("push refusé : %s", pq_status_str(st));
 *   }
 * @endcode
 */
typedef enum pq_status {
    PQ_OK = 0,              /**< Succès. */
    PQ_ERR_INVALID_ARG,     /**< Paramètre NULL / hors bornes. */
    PQ_ERR_NO_MEMORY,       /**< malloc/calloc a échoué. */
    PQ_ERR_QUEUE_FULL,      /**< File pleine et délai d'attente nul ou expiré. */
    PQ_ERR_QUEUE_CLOSED,    /**< File fermée : plus de push possible, pop vide. */
    PQ_ERR_TIMEOUT,         /**< Délai d'attente expiré. */
    PQ_ERR_NOT_FOUND,       /**< Élément (job, imprimante...) introuvable. */
    PQ_ERR_INVALID_STATE,   /**< Opération impossible dans l'état courant. */
    PQ_ERR_QUOTA_EXCEEDED,  /**< Quota de jobs par utilisateur atteint. */
    PQ_ERR_LIMIT_REACHED,   /**< Capacité maximale atteinte (ex. PQ_MAX_PRINTERS). */
    PQ_ERR_THREAD,          /**< Échec d'une primitive pthread (create, init...). */
    PQ_ERR_IO,              /**< Erreur d'entrée/sortie (fichier de log...). */
    PQ_ERR_NOT_IMPLEMENTED, /**< Stub pas encore implémenté. */
    PQ_STATUS_COUNT         /**< Sentinelle, ne pas utiliser comme valeur. */
} pq_status_t;

/**
 * @brief Libellé lisible d'un code de retour.
 * @param status code à traduire.
 * @return chaîne statique (jamais NULL, jamais à libérer).
 * @note Thread-safe (lecture d'une table constante).
 */
const char *pq_status_str(pq_status_t status);

/**
 * @brief Arrête le programme suite à une violation d'invariant.
 *
 * Rôle : point unique de « crash contrôlé » ; logge en FATAL (avec fichier/ligne)
 * puis appelle abort() pour obtenir un core dump / un arrêt sous gdb.
 * Utilisation : jamais directement, passer par PQ_PANIC() ou PQ_PTHREAD_CHECK().
 */
#if defined(__GNUC__)
__attribute__((noreturn))
#endif
void pq_panic(const char *file, int line, const char *func, const char *message);

/** Arrête le programme avec un message (violation d'invariant). */
#define PQ_PANIC(msg) pq_panic(__FILE__, __LINE__, __func__, (msg))

/**
 * @brief Vérifie le code de retour d'un appel pthread qui ne DOIT pas échouer.
 *
 * Les fonctions pthread renvoient 0 ou un code d'erreur (elles ne posent pas errno).
 * Un échec de lock/unlock/signal signifie un bug (mutex détruit, double unlock...) :
 * on panique plutôt que de continuer avec un état incohérent.
 * @code
 *   PQ_PTHREAD_CHECK(pthread_mutex_lock(&q->lock));
 * @endcode
 * Ne PAS l'utiliser sur pthread_cond_timedwait (ETIMEDOUT est un retour normal)
 * ni sur pthread_create (échec récupérable -> PQ_ERR_THREAD).
 */
#define PQ_PTHREAD_CHECK(call)                                                 \
    do {                                                                       \
        int pq_rc_ = (call);                                                   \
        if (pq_rc_ != 0) {                                                     \
            pq_panic(__FILE__, __LINE__, __func__, #call " a échoué");         \
        }                                                                      \
    } while (0)

/** Supprime le warning « paramètre inutilisé » (utile dans les stubs). */
#define PQ_UNUSED(x) ((void)(x))

/** Nombre d'éléments d'un tableau statique (PAS d'un pointeur). */
#define PQ_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define PQ_MIN(a, b) ((a) < (b) ? (a) : (b))
#define PQ_MAX(a, b) ((a) > (b) ? (a) : (b))

/**
 * @brief Copie bornée d'une chaîne, toujours terminée par '\0'.
 *
 * Rôle : remplace strncpy (qui ne termine pas toujours) et strdup (allocation).
 * @param dst  buffer destination (non NULL).
 * @param size taille totale de dst en octets (> 0).
 * @param src  chaîne source (NULL accepté -> chaîne vide).
 * @return true si src tenait entièrement, false si elle a été tronquée.
 */
bool pq_strlcpy(char *dst, size_t size, const char *src);

#endif /* PQ_UTIL_COMMON_H */
