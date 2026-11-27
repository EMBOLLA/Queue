/**
 * @file job.h
 * @brief Job d'impression : données, cycle de vie, propriété, snapshot.
 *
 * Cycle de vie (états) :
 * ```mermaid
 * stateDiagram-v2
 *     [*] --> CREATED : job_create
 *     CREATED --> QUEUED : job_queue_push
 *     QUEUED --> PRINTING : job_queue_pop + handoff
 *     QUEUED --> CANCELLED : server_cancel_job
 *     PRINTING --> DONE : dernière page imprimée
 *     PRINTING --> CANCELLED : cancel_requested
 *     PRINTING --> FAILED : arrêt ABORT
 *     DONE --> [*]
 *     CANCELLED --> [*]
 *     FAILED --> [*]
 * ```
 *
 * RÈGLE DE PROPRIÉTÉ (la plus importante du projet) :
 * à tout instant un `job_t *` a UN SEUL propriétaire, qui seul peut le modifier
 * ou le libérer :
 *   1. le créateur (client / GUI)     : après job_create ;
 *   2. la file (job_queue_t)          : après un push réussi ;
 *   3. l'imprimante (printer_t)       : après le handoff du pop ;
 *   4. le serveur (callback "done")   : qui enregistre les stats/historique
 *                                        puis appelle job_destroy.
 * Un push ÉCHOUÉ rend la propriété à l'appelant (qui doit détruire le job).
 * Personne d'autre ne garde de pointeur : la GUI ne voit que des job_snapshot_t.
 *
 * Champs et concurrence :
 *  - « immuables » : écrits par job_create, ensuite seulement lus -> lisibles
 *    sans verrou par le propriétaire courant ;
 *  - « mutables » : modifiés uniquement par le propriétaire courant, SOUS le
 *    verrou qui protège ce propriétaire (verrou de la file quand le job est en
 *    file, verrou de l'imprimante quand il est en impression) : c'est ce qui
 *    permet aux snapshots d'être cohérents ;
 *  - `cancel_requested` : atomique, peut être posé par n'importe quel thread.
 */
#ifndef PQ_CORE_JOB_H
#define PQ_CORE_JOB_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "util/common.h"

/** Identifiant unique, strictement croissant, jamais réutilisé (0 = invalide). */
typedef uint64_t job_id_t;
#define JOB_ID_INVALID ((job_id_t)0)

/**
 * @brief Priorité d'un job. Valeur numérique PLUS PETITE = PLUS URGENTE
 * (sert directement d'indice dans les FIFO de la file).
 */
typedef enum job_priority {
    JOB_PRIORITY_HIGH = 0,
    JOB_PRIORITY_NORMAL = 1,
    JOB_PRIORITY_LOW = 2,
    JOB_PRIORITY_COUNT = 3 /**< Nombre de niveaux (taille des tableaux). */
} job_priority_t;

/** @brief État courant d'un job (voir diagramme en tête de fichier). */
typedef enum job_state {
    JOB_STATE_CREATED = 0, /**< Alloué, pas encore en file. */
    JOB_STATE_QUEUED,      /**< En file d'attente. */
    JOB_STATE_PRINTING,    /**< Pris en charge par une imprimante. */
    JOB_STATE_DONE,        /**< Imprimé entièrement. (terminal) */
    JOB_STATE_CANCELLED,   /**< Annulé (en file ou pendant l'impression). (terminal) */
    JOB_STATE_FAILED       /**< Échec (ex. arrêt ABORT du serveur). (terminal) */
} job_state_t;

/**
 * @brief Un job d'impression.
 *
 * Utilisation : toujours créé par job_create(), jamais sur la pile, jamais copié
 * par valeur (il contient un atomique et un lien intrusif).
 */
typedef struct job {
    /* ---- Immuables après job_create ---- */
    job_id_t id;                     /**< Unique, attribué par job_create. */
    char owner[PQ_NAME_MAX];         /**< Utilisateur soumetteur ("alice", "gui"...). */
    char title[PQ_TITLE_MAX];        /**< Nom du document. */
    uint32_t pages;                  /**< Nombre total de pages (>= 1). */
    job_priority_t initial_priority; /**< Priorité demandée à la soumission. */
    uint64_t created_at_ms;          /**< time_now_ms() à la création. */

    /* ---- Mutables, par le propriétaire courant, sous son verrou ---- */
    job_priority_t priority; /**< Priorité effective (peut monter par aging). */
    job_state_t state;       /**< État courant. */
    uint64_t enqueued_at_ms; /**< Entrée en file (base du calcul d'aging/attente). */
    uint64_t started_at_ms;  /**< Début d'impression (0 si jamais imprimé). */
    uint64_t finished_at_ms; /**< Passage à un état terminal. */
    uint32_t pages_printed;  /**< Progression (0..pages). */
    int printer_id;          /**< Imprimante assignée (-1 si aucune). */

    /* ---- Partagé ---- */
    atomic_bool cancel_requested; /**< Demande d'annulation coopérative. */

    /* ---- Lien intrusif : réservé à job_queue, sous le verrou de la file ---- */
    struct job *next;
} job_t;

/**
 * @brief Copie figée d'un job, sans pointeur : peut traverser les threads,
 *        être stockée par la GUI, survivre au job d'origine.
 */
typedef struct job_snapshot {
    job_id_t id;
    char owner[PQ_NAME_MAX];
    char title[PQ_TITLE_MAX];
    uint32_t pages;
    uint32_t pages_printed;
    job_priority_t initial_priority;
    job_priority_t priority;
    job_state_t state;
    int printer_id;
    bool cancel_requested;
    uint64_t created_at_ms;
    uint64_t enqueued_at_ms;
    uint64_t started_at_ms;
    uint64_t finished_at_ms;
} job_snapshot_t;

/**
 * @brief Alloue et initialise un job (état CREATED, id unique).
 *
 * @param owner    nom de l'utilisateur (non NULL, tronqué si trop long).
 * @param title    nom du document (non NULL, tronqué si trop long).
 * @param pages    nombre de pages (>= 1).
 * @param priority priorité demandée (< JOB_PRIORITY_COUNT).
 * @return le job (propriété : l'appelant), ou NULL si argument invalide / mémoire.
 * @note Thread-safe : l'id vient d'un compteur atomique global
 *       (atomic_fetch_add), deux threads ne reçoivent jamais le même id.
 * @code
 *   job_t *job = job_create("alice", "rapport.pdf", 12, JOB_PRIORITY_NORMAL);
 *   if (job == NULL) return PQ_ERR_NO_MEMORY;
 * @endcode
 */
job_t *job_create(const char *owner, const char *title, uint32_t pages, job_priority_t priority);

/**
 * @brief Libère un job. NULL accepté (no-op).
 * @pre L'appelant en est le propriétaire et le job n'est plus dans aucune file.
 */
void job_destroy(job_t *job);

/**
 * @brief Demande l'annulation (coopérative) du job. Thread-safe, non bloquant.
 *
 * Ne fait que poser le flag atomique : c'est le propriétaire (l'imprimante)
 * qui le constate entre deux pages et arrête proprement. Pour réveiller une
 * imprimante en attente, passer par printer_cancel_job() / server_cancel_job().
 */
void job_request_cancel(job_t *job);

/** @brief Lit le flag d'annulation (atomique, thread-safe). */
bool job_is_cancel_requested(const job_t *job);

/**
 * @brief Copie l'état du job dans `out`.
 * @pre Appelant = propriétaire OU détenteur du verrou qui protège le job
 *      (sinon la copie peut être incohérente : data race).
 */
void job_to_snapshot(const job_t *job, job_snapshot_t *out);

/** @brief true pour DONE, CANCELLED, FAILED. */
bool job_state_is_terminal(job_state_t state);

/** @brief "en attente", "impression"... (chaîne statique, pour logs et GUI). */
const char *job_state_str(job_state_t state);

/** @brief "haute", "normale", "basse" (chaîne statique). */
const char *job_priority_str(job_priority_t priority);

/**
 * @brief Temps passé en file : started_at (ou now si pas démarré) - enqueued_at.
 * @param snap  snapshot du job.
 * @param now_ms time_now_ms() courant.
 */
uint64_t job_snapshot_wait_ms(const job_snapshot_t *snap, uint64_t now_ms);

#endif /* PQ_CORE_JOB_H */
