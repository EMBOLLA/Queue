/**
 * @file job_list_view.c
 * @brief Liste de jobs (file / historique) (À IMPLÉMENTER).
 *
 * Indications :
 *  - racine : GtkBox verticale [GtkLabel titre + GtkScrolledWindow(GtkListBox)] ;
 *  - une ligne = GtkBox horizontale de labels : #id, owner, titre, pages, priorité
 *    (classe CSS "prio-high" / "prio-low"), attente ; en mode QUEUE un bouton
 *    « ✕ » dont le callback appelle server_cancel_job(view->server, id) ;
 *  - stocker l'id dans le bouton : g_object_set_data(G_OBJECT(btn), "job-id",
 *    GUINT_TO_POINTER(...)) ; attention, job_id_t est 64 bits : préférer un
 *    petit struct alloué + g_object_set_data_full(..., g_free) ;
 *  - vider la liste : gtk_list_box_remove_all() (GTK >= 4.12).
 */
#include "gui/job_list_view.h"

#include "util/log.h"
#include "util/time_utils.h"

struct job_list_view {
    job_list_mode_t mode;
    print_server_t *server;   /**< Non possédé. */
    GtkWidget *root;          /**< Box racine (possédée par le parent GTK). */
    GtkLabel *title_label;    /**< "File d'attente (3 / 16)". */
    GtkListBox *list;         /**< Lignes. */
    uint64_t last_signature;  /**< Hash du dernier contenu affiché (éviter les reconstructions). */
};

job_list_view_t *job_list_view_create(job_list_mode_t mode, const char *title,
                                      print_server_t *server)
{
    /* TODO */
    PQ_UNUSED(mode);
    PQ_UNUSED(title);
    PQ_UNUSED(server);
    return NULL;
}

void job_list_view_free(job_list_view_t *view)
{
    /* TODO: free(view) : ne pas détruire root (appartient au parent). */
    PQ_UNUSED(view);
}

GtkWidget *job_list_view_get_widget(job_list_view_t *view)
{
    /* TODO */
    PQ_UNUSED(view);
    return NULL;
}

void job_list_view_update(job_list_view_t *view, const job_snapshot_t *jobs, size_t count,
                          size_t capacity)
{
    /* TODO */
    PQ_UNUSED(view);
    PQ_UNUSED(jobs);
    PQ_UNUSED(count);
    PQ_UNUSED(capacity);
}
