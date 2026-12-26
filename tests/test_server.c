/**
 * @file test_server.c
 * @brief Tests d'intégration : serveur complet (imprimantes + clients + file + stats).
 *
 * Paramètres accélérés (pages de 2 ms, délais courts) pour que la suite
 * tourne en quelques secondes.
 */
#include <pthread.h>
#include <stdlib.h>

#include "core/server.h"
#include "minitest.h"
#include "util/config.h"
#include "util/log.h"
#include "util/time_utils.h"

static pq_config_t fast_config(size_t printers, size_t clients, uint32_t jobs)
{
    pq_config_t cfg;
    config_set_defaults(&cfg);
    cfg.headless = true;
    cfg.printer_count = printers;
    cfg.client_count = clients;
    cfg.jobs_per_client = jobs;
    cfg.ms_per_page = 2;
    cfg.min_pages = 1;
    cfg.max_pages = 5;
    cfg.client_min_delay_ms = 0;
    cfg.client_max_delay_ms = 5;
    cfg.queue_capacity = 4;
    cfg.seed = 7;
    cfg.log_file[0] = '\0';
    return cfg;
}

/** Fin naturelle : tout ce qui est soumis est imprimé, rien n'est perdu. */
static void test_all_submitted_jobs_are_printed(void)
{
    pq_config_t cfg = fast_config(3, 4, 10);
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);
    MT_ASSERT_EQ_INT(server_get_phase(s), SERVER_PHASE_RUNNING);
    pq_status_t idle = server_wait_idle(s, 20000);
    MT_ASSERT_STATUS(server_stop(s, PQ_SHUTDOWN_DRAIN), PQ_OK);
    MT_ASSERT_STATUS(idle, PQ_OK);
    MT_ASSERT_EQ_INT(server_get_phase(s), SERVER_PHASE_STOPPED);

    server_snapshot_t *snap = server_snapshot_alloc();
    MT_ASSERT(snap != NULL);
    server_get_snapshot(s, snap);
    MT_ASSERT_EQ_INT(snap->stats.jobs_submitted, 40);
    MT_ASSERT_EQ_INT(snap->stats.jobs_rejected, 0);
    MT_ASSERT_EQ_INT(snap->stats.jobs_completed, 40);
    MT_ASSERT_EQ_INT(snap->queued_count, 0);
    MT_ASSERT(snap->stats.queue_peak <= cfg.queue_capacity);
    server_snapshot_free(snap);
    server_destroy(s);
}

/** Soumission non bloquante (cas GUI) sur file pleine -> refus immédiat. */
static void test_nonblocking_submit_on_full_queue(void)
{
    pq_config_t cfg = fast_config(1, 0, 0);
    cfg.queue_capacity = 1;
    cfg.ms_per_page = 50;
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);
    server_pause_printer(s, 0); /* plus personne ne consomme */

    job_id_t id = 0;
    pq_status_t first = server_submit(s, "gui", "a.pdf", 3, JOB_PRIORITY_NORMAL, 0, &id);
    /* Selon le timing, l'imprimante a pu prendre le 1er job avant la pause : on remplit. */
    pq_status_t st = PQ_OK;
    uint64_t t0 = time_now_ms();
    for (int i = 0; i < 3 && st == PQ_OK; ++i) {
        st = server_submit(s, "gui", "b.pdf", 3, JOB_PRIORITY_NORMAL, 0, NULL);
    }
    uint64_t dt = time_now_ms() - t0;
    server_stop(s, PQ_SHUTDOWN_ABORT);
    server_destroy(s);

    MT_ASSERT_STATUS(first, PQ_OK);
    MT_ASSERT(id != JOB_ID_INVALID);
    MT_ASSERT_STATUS(st, PQ_ERR_QUEUE_FULL);
    MT_ASSERT(dt < 50); /* non bloquant */
}

/** Annulation d'un job encore en file. */
static void test_cancel_queued_job(void)
{
    pq_config_t cfg = fast_config(1, 0, 0);
    cfg.queue_capacity = 8;
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);
    server_pause_printer(s, 0);
    time_sleep_ms(20);

    job_id_t a = 0, b = 0;
    server_submit(s, "gui", "a.pdf", 1, JOB_PRIORITY_NORMAL, 0, &a);
    server_submit(s, "gui", "b.pdf", 1, JOB_PRIORITY_NORMAL, 0, &b);
    pq_status_t cancel = server_cancel_job(s, b);
    pq_status_t again = server_cancel_job(s, b);

    server_resume_printer(s, 0);
    server_wait_idle(s, 5000);
    server_stop(s, PQ_SHUTDOWN_DRAIN);

    server_snapshot_t *snap = server_snapshot_alloc();
    MT_ASSERT(snap != NULL);
    server_get_snapshot(s, snap);
    uint64_t cancelled = snap->stats.jobs_cancelled;
    uint64_t completed = snap->stats.jobs_completed;
    server_snapshot_free(snap);
    server_destroy(s);

    MT_ASSERT_STATUS(cancel, PQ_OK);
    MT_ASSERT_STATUS(again, PQ_ERR_NOT_FOUND);
    MT_ASSERT_EQ_INT(cancelled, 1);
    MT_ASSERT_EQ_INT(completed, 1);
}

/** Annulation d'un job PENDANT son impression : l'imprimante s'arrête entre deux pages. */
static void test_cancel_printing_job(void)
{
    pq_config_t cfg = fast_config(1, 0, 0);
    cfg.ms_per_page = 20;
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);

    job_id_t id = 0;
    MT_ASSERT_STATUS(server_submit(s, "gui", "long.pdf", 200, JOB_PRIORITY_HIGH, 0, &id), PQ_OK);
    time_sleep_ms(100); /* ~5 pages imprimées */
    uint64_t t0 = time_now_ms();
    pq_status_t cancel = server_cancel_job(s, id);
    pq_status_t idle = server_wait_idle(s, 2000);
    uint64_t dt = time_now_ms() - t0;
    server_stop(s, PQ_SHUTDOWN_DRAIN);

    server_snapshot_t *snap = server_snapshot_alloc();
    MT_ASSERT(snap != NULL);
    server_get_snapshot(s, snap);
    job_snapshot_t last = snap->history[0];
    size_t history = snap->history_count;
    server_snapshot_free(snap);
    server_destroy(s);

    MT_ASSERT_STATUS(cancel, PQ_OK);
    MT_ASSERT_STATUS(idle, PQ_OK);
    MT_ASSERT(dt < 500); /* annulation réactive (attente interruptible) */
    MT_ASSERT_EQ_INT(history, 1);
    MT_ASSERT_EQ_INT(last.id, id);
    MT_ASSERT_EQ_INT(last.state, JOB_STATE_CANCELLED);
    MT_ASSERT(last.pages_printed > 0 && last.pages_printed < 200);
}

/** Arrêt ABORT avec une file pleine et des clients bloqués : doit terminer vite. */
static void test_abort_shutdown_does_not_hang(void)
{
    pq_config_t cfg = fast_config(2, 6, 0); /* clients infinis */
    cfg.ms_per_page = 30;
    cfg.max_pages = 50;
    cfg.queue_capacity = 2;
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);
    time_sleep_ms(200);
    uint64_t t0 = time_now_ms();
    MT_ASSERT_STATUS(server_stop(s, PQ_SHUTDOWN_ABORT), PQ_OK);
    uint64_t dt = time_now_ms() - t0;
    MT_ASSERT_EQ_INT(server_get_phase(s), SERVER_PHASE_STOPPED);
    server_destroy(s);
    MT_ASSERT(dt < 1000);
}

/** Une imprimante ajoutée à chaud sert la même file, en parallèle de la première. */
static void test_added_printer_takes_waiting_job(void)
{
    pq_config_t cfg = fast_config(1, 0, 0);
    cfg.ms_per_page = 20;
    print_server_t *s = server_create(&cfg);
    MT_ASSERT(s != NULL);
    pq_status_t too_early = server_add_printer(s, 0, NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);

    job_id_t slow = 0, waiting = 0;
    server_submit(s, "gui", "long.pdf", 500, JOB_PRIORITY_NORMAL, 0, &slow);
    time_sleep_ms(50); /* printer-1 est occupée pour 10 s */
    server_submit(s, "gui", "court.pdf", 2, JOB_PRIORITY_NORMAL, 0, &waiting);
    time_sleep_ms(50);

    server_snapshot_t *snap = server_snapshot_alloc();
    MT_ASSERT(snap != NULL);
    server_get_snapshot(s, snap);
    size_t queued_before = snap->queued_count;

    size_t index = 0;
    pq_status_t add = server_add_printer(s, 5, &index);
    uint64_t end = time_now_ms() + 2000;
    do {
        time_sleep_ms(10);
        server_get_snapshot(s, snap);
    } while (snap->history_count == 0 && time_now_ms() < end);
    size_t printers = snap->printer_count;
    uint32_t speed = snap->printers[1].ms_per_page;
    size_t done = snap->history_count;
    job_snapshot_t first = snap->history[0];
    bool slow_still_printing = snap->printers[0].has_job && snap->printers[0].job.id == slow;

    server_stop(s, PQ_SHUTDOWN_ABORT);
    pq_status_t too_late = server_add_printer(s, 0, NULL);
    server_snapshot_free(snap);
    server_destroy(s);

    MT_ASSERT_STATUS(too_early, PQ_ERR_INVALID_STATE);
    MT_ASSERT_STATUS(too_late, PQ_ERR_INVALID_STATE);
    MT_ASSERT_EQ_INT(queued_before, 1);
    MT_ASSERT_STATUS(add, PQ_OK);
    MT_ASSERT_EQ_INT(index, 1);
    MT_ASSERT_EQ_INT(printers, 2);
    MT_ASSERT_EQ_INT(speed, 5);
    MT_ASSERT_EQ_INT(done, 1);
    MT_ASSERT_EQ_INT(first.id, waiting);
    MT_ASSERT_EQ_INT(first.printer_id, 1); /* imprimé par la nouvelle */
    MT_ASSERT(slow_still_printing);        /* sans attendre la première */
}

static void *add_until_full(void *arg)
{
    print_server_t *s = arg;
    while (server_add_printer(s, 1, NULL) == PQ_OK) {
        time_sleep_ms(1);
    }
    return NULL;
}

/**
 * Deux threads ajoutent des imprimantes pendant que le thread principal annule
 * des jobs et lit l'état. Aucun job ne doit être perdu : soumis = terminés +
 * annulés + en échec. À lancer aussi sous TSan.
 */
static void test_add_printers_under_load(void)
{
    pq_config_t cfg = fast_config(1, 6, 0); /* clients infinis */
    cfg.ms_per_page = 1;
    print_server_t *s = server_create(&cfg);
    server_snapshot_t *snap = server_snapshot_alloc();
    MT_ASSERT(s != NULL && snap != NULL);
    MT_ASSERT_STATUS(server_start(s), PQ_OK);

    pthread_t adders[2];
    for (int i = 0; i < 2; ++i) {
        MT_ASSERT(pthread_create(&adders[i], NULL, add_until_full, s) == 0);
    }
    for (int round = 0; round < 60; ++round) {
        server_get_snapshot(s, snap);
        if (snap->queued_count > 0) {
            server_cancel_job(s, snap->queued[0].id);
        }
        time_sleep_ms(2);
    }
    for (int i = 0; i < 2; ++i) {
        pthread_join(adders[i], NULL);
    }
    pq_status_t full = server_add_printer(s, 1, NULL);
    MT_ASSERT_STATUS(server_stop(s, PQ_SHUTDOWN_DRAIN), PQ_OK);
    server_get_snapshot(s, snap);
    size_t printers = snap->printer_count;
    stats_snapshot_t st = snap->stats;
    server_snapshot_free(snap);
    server_destroy(s);

    MT_ASSERT_STATUS(full, PQ_ERR_LIMIT_REACHED);
    MT_ASSERT_EQ_INT(printers, PQ_MAX_PRINTERS);
    MT_ASSERT(st.jobs_submitted > 0);
    MT_ASSERT_EQ_INT(st.jobs_completed + st.jobs_cancelled + st.jobs_failed, st.jobs_submitted);
}

int main(void)
{
    log_init(LOG_LEVEL_WARN);
    log_set_thread_name("test");

    MT_SUITE("core/server (intégration)");
    MT_RUN(test_all_submitted_jobs_are_printed);
    MT_RUN(test_nonblocking_submit_on_full_queue);
    MT_RUN(test_cancel_queued_job);
    MT_RUN(test_cancel_printing_job);
    MT_RUN(test_abort_shutdown_does_not_hang);
    MT_RUN(test_added_printer_takes_waiting_job);
    MT_RUN(test_add_printers_under_load);

    log_shutdown();
    return MT_SUMMARY();
}
