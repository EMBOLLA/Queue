/**
 * @file main_window.c
 * @brief Fenêtre principale (phase 7). Thread GTK uniquement.
 *
 * Assemble les vues (imprimantes, file, historique, logs) et relaie les
 * actions vers le serveur. Ne contient aucune logique de concurrence : elle
 * ne lit que des snapshots (copies) et n'appelle que l'API thread-safe du
 * serveur, avec des opérations non bloquantes.
 */
#include "gui/main_window.h"

#include <stdio.h>
#include <stdlib.h>

#include "gui/job_list_view.h"
#include "gui/log_view.h"
#include "gui/printer_panel.h"
#include "gui/scene_view.h"
#include "gui/submit_dialog.h"
#include "util/log.h"
#include "util/time_utils.h"

/** Lignes conservées dans la vue des logs. */
#define MAIN_WINDOW_LOG_LINES 2000

/** Feuille de style embarquée : couleurs par priorité et par état. */
static const char APP_CSS[] =
    ".stats-bar { padding: 6px 12px; }\n"
    ".section-title { font-weight: bold; margin-top: 4px; }\n"
    ".printer-card { padding: 8px; }\n"
    ".printer-name { font-weight: bold; }\n"
    ".mono { font-family: monospace; }\n"
    ".dim { opacity: 0.65; }\n"
    ".prio-high { color: #d0362a; font-weight: bold; }\n"
    ".prio-low { opacity: 0.65; }\n"
    ".state-idle { opacity: 0.65; }\n"
    ".state-printing { color: #2e7d32; font-weight: bold; }\n"
    ".state-paused { color: #c88a00; font-weight: bold; }\n"
    ".state-stopped { color: #d0362a; }\n"
    ".job-done { color: #2e7d32; }\n"
    ".job-cancelled { color: #c88a00; }\n"
    ".job-failed { color: #d0362a; }\n"
    ".error-text { color: #d0362a; }\n";

struct main_window {
    GtkWindow *window;           /**< Possédée par GTK (détruite à la fermeture). */
    print_server_t *server;      /**< Non possédé. */
    GtkLabel *phase_label;       /**< Phase du serveur dans la HeaderBar. */
    GtkLabel *stats_label;       /**< Barre de statistiques. */
    GtkWidget *add_button;       /**< Menu « Ajouter une imprimante ». */
    uint32_t base_ms_per_page;   /**< Vitesse de printer-1 : référence du menu. */
    scene_view_t *scene;         /**< Possédé (illustration animée). */
    GtkWidget *details;          /**< Onglet « Détails » (cartes et listes). */
    printer_panel_t *printers;   /**< Possédé. */
    job_list_view_t *queue_view; /**< Possédé (mode QUEUE). */
    job_list_view_t *history_view; /**< Possédé (mode HISTORY). */
    log_view_t *logs;            /**< Possédé. */
};

/** Installe la feuille de style une seule fois pour tout l'écran. */
static void install_css(void)
{
    static bool installed = false;
    if (installed) {
        return;
    }
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, APP_CSS);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                               GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
    installed = true;
}

static void on_new_job_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    main_window_t *mw = user_data;
    submit_dialog_present(mw->window, mw->server);
}

/** Vitesses proposées, en % de la durée de page de printer-1. */
typedef struct speed_choice {
    const char *label;
    uint32_t duration_pct;
} speed_choice_t;

static const speed_choice_t SPEEDS[] = {
    {"Rapide : deux fois plus vite que printer-1", 50},
    {"Normale : comme printer-1", 100},
    {"Lente : deux fois moins vite que printer-1", 200},
};

static void on_add_printer_clicked(GtkButton *button, gpointer user_data)
{
    main_window_t *mw = user_data;
    int choice = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "speed-choice"));
    uint32_t ms = mw->base_ms_per_page * SPEEDS[choice].duration_pct / 100u;
    server_add_printer(mw->server, PQ_MAX(ms, 1u), NULL); /* refus éventuel déjà loggé */
    gtk_menu_button_popdown(GTK_MENU_BUTTON(mw->add_button));
}

static GtkWidget *build_add_button(main_window_t *mw)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    for (size_t i = 0; i < G_N_ELEMENTS(SPEEDS); ++i) {
        GtkWidget *item = gtk_button_new_with_label(SPEEDS[i].label);
        gtk_widget_add_css_class(item, "flat");
        g_object_set_data(G_OBJECT(item), "speed-choice", GINT_TO_POINTER((int)i));
        g_signal_connect(item, "clicked", G_CALLBACK(on_add_printer_clicked), mw);
        gtk_box_append(GTK_BOX(box), item);
    }
    GtkWidget *popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(popover), box);
    GtkWidget *button = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(button), "Ajouter une imprimante");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
    return button;
}

/** La GtkWindow est détruite : on libère nos structures (pas les widgets). */
static void on_window_destroy(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    main_window_t *mw = user_data;
    printer_panel_free(mw->printers);
    job_list_view_free(mw->queue_view);
    job_list_view_free(mw->history_view);
    log_view_free(mw->logs);
    scene_view_free(mw->scene);
    free(mw);
}

static GtkWidget *scrolled(GtkWidget *child)
{
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), child);
    return sw;
}

static void set_margins(GtkWidget *widget, int margin)
{
    gtk_widget_set_margin_start(widget, margin);
    gtk_widget_set_margin_end(widget, margin);
    gtk_widget_set_margin_top(widget, margin);
    gtk_widget_set_margin_bottom(widget, margin);
}

main_window_t *main_window_create(GtkApplication *app, print_server_t *server)
{
    main_window_t *mw = calloc(1, sizeof *mw);
    if (mw == NULL) {
        return NULL;
    }
    mw->server = server;
    install_css();

    server_snapshot_t *probe = server_snapshot_alloc();
    size_t printer_count = 0;
    if (probe != NULL) {
        server_get_snapshot(server, probe);
        printer_count = probe->printer_count;
        server_snapshot_free(probe);
    }

    mw->printers = printer_panel_create(server, printer_count);
    mw->queue_view = job_list_view_create(JOB_LIST_MODE_QUEUE, "File d'attente", server);
    mw->history_view = job_list_view_create(JOB_LIST_MODE_HISTORY, "Historique", server);
    mw->logs = log_view_create(MAIN_WINDOW_LOG_LINES);
    mw->scene = scene_view_create(server);
    if (mw->printers == NULL || mw->queue_view == NULL || mw->history_view == NULL ||
        mw->logs == NULL || mw->scene == NULL) {
        printer_panel_free(mw->printers);
        job_list_view_free(mw->queue_view);
        job_list_view_free(mw->history_view);
        log_view_free(mw->logs);
        scene_view_free(mw->scene);
        free(mw);
        return NULL;
    }

    /* --- Fenêtre et barre de titre --- */
    GtkWidget *window = gtk_application_window_new(app);
    mw->window = GTK_WINDOW(window);
    gtk_window_set_title(mw->window, "printq : serveur d'impression multi-thread");
    gtk_window_set_default_size(mw->window, 1280, 820);

    GtkWidget *header = gtk_header_bar_new();
    GtkWidget *new_job = gtk_button_new_with_label("Nouveau job");
    gtk_widget_add_css_class(new_job, "suggested-action");
    g_signal_connect(new_job, "clicked", G_CALLBACK(on_new_job_clicked), mw);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), new_job);
    mw->add_button = build_add_button(mw);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), mw->add_button);
    GtkWidget *phase = gtk_label_new("");
    mw->phase_label = GTK_LABEL(phase);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), phase);
    gtk_window_set_titlebar(mw->window, header);

    /* --- Barre de statistiques --- */
    GtkWidget *stats = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(stats), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(stats), TRUE);
    gtk_widget_add_css_class(stats, "stats-bar");
    mw->stats_label = GTK_LABEL(stats);

    /* --- Zone centrale : imprimantes | (file / historique) --- */
    GtkWidget *printers = scrolled(printer_panel_get_widget(mw->printers));
    set_margins(printer_panel_get_widget(mw->printers), 8);

    GtkWidget *lists = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    GtkWidget *queue = job_list_view_get_widget(mw->queue_view);
    GtkWidget *history = job_list_view_get_widget(mw->history_view);
    set_margins(queue, 8);
    set_margins(history, 8);
    gtk_paned_set_start_child(GTK_PANED(lists), queue);
    gtk_paned_set_end_child(GTK_PANED(lists), history);
    gtk_paned_set_position(GTK_PANED(lists), 300);

    GtkWidget *center = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(center), printers);
    gtk_paned_set_end_child(GTK_PANED(center), lists);
    gtk_paned_set_shrink_start_child(GTK_PANED(center), FALSE);
    gtk_paned_set_position(GTK_PANED(center), 420);

    mw->details = center;

    /* --- Deux onglets : l'illustration animée et le détail chiffré --- */
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_add_titled(GTK_STACK(stack), scene_view_get_widget(mw->scene), "scene", "Atelier");
    gtk_stack_add_titled(GTK_STACK(stack), center, "details", "Détails");
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(stack));
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), switcher);

    /* --- Logs en bas --- */
    GtkWidget *logs = log_view_get_widget(mw->logs);
    set_margins(logs, 8);
    GtkWidget *outer = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(outer), stack);
    gtk_paned_set_shrink_start_child(GTK_PANED(outer), FALSE);
    gtk_paned_set_end_child(GTK_PANED(outer), logs);
    gtk_paned_set_position(GTK_PANED(outer), 540);
    gtk_widget_set_vexpand(outer, TRUE);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(root), stats);
    gtk_box_append(GTK_BOX(root), outer);
    gtk_window_set_child(mw->window, root);

    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), mw);
    return mw;
}

GtkWindow *main_window_get_window(main_window_t *window)
{
    return window != NULL ? window->window : NULL;
}

void main_window_update(main_window_t *window, const server_snapshot_t *snapshot)
{
    if (window == NULL || snapshot == NULL) {
        return;
    }
    char text[512];
    snprintf(text, sizeof text, "Serveur : %s", server_phase_str(snapshot->phase));
    gtk_label_set_text(window->phase_label, text);

    const stats_snapshot_t *st = &snapshot->stats;
    size_t clients_active = 0;
    for (size_t i = 0; i < snapshot->client_count; ++i) {
        if (snapshot->clients[i].running) {
            clients_active++;
        }
    }
    char avg_wait[32], max_wait[32];
    time_format_duration((uint64_t)st->avg_wait_ms, avg_wait, sizeof avg_wait);
    time_format_duration(st->max_wait_ms, max_wait, sizeof max_wait);
    snprintf(text, sizeof text,
             "Soumis %llu · Terminés %llu · Annulés %llu · Échecs %llu · Refusés %llu · "
             "Pages %llu · Attente moy. %s (max %s) · Débit %.1f jobs/min · "
             "Pic de file %zu/%zu · Promotions %llu · Clients actifs %zu/%zu",
             (unsigned long long)st->jobs_submitted, (unsigned long long)st->jobs_completed,
             (unsigned long long)st->jobs_cancelled, (unsigned long long)st->jobs_failed,
             (unsigned long long)st->jobs_rejected, (unsigned long long)st->pages_printed,
             avg_wait, max_wait, st->jobs_per_minute, st->queue_peak, snapshot->queue_capacity,
             (unsigned long long)st->jobs_promoted, clients_active, snapshot->client_count);
    gtk_label_set_text(window->stats_label, text);

    if (snapshot->printer_count > 0) {
        window->base_ms_per_page = snapshot->printers[0].ms_per_page;
    }
    gtk_widget_set_sensitive(window->add_button, snapshot->phase == SERVER_PHASE_RUNNING &&
                                                     snapshot->printer_count < PQ_MAX_PRINTERS);

    scene_view_update(window->scene, snapshot);
    if (!gtk_widget_get_mapped(window->details)) {
        return; /* onglet caché : inutile de reconstruire ses listes 10 fois par seconde */
    }
    printer_panel_update(window->printers, snapshot->printers, snapshot->printer_count);
    job_list_view_update(window->queue_view, snapshot->queued, snapshot->queued_count,
                         snapshot->queue_capacity);
    job_list_view_update(window->history_view, snapshot->history, snapshot->history_count, 0);
}

void main_window_append_logs(main_window_t *window, const log_ring_entry_t *entries, size_t count)
{
    if (window == NULL) {
        return;
    }
    log_view_append(window->logs, entries, count);
}
