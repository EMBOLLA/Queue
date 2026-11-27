/**
 * @file headless.c
 * @brief Simulation en console (À IMPLÉMENTER).
 *
 * Fonctions statiques suggérées :
 *  - static void on_sigint(int signo)          : g_interrupted = 1 ;
 *  - static void print_progress(const server_snapshot_t *s)
 *      ex : "[  12 s] file 5/16 | P1: #17 8/12p | P2: idle | P3: PAUSE | ok 23 annulés 1"
 *  - static void print_final_report(const stats_snapshot_t *st)
 *      tableau : soumis, rejetés, terminés, annulés, pages, attente moy/max,
 *      durée moy, débit, pic de file.
 *
 * Note portabilité : signal(SIGINT, ...) fonctionne sous Linux et Windows
 * (CRT). sigaction serait préférable sous POSIX mais n'existe pas sous MinGW.
 */
#include "headless.h"

#include <signal.h>
#include <stdio.h>

#include "core/server.h"
#include "util/log.h"
#include "util/time_utils.h"

pq_status_t headless_run(const pq_config_t *config)
{
    /* TODO: voir le déroulé dans headless.h. */
    PQ_UNUSED(config);
    return PQ_ERR_NOT_IMPLEMENTED;
}
