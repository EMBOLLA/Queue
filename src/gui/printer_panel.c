/**
 * @file printer_panel.c
 * @brief Cartes imprimantes (À IMPLÉMENTER).
 *
 * Indications :
 *  - GtkFlowBox ou GtkBox verticale de GtkFrame ;
 *  - bouton pause : callback qui lit l'indice (g_object_set_data) et appelle
 *    server_pause_printer / server_resume_printer selon l'état AFFICHÉ ;
 *  - gtk_progress_bar_set_fraction((double)pages_printed / pages) ;
 *  - gtk_widget_add_css_class / remove_css_class pour l'état (idle/printing/paused).
 */
#include "gui/printer_panel.h"

#include "util/log.h"

/** Widgets d'une carte. */
typedef struct printer_card {
    GtkWidget *frame;
    GtkLabel *state_label;
    GtkLabel *job_label;
    GtkProgressBar *progress;
    GtkButton *pause_button;
    GtkLabel *counters_label;
} printer_card_t;

struct printer_panel {
    print_server_t *server;             /**< Non possédé. */
    GtkWidget *root;
    printer_card_t cards[PQ_MAX_PRINTERS];
    size_t count;
};

printer_panel_t *printer_panel_create(print_server_t *server, size_t printer_count)
{
    /* TODO */
    PQ_UNUSED(server);
    PQ_UNUSED(printer_count);
    return NULL;
}

void printer_panel_free(printer_panel_t *panel)
{
    /* TODO */
    PQ_UNUSED(panel);
}

GtkWidget *printer_panel_get_widget(printer_panel_t *panel)
{
    /* TODO */
    PQ_UNUSED(panel);
    return NULL;
}

void printer_panel_update(printer_panel_t *panel, const printer_snapshot_t *printers,
                          size_t count)
{
    /* TODO */
    PQ_UNUSED(panel);
    PQ_UNUSED(printers);
    PQ_UNUSED(count);
}
