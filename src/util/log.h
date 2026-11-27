/**
 * @file log.h
 * @brief Logger thread-safe multi-destination (console, fichier, callbacks).
 *
 * Rôle : tracer ce que fait chaque thread, avec horodatage à la milliseconde,
 * nom du thread et position dans le source. C'est l'outil n°1 pour comprendre
 * (et montrer pendant l'exposé) l'entrelacement des threads.
 *
 * Format d'une ligne :
 * @verbatim
 *   2026-11-25 22:58:01.123 INFO  [printer-2] core/printer.c:142  job #17 terminé (12 p.)
 * @endverbatim
 *
 * Utilisation typique :
 * @code
 *   log_init(LOG_LEVEL_DEBUG);
 *   log_enable_console(true);
 *   log_open_file("logs/printq.log");
 *   log_set_thread_name("main");
 *   LOG_INFO("serveur démarré avec %zu imprimantes", n);
 *   ...
 *   log_shutdown();
 * @endcode
 *
 * Concurrence :
 *  - toutes les fonctions sont thread-safe ;
 *  - un mutex interne sérialise l'écriture : deux lignes ne se mélangent jamais ;
 *  - le verrou du logger est une FEUILLE dans l'ordre global des verrous
 *    (voir docs/CONCURRENCY.md) : on peut logger en tenant n'importe quel autre
 *    verrou, mais un sink ne doit JAMAIS logger ni prendre un verrou du core.
 *  - le seuil de niveau est atomique : le test « ce message doit-il sortir ? »
 *    ne prend aucun verrou (coût quasi nul pour les messages filtrés).
 */
#ifndef PQ_UTIL_LOG_H
#define PQ_UTIL_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "util/common.h"

/**
 * @brief Niveaux de sévérité, du plus verbeux au plus grave.
 * Un message est émis si son niveau >= seuil courant (log_set_level).
 */
typedef enum log_level {
    LOG_LEVEL_TRACE = 0, /**< Détail extrême (chaque lock/wait). Très bavard. */
    LOG_LEVEL_DEBUG,     /**< Infos de debug (push/pop, réveils). */
    LOG_LEVEL_INFO,      /**< Événements métier (job soumis, terminé). */
    LOG_LEVEL_WARN,      /**< Anomalie récupérable (file pleine, quota). */
    LOG_LEVEL_ERROR,     /**< Échec d'une opération. */
    LOG_LEVEL_FATAL,     /**< Violation d'invariant, juste avant abort(). */
    LOG_LEVEL_OFF        /**< Seuil uniquement : désactive tout. */
} log_level_t;

/** Longueur max d'un message formaté (au-delà : tronqué avec "..."). */
#define LOG_MESSAGE_MAX 512
/** Longueur max d'une ligne complète (horodatage + niveau + thread + source + message). */
#define LOG_LINE_MAX 768
/** Nombre max de sinks callback enregistrables simultanément. */
#define LOG_MAX_SINKS 8

/**
 * @brief Un enregistrement de log, transmis aux sinks.
 *
 * Toutes les chaînes pointent vers des buffers valides UNIQUEMENT pendant
 * l'appel du sink : un sink qui veut les garder doit les copier.
 */
typedef struct log_record {
    log_level_t level;       /**< Sévérité. */
    uint64_t timestamp_ms;   /**< Heure murale (ms depuis l'epoch Unix). */
    const char *thread_name; /**< Nom du thread émetteur (log_set_thread_name). */
    const char *file;        /**< Fichier source (chemin relatif à src/). */
    int line;                /**< Ligne source. */
    const char *func;        /**< Fonction émettrice. */
    const char *message;     /**< Message utilisateur déjà formaté. */
} log_record_t;

/**
 * @brief Callback de sortie de log.
 *
 * Rôle : brancher une destination supplémentaire (ex. ring buffer pour la GUI).
 * Contraintes (appelé SOUS le verrou du logger) :
 *  - ne jamais appeler LOG_* (auto-deadlock : le mutex n'est pas récursif) ;
 *  - ne jamais prendre un verrou du core (inversion d'ordre -> deadlock) ;
 *  - rester court (pas d'I/O bloquante, pas d'appel GTK : on peut être sur
 *    n'importe quel thread).
 */
typedef void (*log_sink_fn)(const log_record_t *record, void *user_data);

/**
 * @brief Initialise le logger. À appeler une fois, depuis main, avant tout thread.
 * @param min_level seuil initial.
 * @return PQ_OK, ou PQ_ERR_THREAD si le mutex n'a pas pu être créé.
 * @note Sans log_init, les LOG_* écrivent quand même sur stderr (mode dégradé
 *       sans verrou) pour ne jamais perdre un message de démarrage.
 */
pq_status_t log_init(log_level_t min_level);

/**
 * @brief Vide et ferme toutes les destinations. À appeler en dernier dans main,
 *        après le join de tous les threads.
 */
void log_shutdown(void);

/** @brief Change le seuil à chaud (thread-safe, atomique). */
void log_set_level(log_level_t level);

/** @brief Seuil courant (thread-safe, atomique). */
log_level_t log_get_level(void);

/**
 * @brief Active/désactive la sortie console (stderr).
 * @param use_colors true pour colorer le niveau (codes ANSI ; sous Windows le
 *        mode VT de la console est activé automatiquement).
 */
void log_enable_console(bool use_colors);

/** @brief Désactive la sortie console. */
void log_disable_console(void);

/**
 * @brief Ouvre (en ajout) un fichier de log. Le dossier parent est créé si besoin.
 * @param path chemin du fichier (ex. "logs/printq.log").
 * @return PQ_OK ou PQ_ERR_IO. Un éventuel fichier déjà ouvert est fermé avant.
 */
pq_status_t log_open_file(const char *path);

/**
 * @brief Enregistre un sink callback.
 * @param fn        callback (non NULL), voir contraintes de log_sink_fn.
 * @param user_data pointeur opaque repassé à chaque appel.
 * @param out_id    reçoit l'identifiant à passer à log_remove_sink (peut être NULL).
 * @return PQ_OK, PQ_ERR_INVALID_ARG, ou PQ_ERR_QUOTA_EXCEEDED si LOG_MAX_SINKS atteint.
 */
pq_status_t log_add_sink(log_sink_fn fn, void *user_data, int *out_id);

/**
 * @brief Retire un sink. Après le retour, le callback n'est plus jamais appelé
 *        (on peut libérer user_data en toute sécurité).
 */
pq_status_t log_remove_sink(int sink_id);

/**
 * @brief Nomme le thread appelant pour les logs (stockage _Thread_local).
 *
 * À appeler en première instruction de chaque fonction de thread :
 * @code
 *   static void *printer_thread_main(void *arg) {
 *       printer_t *p = arg;
 *       log_set_thread_name(p->name);   // "printer-1"
 *       ...
 * @endcode
 * @param name nom (tronqué à PQ_NAME_MAX - 1). NULL -> "?".
 */
void log_set_thread_name(const char *name);

/** @brief Nom du thread appelant ("?" si jamais nommé). */
const char *log_get_thread_name(void);

/**
 * @brief Point d'entrée bas niveau. Préférer les macros LOG_*.
 * @param level niveau du message.
 * @param file  __FILE__ ; func : __func__ ; line : __LINE__.
 * @param fmt   format printf (vérifié à la compilation par gcc/clang).
 */
#if defined(__GNUC__)
#if defined(__MINGW32__)
__attribute__((format(gnu_printf, 5, 6)))
#else
__attribute__((format(printf, 5, 6)))
#endif
#endif
void log_write(log_level_t level, const char *file, int line, const char *func, const char *fmt,
               ...);

/** @brief Force l'écriture des buffers (stderr, fichier). */
void log_flush(void);

/** @brief Libellé court ("INFO", "WARN"...). Chaîne statique. */
const char *log_level_str(log_level_t level);

/**
 * @brief Convertit "debug", "INFO", "warn"... en niveau (insensible à la casse).
 * @return true si reconnu (out écrit), false sinon (out inchangé).
 */
bool log_level_from_str(const char *str, log_level_t *out);

/**
 * @brief Formate un enregistrement en ligne complète (sans '\n').
 *
 * Rôle : partager le même format entre console, fichier et GUI.
 * @return nombre de caractères écrits (hors '\0'), tronqué à size - 1.
 */
size_t log_format_record(const log_record_t *record, char *buf, size_t size);

/*
 * Macros d'utilisation. Le test de niveau est fait AVANT l'appel : les arguments
 * d'un message filtré ne sont pas évalués (attention aux effets de bord !).
 */
#define LOG_AT_(lvl, ...)                                                      \
    do {                                                                       \
        if ((lvl) >= log_get_level()) {                                        \
            log_write((lvl), __FILE__, __LINE__, __func__, __VA_ARGS__);       \
        }                                                                      \
    } while (0)

#define LOG_TRACE(...) LOG_AT_(LOG_LEVEL_TRACE, __VA_ARGS__)
#define LOG_DEBUG(...) LOG_AT_(LOG_LEVEL_DEBUG, __VA_ARGS__)
#define LOG_INFO(...)  LOG_AT_(LOG_LEVEL_INFO, __VA_ARGS__)
#define LOG_WARN(...)  LOG_AT_(LOG_LEVEL_WARN, __VA_ARGS__)
#define LOG_ERROR(...) LOG_AT_(LOG_LEVEL_ERROR, __VA_ARGS__)
#define LOG_FATAL(...) LOG_AT_(LOG_LEVEL_FATAL, __VA_ARGS__)

#endif /* PQ_UTIL_LOG_H */
