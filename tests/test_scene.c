/**
 * @file test_scene.c
 * @brief Tests du modèle de l'illustration « Atelier » (sans GTK, sans thread).
 *
 * On fabrique des snapshots à la main et on fait avancer une horloge fictive :
 * les tests sont instantanés et déterministes.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minitest.h"
#include "scene/scene.h"

static scene_t *g_scene;
static server_snapshot_t *g_snap;

static void setup(size_t printers, size_t capacity)
{
    scene_init(g_scene);
    scene_resize(g_scene, 1240, 480);
    memset(g_snap, 0, sizeof *g_snap);
    g_snap->queue_capacity = capacity;
    g_snap->printer_count = printers;
    for (size_t i = 0; i < PQ_MAX_PRINTERS; ++i) {
        printer_snapshot_t *p = &g_snap->printers[i];
        p->id = (int)i;
        p->ms_per_page = 100;
        snprintf(p->name, sizeof p->name, "printer-%zu", i + 1);
    }
}

static job_snapshot_t job(job_id_t id, job_priority_t prio)
{
    job_snapshot_t j = {.id = id, .pages = 5, .priority = prio, .initial_priority = prio,
                        .printer_id = -1, .state = JOB_STATE_QUEUED};
    pq_strlcpy(j.owner, sizeof j.owner, "alice");
    return j;
}

static void enqueue(job_id_t id)
{
    g_snap->queued[g_snap->queued_count++] = job(id, JOB_PRIORITY_NORMAL);
}

/** La tête de file passe chez l'imprimante `p`. */
static void pick(size_t p)
{
    g_snap->printers[p].has_job = true;
    g_snap->printers[p].state = PRINTER_STATE_PRINTING;
    g_snap->printers[p].job = g_snap->queued[0];
    g_snap->queued_count--;
    memmove(&g_snap->queued[0], &g_snap->queued[1], g_snap->queued_count * sizeof g_snap->queued[0]);
}

static const scene_sprite_t *sprite(job_id_t id)
{
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        if (g_scene->sprites[i].used && g_scene->sprites[i].id == id) {
            return &g_scene->sprites[i];
        }
    }
    return NULL;
}

static bool near_point(scene_point_t a, scene_point_t b)
{
    return hypot(a.x - b.x, a.y - b.y) < 0.5;
}

static void test_queue_moves_forward(void)
{
    setup(2, 16);
    enqueue(1);
    enqueue(2);
    enqueue(3);
    scene_update(g_scene, g_snap, 1000);
    MT_ASSERT(sprite(2) != NULL);
    MT_ASSERT(near_point(sprite(2)->pos, scene_slot_point(g_scene, 1)));

    pick(1);
    scene_update(g_scene, g_snap, 2000);
    MT_ASSERT(scene_advance(g_scene, 2050));
    MT_ASSERT_EQ_INT(sprite(1)->place, SCENE_PLACE_PRINTER);
    MT_ASSERT_EQ_INT(sprite(1)->index, 1);
    MT_ASSERT(strstr(g_scene->events[0], "printer-2 était libre") != NULL);

    scene_advance(g_scene, 5000);
    MT_ASSERT(near_point(sprite(1)->pos, g_scene->printers[1].input));
    MT_ASSERT(near_point(sprite(2)->pos, scene_slot_point(g_scene, 0)));
    MT_ASSERT(near_point(sprite(3)->pos, scene_slot_point(g_scene, 1)));
}

static void test_travel_goes_through_gate(void)
{
    setup(3, 16);
    enqueue(1);
    scene_update(g_scene, g_snap, 1000);
    pick(2);
    scene_update(g_scene, g_snap, 2000);
    double closest = 1e9;
    for (uint64_t t = 2000; t < 3200; t += 4) {
        scene_advance(g_scene, t);
        scene_point_t p = sprite(1)->pos;
        closest = fmin(closest, hypot(p.x - g_scene->gate.x, p.y - g_scene->gate.y));
    }
    MT_ASSERT(closest < 5.0);
}

static void test_high_priority_overtakes(void)
{
    setup(1, 16);
    enqueue(1);
    enqueue(2);
    scene_update(g_scene, g_snap, 1000);
    g_snap->queued[2] = g_snap->queued[1];
    g_snap->queued[1] = g_snap->queued[0];
    g_snap->queued[0] = job(3, JOB_PRIORITY_HIGH);
    g_snap->queued_count = 3;
    scene_update(g_scene, g_snap, 2000);
    MT_ASSERT(strstr(g_scene->events[0], "#3 passe devant 2 jobs") != NULL);
    scene_advance(g_scene, 4000);
    MT_ASSERT(near_point(sprite(3)->pos, scene_slot_point(g_scene, 0)));
    MT_ASSERT(near_point(sprite(2)->pos, scene_slot_point(g_scene, 2)));
}

static void test_fifo_arrivals_are_not_overtaking(void)
{
    setup(1, 16);
    scene_update(g_scene, g_snap, 1000);
    enqueue(1);
    enqueue(2);
    scene_update(g_scene, g_snap, 2000);
    MT_ASSERT_EQ_STR(g_scene->events[0], "");
}

static void test_finished_and_cancelled_jobs_leave(void)
{
    setup(1, 16);
    enqueue(1);
    enqueue(2);
    scene_update(g_scene, g_snap, 1000);
    pick(0);
    scene_update(g_scene, g_snap, 2000);
    scene_advance(g_scene, 4000);

    /* #1 imprimé, #2 annulé en file. */
    g_snap->history[0] = g_snap->printers[0].job;
    g_snap->history[0].state = JOB_STATE_DONE;
    g_snap->history[0].printer_id = 0;
    g_snap->history[1] = g_snap->queued[0];
    g_snap->history[1].state = JOB_STATE_CANCELLED;
    g_snap->history_count = 2;
    g_snap->queued_count = 0;
    g_snap->printers[0].has_job = false;
    g_snap->printers[0].state = PRINTER_STATE_IDLE;
    scene_update(g_scene, g_snap, 5000);
    MT_ASSERT_EQ_INT(sprite(1)->place, SCENE_PLACE_EXIT);
    MT_ASSERT_EQ_INT(sprite(1)->outcome, JOB_STATE_DONE);
    MT_ASSERT_EQ_INT(sprite(2)->outcome, JOB_STATE_CANCELLED);
    scene_advance(g_scene, 7000);
    MT_ASSERT(sprite(1) == NULL && sprite(2) == NULL);
    MT_ASSERT(!scene_advance(g_scene, 7100)); /* plus rien à animer */
}

/** Job pris et fini entre deux snapshots : il fait quand même le trajet, puis sort. */
static void test_very_fast_job_is_still_shown(void)
{
    setup(2, 16);
    enqueue(1);
    scene_update(g_scene, g_snap, 1000);
    g_snap->history[0] = g_snap->queued[0];
    g_snap->history[0].state = JOB_STATE_DONE;
    g_snap->history[0].printer_id = 1;
    g_snap->history_count = 1;
    g_snap->queued_count = 0;
    scene_update(g_scene, g_snap, 2000);
    MT_ASSERT_EQ_INT(sprite(1)->place, SCENE_PLACE_PRINTER);
    MT_ASSERT_EQ_INT(sprite(1)->index, 1);
    scene_advance(g_scene, 4000);
    MT_ASSERT_EQ_INT(sprite(1)->place, SCENE_PLACE_EXIT);
    scene_advance(g_scene, 6000);
    MT_ASSERT(sprite(1) == NULL);
}

static void test_added_printer_changes_layout(void)
{
    setup(1, 16);
    scene_update(g_scene, g_snap, 1000);
    MT_ASSERT(g_scene->can_add);
    double x = g_scene->add_slot.x + 5, y = g_scene->add_slot.y + 5;
    MT_ASSERT(scene_add_slot_at(g_scene, x, y));
    MT_ASSERT_EQ_INT(scene_printer_at(g_scene, x, y), -1);

    g_snap->printer_count = 2;
    scene_update(g_scene, g_snap, 2000);
    MT_ASSERT_EQ_INT(g_scene->printer_count, 2);
    MT_ASSERT(strstr(g_scene->events[0], "printer-2 rejoint l'atelier") != NULL);
    const scene_rect_t *b = &g_scene->printers[1].body;
    MT_ASSERT_EQ_INT(scene_printer_at(g_scene, b->x + 5, b->y + 5), 1);

    g_snap->printer_count = PQ_MAX_PRINTERS;
    scene_update(g_scene, g_snap, 3000);
    MT_ASSERT(!g_scene->can_add);
}

static bool inside(const scene_t *s, const scene_rect_t *r)
{
    return r->x >= 0 && r->y >= 0 && r->x + r->w <= s->width && r->y + r->h <= s->height;
}

static bool overlap(const scene_rect_t *a, const scene_rect_t *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

/** Quelle que soit la taille, rien ne déborde et rien ne se chevauche. */
static void test_layout_fits_all_sizes(void)
{
    static const double SIZES[][2] = {{900, 380}, {1240, 480}, {1880, 900}, {700, 700}};
    static const size_t CAPS[] = {1, 4, 16, 1024};
    for (size_t z = 0; z < PQ_ARRAY_LEN(SIZES); ++z) {
        for (size_t c = 0; c < PQ_ARRAY_LEN(CAPS); ++c) {
            for (size_t n = 1; n <= PQ_MAX_PRINTERS; ++n) {
                setup(n, CAPS[c]);
                scene_resize(g_scene, SIZES[z][0], SIZES[z][1]);
                scene_update(g_scene, g_snap, 1000);
                MT_ASSERT(g_scene->slots >= 1 && g_scene->slots <= CAPS[c]);
                MT_ASSERT(inside(g_scene, &g_scene->queue_zone));
                MT_ASSERT(g_scene->gate.x > g_scene->queue_zone.x + g_scene->queue_zone.w);
                MT_ASSERT(g_scene->gate.x < g_scene->trunk_x);
                for (size_t i = 0; i < n; ++i) {
                    MT_ASSERT(inside(g_scene, &g_scene->printers[i].body));
                    MT_ASSERT(!overlap(&g_scene->printers[i].body, &g_scene->queue_zone));
                    for (size_t k = i + 1; k < n; ++k) {
                        MT_ASSERT(!overlap(&g_scene->printers[i].body, &g_scene->printers[k].body));
                    }
                }
            }
        }
    }
}

/** File plus longue que la partie dessinée : pas de débordement mémoire ni de doublon. */
static void test_long_queue_is_summarized(void)
{
    setup(1, 1024);
    for (job_id_t id = 1; id <= 1024; ++id) {
        enqueue(id);
    }
    scene_update(g_scene, g_snap, 1000);
    size_t shown = 0;
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        shown += g_scene->sprites[i].used ? 1u : 0u;
    }
    MT_ASSERT_EQ_INT(shown, g_scene->slots);
    MT_ASSERT_EQ_INT(g_scene->queued_count, 1024);
    scene_resize(g_scene, 700, 380); /* moins de places visibles */
    MT_ASSERT(scene_advance(g_scene, 1100) == false);
}

int main(void)
{
    g_scene = calloc(1, sizeof *g_scene);
    g_snap = calloc(1, sizeof *g_snap);
    if (g_scene == NULL || g_snap == NULL) {
        return 1;
    }
    MT_SUITE("scene (illustration Atelier)");
    MT_RUN(test_queue_moves_forward);
    MT_RUN(test_travel_goes_through_gate);
    MT_RUN(test_high_priority_overtakes);
    MT_RUN(test_fifo_arrivals_are_not_overtaking);
    MT_RUN(test_finished_and_cancelled_jobs_leave);
    MT_RUN(test_very_fast_job_is_still_shown);
    MT_RUN(test_added_printer_changes_layout);
    MT_RUN(test_layout_fits_all_sizes);
    MT_RUN(test_long_queue_is_summarized);
    free(g_scene);
    free(g_snap);
    return MT_SUMMARY();
}
