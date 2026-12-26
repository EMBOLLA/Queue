/**
 * @file scene.c
 * @brief Géométrie, trajets et suivi des jobs de l'illustration « Atelier ».
 *
 * Organisation : 1. géométrie, 2. déplacements, 3. comparaison avec le
 * snapshot, 4. API. Aucun appel GTK, aucun verrou (voir scene.h).
 */
#include "scene/scene.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Géométrie, en pixels logiques. */
#define MARGIN         20.0
#define TITLE_BAND     40.0 /* titres des deux zones */
#define EVENTS_BAND    72.0 /* phrases explicatives, sous la file */
#define SLOT_W         60.0
#define SLOT_H         84.0
#define DOOR_DROP      30.0 /* entrée, sous la dernière place */
#define TRUNK_RATIO    0.47 /* part de la largeur laissée à la file */
#define GATE_GAP       30.0
#define PRINTER_W      210.0
#define PRINTER_H      150.0 /* cellule complète : rail, bac, carrosserie, sortie */
#define PRINTER_MAX_SCALE 1.15

/* Durées des déplacements, en ms. */
#define SHIFT_MS       320u
#define ENTER_MS       520u
#define EXIT_MS        800u
#define TRAVEL_MIN_MS  450u
#define TRAVEL_MAX_MS  950u
#define TRAVEL_PX_PER_MS 0.95

/* ========================================================================= */
/*  1. Géométrie                                                              */
/* ========================================================================= */

static size_t row_of(const scene_t *s, size_t index)
{
    return index / s->cols;
}

scene_point_t scene_slot_point(const scene_t *s, size_t index)
{
    size_t row = row_of(s, index);
    size_t col = index % s->cols;
    /* Lacets : la 1re rangée avance vers la droite (guichet), la suivante
     * revient vers la gauche, etc. La place 0 est contre le guichet. */
    double from_right = row % 2 == 0 ? (double)col : (double)(s->cols - 1 - col);
    scene_point_t p = {
        .x = s->queue_zone.x + s->queue_zone.w - (from_right + 0.5) * s->slot_w,
        .y = s->queue_zone.y + ((double)row + 0.5) * s->slot_h,
    };
    return p;
}

/** Place la file : nombre de rangées, guichet et entrée. */
static void layout_queue(scene_t *s)
{
    double x0 = MARGIN;
    double x1 = s->trunk_x - GATE_GAP * 1.6;
    double avail_h = s->height - TITLE_BAND - EVENTS_BAND - DOOR_DROP;
    double avail_w = fmax(x1 - x0, SLOT_W);

    s->cols = (size_t)fmax(1.0, floor(avail_w / SLOT_W));
    size_t max_rows = (size_t)fmax(1.0, floor(avail_h / SLOT_H));
    size_t cap = s->capacity > 0 ? s->capacity : 1;
    s->slots = PQ_MIN(cap, PQ_MIN(s->cols * max_rows, (size_t)SCENE_MAX_SLOTS));
    if (s->slots < s->cols) {
        s->cols = s->slots;
    }
    size_t rows = (s->slots + s->cols - 1) / s->cols;

    s->slot_w = fmin(avail_w / (double)s->cols, SLOT_W * 1.25);
    s->slot_h = SLOT_H;
    s->queue_zone.w = s->slot_w * (double)s->cols;
    s->queue_zone.h = s->slot_h * (double)rows;
    s->queue_zone.x = x1 - s->queue_zone.w;
    s->queue_zone.y = TITLE_BAND + fmax(0.0, (avail_h - s->queue_zone.h) * 0.4);

    s->gate = scene_slot_point(s, 0);
    s->gate.x = x1 + GATE_GAP * 0.6;
    s->door = scene_slot_point(s, s->slots - 1);
    s->door.y = s->queue_zone.y + s->queue_zone.h + DOOR_DROP * 0.9;
}

/** Place les imprimantes (et l'emplacement libre) dans la grille la plus lisible. */
static void layout_printers(scene_t *s)
{
    double x0 = s->trunk_x + GATE_GAP * 0.8;
    double w = fmax(s->width - MARGIN - x0, 80.0);
    double y0 = TITLE_BAND;
    double h = fmax(s->height - y0 - MARGIN * 0.5, 80.0);

    s->can_add = s->printer_count < PQ_MAX_PRINTERS;
    size_t cells = PQ_MAX(s->printer_count + (s->can_add ? 1u : 0u), 1u);

    size_t best_cols = 1;
    double best = 0.0;
    for (size_t cols = 1; cols <= cells; ++cols) {
        size_t rows = (cells + cols - 1) / cols;
        double scale = fmin(w / (double)cols / PRINTER_W, h / (double)rows / PRINTER_H);
        if (scale > best) {
            best = scale;
            best_cols = cols;
        }
    }
    size_t rows = (cells + best_cols - 1) / best_cols;
    double scale = fmin(best, PRINTER_MAX_SCALE);
    double cell_w = w / (double)best_cols;
    double cell_h = fmin(h / (double)rows, PRINTER_H * scale * 1.25);
    double top = y0 + (h - cell_h * (double)rows) * 0.3;
    s->printer_scale = scale;

    for (size_t i = 0; i < cells; ++i) {
        double cx = x0 + ((double)(i % best_cols) + 0.5) * cell_w;
        double aisle = top + (double)(i / best_cols) * cell_h + 8.0 * scale;
        scene_rect_t body = {
            .x = cx - (PRINTER_W * 0.5 - 14.0) * scale,
            .y = aisle + 44.0 * scale,
            .w = (PRINTER_W - 28.0) * scale,
            .h = 70.0 * scale,
        };
        if (i < s->printer_count) {
            s->printers[i].body = body;
            s->printers[i].aisle_y = aisle;
            s->printers[i].input = (scene_point_t){.x = cx, .y = body.y - 8.0 * scale};
        } else {
            s->add_slot = body;
        }
    }
}

static void layout(scene_t *s)
{
    s->trunk_x = s->width * TRUNK_RATIO;
    layout_queue(s);
    layout_printers(s);
}

int scene_route(const scene_t *s, size_t printer, scene_point_t *out)
{
    const scene_printer_t *p = &s->printers[printer];
    out[0] = s->gate;
    out[1] = (scene_point_t){.x = s->trunk_x, .y = s->gate.y};
    out[2] = (scene_point_t){.x = s->trunk_x, .y = p->aisle_y};
    out[3] = (scene_point_t){.x = p->input.x, .y = p->aisle_y};
    out[4] = p->input;
    return 5;
}

/** Position de repos d'une liasse selon sa destination. */
static scene_point_t rest_point(const scene_t *s, const scene_sprite_t *sp)
{
    if (sp->place == SCENE_PLACE_PRINTER && sp->index < s->printer_count) {
        return s->printers[sp->index].input;
    }
    return scene_slot_point(s, PQ_MIN(sp->index, s->slots - 1));
}

/* ========================================================================= */
/*  2. Déplacements                                                           */
/* ========================================================================= */

static void path_begin(scene_sprite_t *sp)
{
    sp->path[0] = sp->pos;
    sp->path_len = 1;
}

static void path_add(scene_sprite_t *sp, scene_point_t p)
{
    if (sp->path_len < SCENE_PATH_MAX) {
        sp->path[sp->path_len++] = p;
    } else {
        sp->path[SCENE_PATH_MAX - 1] = p; /* l'arrivée compte plus que les détours */
    }
}

/** Suit les lacets de la place `from` à la place `to`, coin par coin. */
static void path_add_queue_walk(const scene_t *s, scene_sprite_t *sp, size_t from, size_t to)
{
    while (row_of(s, from) != row_of(s, to)) {
        if (from > to) { /* avancer vers le guichet */
            size_t first = row_of(s, from) * s->cols;
            path_add(sp, scene_slot_point(s, first));
            from = first - 1;
        } else { /* reculer (un job prioritaire est passé devant) */
            size_t last = (row_of(s, from) + 1) * s->cols - 1;
            path_add(sp, scene_slot_point(s, last));
            from = last + 1;
        }
        path_add(sp, scene_slot_point(s, from));
    }
    path_add(sp, scene_slot_point(s, to));
}

static void path_start(const scene_t *s, scene_sprite_t *sp, uint32_t duration_ms, uint64_t now_ms)
{
    double total = 0.0;
    for (int i = 1; i < sp->path_len; ++i) {
        total += hypot(sp->path[i].x - sp->path[i - 1].x, sp->path[i].y - sp->path[i - 1].y);
    }
    sp->path_total = total;
    sp->move_start_ms = now_ms;
    sp->move_ms = s->animate ? duration_ms : 0;
    sp->moving = true;
}

static uint32_t travel_ms(const scene_sprite_t *sp)
{
    double total = 0.0;
    for (int i = 1; i < sp->path_len; ++i) {
        total += hypot(sp->path[i].x - sp->path[i - 1].x, sp->path[i].y - sp->path[i - 1].y);
    }
    double ms = total / TRAVEL_PX_PER_MS;
    return (uint32_t)fmin(fmax(ms, TRAVEL_MIN_MS), TRAVEL_MAX_MS);
}

/** Point du trajet à la distance `d` de son début. */
static scene_point_t path_point_at(const scene_sprite_t *sp, double d)
{
    for (int i = 1; i < sp->path_len; ++i) {
        scene_point_t a = sp->path[i - 1];
        scene_point_t b = sp->path[i];
        double len = hypot(b.x - a.x, b.y - a.y);
        if (d <= len && len > 0.0) {
            double t = d / len;
            return (scene_point_t){.x = a.x + (b.x - a.x) * t, .y = a.y + (b.y - a.y) * t};
        }
        d -= len;
    }
    return sp->path[sp->path_len - 1];
}

static void go_to_slot(const scene_t *s, scene_sprite_t *sp, size_t slot, uint64_t now_ms)
{
    size_t from = PQ_MIN(sp->index, s->slots - 1);
    path_begin(sp);
    path_add_queue_walk(s, sp, from, slot);
    sp->index = slot;
    path_start(s, sp, SHIFT_MS, now_ms);
}

static void go_to_printer(const scene_t *s, scene_sprite_t *sp, size_t printer, uint64_t now_ms)
{
    path_begin(sp);
    if (sp->place == SCENE_PLACE_QUEUE) {
        path_add_queue_walk(s, sp, PQ_MIN(sp->index, s->slots - 1), 0);
    }
    scene_point_t route[5];
    int n = scene_route(s, printer, route);
    for (int i = 0; i < n; ++i) {
        path_add(sp, route[i]);
    }
    sp->place = SCENE_PLACE_PRINTER;
    sp->index = printer;
    path_start(s, sp, travel_ms(sp), now_ms);
}

/** Sortie : une liasse imprimée glisse sous l'imprimante, une liasse annulée tombe de la file. */
static void go_to_exit(const scene_t *s, scene_sprite_t *sp, uint64_t now_ms)
{
    path_begin(sp);
    scene_point_t end = {.x = sp->pos.x, .y = sp->pos.y + 60.0};
    if (sp->place == SCENE_PLACE_PRINTER && sp->index < s->printer_count) {
        const scene_rect_t *b = &s->printers[sp->index].body;
        /* Ressort par l'avant de l'imprimante, pas par son bac d'alimentation. */
        double x = b->x + b->w * 0.5;
        sp->path[0] = (scene_point_t){.x = x, .y = b->y + b->h - 30.0 * s->printer_scale};
        end = (scene_point_t){.x = x, .y = b->y + b->h + 30.0 * s->printer_scale};
        sp->from_printer = true;
    }
    path_add(sp, end);
    sp->place = SCENE_PLACE_EXIT;
    path_start(s, sp, EXIT_MS, now_ms);
}

/* ========================================================================= */
/*  3. Comparaison avec le snapshot                                           */
/* ========================================================================= */

static scene_sprite_t *find_sprite(scene_t *s, job_id_t id)
{
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        if (s->sprites[i].used && s->sprites[i].id == id) {
            return &s->sprites[i];
        }
    }
    return NULL;
}

static scene_sprite_t *new_sprite(scene_t *s, const job_snapshot_t *job)
{
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene_sprite_t *sp = &s->sprites[i];
        if (!sp->used) {
            memset(sp, 0, sizeof *sp);
            sp->used = true;
            sp->id = job->id;
            pq_strlcpy(sp->owner, sizeof sp->owner, job->owner);
            sp->pages = job->pages;
            sp->alpha = 1.0;
            return sp;
        }
    }
    return NULL; /* scène saturée : ce job ne sera pas dessiné, sans conséquence */
}

static void refresh_priority(scene_sprite_t *sp, const job_snapshot_t *job)
{
    sp->priority = job->priority;
    sp->promoted = job->priority < job->initial_priority;
}

static const job_snapshot_t *find_in_history(const server_snapshot_t *snap, job_id_t id)
{
    for (size_t i = 0; i < snap->history_count; ++i) {
        if (snap->history[i].id == id) {
            return &snap->history[i];
        }
    }
    return NULL;
}

/** Combien de jobs soumis AVANT celui en position `i` se retrouvent derrière lui. */
static size_t jobs_overtaken(const server_snapshot_t *snap, size_t i)
{
    size_t n = 0;
    for (size_t k = i + 1; k < snap->queued_count; ++k) {
        if (snap->queued[k].id < snap->queued[i].id) {
            n++;
        }
    }
    return n;
}

static void track_queue(scene_t *s, const server_snapshot_t *snap, bool relayout, uint64_t now_ms)
{
    for (size_t i = 0; i < snap->queued_count && i < s->slots; ++i) {
        const job_snapshot_t *job = &snap->queued[i];
        scene_sprite_t *sp = find_sprite(s, job->id);
        if (sp == NULL) {
            sp = new_sprite(s, job);
            if (sp == NULL) {
                continue;
            }
            refresh_priority(sp, job);
            sp->place = SCENE_PLACE_QUEUE;
            if (!s->primed) { /* premier affichage : tout est déjà en place */
                sp->index = i;
                sp->pos = scene_slot_point(s, i);
            } else {
                sp->pos = s->door;
                sp->index = s->slots - 1; /* remonte la file depuis l'entrée */
                go_to_slot(s, sp, i, now_ms);
                sp->move_ms = s->animate ? ENTER_MS : 0;
                size_t passed = jobs_overtaken(snap, i);
                if (passed > 0) {
                    char text[SCENE_EVENT_LEN];
                    snprintf(text, sizeof text,
                             "Priorité %s : le job #%" PRIu64 " passe devant %zu job%s.",
                             job_priority_str(job->priority), job->id, passed,
                             passed > 1 ? "s" : "");
                    scene_push_event(s, text);
                }
            }
        } else {
            refresh_priority(sp, job);
            if (sp->place == SCENE_PLACE_QUEUE && (sp->index != i || relayout)) {
                go_to_slot(s, sp, i, now_ms);
            }
        }
        sp->seen = true;
    }
}

static void announce_pick(scene_t *s, const printer_snapshot_t *p, const scene_sprite_t *sp)
{
    char text[SCENE_EVENT_LEN];
    snprintf(text, sizeof text,
             "%s était libre : elle prend le job #%" PRIu64 " (%s%s, %u page%s).", p->name,
             sp->id, job_priority_str(sp->priority), sp->promoted ? " par aging" : "",
             sp->pages, sp->pages > 1 ? "s" : "");
    scene_push_event(s, text);
}

static void track_printers(scene_t *s, const server_snapshot_t *snap, bool relayout,
                           uint64_t now_ms)
{
    for (size_t i = 0; i < s->printer_count; ++i) {
        const printer_snapshot_t *p = &snap->printers[i];
        if (!p->has_job) {
            continue;
        }
        scene_sprite_t *sp = find_sprite(s, p->job.id);
        if (sp == NULL) {
            sp = new_sprite(s, &p->job);
            if (sp == NULL) {
                continue;
            }
            refresh_priority(sp, &p->job);
            sp->pos = scene_slot_point(s, 0); /* passé trop vite pour être vu en file */
            sp->place = SCENE_PLACE_QUEUE;
            sp->index = 0;
            if (!s->primed) {
                sp->place = SCENE_PLACE_PRINTER;
                sp->index = i;
                sp->pos = s->printers[i].input;
            }
        }
        refresh_priority(sp, &p->job);
        if (sp->place == SCENE_PLACE_QUEUE) {
            go_to_printer(s, sp, i, now_ms);
            announce_pick(s, p, sp);
        } else if (relayout && sp->place == SCENE_PLACE_PRINTER) {
            path_begin(sp);
            path_add(sp, s->printers[i].input);
            path_start(s, sp, SHIFT_MS, now_ms);
        }
        sp->seen = true;
    }
}

/** Une liasse qui n'est plus ni en file ni en impression : comment est-elle partie ? */
static void track_departures(scene_t *s, const server_snapshot_t *snap, uint64_t now_ms)
{
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene_sprite_t *sp = &s->sprites[i];
        if (!sp->used || sp->seen || sp->place == SCENE_PLACE_EXIT || sp->leave_on_arrival) {
            continue;
        }
        if (sp->place == SCENE_PLACE_QUEUE && snap->queued_count > s->slots) {
            bool still_queued = false; /* repoussée hors de la partie visible */
            for (size_t q = s->slots; q < snap->queued_count && !still_queued; ++q) {
                still_queued = snap->queued[q].id == sp->id;
            }
            if (still_queued) {
                sp->used = false;
                continue;
            }
        }
        const job_snapshot_t *end = find_in_history(snap, sp->id);
        sp->outcome = end != NULL ? end->state : JOB_STATE_CANCELLED;

        if (sp->place == SCENE_PLACE_QUEUE && end != NULL && end->printer_id >= 0 &&
            (size_t)end->printer_id < s->printer_count) {
            /* Pris ET fini entre deux snapshots : on montre quand même le trajet. */
            go_to_printer(s, sp, (size_t)end->printer_id, now_ms);
            announce_pick(s, &snap->printers[end->printer_id], sp);
            sp->leave_on_arrival = true;
        } else if (sp->place == SCENE_PLACE_PRINTER && sp->moving) {
            sp->leave_on_arrival = true;
        } else {
            if (sp->place == SCENE_PLACE_QUEUE && end != NULL) {
                char text[SCENE_EVENT_LEN];
                snprintf(text, sizeof text, "Job #%" PRIu64 " annulé : il quitte la file.", sp->id);
                scene_push_event(s, text);
            }
            go_to_exit(s, sp, now_ms);
        }
    }
}

static void copy_printers(scene_t *s, const server_snapshot_t *snap, uint64_t now_ms)
{
    for (size_t i = 0; i < s->printer_count; ++i) {
        scene_printer_t *p = &s->printers[i];
        const printer_snapshot_t *next = &snap->printers[i];
        bool new_page = p->snap.state != next->state || p->snap.has_job != next->has_job ||
                        p->snap.job.id != next->job.id ||
                        p->snap.job.pages_printed != next->job.pages_printed;
        if (new_page) {
            p->page_started_ms = now_ms;
        }
        p->snap = *next;
    }
}

/* ========================================================================= */
/*  4. API                                                                    */
/* ========================================================================= */

void scene_init(scene_t *scene)
{
    memset(scene, 0, sizeof *scene);
    scene->animate = true;
    scene->width = 1000.0;
    scene->height = 460.0;
    layout(scene);
}

void scene_push_event(scene_t *scene, const char *text)
{
    memmove(scene->events[1], scene->events[0], (SCENE_EVENTS - 1) * SCENE_EVENT_LEN);
    pq_strlcpy(scene->events[0], SCENE_EVENT_LEN, text);
}

void scene_settle(scene_t *scene)
{
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene_sprite_t *sp = &scene->sprites[i];
        if (!sp->used) {
            continue;
        }
        if (sp->place == SCENE_PLACE_EXIT || sp->leave_on_arrival) {
            sp->used = false;
            continue;
        }
        sp->moving = false;
        sp->pos = rest_point(scene, sp);
    }
}

void scene_resize(scene_t *scene, double width, double height)
{
    if (width <= 0.0 || height <= 0.0 ||
        (fabs(width - scene->width) < 0.5 && fabs(height - scene->height) < 0.5)) {
        return;
    }
    scene->width = width;
    scene->height = height;
    size_t old_slots = scene->slots;
    layout(scene);
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene_sprite_t *sp = &scene->sprites[i];
        /* Une place qui n'est plus dessinée : la liasse rejoint le « +N ». */
        if (sp->used && sp->place == SCENE_PLACE_QUEUE && sp->index >= scene->slots &&
            scene->slots < old_slots) {
            sp->used = false;
        }
    }
    scene_settle(scene);
}

void scene_update(scene_t *scene, const server_snapshot_t *snapshot, uint64_t now_ms)
{
    if (scene == NULL || snapshot == NULL) {
        return;
    }
    size_t printers = PQ_MIN(snapshot->printer_count, (size_t)PQ_MAX_PRINTERS);
    bool relayout =
        printers != scene->printer_count || snapshot->queue_capacity != scene->capacity;
    if (relayout) {
        for (size_t i = scene->printer_count; scene->primed && i < printers; ++i) {
            char text[SCENE_EVENT_LEN];
            snprintf(text, sizeof text,
                     "%s rejoint l'atelier : un thread de plus sert la même file.",
                     snapshot->printers[i].name);
            scene_push_event(scene, text);
        }
        scene->printer_count = printers;
        scene->capacity = snapshot->queue_capacity;
        layout(scene);
    }
    scene->queued_count = snapshot->queued_count;
    copy_printers(scene, snapshot, now_ms);

    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene->sprites[i].seen = false;
    }
    track_queue(scene, snapshot, relayout, now_ms);
    track_printers(scene, snapshot, relayout, now_ms);
    track_departures(scene, snapshot, now_ms);
    scene->primed = true;
}

bool scene_advance(scene_t *scene, uint64_t now_ms)
{
    bool active = false;
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        scene_sprite_t *sp = &scene->sprites[i];
        if (!sp->used || !sp->moving) {
            continue;
        }
        uint64_t elapsed = now_ms > sp->move_start_ms ? now_ms - sp->move_start_ms : 0;
        double t = sp->move_ms > 0 ? fmin((double)elapsed / sp->move_ms, 1.0) : 1.0;
        double eased = t * t * (3.0 - 2.0 * t); /* départ et arrivée en douceur */
        sp->pos = path_point_at(sp, eased * sp->path_total);
        if (sp->place == SCENE_PLACE_EXIT) {
            sp->alpha = 1.0 - t * t;
        }
        if (t < 1.0) {
            active = true;
            continue;
        }
        sp->moving = false;
        sp->pos = sp->path[sp->path_len - 1];
        if (sp->place == SCENE_PLACE_EXIT) {
            sp->used = false;
        } else if (sp->leave_on_arrival) {
            sp->leave_on_arrival = false;
            go_to_exit(scene, sp, now_ms);
            active = true;
        }
    }
    scene->moving = active;
    for (size_t i = 0; i < scene->printer_count && scene->animate; ++i) {
        active = active || scene->printers[i].snap.state == PRINTER_STATE_PRINTING;
    }
    return active;
}

double scene_page_fraction(const scene_printer_t *printer, uint64_t now_ms)
{
    if (printer->snap.state != PRINTER_STATE_PRINTING || !printer->snap.has_job ||
        printer->snap.ms_per_page == 0 || now_ms <= printer->page_started_ms) {
        return 0.0;
    }
    return fmin((double)(now_ms - printer->page_started_ms) / printer->snap.ms_per_page, 1.0);
}

static bool rect_contains(const scene_rect_t *r, double x, double y)
{
    return x >= r->x && x <= r->x + r->w && y >= r->y && y <= r->y + r->h;
}

int scene_printer_at(const scene_t *scene, double x, double y)
{
    for (size_t i = 0; i < scene->printer_count; ++i) {
        if (rect_contains(&scene->printers[i].body, x, y)) {
            return (int)i;
        }
    }
    return -1;
}

bool scene_add_slot_at(const scene_t *scene, double x, double y)
{
    return scene->can_add && rect_contains(&scene->add_slot, x, y);
}
