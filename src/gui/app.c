/**
 * @file app.c
 * @brief Cycle de vie de l'application GTK (phase 7).
 *
 * Seul fichier qui relie le monde GTK (un seul thread) au serveur (N + M
 * threads). Le pont est volontairement minimal :
 *  - un timer GTK (100 ms) lit un SNAPSHOT du serveur et redessine ;
 *  - le même timer vide le RING de logs alimenté par les workers.
 * Aucun thread worker n'appelle GTK, aucun widget ne voit un job_t.
 *
 * Fermeture de la fenêtre = arrêt ABORT (immédiat), quel que soit
 * --shutdown : un arrêt DRAIN imprimerait toute la file, et le processus
 * resterait vivant plusieurs secondes après la disparition de la fenêtre.
 */
#include "gui/app.h"

#include <gtk/gtk.h>

#include "core/server.h"
#include "gui/main_window.h"
#include "util/log.h"
#include "util/log_ring.h"

/** Capacité du ring de logs workers -> GUI. */
#define GUI_LOG_RING_CAPACITY 1024
/** Lignes de log retirées du ring à chaque tick (au plus). */
#define GUI_LOG_BATCH 128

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

/** Tick de rafraîchissement : thread GTK uniquement. */
static gboolean on_refresh_tick(gpointer user_data)
{
    gui_app_t *ga = user_data;
    if (ga->window == NULL) {
        return G_SOURCE_CONTINUE;
    }
    server_get_snapshot(ga->server, ga->snapshot);
    main_window_update(ga->window, ga->snapshot);

    log_ring_entry_t batch[GUI_LOG_BATCH];
    size_t n = log_ring_drain(ga->logs, batch, G_N_ELEMENTS(batch));
    if (n > 0) {
        main_window_append_logs(ga->window, batch, n);
    }
    return G_SOURCE_CONTINUE;
}

/**
 * La fenêtre est détruite : plus aucun tick ne doit toucher ses vues.
 * Exécuté dans la même émission de "destroy" que la libération de
 * main_window_t : aucun tick ne peut s'intercaler (un seul thread).
 */
static void on_window_destroy(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    gui_app_t *ga = user_data;
    if (ga->refresh_source_id != 0) {
        g_source_remove(ga->refresh_source_id);
        ga->refresh_source_id = 0;
    }
    ga->window = NULL;
}

static void on_activate(GtkApplication *app, gpointer user_data)
{
    gui_app_t *ga = user_data;
    if (ga->window != NULL) {
        gtk_window_present(main_window_get_window(ga->window));
        return;
    }
    ga->window = main_window_create(app, ga->server);
    if (ga->window == NULL) {
        LOG_ERROR("impossible de créer la fenêtre principale");
        g_application_quit(G_APPLICATION(app));
        return;
    }
    GtkWindow *window = main_window_get_window(ga->window);
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), ga);
    on_refresh_tick(ga); /* premier affichage sans attendre 100 ms */
    ga->refresh_source_id = g_timeout_add(GUI_REFRESH_PERIOD_MS, on_refresh_tick, ga);
    gtk_window_present(window);
}

pq_status_t gui_app_run(const pq_config_t *config)
{
    if (config == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    gui_app_t ga = {.config = config, .log_sink_id = -1};
    pq_status_t status = PQ_OK;

    ga.logs = log_ring_create(GUI_LOG_RING_CAPACITY);
    ga.snapshot = server_snapshot_alloc();
    if (ga.logs == NULL || ga.snapshot == NULL) {
        status = PQ_ERR_NO_MEMORY;
        goto cleanup;
    }
    /* Les logs de TOUS les threads arrivent dans le ring ; le timer GTK les vide. */
    log_add_sink(log_ring_sink, ga.logs, &ga.log_sink_id);

    ga.server = server_create(config);
    if (ga.server == NULL) {
        status = PQ_ERR_INVALID_ARG;
        goto cleanup;
    }
    status = server_start(ga.server);
    if (status != PQ_OK) {
        goto cleanup;
    }

    /* NON_UNIQUE : pas d'enregistrement D-Bus d'instance unique (inutile ici,
     * et source d'erreurs sous Windows / WSL sans bus de session). */
    ga.gtk_app = gtk_application_new("fr.printq.Server", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(ga.gtk_app, "activate", G_CALLBACK(on_activate), &ga);

    /* argc = 1 : les options ont déjà été traitées par getopt, GTK refuserait
     * celles qu'il ne connaît pas. */
    char arg0[] = "printq";
    char *argv[] = {arg0, NULL};
    int rc = g_application_run(G_APPLICATION(ga.gtk_app), 1, argv);
    if (rc != 0) {
        status = PQ_ERR_INVALID_STATE;
    }

cleanup:
    if (ga.refresh_source_id != 0) {
        g_source_remove(ga.refresh_source_id);
        ga.refresh_source_id = 0;
    }
    if (ga.server != NULL) {
        if (server_get_phase(ga.server) == SERVER_PHASE_RUNNING) {
            LOG_INFO("fenêtre fermée : arrêt immédiat du serveur");
            server_stop(ga.server, PQ_SHUTDOWN_ABORT);
        }
        server_destroy(ga.server);
    }
    /* Retirer le sink AVANT de détruire le ring : plus aucun thread n'y écrit. */
    if (ga.log_sink_id >= 0) {
        log_remove_sink(ga.log_sink_id);
    }
    log_ring_destroy(ga.logs);
    server_snapshot_free(ga.snapshot);
    if (ga.gtk_app != NULL) {
        g_object_unref(ga.gtk_app);
    }
    return status;
}
