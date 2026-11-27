/**
 * @file main_window.h
 * @brief Fenêtre principale : assemble les vues et relaie les actions vers le serveur.
 *
 * Disposition proposée (GtkBox verticale) :
 * ```mermaid
 * flowchart TB
 *     subgraph WIN["GtkApplicationWindow"]
 *         direction TB
 *         HB["HeaderBar : titre, bouton Nouveau job, phase du serveur"]
 *         ST["Barre de stats : soumis, terminés, annulés, attente moy., débit, pic"]
 *         subgraph MID["GtkPaned horizontal"]
 *             direction LR
 *             PP["printer_panel<br/>une carte par imprimante<br/>état, progression, bouton pause"]
 *             subgraph RIGHT["GtkPaned vertical"]
 *                 direction TB
 *                 QV["job_list_view : File d'attente (x / capacité)<br/>bouton annuler par ligne"]
 *                 HV["job_list_view : Historique"]
 *             end
 *         end
 *         LV["log_view : logs temps réel, police monospace"]
 *         HB ~~~ ST ~~~ MID ~~~ LV
 *     end
 * ```
 *
 * Toutes les fonctions : thread GTK uniquement.
 */
#ifndef PQ_GUI_MAIN_WINDOW_H
#define PQ_GUI_MAIN_WINDOW_H

#include <gtk/gtk.h>

#include "core/server.h"
#include "util/log_ring.h"

typedef struct main_window main_window_t;

/**
 * @brief Construit la fenêtre et ses sous-vues.
 * @param app    application GTK propriétaire de la fenêtre.
 * @param server serveur (non possédé) : cible des actions (submit, cancel, pause).
 * @return la fenêtre (libérée automatiquement au signal "destroy" de la GtkWindow), ou NULL.
 */
main_window_t *main_window_create(GtkApplication *app, print_server_t *server);

/** @brief Widget GtkWindow sous-jacent (pour gtk_window_present). */
GtkWindow *main_window_get_window(main_window_t *window);

/**
 * @brief Rafraîchit toutes les vues à partir d'un snapshot (appelée par le timer).
 * @param snapshot copie d'état (aucun pointeur vers le core).
 */
void main_window_update(main_window_t *window, const server_snapshot_t *snapshot);

/** @brief Ajoute des lignes de log à la vue des logs. */
void main_window_append_logs(main_window_t *window, const log_ring_entry_t *entries, size_t count);

#endif /* PQ_GUI_MAIN_WINDOW_H */
