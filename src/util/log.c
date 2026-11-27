/**
 * @file log.c
 * @brief Implémentation du logger thread-safe (fournie, infra).
 *
 * Choix d'implémentation :
 *  - mutex initialisé statiquement (PTHREAD_MUTEX_INITIALIZER) : le logger est
 *    utilisable avant log_init() et sans course à l'initialisation ;
 *  - le message utilisateur est formaté HORS section critique (vsnprintf est
 *    le plus coûteux), seule l'écriture est sérialisée ;
 *  - logger synchrone : à notre échelle (quelques dizaines de lignes/s) la
 *    contention est négligeable. Un logger asynchrone (thread dédié + file)
 *    serait un autre producteur/consommateur : voir docs/CONCURRENCY.md.
 */
#include "util/log.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "util/time_utils.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <windows.h>
#endif

/* ------------------------------------------------------------------------- */
/*  État global (protégé par g_lock sauf mention contraire)                    */
/* ------------------------------------------------------------------------- */

typedef struct log_sink_slot {
    log_sink_fn fn;
    void *user_data;
    bool active;
} log_sink_slot_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_level = LOG_LEVEL_INFO; /* lu sans verrou par LOG_AT_ */
static bool g_initialized = false;
static bool g_console = true;
static bool g_colors = false;
static FILE *g_file = NULL;
static log_sink_slot_t g_sinks[LOG_MAX_SINKS];

/* Un nom par thread : aucun verrou nécessaire. */
static _Thread_local char t_thread_name[PQ_NAME_MAX] = "?";

static const char *const LEVEL_STRINGS[] = {"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL",
                                            "OFF"};

static const char *const LEVEL_COLORS[] = {
    "\033[90m",   /* TRACE : gris */
    "\033[36m",   /* DEBUG : cyan */
    "\033[32m",   /* INFO  : vert */
    "\033[33m",   /* WARN  : jaune */
    "\033[31m",   /* ERROR : rouge */
    "\033[1;41m", /* FATAL : fond rouge */
    "",
};
#define COLOR_RESET "\033[0m"

/* ------------------------------------------------------------------------- */
/*  Helpers internes                                                           */
/* ------------------------------------------------------------------------- */

/** "src/core/printer.c" -> "core/printer.c" (gère aussi les '\'). */
static const char *short_path(const char *path)
{
    if (path == NULL) {
        return "?";
    }
    const char *p = path;
    if (strncmp(p, "./", 2) == 0) {
        p += 2;
    }
    if (strncmp(p, "src/", 4) == 0 || strncmp(p, "src\\", 4) == 0) {
        p += 4;
    }
    return p;
}

static void level_clamp(log_level_t *level)
{
    if ((int)*level < (int)LOG_LEVEL_TRACE) {
        *level = LOG_LEVEL_TRACE;
    } else if (*level > LOG_LEVEL_OFF) {
        *level = LOG_LEVEL_OFF;
    }
}

static int make_dir(const char *path)
{
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0755);
#endif
}

/** Crée récursivement les dossiers parents de `file_path` (mkdir -p dirname). */
static void ensure_parent_dir(const char *file_path)
{
    char buf[512];
    if (!pq_strlcpy(buf, sizeof buf, file_path)) {
        return;
    }
    for (char *p = buf + 1; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (make_dir(buf) != 0 && errno != EEXIST) {
                return;
            }
            *p = saved;
        }
    }
}

#ifdef _WIN32
/** Active l'interprétation des séquences ANSI dans la console Windows 10+. */
static void enable_windows_vt_mode(void)
{
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == NULL) {
        return;
    }
    DWORD mode = 0;
    if (GetConsoleMode(h, &mode)) {
        SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}
#endif

/* Doit être appelée SOUS g_lock (ou en mode dégradé avant init). */
static void emit_locked(const log_record_t *rec)
{
    char line[LOG_LINE_MAX];
    log_format_record(rec, line, sizeof line);

    if (g_console) {
        if (g_colors) {
            /* On recolore uniquement le niveau : le reste reste lisible. */
            char ts[32];
            time_format_timestamp(rec->timestamp_ms, ts, sizeof ts);
            fprintf(stderr, "%s %s%-5s%s [%s] %s:%d  %s\n", ts, LEVEL_COLORS[rec->level],
                    LEVEL_STRINGS[rec->level], COLOR_RESET, rec->thread_name,
                    short_path(rec->file), rec->line, rec->message);
        } else {
            fprintf(stderr, "%s\n", line);
        }
    }
    if (g_file != NULL) {
        fprintf(g_file, "%s\n", line);
    }
    for (size_t i = 0; i < LOG_MAX_SINKS; ++i) {
        if (g_sinks[i].active) {
            g_sinks[i].fn(rec, g_sinks[i].user_data);
        }
    }
    if (rec->level >= LOG_LEVEL_ERROR) {
        fflush(stderr);
        if (g_file != NULL) {
            fflush(g_file);
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  API publique                                                               */
/* ------------------------------------------------------------------------- */

pq_status_t log_init(log_level_t min_level)
{
    level_clamp(&min_level);
    pthread_mutex_lock(&g_lock);
    atomic_store(&g_level, (int)min_level);
    memset(g_sinks, 0, sizeof g_sinks);
    g_initialized = true;
    pthread_mutex_unlock(&g_lock);
    return PQ_OK;
}

void log_shutdown(void)
{
    pthread_mutex_lock(&g_lock);
    fflush(stderr);
    if (g_file != NULL) {
        fclose(g_file);
        g_file = NULL;
    }
    memset(g_sinks, 0, sizeof g_sinks);
    g_initialized = false;
    pthread_mutex_unlock(&g_lock);
}

void log_set_level(log_level_t level)
{
    level_clamp(&level);
    atomic_store(&g_level, (int)level);
}

log_level_t log_get_level(void)
{
    return (log_level_t)atomic_load(&g_level);
}

void log_enable_console(bool use_colors)
{
#ifdef _WIN32
    if (use_colors) {
        enable_windows_vt_mode();
    }
#endif
    pthread_mutex_lock(&g_lock);
    g_console = true;
    g_colors = use_colors;
    pthread_mutex_unlock(&g_lock);
}

void log_disable_console(void)
{
    pthread_mutex_lock(&g_lock);
    g_console = false;
    pthread_mutex_unlock(&g_lock);
}

pq_status_t log_open_file(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return PQ_ERR_INVALID_ARG;
    }
    ensure_parent_dir(path);
    FILE *f = fopen(path, "a");
    if (f == NULL) {
        return PQ_ERR_IO;
    }
    pthread_mutex_lock(&g_lock);
    if (g_file != NULL) {
        fclose(g_file);
    }
    g_file = f;
    pthread_mutex_unlock(&g_lock);
    return PQ_OK;
}

pq_status_t log_add_sink(log_sink_fn fn, void *user_data, int *out_id)
{
    if (fn == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    pq_status_t status = PQ_ERR_QUOTA_EXCEEDED;
    pthread_mutex_lock(&g_lock);
    for (size_t i = 0; i < LOG_MAX_SINKS; ++i) {
        if (!g_sinks[i].active) {
            g_sinks[i] = (log_sink_slot_t){.fn = fn, .user_data = user_data, .active = true};
            if (out_id != NULL) {
                *out_id = (int)i;
            }
            status = PQ_OK;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return status;
}

pq_status_t log_remove_sink(int sink_id)
{
    if (sink_id < 0 || sink_id >= LOG_MAX_SINKS) {
        return PQ_ERR_INVALID_ARG;
    }
    pq_status_t status = PQ_ERR_NOT_FOUND;
    pthread_mutex_lock(&g_lock);
    if (g_sinks[sink_id].active) {
        g_sinks[sink_id].active = false;
        status = PQ_OK;
    }
    pthread_mutex_unlock(&g_lock);
    return status;
}

void log_set_thread_name(const char *name)
{
    pq_strlcpy(t_thread_name, sizeof t_thread_name, name != NULL ? name : "?");
}

const char *log_get_thread_name(void)
{
    return t_thread_name;
}

void log_write(log_level_t level, const char *file, int line, const char *func, const char *fmt,
               ...)
{
    level_clamp(&level);
    if (level == LOG_LEVEL_OFF || level < log_get_level()) {
        return;
    }

    /* 1. Formatage hors verrou. */
    char message[LOG_MESSAGE_MAX];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(message, sizeof message, fmt, args);
    va_end(args);
    if (n >= (int)sizeof message) {
        memcpy(message + sizeof message - 4, "...", 4);
    }

    log_record_t rec = {
        .level = level,
        .timestamp_ms = time_now_realtime_ms(),
        .thread_name = t_thread_name,
        .file = short_path(file),
        .line = line,
        .func = func,
        .message = message,
    };

    /* 2. Écriture sérialisée. */
    pthread_mutex_lock(&g_lock);
    emit_locked(&rec);
    pthread_mutex_unlock(&g_lock);
}

void log_flush(void)
{
    pthread_mutex_lock(&g_lock);
    fflush(stderr);
    if (g_file != NULL) {
        fflush(g_file);
    }
    pthread_mutex_unlock(&g_lock);
}

const char *log_level_str(log_level_t level)
{
    level_clamp(&level);
    return LEVEL_STRINGS[level];
}

bool log_level_from_str(const char *str, log_level_t *out)
{
    if (str == NULL || out == NULL) {
        return false;
    }
    for (int lvl = LOG_LEVEL_TRACE; lvl <= LOG_LEVEL_OFF; ++lvl) {
        const char *ref = LEVEL_STRINGS[lvl];
        size_t i = 0;
        while (ref[i] != '\0' && str[i] != '\0' &&
               toupper((unsigned char)str[i]) == (unsigned char)ref[i]) {
            ++i;
        }
        if (ref[i] == '\0' && str[i] == '\0') {
            *out = (log_level_t)lvl;
            return true;
        }
    }
    return false;
}

size_t log_format_record(const log_record_t *record, char *buf, size_t size)
{
    if (record == NULL || buf == NULL || size == 0) {
        return 0;
    }
    char ts[32];
    time_format_timestamp(record->timestamp_ms, ts, sizeof ts);
    int n = snprintf(buf, size, "%s %-5s [%s] %s:%d  %s", ts, log_level_str(record->level),
                     record->thread_name != NULL ? record->thread_name : "?",
                     short_path(record->file), record->line,
                     record->message != NULL ? record->message : "");
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return (size_t)n < size ? (size_t)n : size - 1;
}
