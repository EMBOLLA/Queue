/**
 * @file submit_dialog.c
 * @brief Fenêtre de soumission manuelle d'un job (phase 7). Thread GTK uniquement.
 *
 * Point d'exposé : la soumission depuis la GUI est NON BLOQUANTE
 * (server_submit avec timeout_ms = 0). Si la file est pleine, on affiche
 * l'erreur au lieu d'attendre : bloquer le thread GTK gèlerait toute
 * l'interface, y compris le timer qui rafraîchit l'affichage.
 */
#include "gui/submit_dialog.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "util/log.h"

/** Contexte de la fenêtre (alloué à l'ouverture, libéré au "destroy"). */
typedef struct submit_dialog {
    GtkWindow *window;
    print_server_t *server;
    GtkEntry *owner_entry;
    GtkEntry *title_entry;
    GtkSpinButton *pages_spin;
    GtkDropDown *priority_dropdown;
    GtkLabel *error_label;
} submit_dialog_t;

/** Message lisible pour l'utilisateur selon le code d'erreur. */
static const char *user_message(pq_status_t st)
{
    switch (st) {
    case PQ_ERR_QUEUE_FULL:
        return "File pleine : réessayez quand une imprimante aura libéré une place.";
    case PQ_ERR_QUOTA_EXCEEDED:
        return "Quota atteint : cet utilisateur a déjà trop de jobs en attente.";
    case PQ_ERR_INVALID_STATE:
    case PQ_ERR_QUEUE_CLOSED:
        return "Le serveur ne prend plus de nouveaux jobs (arrêt en cours).";
    case PQ_ERR_INVALID_ARG:
        return "Paramètres invalides.";
    default:
        return pq_status_str(st);
    }
}

static void show_error(submit_dialog_t *d, const char *message)
{
    gtk_label_set_text(d->error_label, message);
    gtk_widget_set_visible(GTK_WIDGET(d->error_label), TRUE);
}

static void on_submit(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    submit_dialog_t *d = user_data;
    const char *owner = gtk_editable_get_text(GTK_EDITABLE(d->owner_entry));
    const char *title = gtk_editable_get_text(GTK_EDITABLE(d->title_entry));
    if (owner == NULL || owner[0] == '\0' || title == NULL || title[0] == '\0') {
        show_error(d, "L'utilisateur et le nom du document sont obligatoires.");
        return;
    }
    int pages = gtk_spin_button_get_value_as_int(d->pages_spin);
    guint selected = gtk_drop_down_get_selected(d->priority_dropdown);
    job_priority_t priority =
        selected < JOB_PRIORITY_COUNT ? (job_priority_t)selected : JOB_PRIORITY_NORMAL;

    job_id_t id = JOB_ID_INVALID;
    pq_status_t st = server_submit(d->server, owner, title, (uint32_t)(pages > 0 ? pages : 1),
                                   priority, 0 /* non bloquant */, &id);
    if (st == PQ_OK) {
        gtk_window_destroy(d->window); /* libère d via on_destroy */
        return;
    }
    show_error(d, user_message(st));
}

static void on_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    submit_dialog_t *d = user_data;
    gtk_window_destroy(d->window);
}

static void on_destroy(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    free(user_data);
}

static GtkWidget *grid_label(const char *text)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 1.0f);
    return label;
}

void submit_dialog_present(GtkWindow *parent, print_server_t *server)
{
    submit_dialog_t *d = calloc(1, sizeof *d);
    if (d == NULL) {
        return;
    }
    d->server = server;

    GtkWidget *window = gtk_window_new();
    d->window = GTK_WINDOW(window);
    gtk_window_set_title(d->window, "Nouveau job d'impression");
    gtk_window_set_transient_for(d->window, parent);
    gtk_window_set_modal(d->window, TRUE);
    gtk_window_set_resizable(d->window, FALSE);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), d);

    GtkWidget *owner = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(owner), "gui");
    d->owner_entry = GTK_ENTRY(owner);

    GtkWidget *title = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(title), "document.pdf");
    d->title_entry = GTK_ENTRY(title);

    GtkWidget *pages = gtk_spin_button_new_with_range(1, 500, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(pages), 5);
    d->pages_spin = GTK_SPIN_BUTTON(pages);

    /* L'ordre suit job_priority_t : l'indice sélectionné EST la priorité. */
    static const char *const PRIORITIES[] = {"haute", "normale", "basse", NULL};
    GtkWidget *priority = gtk_drop_down_new_from_strings(PRIORITIES);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(priority), JOB_PRIORITY_NORMAL);
    d->priority_dropdown = GTK_DROP_DOWN(priority);

    GtkWidget *error = gtk_label_new("");
    gtk_widget_add_css_class(error, "error-text");
    gtk_label_set_wrap(GTK_LABEL(error), TRUE);
    gtk_widget_set_visible(error, FALSE);
    d->error_label = GTK_LABEL(error);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_attach(GTK_GRID(grid), grid_label("Utilisateur"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), owner, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), grid_label("Document"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), title, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), grid_label("Pages"), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), pages, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), grid_label("Priorité"), 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), priority, 1, 3, 1, 1);

    GtkWidget *cancel = gtk_button_new_with_label("Annuler");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel), d);
    GtkWidget *submit = gtk_button_new_with_label("Soumettre");
    gtk_widget_add_css_class(submit, "suggested-action");
    g_signal_connect(submit, "clicked", G_CALLBACK(on_submit), d);
    /* Entrée dans un champ texte = Soumettre. */
    g_signal_connect(owner, "activate", G_CALLBACK(on_submit), d);
    g_signal_connect(title, "activate", G_CALLBACK(on_submit), d);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), submit);

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(content, 16);
    gtk_widget_set_margin_end(content, 16);
    gtk_widget_set_margin_top(content, 16);
    gtk_widget_set_margin_bottom(content, 16);
    gtk_box_append(GTK_BOX(content), grid);
    gtk_box_append(GTK_BOX(content), error);
    gtk_box_append(GTK_BOX(content), buttons);

    gtk_window_set_child(d->window, content);
    gtk_window_set_default_widget(d->window, submit);
    gtk_window_present(d->window);
}
