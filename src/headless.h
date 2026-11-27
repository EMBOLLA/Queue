/**
 * @file headless.h
 * @brief Mode console : lance la simulation sans GTK et affiche la progression.
 *
 * Utilité :
 *  - développer et tester le core AVANT d'avoir une GUI ;
 *  - lancer sous Valgrind/TSan (une GUI GTK y génère beaucoup de bruit) ;
 *  - plan B en démo si l'interface pose problème.
 */
#ifndef PQ_HEADLESS_H
#define PQ_HEADLESS_H

#include "util/common.h"
#include "util/config.h"

/**
 * @brief Exécute une simulation complète en console.
 *
 * Déroulé attendu :
 *  1. installer un gestionnaire SIGINT (Ctrl+C) qui pose un flag
 *     `static volatile sig_atomic_t g_interrupted` : un handler de signal ne
 *     doit appeler AUCUNE fonction non async-signal-safe (ni printf, ni
 *     pthread_mutex_lock, ni LOG_*) : il pose le flag, c'est tout ;
 *  2. server_create + server_start ;
 *  3. boucle toutes les secondes : snapshot -> une ligne de résumé
 *     (file x/cap, état des imprimantes, terminés) ; sortir si inactif
 *     (server_wait_idle(…, 0) == PQ_OK), si --duration écoulée, ou si g_interrupted ;
 *  4. server_stop(mode de la config) ;
 *  5. afficher le tableau final des statistiques ;
 *  6. server_destroy.
 *
 * @return PQ_OK, ou l'erreur de création/démarrage du serveur.
 */
pq_status_t headless_run(const pq_config_t *config);

#endif /* PQ_HEADLESS_H */
