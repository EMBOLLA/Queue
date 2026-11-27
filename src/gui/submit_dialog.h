/**
 * @file submit_dialog.h
 * @brief Fenêtre modale de soumission manuelle d'un job (utilisateur, document, pages, priorité).
 *
 * GTK4 : GtkDialog est déprécié depuis 4.10 -> utiliser une GtkWindow modale
 * (gtk_window_set_modal + gtk_window_set_transient_for).
 *
 * La soumission DOIT être non bloquante : server_submit(..., timeout_ms = 0).
 * Si la file est pleine, afficher l'erreur (GtkAlertDialog) au lieu d'attendre :
 * bloquer le thread GTK gèlerait toute l'interface (et le timer de refresh).
 */
#ifndef PQ_GUI_SUBMIT_DIALOG_H
#define PQ_GUI_SUBMIT_DIALOG_H

#include <gtk/gtk.h>

#include "core/server.h"

/**
 * @brief Ouvre la fenêtre de soumission. Non bloquant (retour immédiat).
 * @param parent fenêtre parente (modale par rapport à elle).
 * @param server serveur cible (non possédé, doit survivre à la fenêtre).
 */
void submit_dialog_present(GtkWindow *parent, print_server_t *server);

#endif /* PQ_GUI_SUBMIT_DIALOG_H */
