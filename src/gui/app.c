/**
 * @file app.c
 * @brief Cycle de vie de l'application GTK (À IMPLÉMENTER).
 *
 * Callbacks statiques à écrire :
 *
 *  - static void on_activate(GtkApplication *app, gpointer user_data)
 *      gui_app_t *ga = user_data ;
 *      ga->window = main_window_create(app, ga->server) ;
 *      gtk_window_present(main_window_get_window(ga->window)) ;
 *      ga->refresh_source_id = g_timeout_add(GUI_REFRESH_PERIOD_MS, on_refresh_tick, ga) ;
 *
 *  - static gboolean on_refresh_tick(gpointer user_data)     // thread GTK uniquement
 *      server_get_snapshot(ga->server, ga->snapshot) ;
 *      main_window_update(ga->window, ga->snapshot) ;
 *      n = log_ring_drain(ga->logs, batch, ...) ; main_window_append_logs(ga->window, batch, n) ;
 *      return G_SOURCE_CONTINUE ;
 *
 *  - static void on_shutdown(GApplication *app, gpointer user_data)
 *      g_source_remove(refresh_source_id) AVANT server_stop (le tick ne doit
 *      plus lire un serveur en cours de destruction).
 *
 * Remarque : server_stop peut prendre du temps en mode DRAIN (impression des
 * jobs restants) et gèle l'UI pendant ce temps. Amélioration possible : passer
 * en ABORT à la fermeture, ou lancer l'arrêt dans un thread et fermer la
 * fenêtre quand il signale la fin (via g_idle_add).
 */
#include "gui/app.h"

#include <gtk/gtk.h>

#include "core/server.h"
#include "gui/main_window.h"
#include "util/log.h"
#include "util/log_ring.h"

/** Capacité du ring de logs workers -> GUI. */
#define GUI_LOG_RING_CAPACITY 1024

/** État global de l'application GTK (une instance, sur la pile de gui_app_run). */
typedef struct gui_app {
    const pq_config_t *config;     /**< Non possédée. */
    GtkApplication *gtk_app;       /**< Possédée (g_object_unref). */
    print_server_t *server;        /**< Possédé. */
    server_snapshot_t *snapshot;   /**< Buffer réutilisé à chaque tick. */
    log_ring_t *logs;              /**< Possédé. */
    int log_sink_id;               /**< Pour log_remove_sink. */
    main_window_t *window;         /**< Détruite avec la GtkWindow. */
    guint refresh_source_id;       /**< Id du g_timeout_add (0 si inactif). */
} gui_app_t;

pq_status_t gui_app_run(const pq_config_t *config)
{
    /* TODO: voir la séquence dans app.h. Exemple de squelette :
     *   gui_app_t ga = { .config = config, .log_sink_id = -1 };
     *   ga.gtk_app = gtk_application_new("fr.printq.Server", G_APPLICATION_DEFAULT_FLAGS);
     *   g_signal_connect(ga.gtk_app, "activate", G_CALLBACK(on_activate), &ga);
     *   char *argv0[] = {"printq", NULL};
     *   int status = g_application_run(G_APPLICATION(ga.gtk_app), 1, argv0);
     */
    PQ_UNUSED(config);
    gui_app_t unused = {0};
    PQ_UNUSED(unused);
    return PQ_ERR_NOT_IMPLEMENTED;
}
