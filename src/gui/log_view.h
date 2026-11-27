/**
 * @file log_view.h
 * @brief Console de logs temps réel dans l'UI (GtkTextView en lecture seule).
 *
 * Alimentée par le timer GTK avec les lignes retirées du log_ring.
 * Bornée à `max_lines` : au-delà on supprime les plus anciennes lignes du
 * GtkTextBuffer (sinon la mémoire et le coût de rendu grossissent sans fin).
 *
 * Toutes les fonctions : thread GTK uniquement.
 */
#ifndef PQ_GUI_LOG_VIEW_H
#define PQ_GUI_LOG_VIEW_H

#include <gtk/gtk.h>

#include "util/log_ring.h"

typedef struct log_view log_view_t;

/** @brief Crée la vue (police monospace, auto-scroll, tags de couleur par niveau). */
log_view_t *log_view_create(size_t max_lines);

/** @brief Libère la structure (widget détruit par le parent GTK). */
void log_view_free(log_view_t *view);

/** @brief Widget racine (GtkScrolledWindow). */
GtkWidget *log_view_get_widget(log_view_t *view);

/** @brief Ajoute des lignes en fin de buffer, avec la couleur de leur niveau. */
void log_view_append(log_view_t *view, const log_ring_entry_t *entries, size_t count);

/** @brief Vide la vue. */
void log_view_clear(log_view_t *view);

#endif /* PQ_GUI_LOG_VIEW_H */
