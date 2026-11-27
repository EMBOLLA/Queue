/**
 * @file config.h
 * @brief Configuration de la simulation : valeurs par défaut + ligne de commande.
 *
 * Rôle : centraliser TOUS les paramètres réglables (nombre d'imprimantes,
 * taille de file, débit des clients...) pour que les autres modules ne
 * contiennent aucune constante magique.
 *
 * Utilisation (main.c) :
 * @code
 *   pq_config_t cfg;
 *   config_set_defaults(&cfg);
 *   if (config_parse_args(&cfg, argc, argv) != PQ_OK) { usage; return 2; }
 *   if (config_validate(&cfg) != PQ_OK) { return 2; }
 * @endcode
 *
 * Concurrence : la config est remplie dans main AVANT la création des threads,
 * puis n'est plus que lue (ou copiée) -> aucune synchronisation nécessaire.
 */
#ifndef PQ_UTIL_CONFIG_H
#define PQ_UTIL_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "util/common.h"
#include "util/log.h"

/** Bornes dures (dimensionnent les tableaux fixes des snapshots). */
#define PQ_MAX_PRINTERS       16
#define PQ_MAX_CLIENTS        64
#define PQ_MAX_QUEUE_CAPACITY 1024

/** Politique d'arrêt du serveur. */
typedef enum pq_shutdown_mode {
    PQ_SHUTDOWN_DRAIN, /**< Plus de nouvelles soumissions, on imprime tout ce qui reste. */
    PQ_SHUTDOWN_ABORT  /**< On annule les jobs en file et on interrompt les impressions. */
} pq_shutdown_mode_t;

/**
 * @brief Ensemble des paramètres du programme.
 * Les champs *_ms sont des millisecondes. 0 désactive une fonctionnalité quand c'est précisé.
 */
typedef struct pq_config {
    /* --- Serveur / file --- */
    size_t queue_capacity;       /**< Places dans la file (1..PQ_MAX_QUEUE_CAPACITY). */
    uint32_t per_user_quota;     /**< Max de jobs en file par utilisateur (0 = illimité). */
    uint32_t aging_threshold_ms; /**< Attente avant promotion de priorité (0 = pas d'aging). */
    uint32_t submit_timeout_ms;  /**< Attente max d'un client sur file pleine
                                      (PQ_WAIT_FOREVER = bloquer indéfiniment). */
    pq_shutdown_mode_t shutdown_mode; /**< Politique d'arrêt. */

    /* --- Imprimantes (consommateurs) --- */
    size_t printer_count;  /**< Nombre de threads imprimante (1..PQ_MAX_PRINTERS). */
    uint32_t ms_per_page;  /**< Vitesse de base. L'imprimante i est (1 + i/2) fois plus lente,
                                pour visualiser des débits différents. */

    /* --- Clients simulés (producteurs) --- */
    size_t client_count;          /**< Nombre de threads client (0..PQ_MAX_CLIENTS). */
    uint32_t jobs_per_client;     /**< Jobs à soumettre par client (0 = infini). */
    uint32_t client_min_delay_ms; /**< Délai min entre deux soumissions. */
    uint32_t client_max_delay_ms; /**< Délai max entre deux soumissions. */
    uint32_t min_pages;           /**< Taille min d'un document. */
    uint32_t max_pages;           /**< Taille max d'un document. */
    uint32_t high_priority_pct;   /**< % de jobs HAUTE priorité générés (0..100). */
    uint32_t low_priority_pct;    /**< % de jobs BASSE priorité générés (0..100). */
    uint64_t seed;                /**< Graine RNG (0 = dérivée de l'horloge). */

    /* --- Mode d'exécution --- */
    bool headless;          /**< true : simulation console sans GTK. */
    uint32_t duration_s;    /**< Headless : arrêt forcé après N s (0 = à la fin des clients). */

    /* --- Logs --- */
    log_level_t log_level;  /**< Seuil initial. */
    bool log_colors;        /**< Couleurs ANSI sur la console. */
    char log_file[256];     /**< Fichier de log ("" = pas de fichier). */

    /* --- Actions immédiates --- */
    bool show_help;         /**< --help demandé : afficher l'usage et quitter. */
    bool show_version;      /**< --version demandé : afficher la version et quitter. */
} pq_config_t;

/** @brief Remplit `cfg` avec des valeurs par défaut raisonnables pour une démo. */
void config_set_defaults(pq_config_t *cfg);

/**
 * @brief Applique les options de la ligne de commande par-dessus `cfg`.
 *
 * Options longues (getopt_long) : voir config_print_usage().
 * @return PQ_OK, ou PQ_ERR_INVALID_ARG (option inconnue / valeur invalide,
 *         un message explicite est écrit sur stderr).
 * @warning getopt n'est pas thread-safe (état global) : appeler depuis main uniquement.
 */
pq_status_t config_parse_args(pq_config_t *cfg, int argc, char **argv);

/**
 * @brief Vérifie la cohérence (bornes, min <= max, pourcentages...).
 * @return PQ_OK ou PQ_ERR_INVALID_ARG (message sur stderr).
 */
pq_status_t config_validate(const pq_config_t *cfg);

/** @brief Affiche l'aide complète sur `out`. */
void config_print_usage(FILE *out, const char *program_name);

/** @brief Logge la configuration effective (niveau INFO), utile en début de démo. */
void config_log(const pq_config_t *cfg);

/** @brief "drain" / "abort". */
const char *config_shutdown_mode_str(pq_shutdown_mode_t mode);

#endif /* PQ_UTIL_CONFIG_H */
