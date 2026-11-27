/**
 * @file app.h
 * @brief Point d'entrée de l'interface GTK4.
 *
 * Ce header n'inclut volontairement PAS <gtk/gtk.h> : main.c peut l'utiliser
 * sans dépendre de GTK à la compilation (seuls les fichiers de src/gui/ voient GTK).
 *
 * RÈGLE D'OR GTK + threads : GTK n'est PAS thread-safe. Seul le thread qui a
 * lancé g_application_run() (le thread principal) touche aux widgets. Les
 * threads du core ne communiquent avec l'UI que par :
 *   - le snapshot (server_get_snapshot), lu par un timer GTK toutes les 100 ms ;
 *   - le ring de logs (log_ring), vidé par ce même timer.
 * Jamais de gtk_* depuis un thread imprimante/client, jamais de pointeur job_t
 * dans l'UI.
 */
#ifndef PQ_GUI_APP_H
#define PQ_GUI_APP_H

#include "util/common.h"
#include "util/config.h"

/** Période de rafraîchissement de l'UI (ms). */
#define GUI_REFRESH_PERIOD_MS 100

/**
 * @brief Lance l'application GTK et bloque jusqu'à la fermeture de la fenêtre.
 *
 * Séquence attendue :
 *  1. log_ring_create + log_add_sink(log_ring_sink) ;
 *  2. server_create + server_start ;
 *  3. gtk_application_new + signal "activate" -> main_window_create ;
 *  4. g_timeout_add(GUI_REFRESH_PERIOD_MS, on_refresh_tick) ;
 *  5. g_application_run(app, 1, argv0) : on passe argc = 1 car les options ont
 *     déjà été traitées par getopt, GTK refuserait celles qu'il ne connaît pas ;
 *  6. à la fermeture : server_stop, log_remove_sink, destructions dans l'ordre inverse.
 *
 * @param config configuration (lue seulement).
 * @return PQ_OK, ou l'erreur de création du serveur / de l'UI.
 */
pq_status_t gui_app_run(const pq_config_t *config);

#endif /* PQ_GUI_APP_H */
