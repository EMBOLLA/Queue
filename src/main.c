/**
 * @file main.c
 * @brief Point d'entrée : config -> logger -> mode headless ou GUI (fourni).
 *
 * Ordre d'initialisation :
 *  1. configuration (aucun thread n'existe encore : pas de synchronisation) ;
 *  2. logger (avant tout thread, pour que chacun puisse logger dès son démarrage) ;
 *  3. mode d'exécution, qui crée/démarre/arrête le serveur et JOINT ses threads ;
 *  4. fermeture du logger en dernier (plus aucun thread ne peut logger).
 */
#include <stdio.h>

#ifndef PQ_NO_GUI
#include "gui/app.h"
#endif
#include "headless.h"
#include "util/common.h"
#include "util/config.h"
#include "util/log.h"

int main(int argc, char **argv)
{
    pq_config_t cfg;
    config_set_defaults(&cfg);

    const char *prog = (argc > 0 && argv[0] != NULL) ? argv[0] : "printq";
    if (config_parse_args(&cfg, argc, argv) != PQ_OK) {
        fprintf(stderr, "Essayez '%s --help'.\n", prog);
        return 2;
    }
    if (cfg.show_help) {
        config_print_usage(stdout, prog);
        return 0;
    }
    if (cfg.show_version) {
        printf("printq %s\n", PQ_VERSION);
        return 0;
    }
#ifdef PQ_NO_GUI
    /* Binaire printq-cli (make cli) : compilé sans GTK, le mode headless est le seul possible. */
    cfg.headless = true;
#endif
    if (config_validate(&cfg) != PQ_OK) {
        return 2;
    }

    log_init(cfg.log_level);
    log_set_thread_name("main");
    log_enable_console(cfg.log_colors);
    if (cfg.log_file[0] != '\0' && log_open_file(cfg.log_file) != PQ_OK) {
        LOG_WARN("impossible d'ouvrir le fichier de log '%s', console uniquement", cfg.log_file);
    }

    LOG_INFO("printq %s démarre (mode %s)", PQ_VERSION, cfg.headless ? "headless" : "GUI");
    config_log(&cfg);

#ifdef PQ_NO_GUI
    pq_status_t status = headless_run(&cfg);
#else
    pq_status_t status = cfg.headless ? headless_run(&cfg) : gui_app_run(&cfg);
#endif

    if (status == PQ_ERR_NOT_IMPLEMENTED) {
        LOG_WARN("mode %s pas encore implémenté (stub) : la chaîne de build fonctionne, "
                 "au travail !",
                 cfg.headless ? "headless" : "GUI");
    } else if (status != PQ_OK) {
        LOG_ERROR("arrêt sur erreur : %s", pq_status_str(status));
    } else {
        LOG_INFO("arrêt normal");
    }

    log_shutdown();
    return status == PQ_OK ? 0 : 1;
}
