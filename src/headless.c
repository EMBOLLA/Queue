/**
 * @file headless.c
 * @brief Simulation en console, sans GTK (phase 5).
 *
 * Déroulé : installer le gestionnaire SIGINT, créer et démarrer le serveur,
 * afficher une ligne de progression par seconde, puis arrêter quand la
 * simulation est finie, que --duration est écoulée ou que l'utilisateur fait
 * Ctrl+C. Pour finir, rapport des statistiques.
 *
 * Sorties : la progression et le rapport vont sur stdout, les logs sur stderr.
 * `make headless ARGS="--log-level warn"` ne garde donc que la progression.
 *
 * Gestion de Ctrl+C, point d'exposé : un gestionnaire de signal interrompt le
 * thread n'importe où, y compris au milieu d'un printf ou pendant qu'il tient
 * un mutex. Il ne doit appeler QUE des fonctions async-signal-safe : ni printf,
 * ni malloc, ni pthread_mutex_lock, ni LOG_*. Il pose un drapeau de type
 * `volatile sig_atomic_t`, le seul type dont l'écriture depuis un gestionnaire
 * est garantie par la norme C. La boucle principale le lit et fait l'arrêt
 * proprement, dans un contexte normal.
 */
#include "headless.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "core/server.h"
#include "util/log.h"
#include "util/time_utils.h"

/** Période d'affichage de la progression. */
#define PROGRESS_PERIOD_MS 1000
/** Granularité de l'attente : réactivité à Ctrl+C et à la fin de simulation. */
#define POLL_SLICE_MS 100

/** Posé par le gestionnaire SIGINT, lu par la boucle principale. */
static volatile sig_atomic_t g_interrupted = 0;

/* Gestionnaire de signal : UNE affectation, rien d'autre. */
static void on_sigint(int signo)
{
    (void)signo;
    g_interrupted = 1;
}

/* ------------------------------------------------------------------------- */
/*  Installation / restauration du gestionnaire                               */
/* ------------------------------------------------------------------------- */

#ifdef _WIN32
/* MinGW n'a pas sigaction : signal() du CRT. Sous Windows, Ctrl+C est traité
 * dans un thread créé par le système, et le gestionnaire est réinitialisé à
 * SIG_DFL après chaque appel : un second Ctrl+C tue le processus, ce qui sert
 * d'arrêt forcé si l'arrêt propre (DRAIN) est trop long. */
typedef void (*sig_handler_t)(int);
static sig_handler_t g_previous_handler = SIG_DFL;

static void install_sigint_handler(void)
{
    g_interrupted = 0;
    g_previous_handler = signal(SIGINT, on_sigint);
}

static void restore_sigint_handler(void)
{
    signal(SIGINT, g_previous_handler);
}
#else
/* POSIX : sigaction plutôt que signal(), dont la sémantique varie selon les
 * systèmes. Pas de SA_RESTART : time_sleep_ms gère EINTR, et les attentes
 * pthread_cond_* ne sont pas interrompues par un signal (au pire un réveil
 * intempestif, déjà géré par les boucles while). SA_RESETHAND : comme sous
 * Windows, un second Ctrl+C reprend le comportement par défaut (arrêt forcé). */
static struct sigaction g_previous_action;

static void install_sigint_handler(void)
{
    g_interrupted = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
    sigaction(SIGINT, &sa, &g_previous_action);
}

static void restore_sigint_handler(void)
{
    sigaction(SIGINT, &g_previous_action, NULL);
}
#endif

/* ------------------------------------------------------------------------- */
/*  Affichage                                                                 */
/* ------------------------------------------------------------------------- */

/** "[  12 s] file  5/16 | printer-1 #17 8/12 p. | printer-2 inactive | ok 23 ..." */
static void print_progress(const server_snapshot_t *s, uint64_t elapsed_ms)
{
    printf("[%4llu s] file %2zu/%-2zu", (unsigned long long)(elapsed_ms / 1000u), s->queued_count,
           s->queue_capacity);
    for (size_t i = 0; i < s->printer_count; ++i) {
        const printer_snapshot_t *p = &s->printers[i];
        if (p->has_job) {
            printf(" | %s #%llu %u/%u p.%s", p->name, (unsigned long long)p->job.id,
                   p->job.pages_printed, p->job.pages,
                   p->state == PRINTER_STATE_PAUSED ? " (pause)" : "");
        } else {
            printf(" | %s %s", p->name, printer_state_str(p->state));
        }
    }
    printf(" | ok %llu, annulés %llu, refusés %llu\n",
           (unsigned long long)s->stats.jobs_completed,
           (unsigned long long)s->stats.jobs_cancelled,
           (unsigned long long)s->stats.jobs_rejected);
    fflush(stdout);
}

/**
 * Nombre de caractères affichés d'une chaîne UTF-8 (= octets qui ne sont pas
 * des octets de continuation 10xxxxxx). printf("%-28s") compte des OCTETS :
 * « é » en vaut 2, ce qui décalerait les colonnes des libellés accentués.
 */
static size_t utf8_width(const char *s)
{
    size_t n = 0;
    for (; *s != '\0'; ++s) {
        if (((unsigned char)*s & 0xC0u) != 0x80u) {
            n++;
        }
    }
    return n;
}

/** Affiche "  <label>" complété par des espaces jusqu'à la colonne des valeurs. */
static void print_label(const char *label)
{
    enum { LABEL_COLUMN = 28 };
    printf("  %s", label);
    for (size_t w = utf8_width(label); w < LABEL_COLUMN; ++w) {
        putchar(' ');
    }
    putchar(' ');
}

static void print_final_report(const server_snapshot_t *s)
{
    const stats_snapshot_t *st = &s->stats;
    char uptime[32], avg_wait[32], max_wait[32], avg_print[32];
    time_format_duration(st->uptime_ms, uptime, sizeof uptime);
    time_format_duration((uint64_t)st->avg_wait_ms, avg_wait, sizeof avg_wait);
    time_format_duration(st->max_wait_ms, max_wait, sizeof max_wait);
    time_format_duration((uint64_t)st->avg_print_ms, avg_print, sizeof avg_print);

    printf("\n=== Rapport final ===\n");
    print_label("Durée");
    printf("%s\n", uptime);
    print_label("Jobs soumis / refusés");
    printf("%llu / %llu\n", (unsigned long long)st->jobs_submitted,
           (unsigned long long)st->jobs_rejected);
    print_label("Jobs terminés");
    printf("%llu\n", (unsigned long long)st->jobs_completed);
    print_label("Jobs annulés / en échec");
    printf("%llu / %llu\n", (unsigned long long)st->jobs_cancelled,
           (unsigned long long)st->jobs_failed);
    print_label("Pages imprimées");
    printf("%llu\n", (unsigned long long)st->pages_printed);
    print_label("Attente moyenne / max");
    printf("%s / %s\n", avg_wait, max_wait);
    print_label("Impression moyenne");
    printf("%s\n", avg_print);
    print_label("Débit");
    printf("%.1f jobs/min\n", st->jobs_per_minute);
    print_label("Pic de file");
    printf("%zu / %zu\n", st->queue_peak, s->queue_capacity);
    print_label("Promotions (aging)");
    printf("%llu\n", (unsigned long long)st->jobs_promoted);
    printf("  Par imprimante :\n");
    for (size_t i = 0; i < s->printer_count; ++i) {
        const printer_snapshot_t *p = &s->printers[i];
        printf("    %-12s %3u ms/page : %llu job(s), %llu page(s)\n", p->name, p->ms_per_page,
               (unsigned long long)p->jobs_done, (unsigned long long)p->pages_printed);
    }
    printf("  Par client :\n");
    for (size_t i = 0; i < s->client_count; ++i) {
        const client_snapshot_t *c = &s->clients[i];
        printf("    %-12s %u soumis, %u refusé(s)\n", c->name, c->submitted, c->rejected);
    }
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
/*  Point d'entrée                                                            */
/* ------------------------------------------------------------------------- */

/** Raison de la fin de la boucle principale. */
typedef enum stop_reason {
    STOP_FINISHED,    /**< Clients terminés, file vide, imprimantes inactives. */
    STOP_DURATION,    /**< --duration écoulée. */
    STOP_INTERRUPTED, /**< Ctrl+C. */
} stop_reason_t;

pq_status_t headless_run(const pq_config_t *config)
{
    if (config == NULL) {
        return PQ_ERR_INVALID_ARG;
    }

    server_snapshot_t *snap = server_snapshot_alloc();
    if (snap == NULL) {
        return PQ_ERR_NO_MEMORY;
    }
    print_server_t *server = server_create(config);
    if (server == NULL) {
        server_snapshot_free(snap);
        return PQ_ERR_INVALID_ARG; /* détail déjà loggé par server_create */
    }

    install_sigint_handler();
    pq_status_t status = server_start(server);
    if (status != PQ_OK) {
        restore_sigint_handler();
        server_destroy(server);
        server_snapshot_free(snap);
        return status;
    }

    printf("Simulation lancée (Ctrl+C pour arrêter, deux fois pour forcer).\n");
    fflush(stdout);

    uint64_t t0 = time_now_ms();
    uint64_t next_progress = t0 + PROGRESS_PERIOD_MS;
    uint64_t duration_ms = (uint64_t)config->duration_s * 1000u;
    stop_reason_t reason;
    for (;;) {
        time_sleep_ms(POLL_SLICE_MS);
        uint64_t now = time_now_ms();

        if (g_interrupted) {
            reason = STOP_INTERRUPTED;
            break;
        }
        if (duration_ms != 0 && now - t0 >= duration_ms) {
            reason = STOP_DURATION;
            break;
        }
        /* Fin naturelle : seulement si les clients ont un nombre de jobs fini. */
        if (config->jobs_per_client != 0 && server_wait_idle(server, 0) == PQ_OK) {
            reason = STOP_FINISHED;
            break;
        }
        if (now >= next_progress) {
            server_get_snapshot(server, snap);
            print_progress(snap, now - t0);
            next_progress += PROGRESS_PERIOD_MS;
        }
    }

    switch (reason) {
    case STOP_FINISHED:
        LOG_INFO("simulation terminée : tous les jobs ont été traités");
        break;
    case STOP_DURATION:
        LOG_INFO("durée de %u s écoulée", config->duration_s);
        break;
    case STOP_INTERRUPTED:
        LOG_WARN("Ctrl+C reçu : arrêt en mode %s", config_shutdown_mode_str(config->shutdown_mode));
        break;
    }

    server_stop(server, config->shutdown_mode);
    restore_sigint_handler();

    server_get_snapshot(server, snap);
    print_progress(snap, time_now_ms() - t0);
    print_final_report(snap);

    server_destroy(server);
    server_snapshot_free(snap);
    return PQ_OK;
}
