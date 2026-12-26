/**
 * @file printer_panel.c
 * @brief Cartes des imprimantes (phase 7). Thread GTK uniquement.
 *
 * Chaque carte est construite UNE fois, puis seulement mise à jour à chaque
 * tick (texte, barre de progression, classe CSS d'état). Le nombre d'imprimantes
 * ne fait que grandir : une nouvelle imprimante ajoute une carte à la fin.
 *
 * Le bouton Pause/Reprendre agit selon l'état AFFICHÉ au dernier tick. Si
 * l'état réel a changé entre-temps, le tick suivant corrige l'affichage :
 * printer_pause et printer_resume sont idempotents, donc sans danger.
 */
#include "gui/printer_panel.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "util/log.h"

/** Widgets d'une carte. */
typedef struct printer_card {
    GtkWidget *frame;
    GtkLabel *name_label;
    GtkLabel *state_label;
    GtkLabel *job_label;
    GtkProgressBar *progress;
    GtkButton *pause_button;
    GtkLabel *counters_label;
    bool paused_shown; /**< État affiché au dernier tick (pilote le bouton). */
} printer_card_t;

struct printer_panel {
    print_server_t *server;             /**< Non possédé. */
    GtkWidget *root;
    printer_card_t cards[PQ_MAX_PRINTERS];
    size_t count;
};

static const char *const STATE_CLASSES[] = {"state-idle", "state-printing", "state-paused",
                                            "state-stopped"};

static const char *state_class(printer_state_t state)
{
    switch (state) {
    case PRINTER_STATE_IDLE:
        return "state-idle";
    case PRINTER_STATE_PRINTING:
        return "state-printing";
    case PRINTER_STATE_PAUSED:
        return "state-paused";
    case PRINTER_STATE_STOPPED:
        return "state-stopped";
    }
    return "state-idle";
}

static void on_pause_clicked(GtkButton *button, gpointer user_data)
{
    printer_panel_t *panel = user_data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "printer-index"));
    if (index < 0 || (size_t)index >= panel->count) {
        return;
    }
    if (panel->cards[index].paused_shown) {
        server_resume_printer(panel->server, (size_t)index);
    } else {
        server_pause_printer(panel->server, (size_t)index);
    }
}

static GtkLabel *add_label(GtkWidget *box, const char *text, const char *css_class)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    if (css_class != NULL) {
        gtk_widget_add_css_class(label, css_class);
    }
    gtk_box_append(GTK_BOX(box), label);
    return GTK_LABEL(label);
}

static void build_card(printer_panel_t *panel, size_t index)
{
    printer_card_t *card = &panel->cards[index];

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    card->name_label = add_label(header, "?", "printer-name");
    card->state_label = add_label(header, "?", "state-idle");
    gtk_widget_set_hexpand(GTK_WIDGET(card->state_label), TRUE);
    GtkWidget *pause = gtk_button_new_with_label("Pause");
    g_object_set_data(G_OBJECT(pause), "printer-index", GINT_TO_POINTER((int)index));
    g_signal_connect(pause, "clicked", G_CALLBACK(on_pause_clicked), panel);
    gtk_box_append(GTK_BOX(header), pause);
    card->pause_button = GTK_BUTTON(pause);

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(body, "printer-card");
    gtk_box_append(GTK_BOX(body), header);
    card->job_label = add_label(body, "aucun job", NULL);
    GtkWidget *progress = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress), TRUE);
    gtk_box_append(GTK_BOX(body), progress);
    card->progress = GTK_PROGRESS_BAR(progress);
    card->counters_label = add_label(body, "", "dim");

    card->frame = gtk_frame_new(NULL);
    gtk_frame_set_child(GTK_FRAME(card->frame), body);
    gtk_box_append(GTK_BOX(panel->root), card->frame);
}

printer_panel_t *printer_panel_create(print_server_t *server, size_t printer_count)
{
    printer_panel_t *panel = calloc(1, sizeof *panel);
    if (panel == NULL) {
        return NULL;
    }
    panel->server = server;
    panel->count = PQ_MIN(printer_count, (size_t)PQ_MAX_PRINTERS);

    panel->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *title = gtk_label_new("Imprimantes (threads consommateurs)");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "section-title");
    gtk_box_append(GTK_BOX(panel->root), title);
    for (size_t i = 0; i < panel->count; ++i) {
        build_card(panel, i);
    }
    return panel;
}

void printer_panel_free(printer_panel_t *panel)
{
    free(panel); /* widgets détruits par leur parent GTK */
}

GtkWidget *printer_panel_get_widget(printer_panel_t *panel)
{
    return panel != NULL ? panel->root : NULL;
}

static void update_card(printer_card_t *card, const printer_snapshot_t *p)
{
    gtk_label_set_text(card->name_label, p->name);

    gtk_label_set_text(card->state_label, printer_state_str(p->state));
    for (size_t i = 0; i < G_N_ELEMENTS(STATE_CLASSES); ++i) {
        gtk_widget_remove_css_class(GTK_WIDGET(card->state_label), STATE_CLASSES[i]);
    }
    gtk_widget_add_css_class(GTK_WIDGET(card->state_label), state_class(p->state));

    char text[160];
    if (p->has_job) {
        snprintf(text, sizeof text, "#%" PRIu64 "  %s · %s  (%s)", p->job.id, p->job.owner,
                 p->job.title, job_priority_str(p->job.priority));
        gtk_label_set_text(card->job_label, text);
        double fraction = p->job.pages > 0 ? (double)p->job.pages_printed / p->job.pages : 0.0;
        gtk_progress_bar_set_fraction(card->progress, fraction);
        snprintf(text, sizeof text, "%u / %u pages", p->job.pages_printed, p->job.pages);
        gtk_progress_bar_set_text(card->progress, text);
    } else {
        gtk_label_set_text(card->job_label, "aucun job");
        gtk_progress_bar_set_fraction(card->progress, 0.0);
        gtk_progress_bar_set_text(card->progress, "en attente de travail");
    }

    snprintf(text, sizeof text, "%u ms/page · %" PRIu64 " job(s) traité(s) · %" PRIu64 " page(s)",
             p->ms_per_page, p->jobs_done, p->pages_printed);
    gtk_label_set_text(card->counters_label, text);

    card->paused_shown = p->state == PRINTER_STATE_PAUSED;
    gtk_button_set_label(card->pause_button, card->paused_shown ? "Reprendre" : "Pause");
    gtk_widget_set_sensitive(GTK_WIDGET(card->pause_button), p->state != PRINTER_STATE_STOPPED);
}

void printer_panel_update(printer_panel_t *panel, const printer_snapshot_t *printers,
                          size_t count)
{
    if (panel == NULL || printers == NULL) {
        return;
    }
    size_t n = PQ_MIN(count, (size_t)PQ_MAX_PRINTERS);
    while (panel->count < n) { /* imprimantes ajoutées depuis le dernier tick */
        build_card(panel, panel->count);
        panel->count++;
    }
    for (size_t i = 0; i < n; ++i) {
        update_card(&panel->cards[i], &printers[i]);
    }
}
