/**
 * @file job_list_view.h
 * @brief Liste de jobs affichée (file d'attente OU historique), reconstruite depuis un snapshot.
 *
 * Choix : GtkListBox reconstruite à chaque tick plutôt que GtkColumnView.
 * GtkColumnView impose un GObject par ligne (G_DECLARE_FINAL_TYPE + GListStore)
 * soit beaucoup de code GTK pour peu de valeur dans un exposé de programmation
 * système. Pour quelques dizaines de lignes rafraîchies à 10 Hz, reconstruire
 * est suffisant. Optimisation simple : ne reconstruire que si le contenu a
 * changé (comparer ids + états + pages_printed avec le tick précédent).
 *
 * Toutes les fonctions : thread GTK uniquement.
 */
#ifndef PQ_GUI_JOB_LIST_VIEW_H
#define PQ_GUI_JOB_LIST_VIEW_H

#include <gtk/gtk.h>

#include "core/job.h"
#include "core/server.h"

/** @brief Ce que la liste affiche (change les colonnes et les actions). */
typedef enum job_list_mode {
    JOB_LIST_MODE_QUEUE,  /**< Jobs en attente : bouton « Annuler » par ligne. */
    JOB_LIST_MODE_HISTORY /**< Jobs terminés : état final, attente, durée. */
} job_list_mode_t;

typedef struct job_list_view job_list_view_t;

/**
 * @brief Crée la vue.
 * @param mode   QUEUE ou HISTORY.
 * @param title  titre de la section ("File d'attente", "Historique").
 * @param server serveur (non possédé) pour l'action Annuler (server_cancel_job).
 */
job_list_view_t *job_list_view_create(job_list_mode_t mode, const char *title,
                                      print_server_t *server);

/** @brief Libère la structure (le widget est détruit par son parent GTK). */
void job_list_view_free(job_list_view_t *view);

/** @brief Widget racine à insérer dans la fenêtre. */
GtkWidget *job_list_view_get_widget(job_list_view_t *view);

/**
 * @brief Met à jour l'affichage.
 * @param jobs     tableau de snapshots (copiés : la vue ne garde que les ids).
 * @param count    nombre d'éléments.
 * @param capacity capacité de la file (affichée "x / capacity" en mode QUEUE, 0 sinon).
 */
void job_list_view_update(job_list_view_t *view, const job_snapshot_t *jobs, size_t count,
                          size_t capacity);

#endif /* PQ_GUI_JOB_LIST_VIEW_H */
