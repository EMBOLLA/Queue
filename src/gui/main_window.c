/**
 * @file main_window.c
 * @brief Fenêtre principale (À IMPLÉMENTER).
 *
 * Indications :
 *  - gtk_application_window_new(app) ; gtk_window_set_default_size(1200, 800) ;
 *  - GtkPaned pour les séparations redimensionnables ;
 *  - bouton « Nouveau job » -> submit_dialog_present(window, server) ;
 *  - g_signal_connect(window, "destroy", on_destroy, mw) -> libère les sous-vues + free(mw) ;
 *  - style : un fichier CSS embarqué (GtkCssProvider) pour colorer priorités/états.
 */
#include "gui/main_window.h"

#include "gui/job_list_view.h"
#include "gui/log_view.h"
#include "gui/printer_panel.h"
#include "gui/submit_dialog.h"
#include "util/log.h"

struct main_window {
    GtkWindow *window;           /**< Possédée par GTK (détruite à la fermeture). */
    print_server_t *server;      /**< Non possédé. */
    GtkLabel *phase_label;       /**< Phase du serveur dans la HeaderBar. */
    GtkLabel *stats_label;       /**< Barre de statistiques. */
    printer_panel_t *printers;   /**< Possédé. */
    job_list_view_t *queue_view; /**< Possédé (mode QUEUE). */
    job_list_view_t *history_view; /**< Possédé (mode HISTORY). */
    log_view_t *logs;            /**< Possédé. */
};

main_window_t *main_window_create(GtkApplication *app, print_server_t *server)
{
    /* TODO */
    PQ_UNUSED(app);
    PQ_UNUSED(server);
    return NULL;
}

GtkWindow *main_window_get_window(main_window_t *window)
{
    /* TODO */
    PQ_UNUSED(window);
    return NULL;
}

void main_window_update(main_window_t *window, const server_snapshot_t *snapshot)
{
    /* TODO: phase_label, stats_label (time_format_duration), printer_panel_update,
     *       job_list_view_update(queue_view, snapshot->queued, ...),
     *       job_list_view_update(history_view, snapshot->history, ...). */
    PQ_UNUSED(window);
    PQ_UNUSED(snapshot);
}

void main_window_append_logs(main_window_t *window, const log_ring_entry_t *entries, size_t count)
{
    /* TODO: log_view_append(window->logs, entries, count). */
    PQ_UNUSED(window);
    PQ_UNUSED(entries);
    PQ_UNUSED(count);
}
