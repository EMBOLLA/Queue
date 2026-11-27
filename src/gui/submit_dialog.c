/**
 * @file submit_dialog.c
 * @brief Soumission manuelle (À IMPLÉMENTER).
 *
 * Indications :
 *  - champs : GtkEntry (utilisateur, défaut "gui"), GtkEntry (titre),
 *    GtkSpinButton (pages 1..500), GtkDropDown (haute/normale/basse) ;
 *  - bouton « Soumettre » : server_submit(server, ..., 0, &id) puis :
 *      PQ_OK                 -> fermer la fenêtre ;
 *      PQ_ERR_QUEUE_FULL     -> message « file pleine, réessayez » ;
 *      PQ_ERR_QUOTA_EXCEEDED -> message quota ;
 *    (pq_status_str pour le texte générique) ;
 *  - le struct de contexte des callbacks est libéré au "destroy" de la fenêtre.
 */
#include "gui/submit_dialog.h"

#include "util/log.h"

/** Contexte de la fenêtre (alloué à l'ouverture, libéré au "destroy"). */
typedef struct submit_dialog {
    GtkWindow *window;
    print_server_t *server;
    GtkEntry *owner_entry;
    GtkEntry *title_entry;
    GtkSpinButton *pages_spin;
    GtkDropDown *priority_dropdown;
    GtkLabel *error_label;
} submit_dialog_t;

void submit_dialog_present(GtkWindow *parent, print_server_t *server)
{
    /* TODO */
    PQ_UNUSED(parent);
    PQ_UNUSED(server);
    submit_dialog_t unused = {0};
    PQ_UNUSED(unused);
}
