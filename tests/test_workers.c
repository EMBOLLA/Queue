/**
 * @file test_workers.c
 * @brief Spécification exécutable de la phase 3 : stats, imprimante, client.
 *
 * Ces tests n'utilisent PAS server.c : l'imprimante est branchée sur une vraie
 * file et sur un collecteur de jobs terminés ; le client sur une fausse
 * fonction de soumission. On valide ainsi chaque module isolément.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "core/client.h"
#include "core/job.h"
#include "core/job_queue.h"
#include "core/printer.h"
#include "core/stats.h"
#include "minitest.h"
#include "util/log.h"
#include "util/time_utils.h"

/* ========================================================================= */
/*  Stats                                                                     */
/* ========================================================================= */

static void test_stats_counts_and_averages(void)
{
    stats_t *st = stats_create();
    MT_ASSERT(st != NULL);
    stats_record_submitted(st, 1);
    stats_record_submitted(st, 3);
    stats_record_submitted(st, 2);
    stats_record_rejected(st);
    stats_record_page(st);
    stats_record_page(st);

    job_snapshot_t done = {.id = 1, .state = JOB_STATE_DONE, .enqueued_at_ms = 100,
                           .started_at_ms = 300, .finished_at_ms = 700};
    job_snapshot_t cancelled_in_queue = {.id = 2, .state = JOB_STATE_CANCELLED,
                                         .enqueued_at_ms = 100, .finished_at_ms = 150};
    stats_record_finished(st, &done);
    stats_record_finished(st, &cancelled_in_queue);

    stats_snapshot_t s;
    stats_get_snapshot(st, &s);
    stats_destroy(st);

    MT_ASSERT_EQ_INT(s.jobs_submitted, 3);
    MT_ASSERT_EQ_INT(s.jobs_rejected, 1);
    MT_ASSERT_EQ_INT(s.pages_printed, 2);
    MT_ASSERT_EQ_INT(s.queue_peak, 3);
    MT_ASSERT_EQ_INT(s.jobs_completed, 1);
    MT_ASSERT_EQ_INT(s.jobs_cancelled, 1);
    MT_ASSERT_EQ_INT(s.max_wait_ms, 200);
    /* Le job annulé en file n'a jamais démarré : hors des moyennes. */
    MT_ASSERT(s.avg_wait_ms > 199.9 && s.avg_wait_ms < 200.1);
    MT_ASSERT(s.avg_print_ms > 399.9 && s.avg_print_ms < 400.1);
}

/* ========================================================================= */
/*  Imprimante                                                                */
/* ========================================================================= */

/** Collecte thread-safe des jobs rendus par l'imprimante (callback on_done). */
typedef struct collector {
    pthread_mutex_t lock;
    job_snapshot_t done[64];
    size_t count;
} collector_t;

static void collector_init(collector_t *c)
{
    memset(c, 0, sizeof *c);
    pthread_mutex_init(&c->lock, NULL);
}

static void collector_destroy(collector_t *c)
{
    pthread_mutex_destroy(&c->lock);
}

/* Appelé par le thread imprimante, hors de tout verrou, avec la propriété du job. */
static void collect_job(job_t *job, void *user_data)
{
    collector_t *c = user_data;
    pthread_mutex_lock(&c->lock);
    if (c->count < PQ_ARRAY_LEN(c->done)) {
        job_to_snapshot(job, &c->done[c->count]);
    }
    c->count++;
    pthread_mutex_unlock(&c->lock);
    job_destroy(job);
}

static size_t collector_count(collector_t *c)
{
    pthread_mutex_lock(&c->lock);
    size_t n = c->count;
    pthread_mutex_unlock(&c->lock);
    return n;
}

/** Attend (en sondant) que `n` jobs aient été rendus. */
static bool collector_wait(collector_t *c, size_t n, uint32_t timeout_ms)
{
    uint64_t end = time_now_ms() + timeout_ms;
    while (collector_count(c) < n) {
        if (time_now_ms() > end) {
            return false;
        }
        time_sleep_ms(5);
    }
    return true;
}

typedef struct printer_fixture {
    job_queue_t *queue;
    stats_t *stats;
    printer_t *printer;
    collector_t col;
} printer_fixture_t;

static bool fixture_setup(printer_fixture_t *f, uint32_t ms_per_page)
{
    memset(f, 0, sizeof *f);
    collector_init(&f->col);
    job_queue_config_t qc = {.capacity = 16};
    f->queue = job_queue_create(&qc);
    f->stats = stats_create();
    printer_config_t pc = {.id = 0, .name = "printer-test", .ms_per_page = ms_per_page};
    f->printer = printer_create(&pc, f->queue, f->stats, collect_job, &f->col);
    return f->queue != NULL && f->stats != NULL && f->printer != NULL;
}

/** Arrêt propre quel que soit l'état : fermer la file réveille le pop, puis join. */
static void fixture_teardown(printer_fixture_t *f)
{
    if (f->queue != NULL) {
        job_queue_close(f->queue);
    }
    if (f->printer != NULL) {
        printer_request_stop(f->printer);
        printer_join(f->printer);
        printer_destroy(f->printer);
    }
    job_queue_destroy(f->queue);
    stats_destroy(f->stats);
    collector_destroy(&f->col);
}

static job_id_t push_job(job_queue_t *q, uint32_t pages, job_priority_t prio)
{
    job_t *job = job_create("test", "doc", pages, prio);
    if (job == NULL) {
        return JOB_ID_INVALID;
    }
    job_id_t id = job->id;
    if (job_queue_push(q, job, 0) != PQ_OK) {
        job_destroy(job);
        return JOB_ID_INVALID;
    }
    return id;
}

static void test_printer_prints_in_priority_order(void)
{
    printer_fixture_t f;
    bool ok = fixture_setup(&f, 2);
    job_id_t low = push_job(f.queue, 2, JOB_PRIORITY_LOW);
    job_id_t norm = push_job(f.queue, 2, JOB_PRIORITY_NORMAL);
    job_id_t high = push_job(f.queue, 2, JOB_PRIORITY_HIGH);
    pq_status_t st = ok ? printer_start(f.printer) : PQ_ERR_INVALID_STATE;
    bool all_done = st == PQ_OK && collector_wait(&f.col, 3, 3000);
    fixture_teardown(&f);

    MT_ASSERT(ok);
    MT_ASSERT_STATUS(st, PQ_OK);
    MT_ASSERT(all_done);
    MT_ASSERT_EQ_INT(f.col.done[0].id, high);
    MT_ASSERT_EQ_INT(f.col.done[1].id, norm);
    MT_ASSERT_EQ_INT(f.col.done[2].id, low);
    for (int i = 0; i < 3; ++i) {
        MT_ASSERT_EQ_INT(f.col.done[i].state, JOB_STATE_DONE);
        MT_ASSERT_EQ_INT(f.col.done[i].pages_printed, 2);
        MT_ASSERT_EQ_INT(f.col.done[i].printer_id, 0);
        MT_ASSERT(f.col.done[i].started_at_ms != 0);
    }
}

static void test_printer_cancel_during_print(void)
{
    printer_fixture_t f;
    bool ok = fixture_setup(&f, 10);
    job_id_t id = push_job(f.queue, 200, JOB_PRIORITY_NORMAL);
    pq_status_t st = ok ? printer_start(f.printer) : PQ_ERR_INVALID_STATE;
    time_sleep_ms(80);
    pq_status_t unknown = ok ? printer_cancel_job(f.printer, 999999) : PQ_OK;
    uint64_t t0 = time_now_ms();
    pq_status_t cancel = ok ? printer_cancel_job(f.printer, id) : PQ_ERR_INVALID_STATE;
    bool done = collector_wait(&f.col, 1, 2000);
    uint64_t dt = time_now_ms() - t0;
    fixture_teardown(&f);

    MT_ASSERT(ok);
    MT_ASSERT_STATUS(st, PQ_OK);
    MT_ASSERT_STATUS(unknown, PQ_ERR_NOT_FOUND);
    MT_ASSERT_STATUS(cancel, PQ_OK);
    MT_ASSERT(done);
    MT_ASSERT(dt < 300); /* attente interruptible : pas besoin de finir la page */
    MT_ASSERT_EQ_INT(f.col.done[0].state, JOB_STATE_CANCELLED);
    MT_ASSERT(f.col.done[0].pages_printed > 0 && f.col.done[0].pages_printed < 200);
}

static void test_printer_pause_freezes_progress(void)
{
    printer_fixture_t f;
    bool ok = fixture_setup(&f, 10);
    push_job(f.queue, 8, JOB_PRIORITY_NORMAL);
    pq_status_t st = ok ? printer_start(f.printer) : PQ_ERR_INVALID_STATE;
    time_sleep_ms(35);

    printer_snapshot_t s1 = {0}, s2 = {0}, s3 = {0};
    if (ok) {
        printer_pause(f.printer);
        time_sleep_ms(30); /* laisse la page interrompue se figer */
        printer_get_snapshot(f.printer, &s1);
        time_sleep_ms(100);
        printer_get_snapshot(f.printer, &s2);
        printer_resume(f.printer);
    }
    bool done = collector_wait(&f.col, 1, 3000);
    if (ok) {
        printer_get_snapshot(f.printer, &s3);
    }
    fixture_teardown(&f);

    MT_ASSERT(ok);
    MT_ASSERT_STATUS(st, PQ_OK);
    MT_ASSERT_EQ_INT(s1.state, PRINTER_STATE_PAUSED);
    MT_ASSERT(s1.has_job);
    MT_ASSERT_EQ_INT(s2.job.pages_printed, s1.job.pages_printed); /* aucune progression */
    MT_ASSERT(done);
    MT_ASSERT_EQ_INT(f.col.done[0].state, JOB_STATE_DONE);
    MT_ASSERT_EQ_INT(f.col.done[0].pages_printed, 8);
    MT_ASSERT_EQ_INT(s3.jobs_done, 1);
    MT_ASSERT_EQ_INT(s3.pages_printed, 8);
}

static void test_printer_stop_fails_current_job(void)
{
    printer_fixture_t f;
    bool ok = fixture_setup(&f, 10);
    push_job(f.queue, 1000, JOB_PRIORITY_NORMAL);
    pq_status_t st = ok ? printer_start(f.printer) : PQ_ERR_INVALID_STATE;
    time_sleep_ms(50);
    uint64_t t0 = time_now_ms();
    if (ok) {
        printer_request_stop(f.printer);
    }
    bool done = collector_wait(&f.col, 1, 2000);
    uint64_t dt = time_now_ms() - t0;
    printer_snapshot_t snap = {0};
    if (ok) {
        job_queue_close(f.queue);
        printer_join(f.printer);
        printer_get_snapshot(f.printer, &snap);
    }
    fixture_teardown(&f);

    MT_ASSERT(ok);
    MT_ASSERT_STATUS(st, PQ_OK);
    MT_ASSERT(done);
    MT_ASSERT(dt < 300);
    MT_ASSERT_EQ_INT(f.col.done[0].state, JOB_STATE_FAILED);
    MT_ASSERT_EQ_INT(snap.state, PRINTER_STATE_STOPPED);
    MT_ASSERT(!snap.has_job);
}

static void test_printer_exits_when_queue_closed(void)
{
    printer_fixture_t f;
    bool ok = fixture_setup(&f, 1);
    pq_status_t st = ok ? printer_start(f.printer) : PQ_ERR_INVALID_STATE;
    time_sleep_ms(20); /* l'imprimante est bloquée dans pop, file vide */
    uint64_t t0 = time_now_ms();
    pq_status_t join = PQ_ERR_INVALID_STATE;
    if (ok) {
        job_queue_close(f.queue);
        join = printer_join(f.printer); /* bloquerait si close n'avait pas de broadcast */
    }
    uint64_t dt = time_now_ms() - t0;
    fixture_teardown(&f);

    MT_ASSERT(ok);
    MT_ASSERT_STATUS(st, PQ_OK);
    MT_ASSERT_STATUS(join, PQ_OK);
    MT_ASSERT(dt < 300);
}

/* ========================================================================= */
/*  Client                                                                    */
/* ========================================================================= */

/** Fausse fonction de soumission : compte et vérifie, sans serveur. */
typedef struct fake_server {
    pthread_mutex_t lock;
    pq_status_t answer; /**< Ce que renvoie submit. */
    uint32_t calls;
    uint32_t bad_args;
    uint32_t by_priority[JOB_PRIORITY_COUNT];
    uint32_t min_pages, max_pages;
} fake_server_t;

static pq_status_t fake_submit(void *ctx, const char *owner, const char *title, uint32_t pages,
                               job_priority_t priority, job_id_t *out_id)
{
    fake_server_t *s = ctx;
    pthread_mutex_lock(&s->lock);
    s->calls++;
    if (owner == NULL || title == NULL || pages < s->min_pages || pages > s->max_pages ||
        (int)priority < 0 || (int)priority >= (int)JOB_PRIORITY_COUNT) {
        s->bad_args++;
    } else {
        s->by_priority[priority]++;
    }
    pq_status_t answer = s->answer;
    pthread_mutex_unlock(&s->lock);
    if (out_id != NULL) {
        *out_id = 42;
    }
    return answer;
}

static client_config_t client_cfg(uint32_t jobs, uint32_t min_delay, uint32_t max_delay)
{
    client_config_t cfg = {
        .id = 0,
        .name = "alice",
        .job_count = jobs,
        .min_delay_ms = min_delay,
        .max_delay_ms = max_delay,
        .min_pages = 1,
        .max_pages = 20,
        .high_priority_pct = 20,
        .low_priority_pct = 30,
        .seed = 1234,
    };
    return cfg;
}

static void fake_init(fake_server_t *s, pq_status_t answer)
{
    memset(s, 0, sizeof *s);
    pthread_mutex_init(&s->lock, NULL);
    s->answer = answer;
    s->min_pages = 1;
    s->max_pages = 20;
}

static void test_client_rejects_invalid_config(void)
{
    fake_server_t s;
    fake_init(&s, PQ_OK);
    client_config_t cfg = client_cfg(1, 10, 5); /* min_delay > max_delay */
    MT_ASSERT(client_create(&cfg, fake_submit, &s) == NULL);
    cfg = client_cfg(1, 0, 0);
    MT_ASSERT(client_create(&cfg, NULL, &s) == NULL);
    cfg.high_priority_pct = 80;
    cfg.low_priority_pct = 30;
    MT_ASSERT(client_create(&cfg, fake_submit, &s) == NULL);
    pthread_mutex_destroy(&s.lock);
}

static void test_client_submits_exact_count(void)
{
    fake_server_t s;
    fake_init(&s, PQ_OK);
    client_config_t cfg = client_cfg(200, 0, 0); /* délai nul : le timer Windows (~15 ms) ralentirait */
    client_t *c = client_create(&cfg, fake_submit, &s);
    MT_ASSERT(c != NULL);
    MT_ASSERT_STATUS(client_start(c), PQ_OK);
    MT_ASSERT_STATUS(client_join(c), PQ_OK);
    client_snapshot_t snap;
    client_get_snapshot(c, &snap);
    client_destroy(c);
    pthread_mutex_destroy(&s.lock);

    MT_ASSERT_EQ_INT(s.calls, 200);
    MT_ASSERT_EQ_INT(s.bad_args, 0);
    MT_ASSERT_EQ_INT(snap.submitted, 200);
    MT_ASSERT_EQ_INT(snap.rejected, 0);
    MT_ASSERT(!snap.running);
    MT_ASSERT_EQ_STR(snap.name, "alice");
    /* 20 % / 30 % / 50 % : sur 200 tirages, chaque classe est forcément représentée. */
    MT_ASSERT(s.by_priority[JOB_PRIORITY_HIGH] > 0);
    MT_ASSERT(s.by_priority[JOB_PRIORITY_NORMAL] > 0);
    MT_ASSERT(s.by_priority[JOB_PRIORITY_LOW] > 0);
}

static void test_client_stop_interrupts_wait(void)
{
    fake_server_t s;
    fake_init(&s, PQ_OK);
    client_config_t cfg = client_cfg(0, 10000, 10000); /* infini, 10 s entre deux jobs */
    client_t *c = client_create(&cfg, fake_submit, &s);
    MT_ASSERT(c != NULL);
    MT_ASSERT_STATUS(client_start(c), PQ_OK);
    MT_ASSERT(client_is_running(c)); /* vrai dès le retour de start */
    time_sleep_ms(30);
    uint64_t t0 = time_now_ms();
    client_request_stop(c);
    client_join(c);
    uint64_t dt = time_now_ms() - t0;
    bool running = client_is_running(c);
    client_destroy(c);
    pthread_mutex_destroy(&s.lock);

    MT_ASSERT(dt < 300); /* le délai de 10 s a bien été interrompu */
    MT_ASSERT_EQ_INT(s.calls, 0);
    MT_ASSERT(!running);
}

static void test_client_stops_when_server_closes(void)
{
    fake_server_t s;
    fake_init(&s, PQ_ERR_QUEUE_CLOSED);
    client_config_t cfg = client_cfg(0, 0, 0); /* infini : seul CLOSED peut l'arrêter */
    client_t *c = client_create(&cfg, fake_submit, &s);
    MT_ASSERT(c != NULL);
    MT_ASSERT_STATUS(client_start(c), PQ_OK);
    MT_ASSERT_STATUS(client_join(c), PQ_OK);
    client_snapshot_t snap;
    client_get_snapshot(c, &snap);
    client_destroy(c);
    pthread_mutex_destroy(&s.lock);

    MT_ASSERT_EQ_INT(s.calls, 1);
    MT_ASSERT_EQ_INT(snap.rejected, 1);
    MT_ASSERT_EQ_INT(snap.submitted, 0);
}

/* ========================================================================= */
/*  Intégration file + imprimantes + clients (sans server.c)                  */
/* ========================================================================= */

typedef struct queue_ctx {
    job_queue_t *queue;
} queue_ctx_t;

/** Vraie soumission dans une vraie file, avec attente illimitée (backpressure). */
static pq_status_t queue_submit(void *ctx, const char *owner, const char *title, uint32_t pages,
                                job_priority_t priority, job_id_t *out_id)
{
    queue_ctx_t *qc = ctx;
    job_t *job = job_create(owner, title, pages, priority);
    if (job == NULL) {
        return PQ_ERR_NO_MEMORY;
    }
    if (out_id != NULL) {
        *out_id = job->id; /* lu AVANT le push : après, le job ne nous appartient plus */
    }
    pq_status_t st = job_queue_push(qc->queue, job, PQ_WAIT_FOREVER);
    if (st != PQ_OK) {
        job_destroy(job);
    }
    return st;
}

static void test_clients_and_printers_together(void)
{
    enum { CLIENTS = 4, PRINTERS = 3, JOBS = 10 };
    job_queue_config_t qcfg = {.capacity = 3};
    job_queue_t *q = job_queue_create(&qcfg);
    stats_t *stats = stats_create();
    MT_ASSERT(q != NULL && stats != NULL);
    queue_ctx_t qctx = {.queue = q};

    collector_t col;
    collector_init(&col);
    printer_t *printers[PRINTERS];
    client_t *clients[CLIENTS];
    for (int i = 0; i < PRINTERS; ++i) {
        printer_config_t pc = {.id = i, .ms_per_page = 1};
        snprintf(pc.name, sizeof pc.name, "printer-%d", i + 1);
        printers[i] = printer_create(&pc, q, stats, collect_job, &col);
        MT_ASSERT(printers[i] != NULL);
        MT_ASSERT_STATUS(printer_start(printers[i]), PQ_OK);
    }
    for (int i = 0; i < CLIENTS; ++i) {
        client_config_t cc = client_cfg(JOBS, 0, 2);
        cc.id = i;
        cc.max_pages = 3;
        cc.seed = (uint64_t)i + 1;
        snprintf(cc.name, sizeof cc.name, "user-%d", i + 1);
        clients[i] = client_create(&cc, queue_submit, &qctx);
        MT_ASSERT(clients[i] != NULL);
        MT_ASSERT_STATUS(client_start(clients[i]), PQ_OK);
    }

    /* Ordre d'arrêt DRAIN : producteurs d'abord, puis fermeture, puis consommateurs. */
    for (int i = 0; i < CLIENTS; ++i) {
        client_join(clients[i]);
        client_destroy(clients[i]);
    }
    job_queue_close(q);
    for (int i = 0; i < PRINTERS; ++i) {
        printer_join(printers[i]);
        printer_destroy(printers[i]);
    }
    stats_snapshot_t s;
    stats_get_snapshot(stats, &s);
    size_t done = collector_count(&col);
    job_queue_destroy(q);
    stats_destroy(stats);
    collector_destroy(&col);

    MT_ASSERT_EQ_INT(done, CLIENTS * JOBS);
    MT_ASSERT(s.pages_printed >= (uint64_t)CLIENTS * JOBS); /* au moins 1 page par job */
}

/* ========================================================================= */

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("phase 3 : stats, imprimante, client");
    MT_RUN(test_stats_counts_and_averages);
    MT_RUN(test_printer_prints_in_priority_order);
    MT_RUN(test_printer_cancel_during_print);
    MT_RUN(test_printer_pause_freezes_progress);
    MT_RUN(test_printer_stop_fails_current_job);
    MT_RUN(test_printer_exits_when_queue_closed);
    MT_RUN(test_client_rejects_invalid_config);
    MT_RUN(test_client_submits_exact_count);
    MT_RUN(test_client_stop_interrupts_wait);
    MT_RUN(test_client_stops_when_server_closes);
    MT_RUN(test_clients_and_printers_together);

    log_shutdown();
    return MT_SUMMARY();
}
