/**
 * @file printer.h
 * @brief Imprimante simulée = thread CONSOMMATEUR de la file.
 *
 * Chaque printer_t possède un thread qui boucle :
 *   attendre (si en pause) -> job_queue_pop -> imprimer page par page -> rendre le job.
 *
 * « Imprimer » = attendre `ms_per_page` par page, mais de façon INTERRUPTIBLE :
 * pthread_cond_timedwait sur la condition `wake` de l'imprimante, et non
 * sleep(). Ainsi pause, annulation et arrêt sont pris en compte immédiatement
 * (sleep(2) rendrait l'imprimante sourde pendant 2 s).
 *
 * Machine à états :
 * ```mermaid
 * stateDiagram-v2
 *     [*] --> STOPPED : printer_create
 *     STOPPED --> IDLE : printer_start
 *     IDLE --> PRINTING : job_queue_pop + handoff
 *     PRINTING --> IDLE : job terminé, annulé ou en échec
 *     IDLE --> PAUSED : printer_pause
 *     PRINTING --> PAUSED : printer_pause (job conservé)
 *     PAUSED --> IDLE : printer_resume (sans job)
 *     PAUSED --> PRINTING : printer_resume (reprise à la page suivante)
 *     IDLE --> STOPPED : file fermée et vide
 *     PRINTING --> STOPPED : printer_request_stop (job FAILED)
 *     PAUSED --> STOPPED : printer_request_stop
 *     STOPPED --> [*] : printer_join
 * ```
 *
 * Concurrence :
 *  - `lock` protège state, paused, stop_requested, current_job (et les champs
 *    mutables de ce job), compteurs ;
 *  - `wake` est signalée par pause/resume/cancel/stop ;
 *  - la pause n'empêche pas un pop déjà en cours : si l'imprimante attendait
 *    dans job_queue_pop au moment de la pause, elle peut recevoir un job, qui
 *    attendra la reprise (documenté, acceptable).
 */
#ifndef PQ_CORE_PRINTER_H
#define PQ_CORE_PRINTER_H

#include <stdbool.h>
#include <stdint.h>

#include "core/job.h"
#include "core/job_queue.h"
#include "core/stats.h"
#include "util/common.h"

typedef struct printer printer_t;

/** @brief État observable d'une imprimante. */
typedef enum printer_state {
    PRINTER_STATE_IDLE = 0, /**< En attente d'un job (bloquée dans pop). */
    PRINTER_STATE_PRINTING, /**< Imprime current_job. */
    PRINTER_STATE_PAUSED,   /**< Mise en pause par l'utilisateur. */
    PRINTER_STATE_STOPPED   /**< Thread terminé ou jamais démarré. */
} printer_state_t;

/**
 * @brief Callback « job terminé » : appelé par le thread imprimante, HORS de
 *        tout verrou, quand le job atteint un état terminal.
 *
 * TRANSFERT DE PROPRIÉTÉ : le callback devient propriétaire du job et doit le
 * libérer (job_destroy) après l'avoir enregistré (stats, historique).
 * Au moment de l'appel, l'imprimante a déjà remis current_job à NULL : plus
 * personne ne peut trouver ce job via printer_cancel_job.
 */
typedef void (*printer_job_done_fn)(job_t *job, void *user_data);

/** @brief Paramètres d'une imprimante. */
typedef struct printer_config {
    int id;                  /**< Indice 0..N-1 (sert à l'ordre des verrous). */
    char name[PQ_NAME_MAX];  /**< Nom affiché / nom du thread ("printer-1"). */
    uint32_t ms_per_page;    /**< Durée d'une page (>= 1). */
} printer_config_t;

/** @brief Copie de l'état d'une imprimante pour la GUI / le headless. */
typedef struct printer_snapshot {
    int id;
    char name[PQ_NAME_MAX];
    printer_state_t state;
    uint32_t ms_per_page;
    bool has_job;            /**< true si `job` est valide. */
    job_snapshot_t job;      /**< Job en cours (si has_job). */
    uint64_t jobs_done;      /**< Jobs terminés par cette imprimante (tous états terminaux). */
    uint64_t pages_printed;  /**< Pages imprimées par cette imprimante. */
} printer_snapshot_t;

/**
 * @brief Crée une imprimante (thread NON démarré).
 * @param config    paramètres (copiés).
 * @param queue     file à consommer (non possédée, doit survivre à l'imprimante).
 * @param stats     métriques à alimenter (non possédées, peut être NULL).
 * @param on_done   callback de fin de job (non NULL).
 * @param user_data contexte du callback (le serveur).
 * @return l'imprimante (état STOPPED), ou NULL.
 */
printer_t *printer_create(const printer_config_t *config, job_queue_t *queue, stats_t *stats,
                          printer_job_done_fn on_done, void *user_data);

/**
 * @brief Libère l'imprimante. @pre thread joint (printer_join) ou jamais démarré.
 */
void printer_destroy(printer_t *printer);

/**
 * @brief Lance le thread (pthread_create sur la fonction de boucle interne).
 * @return PQ_OK, PQ_ERR_INVALID_STATE si déjà démarré, PQ_ERR_THREAD si échec.
 */
pq_status_t printer_start(printer_t *printer);

/**
 * @brief Demande l'arrêt IMMÉDIAT (mode ABORT) : le job en cours est interrompu
 *        à la fin de la page courante et passe FAILED. Non bloquant.
 * @note Pour un arrêt en mode DRAIN, NE PAS appeler cette fonction : fermer la
 *       file suffit (pop renverra QUEUE_CLOSED une fois la file vidée).
 */
void printer_request_stop(printer_t *printer);

/**
 * @brief Attend la fin du thread (pthread_join). Bloquant.
 * @pre la file est fermée ou printer_request_stop a été appelé, sinon blocage infini.
 * @return PQ_OK, PQ_ERR_INVALID_STATE si jamais démarré.
 */
pq_status_t printer_join(printer_t *printer);

/** @brief Met en pause (effet entre deux pages). Idempotent. */
pq_status_t printer_pause(printer_t *printer);

/** @brief Reprend après une pause (signal sur `wake`). Idempotent. */
pq_status_t printer_resume(printer_t *printer);

/**
 * @brief Annule le job `id` s'il est en cours d'impression sur cette imprimante.
 * @return PQ_OK (flag posé + imprimante réveillée), ou PQ_ERR_NOT_FOUND.
 * @note Conçue pour être appelée par server_cancel_job SOUS le verrou de la
 *       file (ordre queue -> printer respecté).
 */
pq_status_t printer_cancel_job(printer_t *printer, job_id_t id);

/** @brief Copie cohérente de l'état (sous le verrou de l'imprimante). */
void printer_get_snapshot(printer_t *printer, printer_snapshot_t *out);

/** @brief Identifiant (immuable). */
int printer_get_id(const printer_t *printer);

/** @brief "inactive", "impression", "pause", "arrêtée" (chaîne statique). */
const char *printer_state_str(printer_state_t state);

#endif /* PQ_CORE_PRINTER_H */
