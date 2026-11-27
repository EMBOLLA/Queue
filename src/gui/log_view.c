/**
 * @file log_view.c
 * @brief Vue des logs (À IMPLÉMENTER).
 *
 * Indications :
 *  - gtk_text_buffer_create_tag(buffer, "WARN", "foreground", "#c88a00", NULL)
 *    pour chaque niveau ; gtk_text_buffer_insert_with_tags_by_name ;
 *  - auto-scroll : gtk_text_view_scroll_to_mark sur une GtkTextMark de fin ;
 *  - au-delà de max_lines : supprimer de la ligne 0 à la ligne (n - max_lines).
 */
#include "gui/log_view.h"

struct log_view {
    GtkWidget *root;          /**< GtkScrolledWindow. */
    GtkTextView *text_view;
    GtkTextBuffer *buffer;
    GtkTextMark *end_mark;    /**< Pour l'auto-scroll. */
    size_t max_lines;
    size_t line_count;
};

log_view_t *log_view_create(size_t max_lines)
{
    /* TODO */
    PQ_UNUSED(max_lines);
    return NULL;
}

void log_view_free(log_view_t *view)
{
    /* TODO */
    PQ_UNUSED(view);
}

GtkWidget *log_view_get_widget(log_view_t *view)
{
    /* TODO */
    PQ_UNUSED(view);
    return NULL;
}

void log_view_append(log_view_t *view, const log_ring_entry_t *entries, size_t count)
{
    /* TODO */
    PQ_UNUSED(view);
    PQ_UNUSED(entries);
    PQ_UNUSED(count);
}

void log_view_clear(log_view_t *view)
{
    /* TODO */
    PQ_UNUSED(view);
}
