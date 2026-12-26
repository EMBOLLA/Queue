/**
 * @file scene_view.h
 * @brief Vue « Atelier » : illustration animée de la file et des imprimantes.
 *
 * Dessine le modèle de scene/scene.h avec Cairo dans une GtkDrawingArea.
 * Interactions : cliquer une imprimante la met en pause ou la relance, cliquer
 * l'emplacement « + » en ajoute une (server_add_printer).
 *
 * L'horloge d'image de GTK n'est sollicitée que lorsqu'une animation est en
 * cours, et jamais quand la vue est masquée : au repos, elle ne coûte rien.
 *
 * Toutes les fonctions : thread GTK uniquement.
 */
#ifndef PQ_GUI_SCENE_VIEW_H
#define PQ_GUI_SCENE_VIEW_H

#include <gtk/gtk.h>

#include "core/server.h"

typedef struct scene_view scene_view_t;

/**
 * @brief Crée la vue.
 * @param server serveur (non possédé), cible des clics.
 */
scene_view_t *scene_view_create(print_server_t *server);

/** @brief Libère la structure (widget détruit par le parent GTK). */
void scene_view_free(scene_view_t *view);

/** @brief Widget racine. */
GtkWidget *scene_view_get_widget(scene_view_t *view);

/** @brief Recale l'illustration sur l'état réel (appelée par le timer). */
void scene_view_update(scene_view_t *view, const server_snapshot_t *snapshot);

#endif /* PQ_GUI_SCENE_VIEW_H */
