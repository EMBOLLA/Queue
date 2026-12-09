/**
 * @file log_view.c
 * @brief Console de logs temps réel (phase 7). Thread GTK uniquement.
 *
 * Alimentée par le timer de app.c avec les lignes retirées du log_ring : les
 * workers n'appellent JAMAIS cette vue. Le buffer est borné à max_lines pour
 * que la mémoire et le coût de rendu restent constants sur une longue démo.
 */
#include "gui/log_view.h"

#include <stdlib.h>

/** Une étiquette de couleur par niveau (INFO garde la couleur du thème). */
typedef struct level_tag {
    log_level_t level;
    const char *foreground;
    int weight; /**< PANGO_WEIGHT_* */
} level_tag_t;

static const level_tag_t LEVEL_TAGS[] = {
    {LOG_LEVEL_TRACE, "#8a8a8a", PANGO_WEIGHT_NORMAL},
    {LOG_LEVEL_DEBUG, "#2a8a9a", PANGO_WEIGHT_NORMAL},
    {LOG_LEVEL_WARN, "#c88a00", PANGO_WEIGHT_NORMAL},
    {LOG_LEVEL_ERROR, "#d0362a", PANGO_WEIGHT_BOLD},
    {LOG_LEVEL_FATAL, "#d0362a", PANGO_WEIGHT_HEAVY},
};

struct log_view {
    GtkWidget *root;          /**< Box : titre + GtkScrolledWindow. */
    GtkTextView *text_view;
    GtkTextBuffer *buffer;
    GtkTextMark *end_mark;    /**< Pour l'auto-scroll. */
    size_t max_lines;
    size_t line_count;
};

log_view_t *log_view_create(size_t max_lines)
{
    log_view_t *view = calloc(1, sizeof *view);
    if (view == NULL) {
        return NULL;
    }
    view->max_lines = max_lines > 0 ? max_lines : 1000;

    GtkWidget *text = gtk_text_view_new();
    view->text_view = GTK_TEXT_VIEW(text);
    gtk_text_view_set_editable(view->text_view, FALSE);
    gtk_text_view_set_cursor_visible(view->text_view, FALSE);
    gtk_text_view_set_monospace(view->text_view, TRUE);
    gtk_text_view_set_wrap_mode(view->text_view, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(view->text_view, 6);
    view->buffer = gtk_text_view_get_buffer(view->text_view);

    for (size_t i = 0; i < G_N_ELEMENTS(LEVEL_TAGS); ++i) {
        gtk_text_buffer_create_tag(view->buffer, log_level_str(LEVEL_TAGS[i].level), "foreground",
                                   LEVEL_TAGS[i].foreground, "weight", LEVEL_TAGS[i].weight, NULL);
    }

    /* Marque à gravité droite : elle reste en fin de buffer après chaque insertion. */
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(view->buffer, &end);
    view->end_mark = gtk_text_buffer_create_mark(view->buffer, "end", &end, FALSE);

    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), text);
    gtk_widget_set_vexpand(scrolled, TRUE);

    GtkWidget *title = gtk_label_new("Journal (logs de tous les threads)");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "section-title");

    view->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(view->root), title);
    gtk_box_append(GTK_BOX(view->root), scrolled);
    return view;
}

void log_view_free(log_view_t *view)
{
    free(view); /* widgets détruits par leur parent GTK */
}

GtkWidget *log_view_get_widget(log_view_t *view)
{
    return view != NULL ? view->root : NULL;
}

static const char *tag_for_level(log_level_t level)
{
    for (size_t i = 0; i < G_N_ELEMENTS(LEVEL_TAGS); ++i) {
        if (LEVEL_TAGS[i].level == level) {
            return log_level_str(level);
        }
    }
    return NULL; /* INFO : couleur du thème */
}

void log_view_append(log_view_t *view, const log_ring_entry_t *entries, size_t count)
{
    if (view == NULL || entries == NULL || count == 0) {
        return;
    }
    GtkTextIter end;
    for (size_t i = 0; i < count; ++i) {
        gtk_text_buffer_get_end_iter(view->buffer, &end);
        const char *tag = tag_for_level(entries[i].level);
        if (tag != NULL) {
            gtk_text_buffer_insert_with_tags_by_name(view->buffer, &end, entries[i].text, -1, tag,
                                                     NULL);
        } else {
            gtk_text_buffer_insert(view->buffer, &end, entries[i].text, -1);
        }
        gtk_text_buffer_get_end_iter(view->buffer, &end);
        gtk_text_buffer_insert(view->buffer, &end, "\n", 1);
        view->line_count++;
    }

    /* Borne : on supprime les plus anciennes lignes en un seul appel. */
    if (view->line_count > view->max_lines) {
        size_t excess = view->line_count - view->max_lines;
        GtkTextIter start, cut;
        gtk_text_buffer_get_start_iter(view->buffer, &start);
        gtk_text_buffer_get_iter_at_line(view->buffer, &cut, (int)excess);
        gtk_text_buffer_delete(view->buffer, &start, &cut);
        view->line_count = view->max_lines;
    }

    gtk_text_view_scroll_to_mark(view->text_view, view->end_mark, 0.0, FALSE, 0.0, 1.0);
}

void log_view_clear(log_view_t *view)
{
    if (view == NULL) {
        return;
    }
    gtk_text_buffer_set_text(view->buffer, "", 0);
    view->line_count = 0;
}
