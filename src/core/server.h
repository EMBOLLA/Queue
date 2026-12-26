/**
 * @file server.h
 * @brief Serveur d'impression : façade qui orchestre file, imprimantes, clients, stats.
 *
 * C'est la SEULE API que voient main.c, le mode headless et la GUI :
 *   create -> start -> (submit / cancel / pause / snapshot)* -> stop -> destroy
 *
 * Threads créés par server_start :
 *   N threads imprimante (consommateurs) puis M threads client (producteurs).
 * Le thread appelant (main ou GTK) n'est jamais bloqué longtemps par l'API,
 * SAUF server_stop() (qui joint tous les threads) et server_wait_idle().
 *
 * Ordre GLOBAL des verrous (du plus externe au plus interne) :
 * ```mermaid
 * flowchart LR
 *     LC[server.lifecycle] --> Q[queue]
 *     Q --> P["printer[0..N-1]<br/>indice croissant"]
 *     P --> C["client[i]"]
 *     C --> H[server.history]
 *     H --> S[stats]
 *     S --> LG[log]
 *     LG --> LR[log_ring]
 * ```
 * Un thread ne prend un verrou que s'il ne tient aucun verrou situé APRÈS lui
 * dans cette liste. C'est ce qui rend l'interblocage impossible (pas de cycle
 * dans le graphe d'attente). Voir docs/CONCURRENCY.md.
 */
#ifndef PQ_CORE_SERVER_H
#define PQ_CORE_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/client.h"
#include "core/job.h"
#include "core/printer.h"
#include "core/stats.h"
#include "util/common.h"
#include "util/config.h"

/** Taille de l'historique des derniers jobs terminés conservés pour l'affichage. */
#define SERVER_HISTORY_MAX 64

typedef struct print_server print_server_t;

/** @brief Phase du cycle de vie du serveur. */
typedef enum server_phase {
    SERVER_PHASE_CREATED = 0, /**< Créé, threads non lancés. */
    SERVER_PHASE_RUNNING,     /**< Threads actifs, soumissions acceptées. */
    SERVER_PHASE_STOPPING,    /**< Arrêt en cours (file fermée, join en cours). */
    SERVER_PHASE_STOPPED      /**< Tous les threads joints. */
} server_phase_t;

/**
 * @brief Photographie complète de l'état, sans aucun pointeur vers le core.
 *
 * Volumineuse (jusqu'à PQ_MAX_QUEUE_CAPACITY jobs) : l'allouer UNE fois avec
 * server_snapshot_alloc() et la réutiliser à chaque rafraîchissement.
 * Cohérence : chaque section est cohérente en elle-même (prise sous son
 * verrou) ; entre deux sections un job peut avoir avancé, ce qui est acceptable pour
 * de l'affichage.
 */
typedef struct server_snapshot {
    server_phase_t phase;
    uint64_t taken_at_ms; /**< time_now_ms() au moment de la capture. */

    size_t queue_capacity;
    size_t queued_count;                          /**< Jobs en file. */
    job_snapshot_t queued[PQ_MAX_QUEUE_CAPACITY]; /**< Dans l'ordre de service. */

    size_t printer_count;
    printer_snapshot_t printers[PQ_MAX_PRINTERS];

    size_t client_count;
    client_snapshot_t clients[PQ_MAX_CLIENTS];

    size_t history_count;                         /**< Jobs terminés (plus récent d'abord). */
    job_snapshot_t history[SERVER_HISTORY_MAX];

    stats_snapshot_t stats;
} server_snapshot_t;

/**
 * @brief Construit le serveur à partir de la config (copiée) : file, stats,
 *        imprimantes et clients créés mais AUCUN thread lancé.
 * @return le serveur (phase CREATED), ou NULL (le détail est loggé).
 */
print_server_t *server_create(const pq_config_t *config);

/**
 * @brief Libère tout. Si le serveur tourne encore, appelle d'abord server_stop
 *        avec le mode de la config.
 */
void server_destroy(print_server_t *server);

/**
 * @brief Lance les threads : imprimantes D'ABORD (consommateurs prêts), puis clients.
 * @return PQ_OK, PQ_ERR_INVALID_STATE (pas en phase CREATED), PQ_ERR_THREAD
 *         (dans ce cas les threads déjà lancés sont arrêtés proprement).
 */
pq_status_t server_start(print_server_t *server);

/**
 * @brief Arrête le serveur et JOINT tous les threads. Bloquant. Idempotent.
 *
 * Séquence (l'ordre compte !) :
 *  1. phase = STOPPING ; client_request_stop() sur chaque client ;
 *  2. ABORT : job_queue_take_all() -> jobs marqués CANCELLED et finalisés,
 *             printer_request_stop() sur chaque imprimante ;
 *  3. job_queue_close() : débloque les producteurs coincés sur file pleine et
 *     les consommateurs en attente ; en DRAIN les imprimantes vident la file ;
 *  4. client_join() de tous, puis printer_join() de tous ;
 *  5. phase = STOPPED.
 * @return PQ_OK, PQ_ERR_INVALID_STATE si jamais démarré.
 */
pq_status_t server_stop(print_server_t *server, pq_shutdown_mode_t mode);

/** @brief Phase courante (thread-safe). */
server_phase_t server_get_phase(print_server_t *server);

/**
 * @brief Soumet un job (utilisé par la GUI et, via un adaptateur, par les clients).
 * @param owner, title, pages, priority  description du document.
 * @param timeout_ms 0 = non bloquant (OBLIGATOIRE depuis le thread GTK : bloquer
 *                   la boucle principale gèle l'interface), PQ_WAIT_FOREVER, ou délai.
 * @param out_id     reçoit l'id attribué (peut être NULL).
 * @return PQ_OK, PQ_ERR_INVALID_STATE (pas RUNNING), ou erreur de job_queue_push
 *         (le job refusé est détruit ici, et stats_record_rejected appelé).
 */
pq_status_t server_submit(print_server_t *server, const char *owner, const char *title,
                          uint32_t pages, job_priority_t priority, uint32_t timeout_ms,
                          job_id_t *out_id);

/**
 * @brief Annule un job, qu'il soit en file ou en cours d'impression.
 *
 * Exécuté SOUS le verrou de la file (job_queue_with_lock) pour qu'un job ne
 * puisse pas « glisser » de la file vers une imprimante pendant la recherche :
 *  - trouvé en file  -> retiré, CANCELLED, finalisé (stats + historique + destroy) ;
 *  - sinon cherché chez chaque imprimante (printer_cancel_job) -> annulation
 *    coopérative, l'imprimante finalisera via son callback.
 * @return PQ_OK, PQ_ERR_NOT_FOUND (inconnu ou déjà terminé).
 */
pq_status_t server_cancel_job(print_server_t *server, job_id_t id);

/** @brief Met en pause l'imprimante d'indice `index`. PQ_ERR_NOT_FOUND si hors bornes. */
pq_status_t server_pause_printer(print_server_t *server, size_t index);

/** @brief Reprend l'imprimante d'indice `index`. */
pq_status_t server_resume_printer(print_server_t *server, size_t index);

/**
 * @brief Ajoute une imprimante À CHAUD : crée et lance un nouveau thread consommateur.
 *
 * La nouvelle imprimante sert aussitôt la même file que les autres. Appelable
 * depuis n'importe quel thread, GUI comprise (aucune attente longue).
 *
 * Concurrence : le thread est lancé ET l'imprimante publiée dans la même
 * section critique de la file. Le nouveau thread ne peut donc pas prendre un
 * job avant d'être visible de server_cancel_job (invariant du handoff).
 * Il n'y a pas de suppression : le tableau ne fait que grandir, un indice
 * obtenu reste valable jusqu'à server_destroy.
 *
 * @param ms_per_page durée d'une page (0 = vitesse de base de la configuration).
 * @param out_index   reçoit l'indice de la nouvelle imprimante (peut être NULL).
 * @return PQ_OK, PQ_ERR_INVALID_STATE (serveur pas RUNNING),
 *         PQ_ERR_LIMIT_REACHED (déjà PQ_MAX_PRINTERS), PQ_ERR_NO_MEMORY, PQ_ERR_THREAD.
 */
pq_status_t server_add_printer(print_server_t *server, uint32_t ms_per_page, size_t *out_index);

/** @brief Alloue un snapshot (calloc) réutilisable. NULL si mémoire insuffisante. */
server_snapshot_t *server_snapshot_alloc(void);

/** @brief Libère un snapshot (NULL accepté). */
void server_snapshot_free(server_snapshot_t *snapshot);

/**
 * @brief Remplit `out` (prend successivement les verrous queue, printer[i],
 *        client[i], history, stats ; jamais deux à la fois).
 */
void server_get_snapshot(print_server_t *server, server_snapshot_t *out);

/**
 * @brief Attend que tous les clients aient fini, que la file soit vide et que
 *        toutes les imprimantes soient inactives (fin naturelle d'une simulation).
 * @param timeout_ms délai max (PQ_WAIT_FOREVER accepté).
 * @return PQ_OK si inactif, PQ_ERR_TIMEOUT sinon.
 * @note Implémentation simple acceptée : sonder via snapshot toutes les 50 ms.
 */
pq_status_t server_wait_idle(print_server_t *server, uint32_t timeout_ms);

/** @brief "créé", "en marche", "arrêt en cours", "arrêté". */
const char *server_phase_str(server_phase_t phase);

#endif /* PQ_CORE_SERVER_H */
