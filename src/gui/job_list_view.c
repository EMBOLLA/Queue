/**
 * @file job_list_view.c
 * @brief Liste de jobs (file d'attente ou historique), phase 7. Thread GTK uniquement.
 *
 * La liste est reconstruite à partir du snapshot, mais SEULEMENT quand son
 * contenu affiché change : une « signature » (hash FNV-1a des ids, états,
 * priorités, pages et attente à la seconde près) est comparée à celle du tick
 * précédent. Au repos, un tick à 10 Hz ne coûte donc presque rien.
 *
 * La vue ne garde aucun pointeur vers un job : le bouton Annuler ne connaît
 * que l'id (copié dans un petit bloc alloué, libéré avec le bouton).
 */
#include "gui/job_list_view.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "util/log.h"
#include "util/time_utils.h"

struct job_list_view {
    job_list_mode_t mode;
    print_server_t *server;   /**< Non possédé. */
    GtkWidget *root;          /**< Box racine (possédée par le parent GTK). */
    GtkLabel *title_label;    /**< "File d'attente (3 / 16)". */
    GtkListBox *list;         /**< Lignes. */
    uint64_t last_signature;  /**< Hash du dernier contenu affiché (éviter les reconstructions). */
    bool has_signature;
    char title[64];
};

/* ------------------------------------------------------------------------- */
/*  Signature du contenu                                                      */
/* ------------------------------------------------------------------------- */

static uint64_t fnv1a_mix(uint64_t hash, uint64_t value)
{
    for (int i = 0; i < 8; ++i) {
        hash ^= (value >> (i * 8)) & 0xFFu;
        hash *= 1099511628211ull;
    }
    return hash;
}

static uint64_t compute_signature(const job_list_view_t *view, const job_snapshot_t *jobs,
                                  size_t count, size_t capacity, uint64_t now_ms)
{
    uint64_t h = fnv1a_mix(1469598103934665603ull, count);
    h = fnv1a_mix(h, capacity);
    for (size_t i = 0; i < count; ++i) {
        h = fnv1a_mix(h, jobs[i].id);
        h = fnv1a_mix(h, (uint64_t)jobs[i].state);
        h = fnv1a_mix(h, (uint64_t)jobs[i].priority);
        h = fnv1a_mix(h, jobs[i].pages_printed);
        if (view->mode == JOB_LIST_MODE_QUEUE) {
            /* L'attente change en continu : on l'arrondit à la seconde. */
            h = fnv1a_mix(h, job_snapshot_wait_ms(&jobs[i], now_ms) / 1000u);
        }
    }
    return h;
}

/* ------------------------------------------------------------------------- */
/*  Construction des lignes                                                   */
/* ------------------------------------------------------------------------- */

/** Une « cellule » : label aligné à gauche, largeur fixe ou extensible. */
static GtkWidget *make_cell(const char *text, int width_chars, gboolean expand,
                            const char *css_class)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    if (width_chars > 0) {
        gtk_label_set_width_chars(GTK_LABEL(label), width_chars);
    }
    if (expand) {
        gtk_widget_set_hexpand(label, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    }
    if (css_class != NULL) {
        gtk_widget_add_css_class(label, css_class);
    }
    return label;
}

static const char *priority_css(job_priority_t priority)
{
    switch (priority) {
    case JOB_PRIORITY_HIGH:
        return "prio-high";
    case JOB_PRIORITY_LOW:
        return "prio-low";
    case JOB_PRIORITY_NORMAL:
    case JOB_PRIORITY_COUNT:
        break;
    }
    return NULL;
}

static const char *state_css(job_state_t state)
{
    switch (state) {
    case JOB_STATE_DONE:
        return "job-done";
    case JOB_STATE_CANCELLED:
        return "job-cancelled";
    case JOB_STATE_FAILED:
        return "job-failed";
    case JOB_STATE_CREATED:
    case JOB_STATE_QUEUED:
    case JOB_STATE_PRINTING:
        break;
    }
    return NULL;
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data)
{
    job_list_view_t *view = user_data;
    const job_id_t *id = g_object_get_data(G_OBJECT(button), "job-id");
    if (id == NULL) {
        return;
    }
    /* Non bloquant : server_cancel_job ne fait que prendre des verrous courts. */
    pq_status_t st = server_cancel_job(view->server, *id);
    if (st != PQ_OK) {
        LOG_INFO("annulation du job #%" PRIu64 " impossible : %s", *id, pq_status_str(st));
    }
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
}

/** Libellé de priorité, avec une flèche si l'aging l'a fait monter. */
static void format_priority(const job_snapshot_t *job, char *buf, size_t size)
{
    if (job->priority < job->initial_priority) {
        snprintf(buf, size, "%s ↑", job_priority_str(job->priority));
    } else {
        snprintf(buf, size, "%s", job_priority_str(job->priority));
    }
}

static GtkWidget *make_queue_row(job_list_view_t *view, const job_snapshot_t *job,
                                 uint64_t now_ms)
{
    char id[24], pages[24], prio[32], wait[32];
    snprintf(id, sizeof id, "#%" PRIu64, job->id);
    snprintf(pages, sizeof pages, "%u p.", job->pages);
    format_priority(job, prio, sizeof prio);
    time_format_duration(job_snapshot_wait_ms(job, now_ms), wait, sizeof wait);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_append(GTK_BOX(row), make_cell(id, 5, FALSE, "mono"));
    gtk_box_append(GTK_BOX(row), make_cell(job->owner, 8, FALSE, NULL));
    gtk_box_append(GTK_BOX(row), make_cell(job->title, 0, TRUE, NULL));
    gtk_box_append(GTK_BOX(row), make_cell(pages, 7, FALSE, "mono"));
    GtkWidget *prio_cell = make_cell(prio, 9, FALSE, priority_css(job->priority));
    if (job->priority < job->initial_priority) {
        char tip[64];
        snprintf(tip, sizeof tip, "promu par aging (priorité demandée : %s)",
                 job_priority_str(job->initial_priority));
        gtk_widget_set_tooltip_text(prio_cell, tip);
    }
    gtk_box_append(GTK_BOX(row), prio_cell);
    gtk_box_append(GTK_BOX(row), make_cell(wait, 9, FALSE, "mono"));

    GtkWidget *cancel = gtk_button_new_with_label("Annuler");
    gtk_widget_add_css_class(cancel, "flat");
    job_id_t *id_copy = g_new(job_id_t, 1);
    *id_copy = job->id;
    g_object_set_data_full(G_OBJECT(cancel), "job-id", id_copy, g_free);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), view);
    gtk_box_append(GTK_BOX(row), cancel);
    return row;
}

static GtkWidget *make_history_row(const job_snapshot_t *job)
{
    char id[24], pages[32], wait[32], print[32], durations[96];
    snprintf(id, sizeof id, "#%" PRIu64, job->id);
    snprintf(pages, sizeof pages, "%u/%u p.", job->pages_printed, job->pages);
    if (job->started_at_ms != 0) {
        time_format_duration(job_snapshot_wait_ms(job, job->started_at_ms), wait, sizeof wait);
        time_format_duration(job->finished_at_ms - job->started_at_ms, print, sizeof print);
        snprintf(durations, sizeof durations, "attente %s, impression %s", wait, print);
    } else {
        snprintf(durations, sizeof durations, "jamais imprimé");
    }

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_append(GTK_BOX(row), make_cell(id, 5, FALSE, "mono"));
    gtk_box_append(GTK_BOX(row), make_cell(job->owner, 8, FALSE, NULL));
    gtk_box_append(GTK_BOX(row), make_cell(job->title, 0, TRUE, NULL));
    gtk_box_append(GTK_BOX(row), make_cell(pages, 9, FALSE, "mono"));
    gtk_box_append(GTK_BOX(row), make_cell(job_state_str(job->state), 9, FALSE,
                                           state_css(job->state)));
    gtk_box_append(GTK_BOX(row), make_cell(durations, 30, FALSE, "dim"));
    return row;
}

/* ------------------------------------------------------------------------- */
/*  API publique                                                              */
/* ------------------------------------------------------------------------- */

job_list_view_t *job_list_view_create(job_list_mode_t mode, const char *title,
                                      print_server_t *server)
{
    job_list_view_t *view = calloc(1, sizeof *view);
    if (view == NULL) {
        return NULL;
    }
    view->mode = mode;
    view->server = server;
    pq_strlcpy(view->title, sizeof view->title, title != NULL ? title : "");

    GtkWidget *title_label = gtk_label_new(view->title);
    gtk_label_set_xalign(GTK_LABEL(title_label), 0.0f);
    gtk_widget_add_css_class(title_label, "section-title");
    view->title_label = GTK_LABEL(title_label);

    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "boxed-list");
    GtkWidget *placeholder =
        gtk_label_new(mode == JOB_LIST_MODE_QUEUE ? "File vide" : "Aucun job terminé");
    gtk_widget_add_css_class(placeholder, "dim");
    gtk_widget_set_margin_top(placeholder, 12);
    gtk_widget_set_margin_bottom(placeholder, 12);
    gtk_list_box_set_placeholder(GTK_LIST_BOX(list), placeholder);
    view->list = GTK_LIST_BOX(list);

    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
    gtk_widget_set_vexpand(scrolled, TRUE);

    view->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(view->root), title_label);
    gtk_box_append(GTK_BOX(view->root), scrolled);
    return view;
}

void job_list_view_free(job_list_view_t *view)
{
    free(view); /* root appartient au parent GTK */
}

GtkWidget *job_list_view_get_widget(job_list_view_t *view)
{
    return view != NULL ? view->root : NULL;
}

void job_list_view_update(job_list_view_t *view, const job_snapshot_t *jobs, size_t count,
                          size_t capacity)
{
    if (view == NULL || (jobs == NULL && count > 0)) {
        return;
    }
    uint64_t now = time_now_ms();
    uint64_t signature = compute_signature(view, jobs, count, capacity, now);
    if (view->has_signature && signature == view->last_signature) {
        return; /* rien de visible n'a changé */
    }
    view->last_signature = signature;
    view->has_signature = true;

    char title[96];
    if (view->mode == JOB_LIST_MODE_QUEUE) {
        snprintf(title, sizeof title, "%s (%zu / %zu)", view->title, count, capacity);
    } else {
        snprintf(title, sizeof title, "%s (%zu derniers)", view->title, count);
    }
    gtk_label_set_text(view->title_label, title);

    gtk_list_box_remove_all(view->list);
    for (size_t i = 0; i < count; ++i) {
        GtkWidget *row = view->mode == JOB_LIST_MODE_QUEUE ? make_queue_row(view, &jobs[i], now)
                                                           : make_history_row(&jobs[i]);
        gtk_widget_set_margin_start(row, 8);
        gtk_widget_set_margin_end(row, 8);
        gtk_widget_set_margin_top(row, 2);
        gtk_widget_set_margin_bottom(row, 2);
        gtk_list_box_append(view->list, row);
    }
}
