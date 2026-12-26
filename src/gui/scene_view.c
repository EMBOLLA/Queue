/**
 * @file scene_view.c
 * @brief Dessin Cairo de l'illustration « Atelier ». Thread GTK uniquement.
 *
 * Aucune décision ici : les positions et les trajets viennent de scene.c, qui
 * est testé sans fenêtre. Ordre de dessin : tapis et rails, liasses, imprimantes
 * par-dessus (la liasse semble ainsi enfoncée dans le bac), puis les liasses
 * en déplacement.
 */
#include "gui/scene_view.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "scene/scene.h"
#include "util/log.h"
#include "util/time_utils.h"

#define SHEET_W 42.0
#define SHEET_H 54.0
#define HOVER_NONE (-1)
#define HOVER_ADD  (-2)
/** Intervalle entre deux images : environ 30 par seconde pendant un déplacement,
 *  10 quand seules les pages avancent. GTK n'a pas toujours de rendu matériel
 *  (sous Windows sans DirectComposition) : dessiner moins souvent est alors le
 *  seul vrai levier sur le processeur. */
#define MOVING_FRAME_MS 30u
#define PAGES_FRAME_MS  100u

struct scene_view {
    print_server_t *server; /**< Non possédé. */
    GtkWidget *area;        /**< GtkDrawingArea (possédée par le parent GTK). */
    scene_t scene;
    guint tick_id;          /**< Animation en cours (0 = au repos). */
    uint64_t last_frame_ms; /**< Dernière image demandée. */
    int hover;              /**< Indice d'imprimante, HOVER_ADD ou HOVER_NONE. */
};

typedef struct rgb {
    double r, g, b;
} rgb_t;

static const rgb_t PAPER = {1.0, 1.0, 1.0};
static const rgb_t INK = {0.13, 0.15, 0.19};
static const rgb_t BODY = {0.27, 0.31, 0.38};
static const rgb_t BODY_LID = {0.35, 0.40, 0.48};
static const rgb_t SCREEN = {0.11, 0.13, 0.17};
static const rgb_t WHITE = {1.0, 1.0, 1.0};
static const rgb_t GREEN = {0.30, 0.76, 0.42};
static const rgb_t AMBER = {0.95, 0.66, 0.16};
static const rgb_t RED = {0.85, 0.24, 0.19};

/* ========================================================================= */
/*  Primitives                                                                */
/* ========================================================================= */

static rgb_t priority_color(job_priority_t priority)
{
    switch (priority) {
    case JOB_PRIORITY_HIGH:
        return RED;
    case JOB_PRIORITY_LOW:
        return (rgb_t){0.55, 0.59, 0.65};
    case JOB_PRIORITY_NORMAL:
    case JOB_PRIORITY_COUNT:
        break;
    }
    return (rgb_t){0.21, 0.52, 0.89};
}

static void set_rgb(cairo_t *cr, rgb_t c, double alpha)
{
    cairo_set_source_rgba(cr, c.r, c.g, c.b, alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    r = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
    cairo_close_path(cr);
}

/** Style d'un texte. `anchor` : 0 = gauche, 0.5 = centré, 1 = droite. */
typedef struct text_style {
    double size;
    double anchor;
    double max_width; /**< 0 = libre, sinon tronqué par « … ». */
    bool bold;
    rgb_t color;
    double alpha;
} text_style_t;

/** Écrit `text` centré verticalement sur `y`. */
static void draw_text(cairo_t *cr, PangoLayout *layout, double x, double y, const char *text,
                      text_style_t style)
{
    PangoFontDescription *font =
        pango_font_description_copy(pango_context_get_font_description(
            pango_layout_get_context(layout)));
    pango_font_description_set_absolute_size(font, style.size * PANGO_SCALE);
    pango_font_description_set_weight(font, style.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, text, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_width(layout, -1);

    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    if (style.max_width > 0.0 && w > style.max_width) {
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        pango_layout_set_width(layout, (int)(style.max_width * PANGO_SCALE));
        pango_layout_get_pixel_size(layout, &w, &h);
    }
    set_rgb(cr, style.color, style.alpha);
    cairo_move_to(cr, x - w * style.anchor, y - h * 0.5);
    pango_cairo_show_layout(cr, layout);
}

/* ========================================================================= */
/*  Décor : tapis, guichet, rails                                             */
/* ========================================================================= */

static void draw_belt(cairo_t *cr, PangoLayout *layout, const scene_t *s, rgb_t fg)
{
    /* Le tapis est UN trait épais qui suit les lacets. */
    size_t rows = (s->slots + s->cols - 1) / s->cols;
    cairo_set_line_width(cr, s->slot_h * 0.82);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    scene_point_t p = scene_slot_point(s, 0);
    cairo_move_to(cr, p.x, p.y);
    for (size_t row = 0; row < rows; ++row) {
        size_t last = PQ_MIN((row + 1) * s->cols, s->slots) - 1;
        p = scene_slot_point(s, row * s->cols);
        cairo_line_to(cr, p.x, p.y);
        p = scene_slot_point(s, last);
        cairo_line_to(cr, p.x + 0.01, p.y);
    }
    set_rgb(cr, fg, 0.07);
    cairo_stroke(cr);

    /* Une place libre = un contour : la capacité bornée se voit. */
    static const double DASH[] = {4.0, 4.0};
    cairo_set_line_width(cr, 1.0);
    for (size_t i = 0; i < s->slots; ++i) {
        p = scene_slot_point(s, i);
        rounded_rect(cr, p.x - SHEET_W / 2, p.y - SHEET_H / 2, SHEET_W, SHEET_H, 4.0);
    }
    cairo_set_dash(cr, DASH, 2, 0.0);
    set_rgb(cr, fg, 0.28);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0.0);

    char text[96];
    bool full = s->capacity > 0 && s->queued_count >= s->capacity;
    const char *doorstep = full ? "File pleine : les clients attendent" : "Arrivées";
    if (s->queued_count > s->slots) {
        snprintf(text, sizeof text, "%s (+%zu hors champ)", doorstep, s->queued_count - s->slots);
    } else {
        snprintf(text, sizeof text, "%s", doorstep);
    }
    /* À côté de l'entrée, du côté libre : les liasses passent sur la porte. */
    bool door_on_left = s->door.x < s->queue_zone.x + s->queue_zone.w * 0.5;
    draw_text(cr, layout, s->door.x + (door_on_left ? 34.0 : -34.0), s->door.y + 6.0, text,
              (text_style_t){.size = 12, .anchor = door_on_left ? 0.0 : 1.0, .bold = full,
                             .color = full ? RED : fg, .alpha = full ? 1.0 : 0.7});
    cairo_set_line_width(cr, 2.0); /* chevron d'entrée */
    cairo_move_to(cr, s->door.x - 7.0, s->door.y + 8.0);
    cairo_line_to(cr, s->door.x, s->door.y + 1.0);
    cairo_line_to(cr, s->door.x + 7.0, s->door.y + 8.0);
    set_rgb(cr, fg, 0.6);
    cairo_stroke(cr);
}

static void draw_gate(cairo_t *cr, PangoLayout *layout, const scene_t *s, rgb_t fg)
{
    bool passing = false;
    for (size_t i = 0; i < SCENE_MAX_SPRITES && !passing; ++i) {
        const scene_sprite_t *sp = &s->sprites[i];
        passing = sp->used && sp->moving && sp->place == SCENE_PLACE_PRINTER &&
                  hypot(sp->pos.x - s->gate.x, sp->pos.y - s->gate.y) < SHEET_W;
    }
    rounded_rect(cr, s->gate.x - 3.0, s->gate.y - 40.0, 6.0, 80.0, 3.0);
    set_rgb(cr, passing ? GREEN : fg, passing ? 1.0 : 0.45);
    cairo_fill(cr);
    draw_text(cr, layout, s->gate.x, s->gate.y + 52.0, "mutex",
              (text_style_t){.size = 11, .anchor = 0.5, .bold = passing, .color = fg,
                             .alpha = 0.75});
}

static void trace_route(cairo_t *cr, const scene_t *s, size_t printer)
{
    scene_point_t route[5];
    int n = scene_route(s, printer, route);
    cairo_move_to(cr, route[0].x, route[0].y);
    for (int i = 1; i < n; ++i) {
        cairo_line_to(cr, route[i].x, route[i].y);
    }
}

static void draw_rails(cairo_t *cr, const scene_t *s, rgb_t fg)
{
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 3.0);
    for (size_t i = 0; i < s->printer_count; ++i) {
        trace_route(cr, s, i);
    }
    set_rgb(cr, fg, 0.18); /* un seul stroke : les tronçons communs ne s'assombrissent pas */
    cairo_stroke(cr);

    /* Trajets en cours, à la couleur du job qui les emprunte. */
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        const scene_sprite_t *sp = &s->sprites[i];
        if (sp->used && sp->moving && sp->place == SCENE_PLACE_PRINTER &&
            sp->index < s->printer_count) {
            trace_route(cr, s, sp->index);
            cairo_set_line_width(cr, 4.0);
            set_rgb(cr, priority_color(sp->priority), 0.75);
            cairo_stroke(cr);
        }
    }
}

/* ========================================================================= */
/*  Liasses de papier                                                         */
/* ========================================================================= */

/** Partie cachée par une imprimante : posée dans son bac, ou sortant par l'avant. */
static bool is_behind_printer(const scene_sprite_t *sp)
{
    return (sp->place == SCENE_PLACE_PRINTER && !sp->moving) ||
           (sp->place == SCENE_PLACE_EXIT && sp->from_printer);
}

/** Dessine la liasse centrée sur l'origine. */
static void draw_sheet(cairo_t *cr, PangoLayout *layout, const scene_sprite_t *sp)
{
    const double x = -SHEET_W / 2, y = -SHEET_H / 2, fold = 9.0;
    int layers = 1 + (int)PQ_MIN((sp->pages > 0 ? sp->pages - 1 : 0) / 5u, 3u);

    cairo_set_line_width(cr, 1.0);
    for (int l = layers - 1; l >= 0; --l) { /* épaisseur selon le nombre de pages */
        double o = l * 2.5;
        cairo_move_to(cr, x + o, y + o);
        cairo_line_to(cr, x + SHEET_W - fold + o, y + o);
        cairo_line_to(cr, x + SHEET_W + o, y + fold + o);
        cairo_line_to(cr, x + SHEET_W + o, y + SHEET_H + o);
        cairo_line_to(cr, x + o, y + SHEET_H + o);
        cairo_close_path(cr);
        set_rgb(cr, PAPER, 1.0);
        cairo_fill_preserve(cr);
        set_rgb(cr, INK, 0.45);
        cairo_stroke(cr);
    }

    rgb_t color = priority_color(sp->priority);
    cairo_rectangle(cr, x + 0.5, y + 0.5, SHEET_W - fold - 1.0, 7.0);
    set_rgb(cr, color, 1.0);
    cairo_fill(cr);
    cairo_move_to(cr, x + SHEET_W - fold, y);
    cairo_line_to(cr, x + SHEET_W - fold, y + fold);
    cairo_line_to(cr, x + SHEET_W, y + fold);
    set_rgb(cr, INK, 0.45);
    cairo_stroke(cr);

    char text[40];
    snprintf(text, sizeof text, "#%" PRIu64, sp->id);
    draw_text(cr, layout, 0, y + 19, text,
              (text_style_t){.size = 13, .anchor = 0.5, .max_width = SHEET_W - 4, .bold = true,
                             .color = INK, .alpha = 1.0});
    draw_text(cr, layout, 0, y + 33, sp->owner,
              (text_style_t){.size = 10, .anchor = 0.5, .max_width = SHEET_W - 5, .color = INK,
                             .alpha = 0.85});
    snprintf(text, sizeof text, "%u p.", sp->pages);
    draw_text(cr, layout, 0, y + 45, text,
              (text_style_t){.size = 10, .anchor = 0.5, .color = INK, .alpha = 0.85});

    if (sp->promoted) {
        cairo_arc(cr, x + 1, y + 1, 8.0, 0, 2 * G_PI);
        set_rgb(cr, color, 1.0);
        cairo_fill_preserve(cr);
        set_rgb(cr, WHITE, 1.0);
        cairo_stroke(cr);
        draw_text(cr, layout, x + 1, y + 0.5, "↑",
                  (text_style_t){.size = 11, .anchor = 0.5, .bold = true, .color = WHITE,
                                 .alpha = 1.0});
    }

    if (sp->place == SCENE_PLACE_EXIT) { /* verdict tamponné en travers */
        bool done = sp->outcome == JOB_STATE_DONE;
        cairo_set_line_width(cr, 5.0);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        if (done) {
            cairo_move_to(cr, -11, 3);
            cairo_line_to(cr, -3, 11);
            cairo_line_to(cr, 12, -9);
        } else {
            cairo_move_to(cr, -11, -11);
            cairo_line_to(cr, 11, 11);
            cairo_move_to(cr, 11, -11);
            cairo_line_to(cr, -11, 11);
        }
        set_rgb(cr, done ? GREEN : RED, 0.95);
        cairo_stroke(cr);
    }
}

static void draw_sprite(cairo_t *cr, PangoLayout *layout, const scene_t *s,
                        const scene_sprite_t *sp, uint64_t now_ms)
{
    double scale = 1.0;
    double sink = 0.0;
    if (sp->place != SCENE_PLACE_QUEUE) {
        scale = fmin(s->printer_scale, 1.0); /* les petites imprimantes ont de petits bacs */
        if (sp->moving && sp->place == SCENE_PLACE_PRINTER && sp->move_ms > 0) {
            double t = fmin((double)(now_ms - PQ_MIN(sp->move_start_ms, now_ms)) / sp->move_ms, 1.0);
            scale = 1.0 + (scale - 1.0) * t;
        }
    }
    if (sp->place == SCENE_PLACE_PRINTER && !sp->moving && sp->index < s->printer_count) {
        /* La liasse s'enfonce dans le bac au fil des pages. */
        const scene_printer_t *p = &s->printers[sp->index];
        if (p->snap.has_job && p->snap.job.id == sp->id && p->snap.job.pages > 0) {
            double printed = p->snap.job.pages_printed + scene_page_fraction(p, now_ms);
            sink = fmin(printed / p->snap.job.pages, 1.0) * 26.0 * s->printer_scale;
        }
    }
    cairo_save(cr);
    cairo_translate(cr, sp->pos.x, sp->pos.y + sink);
    cairo_scale(cr, scale, scale);
    if (sp->alpha < 1.0) {
        cairo_push_group(cr);
        draw_sheet(cr, layout, sp);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, sp->alpha);
    } else {
        draw_sheet(cr, layout, sp);
    }
    cairo_restore(cr);
}

/* ========================================================================= */
/*  Imprimantes                                                               */
/* ========================================================================= */

static rgb_t led_color(printer_state_t state)
{
    switch (state) {
    case PRINTER_STATE_PRINTING:
        return GREEN;
    case PRINTER_STATE_PAUSED:
        return AMBER;
    case PRINTER_STATE_STOPPED:
        return RED;
    case PRINTER_STATE_IDLE:
        break;
    }
    return (rgb_t){0.62, 0.67, 0.74};
}

static void screen_text(const printer_snapshot_t *p, char *buf, size_t size)
{
    if (p->state == PRINTER_STATE_STOPPED) {
        snprintf(buf, size, "arrêtée");
    } else if (p->has_job) {
        snprintf(buf, size, "#%" PRIu64 "  %u/%u p.%s", p->job.id, p->job.pages_printed,
                 p->job.pages, p->state == PRINTER_STATE_PAUSED ? "  en pause" : "");
    } else if (p->state == PRINTER_STATE_PAUSED) {
        snprintf(buf, size, "en pause");
    } else {
        snprintf(buf, size, "libre, attend un job");
    }
}

/** Symbole pause (deux barres) ou lecture (triangle), centré sur (x, y). */
static void draw_pause_glyph(cairo_t *cr, double x, double y, double size, bool resume)
{
    if (resume) {
        cairo_move_to(cr, x - size * 0.4, y - size * 0.5);
        cairo_line_to(cr, x + size * 0.5, y);
        cairo_line_to(cr, x - size * 0.4, y + size * 0.5);
        cairo_close_path(cr);
    } else {
        cairo_rectangle(cr, x - size * 0.42, y - size * 0.5, size * 0.3, size);
        cairo_rectangle(cr, x + size * 0.12, y - size * 0.5, size * 0.3, size);
    }
    set_rgb(cr, WHITE, 1.0);
    cairo_fill(cr);
}

static void draw_printer(cairo_t *cr, PangoLayout *layout, const scene_printer_t *p, double k,
                         bool hover, uint64_t now_ms)
{
    const scene_rect_t b = p->body;
    const printer_snapshot_t *snap = &p->snap;

    /* Page en cours : elle sort par l'avant, sous la carrosserie. */
    double out = scene_page_fraction(p, now_ms) * 20.0 * k;
    if (out > 0.5) {
        cairo_rectangle(cr, b.x + b.w * 0.28, b.y + b.h - 2.0, b.w * 0.44, out + 2.0);
        set_rgb(cr, PAPER, 1.0);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.0);
        set_rgb(cr, INK, 0.4);
        cairo_stroke(cr);
    }

    rounded_rect(cr, b.x, b.y, b.w, b.h, 9.0 * k);
    set_rgb(cr, BODY, 1.0);
    cairo_fill_preserve(cr);
    cairo_save(cr);
    cairo_clip(cr);
    cairo_rectangle(cr, b.x, b.y, b.w, 7.0 * k); /* fente du bac d'alimentation */
    set_rgb(cr, BODY_LID, 1.0);
    cairo_fill(cr);
    cairo_restore(cr);

    double pad = 10.0 * k;
    double name_y = b.y + 20.0 * k;
    cairo_arc(cr, b.x + pad + 4.0 * k, name_y, 4.5 * k, 0, 2 * G_PI);
    set_rgb(cr, led_color(snap->state), 1.0);
    cairo_fill(cr);

    char text[64];
    double font = fmax(12.5 * k, 9.0);
    draw_text(cr, layout, b.x + pad + 14.0 * k, name_y, snap->name,
              (text_style_t){.size = font, .max_width = b.w * 0.5, .bold = true, .color = WHITE,
                             .alpha = 1.0});
    snprintf(text, sizeof text, "%u ms/p.", snap->ms_per_page);
    draw_text(cr, layout, b.x + b.w - pad, name_y, text,
              (text_style_t){.size = fmax(10.5 * k, 8.0), .anchor = 1.0, .color = WHITE,
                             .alpha = 0.8});

    /* Écran : texte et barre de progression. */
    scene_rect_t scr = {b.x + pad, b.y + 33.0 * k, b.w - 2 * pad, 28.0 * k};
    rounded_rect(cr, scr.x, scr.y, scr.w, scr.h, 4.0 * k);
    set_rgb(cr, SCREEN, 1.0);
    cairo_fill(cr);
    screen_text(snap, text, sizeof text);
    draw_text(cr, layout, scr.x + scr.w * 0.5, scr.y + scr.h * 0.42, text,
              (text_style_t){.size = fmax(11.5 * k, 8.5), .anchor = 0.5,
                             .max_width = scr.w - 6.0 * k, .color = WHITE, .alpha = 0.95});
    if (snap->has_job && snap->job.pages > 0) {
        double done = (snap->job.pages_printed + scene_page_fraction(p, now_ms)) / snap->job.pages;
        cairo_rectangle(cr, scr.x + 5.0 * k, scr.y + scr.h - 6.0 * k,
                        (scr.w - 10.0 * k) * fmin(done, 1.0), 3.0 * k);
        set_rgb(cr, led_color(snap->state), 1.0);
        cairo_fill(cr);
    }

    if (hover && snap->state != PRINTER_STATE_STOPPED) {
        rounded_rect(cr, b.x, b.y, b.w, b.h, 9.0 * k);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.5);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2.0);
        set_rgb(cr, WHITE, 0.9);
        cairo_stroke(cr);
        draw_pause_glyph(cr, b.x + b.w * 0.5, b.y + b.h * 0.5, 22.0 * k,
                         snap->state == PRINTER_STATE_PAUSED);
    }
}

static void draw_add_slot(cairo_t *cr, PangoLayout *layout, const scene_t *s, rgb_t fg, bool hover)
{
    static const double DASH[] = {7.0, 5.0};
    const scene_rect_t b = s->add_slot;
    double k = s->printer_scale;
    rounded_rect(cr, b.x, b.y, b.w, b.h, 9.0 * k);
    set_rgb(cr, fg, hover ? 0.14 : 0.04);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.5);
    cairo_set_dash(cr, DASH, 2, 0.0);
    set_rgb(cr, fg, hover ? 0.9 : 0.45);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0.0);
    draw_text(cr, layout, b.x + b.w * 0.5, b.y + b.h * 0.34, "+",
              (text_style_t){.size = 26.0 * k, .anchor = 0.5, .color = fg, .alpha = 0.85});
    draw_text(cr, layout, b.x + b.w * 0.5, b.y + b.h * 0.74, "Ajouter une imprimante",
              (text_style_t){.size = fmax(12.0 * k, 9.0), .anchor = 0.5, .max_width = b.w - 8.0,
                             .color = fg, .alpha = 0.85});
}

/* ========================================================================= */
/*  Titres et phrases                                                         */
/* ========================================================================= */

static void draw_titles(cairo_t *cr, PangoLayout *layout, const scene_t *s, rgb_t fg)
{
    const double y = 20.0;
    char text[96];
    bool full = s->capacity > 0 && s->queued_count >= s->capacity;
    snprintf(text, sizeof text, "File d'attente  %zu / %zu", s->queued_count, s->capacity);
    draw_text(cr, layout, 20.0, y, text,
              (text_style_t){.size = 14, .bold = true, .color = full ? RED : fg, .alpha = 1.0});

    /* Légende des priorités, à droite de la zone de file. */
    static const job_priority_t PRIOS[] = {JOB_PRIORITY_LOW, JOB_PRIORITY_NORMAL,
                                           JOB_PRIORITY_HIGH};
    double x = s->trunk_x - 24.0;
    for (size_t i = 0; i < G_N_ELEMENTS(PRIOS); ++i) {
        draw_text(cr, layout, x, y, job_priority_str(PRIOS[i]),
                  (text_style_t){.size = 12, .anchor = 1.0, .color = fg, .alpha = 0.8});
        int w = 0;
        pango_layout_get_pixel_size(layout, &w, NULL);
        x -= w + 15.0;
        rounded_rect(cr, x, y - 5.0, 10.0, 10.0, 2.0);
        set_rgb(cr, priority_color(PRIOS[i]), 1.0);
        cairo_fill(cr);
        x -= 14.0;
    }

    snprintf(text, sizeof text, "Imprimantes  %zu / %d", s->printer_count, PQ_MAX_PRINTERS);
    draw_text(cr, layout, s->trunk_x + 26.0, y, text,
              (text_style_t){.size = 14, .bold = true, .color = fg, .alpha = 1.0});
    draw_text(cr, layout, s->width - 20.0, y, "clic sur une imprimante : pause ou reprise",
              (text_style_t){.size = 12, .anchor = 1.0,
                             .max_width = fmax(s->width - s->trunk_x - 210.0, 10.0), .color = fg,
                             .alpha = 0.7});
}

static void draw_events(cairo_t *cr, PangoLayout *layout, const scene_t *s, rgb_t fg)
{
    static const double ALPHA[SCENE_EVENTS] = {1.0, 0.6, 0.4};
    for (int i = 0; i < SCENE_EVENTS; ++i) {
        draw_text(cr, layout, 20.0, s->height - 58.0 + i * 20.0, s->events[i],
                  (text_style_t){.size = i == 0 ? 14 : 12, .max_width = s->trunk_x - 40.0,
                                 .bold = i == 0, .color = fg, .alpha = ALPHA[i]});
    }
}

static void draw_scene(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                       gpointer user_data)
{
    (void)width;
    (void)height;
    scene_view_t *view = user_data;
    const scene_t *s = &view->scene;
    uint64_t now = time_now_ms();

    GdkRGBA c; /* couleur du texte du thème : lisible en clair comme en sombre */
    gtk_widget_get_color(GTK_WIDGET(area), &c);
    rgb_t fg = {c.red, c.green, c.blue};
    PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(area), NULL);

    draw_titles(cr, layout, s, fg);
    draw_belt(cr, layout, s, fg);
    draw_rails(cr, s, fg);
    draw_gate(cr, layout, s, fg);

    /* 1. Liasses dans les bacs ou en sortie, 2. imprimantes, 3. le reste par-dessus. */
    for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
        const scene_sprite_t *sp = &s->sprites[i];
        if (sp->used && is_behind_printer(sp)) {
            draw_sprite(cr, layout, s, sp, now);
        }
    }
    for (size_t i = 0; i < s->printer_count; ++i) {
        draw_printer(cr, layout, &s->printers[i], s->printer_scale, view->hover == (int)i, now);
    }
    if (s->can_add) {
        draw_add_slot(cr, layout, s, fg, view->hover == HOVER_ADD);
    }
    for (int moving = 0; moving <= 1; ++moving) { /* ceux qui bougent passent devant */
        for (size_t i = 0; i < SCENE_MAX_SPRITES; ++i) {
            const scene_sprite_t *sp = &s->sprites[i];
            if (sp->used && !is_behind_printer(sp) && sp->moving == (moving == 1)) {
                draw_sprite(cr, layout, s, sp, now);
            }
        }
    }
    draw_events(cr, layout, s, fg);
    g_object_unref(layout);
}

/* ========================================================================= */
/*  Animation et interactions                                                 */
/* ========================================================================= */

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user_data)
{
    (void)clock;
    scene_view_t *view = user_data;
    uint64_t now = time_now_ms();
    if (now - view->last_frame_ms < (view->scene.moving ? MOVING_FRAME_MS : PAGES_FRAME_MS)) {
        return G_SOURCE_CONTINUE;
    }
    view->last_frame_ms = now;
    bool active = scene_advance(&view->scene, now);
    gtk_widget_queue_draw(widget);
    if (!active) {
        view->tick_id = 0; /* plus rien ne bouge : on rend l'horloge à GTK */
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void on_resize(GtkDrawingArea *area, int width, int height, gpointer user_data)
{
    (void)area;
    scene_view_t *view = user_data;
    scene_resize(&view->scene, width, height);
}

static int hit_test(const scene_t *s, double x, double y)
{
    if (scene_add_slot_at(s, x, y)) {
        return HOVER_ADD;
    }
    int printer = scene_printer_at(s, x, y);
    return printer >= 0 ? printer : HOVER_NONE;
}

static void set_hover(scene_view_t *view, int hover)
{
    if (hover != view->hover) {
        view->hover = hover;
        gtk_widget_set_cursor_from_name(view->area, hover == HOVER_NONE ? NULL : "pointer");
        gtk_widget_queue_draw(view->area);
    }
}

static void on_motion(GtkEventControllerMotion *controller, double x, double y, gpointer user_data)
{
    (void)controller;
    scene_view_t *view = user_data;
    set_hover(view, hit_test(&view->scene, x, y));
}

static void on_leave(GtkEventControllerMotion *controller, gpointer user_data)
{
    (void)controller;
    set_hover(user_data, HOVER_NONE);
}

static void on_click(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
    (void)gesture;
    (void)n_press;
    scene_view_t *view = user_data;
    int hit = hit_test(&view->scene, x, y);
    if (hit == HOVER_ADD) {
        server_add_printer(view->server, 0, NULL); /* refus éventuel déjà loggé */
    } else if (hit >= 0) {
        printer_state_t state = view->scene.printers[hit].snap.state;
        if (state == PRINTER_STATE_PAUSED) {
            server_resume_printer(view->server, (size_t)hit);
        } else if (state != PRINTER_STATE_STOPPED) {
            server_pause_printer(view->server, (size_t)hit);
        }
    }
}

scene_view_t *scene_view_create(print_server_t *server)
{
    scene_view_t *view = calloc(1, sizeof *view);
    if (view == NULL) {
        return NULL;
    }
    view->server = server;
    view->hover = HOVER_NONE;
    scene_init(&view->scene);

    view->area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(view->area, TRUE);
    gtk_widget_set_vexpand(view->area, TRUE);
    gtk_widget_set_size_request(view->area, 720, 340);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(view->area), draw_scene, view, NULL);
    g_signal_connect(view->area, "resize", G_CALLBACK(on_resize), view);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_click), view);
    gtk_widget_add_controller(view->area, GTK_EVENT_CONTROLLER(click));
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), view);
    g_signal_connect(motion, "leave", G_CALLBACK(on_leave), view);
    gtk_widget_add_controller(view->area, motion);
    return view;
}

void scene_view_free(scene_view_t *view)
{
    free(view); /* area et son tick sont détruits avec le parent GTK */
}

GtkWidget *scene_view_get_widget(scene_view_t *view)
{
    return view != NULL ? view->area : NULL;
}

void scene_view_update(scene_view_t *view, const server_snapshot_t *snapshot)
{
    if (view == NULL || snapshot == NULL) {
        return;
    }
    gboolean animate = TRUE; /* réglage système « réduire les animations » */
    g_object_get(gtk_widget_get_settings(view->area), "gtk-enable-animations", &animate, NULL);
    view->scene.animate = animate;

    uint64_t now = time_now_ms();
    scene_update(&view->scene, snapshot, now);
    view->last_frame_ms = 0; /* un déplacement a pu commencer : image dès le prochain tick */
    if (!gtk_widget_get_mapped(view->area)) {
        scene_settle(&view->scene); /* masquée : on suit l'état sans rien animer */
        return;
    }
    if (view->tick_id == 0) {
        if (scene_advance(&view->scene, now)) {
            view->tick_id = gtk_widget_add_tick_callback(view->area, on_tick, view, NULL);
        }
        gtk_widget_queue_draw(view->area);
    }
}
