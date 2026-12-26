/**
 * @file scene.h
 * @brief Modèle de l'illustration animée « Atelier » : où est chaque job, et vers où il va.
 *
 * Métaphore : les jobs sont des liasses de papier qui font la queue dans une
 * file à lacets. Le premier franchit le guichet (le mutex de la file : un seul
 * passage à la fois), suit un rail et arrive chez l'imprimante qui l'a PRIS.
 *
 * ```mermaid
 * flowchart LR
 *     A["Arrivées"] --> F["File à lacets<br/>une place = un slot de la file bornée"]
 *     F --> G{"Guichet<br/>mutex"}
 *     G --> R["Rail"]
 *     R --> P1["printer-1"]
 *     R --> P2["printer-2"]
 *     R --> PN["... jusqu'à 16"]
 *     P1 --> S["Sortie"]
 *     P2 --> S
 *     PN --> S
 * ```
 *
 * Principe : la scène ne commande RIEN. Elle compare le snapshot reçu à ce
 * qu'elle affichait, en déduit les déplacements, puis anime. Si une image est
 * sautée, la suivante se recale sur l'état réel : l'animation ne peut pas dériver.
 *
 * Ce module n'inclut pas GTK : la géométrie et les trajets se testent sans
 * fenêtre (tests/test_scene.c). Le dessin est dans gui/scene_view.c.
 *
 * Concurrence : aucune. Toutes les fonctions sont appelées par un seul thread
 * (celui de GTK) et ne lisent que des copies (server_snapshot_t).
 */
#ifndef PQ_SCENE_SCENE_H
#define PQ_SCENE_SCENE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/server.h"

#define SCENE_MAX_SPRITES 192 /**< Places visibles + imprimantes + sorties en cours. */
#define SCENE_MAX_SLOTS   60  /**< Au-delà, la fin de la file est résumée par « +N ». */
#define SCENE_PATH_MAX    24  /**< Points d'un trajet (lacets + rail). */
#define SCENE_EVENTS      3   /**< Dernières phrases explicatives conservées. */
#define SCENE_EVENT_LEN   160

/** @brief Point en pixels logiques. */
typedef struct scene_point {
    double x, y;
} scene_point_t;

/** @brief Rectangle en pixels logiques. */
typedef struct scene_rect {
    double x, y, w, h;
} scene_rect_t;

/** @brief Où se trouve (ou se rend) une liasse. */
typedef enum scene_place {
    SCENE_PLACE_QUEUE,   /**< Dans la file, à la position `index`. */
    SCENE_PLACE_PRINTER, /**< Chez l'imprimante `index`. */
    SCENE_PLACE_EXIT     /**< Quitte la scène (terminée, annulée ou en échec). */
} scene_place_t;

/** @brief Une liasse de papier à l'écran (= un job). */
typedef struct scene_sprite {
    bool used;
    job_id_t id;
    char owner[PQ_NAME_MAX];
    uint32_t pages;
    job_priority_t priority;
    bool promoted;          /**< Priorité montée par l'aging. */

    scene_place_t place;    /**< Destination actuelle. */
    size_t index;           /**< Place dans la file ou indice d'imprimante. */
    bool from_printer;      /**< Sortie par l'avant d'une imprimante (place == EXIT). */
    bool leave_on_arrival;  /**< Job déjà fini côté serveur : sortir dès l'arrivée. */
    job_state_t outcome;    /**< État final (si place == EXIT ou leave_on_arrival). */

    scene_point_t pos;      /**< Centre, mis à jour par scene_advance. */
    double alpha;           /**< Opacité (disparition à la sortie). */
    bool moving;
    scene_point_t path[SCENE_PATH_MAX];
    int path_len;
    double path_total;      /**< Longueur du trajet. */
    uint64_t move_start_ms;
    uint32_t move_ms;

    bool seen;              /**< Marqueur interne de scene_update. */
} scene_sprite_t;

/** @brief Une imprimante à l'écran. */
typedef struct scene_printer {
    printer_snapshot_t snap;   /**< Dernier état connu. */
    scene_rect_t body;         /**< Carrosserie (zone cliquable). */
    scene_point_t input;       /**< Où la liasse se pose (bac d'alimentation). */
    double aisle_y;            /**< Hauteur du rail qui dessert sa rangée. */
    uint64_t page_started_ms;  /**< Début estimé de la page en cours. */
} scene_printer_t;

/** @brief Toute la scène. Structure de données simple, lue par la vue. */
typedef struct scene {
    double width, height;
    bool animate;           /**< false : déplacements instantanés (réglage d'accessibilité). */
    bool moving;            /**< Une liasse se déplace (sinon, seules des pages avancent). */
    bool primed;            /**< Un premier snapshot a été reçu. */

    /* --- File --- */
    size_t capacity;
    size_t queued_count;
    size_t slots;           /**< Places dessinées (<= capacity). */
    size_t cols;            /**< Places par rangée. */
    double slot_w, slot_h;
    scene_rect_t queue_zone;
    scene_point_t gate;     /**< Guichet. */
    scene_point_t door;     /**< Arrivées. */
    double trunk_x;         /**< Rail vertical principal. */

    /* --- Imprimantes --- */
    size_t printer_count;
    double printer_scale;   /**< Facteur de taille (rétrécit quand il y en a beaucoup). */
    scene_printer_t printers[PQ_MAX_PRINTERS];
    bool can_add;           /**< Un emplacement libre est proposé. */
    scene_rect_t add_slot;  /**< Emplacement « + » cliquable (si can_add). */

    /* --- Liasses et légende --- */
    scene_sprite_t sprites[SCENE_MAX_SPRITES];
    char events[SCENE_EVENTS][SCENE_EVENT_LEN]; /**< [0] = la plus récente. */
} scene_t;

/** @brief Scène vide, animations actives. */
void scene_init(scene_t *scene);

/** @brief Change la taille : recalcule la géométrie et pose chaque liasse à sa place. */
void scene_resize(scene_t *scene, double width, double height);

/**
 * @brief Recale la scène sur l'état réel et lance les déplacements nécessaires.
 * @param snapshot état du serveur (copié, aucun pointeur conservé).
 * @param now_ms   time_now_ms().
 */
void scene_update(scene_t *scene, const server_snapshot_t *snapshot, uint64_t now_ms);

/**
 * @brief Avance les animations jusqu'à `now_ms`.
 * @return true s'il reste quelque chose à animer (sinon la vue peut cesser de
 *         redessiner jusqu'au prochain snapshot).
 */
bool scene_advance(scene_t *scene, uint64_t now_ms);

/** @brief Termine tous les déplacements en cours (vue masquée). */
void scene_settle(scene_t *scene);

/** @brief Centre de la place `index` de la file (0 = prochain servi). */
scene_point_t scene_slot_point(const scene_t *scene, size_t index);

/**
 * @brief Trajet guichet -> imprimante.
 * @param out au moins 5 points.
 * @return nombre de points écrits.
 */
int scene_route(const scene_t *scene, size_t printer, scene_point_t *out);

/** @brief Avancement 0..1 de la page en cours (0 si l'imprimante n'imprime pas). */
double scene_page_fraction(const scene_printer_t *printer, uint64_t now_ms);

/** @brief Indice de l'imprimante sous (x, y), ou -1. */
int scene_printer_at(const scene_t *scene, double x, double y);

/** @brief true si (x, y) est sur l'emplacement « + ». */
bool scene_add_slot_at(const scene_t *scene, double x, double y);

/** @brief Ajoute une phrase explicative (la plus ancienne est oubliée). */
void scene_push_event(scene_t *scene, const char *text);

#endif /* PQ_SCENE_SCENE_H */
