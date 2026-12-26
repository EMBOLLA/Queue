/**
 * @file printer_panel.h
 * @brief Panneau des imprimantes : une « carte » par imprimante.
 *
 * Carte = nom + état (pastille colorée) + job courant + GtkProgressBar
 * (pages_printed / pages) + bouton Pause/Reprendre + compteurs.
 * Chaque carte est créée UNE fois puis seulement mise à jour. Une imprimante
 * ajoutée à chaud (server_add_printer) reçoit sa carte au tick suivant.
 *
 * Toutes les fonctions : thread GTK uniquement.
 */
#ifndef PQ_GUI_PRINTER_PANEL_H
#define PQ_GUI_PRINTER_PANEL_H

#include <gtk/gtk.h>

#include "core/printer.h"
#include "core/server.h"

typedef struct printer_panel printer_panel_t;

/**
 * @brief Crée le panneau avec `printer_count` cartes.
 * @param server serveur (non possédé) pour pause/reprise (server_pause_printer...).
 */
printer_panel_t *printer_panel_create(print_server_t *server, size_t printer_count);

/** @brief Libère la structure (widgets détruits par le parent GTK). */
void printer_panel_free(printer_panel_t *panel);

/** @brief Widget racine. */
GtkWidget *printer_panel_get_widget(printer_panel_t *panel);

/** @brief Met à jour chaque carte depuis les snapshots. */
void printer_panel_update(printer_panel_t *panel, const printer_snapshot_t *printers,
                          size_t count);

#endif /* PQ_GUI_PRINTER_PANEL_H */
