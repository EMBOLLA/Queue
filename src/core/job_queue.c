/**
 * @file job_queue.c
 * @brief File bornée à priorités, thread-safe (phase 2).
 *
 * Organisation du fichier :
 *  1. structures internes ;
 *  2. helpers FIFO (listes intrusives, aucune allocation) ;
 *  3. helpers « _locked » (supposent q->lock détenu) : aging, quota, invariants ;
 *  4. API publique.
 *
 * Règles suivies partout (et à montrer à l'exposé) :
 *  - toute attente sur une condition est dans un `while` qui re-teste le
 *    prédicat : réveils intempestifs (spurious wakeups) et « vol » du job par
 *    un autre consommateur entre le signal et la reprise du verrou ;
 *  - l'état partagé (size, closed, fifos) n'est modifié QUE sous le verrou,
 *    et le signal est émis après la modification : pas de réveil perdu ;
 *  - close() fait un broadcast sur les DEUX conditions : tous les threads
 *    bloqués se réveillent et constatent la fermeture ;
 *  - pthread_cond_timedwait renvoie ETIMEDOUT (pas -1/errno) : on teste son
 *    code de retour, puis on re-teste le prédicat (le job a pu arriver pile
 *    au moment du timeout).
 */
#include "core/job_queue.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "util/log.h"
#include "util/time_utils.h"

/* ========================================================================= */
/*  1. Structures internes                                                    */
/* ========================================================================= */

/** Une FIFO intrusive (liste simplement chaînée via job->next). */
typedef struct job_fifo {
    job_t *head;   /**< Prochain job à servir (NULL si vide). */
    job_t *tail;   /**< Dernier inséré (NULL si vide). */
    size_t length; /**< Nombre d'éléments. */
} job_fifo_t;

/** Représentation interne (opaque pour les autres modules). */
struct job_queue {
    pthread_mutex_t lock;     /**< Protège tous les champs ci-dessous. */
    pthread_cond_t not_empty; /**< Attendue par les consommateurs (pop). */
    pthread_cond_t not_full;  /**< Attendue par les producteurs (push). */

    job_fifo_t fifos[JOB_PRIORITY_COUNT]; /**< fifos[JOB_PRIORITY_HIGH] servie en premier. */
    size_t size;                          /**< Total des 3 FIFO (invariant I1). */
    bool closed;                          /**< Fermée (invariant I4). */
    uint64_t promotions;                  /**< Compteur de promotions par aging. */

    /* Configuration, immuable après create : lisible sans verrou. */
    size_t capacity;
    uint32_t per_owner_quota;
    uint32_t aging_threshold_ms;
};

/* ========================================================================= */
/*  2. Helpers FIFO (aucun verrou ici : l'appelant détient q->lock)           */
/* ========================================================================= */

/** Ajoute `job` en queue de FIFO. O(1). */
static void fifo_push_back(job_fifo_t *f, job_t *job)
{
    job->next = NULL;
    if (f->tail == NULL) {
        f->head = job;
    } else {
        f->tail->next = job;
    }
    f->tail = job;
    f->length++;
}

/** Retire et renvoie la tête (NULL si vide). Le job rendu est détaché (next == NULL). O(1). */
static job_t *fifo_pop_front(job_fifo_t *f)
{
    job_t *job = f->head;
    if (job == NULL) {
        return NULL;
    }
    f->head = job->next;
    if (f->head == NULL) {
        f->tail = NULL;
    }
    f->length--;
    job->next = NULL;
    return job;
}

/**
 * Détache `job` de la FIFO, sachant que `prev` est son prédécesseur (NULL si
 * c'est la tête). Rend le successeur, pour poursuivre un parcours. O(1).
 */
static job_t *fifo_unlink(job_fifo_t *f, job_t *prev, job_t *job)
{
    job_t *next = job->next;
    if (prev == NULL) {
        f->head = next;
    } else {
        prev->next = next;
    }
    if (f->tail == job) {
        f->tail = prev;
    }
    f->length--;
    job->next = NULL;
    return next;
}

/** Retire le job d'identifiant `id` s'il est présent (NULL sinon). O(n). */
static job_t *fifo_remove_id(job_fifo_t *f, job_id_t id)
{
    job_t *prev = NULL;
    for (job_t *cur = f->head; cur != NULL; prev = cur, cur = cur->next) {
        if (cur->id == id) {
            fifo_unlink(f, prev, cur);
            return cur;
        }
    }
    return NULL;
}

/* ========================================================================= */
/*  3. Helpers « _locked » : supposent q->lock détenu                         */
/* ========================================================================= */

#ifdef PQ_DEBUG
/**
 * Vérifie les invariants I1 à I3 (voir job_queue.h). Uniquement en debug :
 * coût O(n), mais attrape une corruption au plus près de sa cause plutôt
 * que trois appels plus tard dans un autre thread.
 */
static void check_invariants_locked(const job_queue_t *q)
{
    size_t total = 0;
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        const job_fifo_t *f = &q->fifos[p];
        size_t n = 0;
        const job_t *last = NULL;
        for (const job_t *j = f->head; j != NULL; j = j->next) {
            if (j->state != JOB_STATE_QUEUED) {
                PQ_PANIC("invariant I3 violé : job en file dont l'état n'est pas QUEUED");
            }
            if ((int)j->priority != p) {
                PQ_PANIC("invariant I3 violé : priorité différente de l'indice de la FIFO");
            }
            last = j;
            n++;
        }
        if (n != f->length || last != f->tail) {
            PQ_PANIC("FIFO corrompue : longueur ou queue incohérente");
        }
        total += n;
    }
    if (total != q->size) {
        PQ_PANIC("invariant I1 violé : size != somme des FIFO");
    }
    if (q->size > q->capacity) {
        PQ_PANIC("invariant I2 violé : size > capacity");
    }
}
#define CHECK_INVARIANTS(q) check_invariants_locked(q)
#else
#define CHECK_INVARIANTS(q) ((void)0)
#endif

/**
 * Anti-famine. Priorité effective = initial_priority - floor(attente / seuil),
 * bornée à HIGH. `enqueued_at_ms` n'est jamais modifié : la formule est sans
 * état, un job qui a attendu 2 seuils saute directement 2 niveaux.
 * Coût O(n) par pop, n <= capacité : négligeable à notre échelle.
 */
static void apply_aging_locked(job_queue_t *q, uint64_t now_ms)
{
    if (q->aging_threshold_ms == 0) {
        return;
    }
    /* HIGH ne peut pas monter : on ne parcourt que NORMAL puis LOW. Un job
     * déplacé de LOW vers NORMAL n'est pas re-traité : sa cible est déjà finale. */
    for (int p = JOB_PRIORITY_NORMAL; p < JOB_PRIORITY_COUNT; ++p) {
        job_fifo_t *f = &q->fifos[p];
        job_t *prev = NULL;
        job_t *cur = f->head;
        while (cur != NULL) {
            uint64_t waited = now_ms > cur->enqueued_at_ms ? now_ms - cur->enqueued_at_ms : 0;
            uint64_t levels = waited / q->aging_threshold_ms;
            uint64_t initial = (uint64_t)cur->initial_priority;
            int target = levels >= initial ? (int)JOB_PRIORITY_HIGH : (int)(initial - levels);
            if (target < p) {
                job_t *job = cur;
                cur = fifo_unlink(f, prev, job); /* prev ne bouge pas */
                job->priority = (job_priority_t)target;
                fifo_push_back(&q->fifos[target], job);
                q->promotions++;
                LOG_DEBUG("aging : job #%" PRIu64 " promu %s -> %s après %" PRIu64 " ms d'attente",
                          job->id, job_priority_str((job_priority_t)p),
                          job_priority_str(job->priority), waited);
            } else {
                prev = cur;
                cur = cur->next;
            }
        }
    }
}

/** Nombre de jobs de `owner` présents dans les 3 FIFO. O(n). */
static size_t count_owner_locked(const job_queue_t *q, const char *owner)
{
    size_t n = 0;
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        for (const job_t *j = q->fifos[p].head; j != NULL; j = j->next) {
            if (strcmp(j->owner, owner) == 0) {
                n++;
            }
        }
    }
    return n;
}

static bool quota_exceeded_locked(const job_queue_t *q, const char *owner)
{
    return q->per_owner_quota != 0 && count_owner_locked(q, owner) >= q->per_owner_quota;
}

/**
 * Attend une place libre (ou la fermeture), selon `timeout_ms`.
 * @return true si on peut insérer (place libre ET file ouverte), false sinon :
 *         l'appelant distingue ensuite fermée / pleine / expirée.
 */
static bool wait_not_full_locked(job_queue_t *q, uint32_t timeout_ms)
{
    if (timeout_ms == PQ_WAIT_FOREVER) {
        while (q->size >= q->capacity && !q->closed) {
            PQ_PTHREAD_CHECK(pthread_cond_wait(&q->not_full, &q->lock));
        }
    } else if (timeout_ms > 0) {
        /* Échéance calculée UNE fois : les réveils intempestifs ne
         * rallongent pas l'attente totale. */
        struct timespec deadline;
        time_deadline_from_now(&deadline, timeout_ms);
        while (q->size >= q->capacity && !q->closed) {
            int rc = pthread_cond_timedwait(&q->not_full, &q->lock, &deadline);
            if (rc == ETIMEDOUT) {
                break; /* le prédicat est re-testé par l'appelant */
            }
            if (rc != 0) {
                PQ_PANIC("pthread_cond_timedwait a échoué");
            }
        }
    }
    /* timeout_ms == 0 : essai non bloquant, aucune attente. */
    return !q->closed && q->size < q->capacity;
}

/** Retire le prochain job à servir (FIFO de plus haute priorité non vide). */
static job_t *take_next_locked(job_queue_t *q)
{
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        job_t *job = fifo_pop_front(&q->fifos[p]);
        if (job != NULL) {
            q->size--;
            return job;
        }
    }
    return NULL;
}

/* ========================================================================= */
/*  4. API publique                                                           */
/* ========================================================================= */

job_queue_t *job_queue_create(const job_queue_config_t *config)
{
    if (config == NULL || config->capacity == 0) {
        return NULL;
    }
    job_queue_t *q = calloc(1, sizeof *q);
    if (q == NULL) {
        LOG_ERROR("job_queue_create : mémoire insuffisante");
        return NULL;
    }
    q->capacity = config->capacity;
    q->per_owner_quota = config->per_owner_quota;
    q->aging_threshold_ms = config->aging_threshold_ms;

    /* Initialisation en cascade : en cas d'échec, on défait exactement ce qui
     * a réussi (détruire un objet pthread jamais initialisé = UB). */
    if (pthread_mutex_init(&q->lock, NULL) != 0) {
        goto fail_free;
    }
    if (pthread_cond_init(&q->not_empty, NULL) != 0) {
        goto fail_mutex;
    }
    if (pthread_cond_init(&q->not_full, NULL) != 0) {
        goto fail_not_empty;
    }
    LOG_DEBUG("file créée : capacité %zu, quota %u, aging %u ms", q->capacity, q->per_owner_quota,
              q->aging_threshold_ms);
    return q;

fail_not_empty:
    pthread_cond_destroy(&q->not_empty);
fail_mutex:
    pthread_mutex_destroy(&q->lock);
fail_free:
    LOG_ERROR("job_queue_create : échec d'initialisation pthread");
    free(q);
    return NULL;
}

void job_queue_destroy(job_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }
    /* Précondition : plus aucun thread n'utilise la file. Pas de verrou ici :
     * le prendre ne protégerait de rien et masquerait un bug d'ordre d'arrêt. */
    size_t freed = 0;
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        job_t *job;
        while ((job = fifo_pop_front(&queue->fifos[p])) != NULL) {
            job_destroy(job);
            freed++;
        }
    }
    if (freed > 0) {
        LOG_DEBUG("file détruite : %zu job(s) restant(s) libéré(s)", freed);
    }
    pthread_cond_destroy(&queue->not_full);
    pthread_cond_destroy(&queue->not_empty);
    pthread_mutex_destroy(&queue->lock);
    free(queue);
}

pq_status_t job_queue_push(job_queue_t *queue, job_t *job, uint32_t timeout_ms)
{
    if (queue == NULL || job == NULL || job->next != NULL || (int)job->priority < 0 ||
        (int)job->priority >= (int)JOB_PRIORITY_COUNT) {
        return PQ_ERR_INVALID_ARG;
    }

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));

    /* Le quota est une politique de REFUS, pas de backpressure : inutile de
     * faire attendre un producteur qui sera refusé de toute façon. */
    pq_status_t status = PQ_OK;
    if (queue->closed) {
        status = PQ_ERR_QUEUE_CLOSED;
    } else if (quota_exceeded_locked(queue, job->owner)) {
        status = PQ_ERR_QUOTA_EXCEEDED;
    } else if (!wait_not_full_locked(queue, timeout_ms)) {
        if (queue->closed) {
            status = PQ_ERR_QUEUE_CLOSED;
        } else {
            status = timeout_ms == 0 ? PQ_ERR_QUEUE_FULL : PQ_ERR_TIMEOUT;
        }
    } else if (quota_exceeded_locked(queue, job->owner)) {
        /* Re-test : pendant l'attente, un autre thread du même utilisateur
         * (ex. plusieurs soumissions GUI) a pu prendre les places du quota. */
        status = PQ_ERR_QUOTA_EXCEEDED;
    }

    if (status == PQ_OK) {
        job->state = JOB_STATE_QUEUED;
        job->enqueued_at_ms = time_now_ms();
        fifo_push_back(&queue->fifos[job->priority], job);
        queue->size++;
        CHECK_INVARIANTS(queue);
        /* signal (et non broadcast) : un seul job ajouté, un seul consommateur utile. */
        PQ_PTHREAD_CHECK(pthread_cond_signal(&queue->not_empty));
        LOG_TRACE("push job #%" PRIu64 " (%s) : %zu/%zu", job->id,
                  job_priority_str(job->priority), queue->size, queue->capacity);
    }

    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return status;
}

pq_status_t job_queue_pop(job_queue_t *queue, job_t **out_job, job_queue_handoff_fn handoff,
                          void *user_data)
{
    if (queue == NULL || out_job == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    *out_job = NULL;

    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));

    while (queue->size == 0 && !queue->closed) { /* WHILE, jamais IF */
        PQ_PTHREAD_CHECK(pthread_cond_wait(&queue->not_empty, &queue->lock));
    }

    if (queue->size == 0) { /* donc fermée ET vide : fin pour ce consommateur */
        PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
        return PQ_ERR_QUEUE_CLOSED;
    }

    apply_aging_locked(queue, time_now_ms());
    job_t *job = take_next_locked(queue);
    if (job == NULL) {
        PQ_PANIC("size > 0 mais toutes les FIFO sont vides"); /* invariant I1 */
    }
    CHECK_INVARIANTS(queue);

    /* Transfert de propriété SOUS le verrou de la file : à aucun instant le
     * job n'est invisible pour server_cancel_job (voir job_queue_handoff_fn). */
    if (handoff != NULL) {
        handoff(job, user_data);
    }
    *out_job = job;

    PQ_PTHREAD_CHECK(pthread_cond_signal(&queue->not_full));
    LOG_TRACE("pop job #%" PRIu64 " (%s) : %zu/%zu", job->id, job_priority_str(job->priority),
              queue->size, queue->capacity);
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return PQ_OK;
}

pq_status_t job_queue_remove(job_queue_t *queue, job_id_t id, job_t **out_job)
{
    if (queue == NULL || out_job == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    pq_status_t status = job_queue_remove_locked(queue, id, out_job);
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return status;
}

pq_status_t job_queue_remove_locked(job_queue_t *queue, job_id_t id, job_t **out_job)
{
    if (queue == NULL || out_job == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    *out_job = NULL;
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        job_t *job = fifo_remove_id(&queue->fifos[p], id);
        if (job != NULL) {
            queue->size--;
            CHECK_INVARIANTS(queue);
            PQ_PTHREAD_CHECK(pthread_cond_signal(&queue->not_full));
            *out_job = job;
            LOG_TRACE("remove job #%" PRIu64 " : %zu/%zu", id, queue->size, queue->capacity);
            return PQ_OK;
        }
    }
    return PQ_ERR_NOT_FOUND;
}

void job_queue_close(job_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    bool was_open = !queue->closed;
    queue->closed = true;
    /* BROADCAST sur les deux conditions : TOUS les producteurs et TOUS les
     * consommateurs bloqués doivent constater la fermeture. Un simple signal
     * n'en réveillerait qu'un ; les autres resteraient bloqués et le
     * pthread_join du serveur ne reviendrait jamais. */
    PQ_PTHREAD_CHECK(pthread_cond_broadcast(&queue->not_empty));
    PQ_PTHREAD_CHECK(pthread_cond_broadcast(&queue->not_full));
    size_t remaining = queue->size;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    if (was_open) {
        LOG_DEBUG("file fermée (%zu job(s) restant(s))", remaining);
    }
}

bool job_queue_is_closed(job_queue_t *queue)
{
    if (queue == NULL) {
        return true;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    bool closed = queue->closed;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return closed;
}

job_t *job_queue_take_all(job_queue_t *queue)
{
    if (queue == NULL) {
        return NULL;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    /* Concaténation HIGH -> NORMAL -> LOW en O(1) par FIFO, grâce aux pointeurs tail. */
    job_t *head = NULL;
    job_t *tail = NULL;
    for (int p = 0; p < JOB_PRIORITY_COUNT; ++p) {
        job_fifo_t *f = &queue->fifos[p];
        if (f->head == NULL) {
            continue;
        }
        if (tail == NULL) {
            head = f->head;
        } else {
            tail->next = f->head;
        }
        tail = f->tail;
        *f = (job_fifo_t){0};
    }
    size_t taken = queue->size;
    queue->size = 0;
    CHECK_INVARIANTS(queue);
    PQ_PTHREAD_CHECK(pthread_cond_broadcast(&queue->not_full));
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    LOG_DEBUG("take_all : %zu job(s) retiré(s)", taken);
    return head;
}

size_t job_queue_size(job_queue_t *queue)
{
    if (queue == NULL) {
        return 0;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    size_t n = queue->size;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return n;
}

size_t job_queue_capacity(const job_queue_t *queue)
{
    return queue != NULL ? queue->capacity : 0; /* immuable : pas de verrou */
}

uint64_t job_queue_promotion_count(job_queue_t *queue)
{
    if (queue == NULL) {
        return 0;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    uint64_t n = queue->promotions;
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return n;
}

size_t job_queue_count_by_owner(job_queue_t *queue, const char *owner)
{
    if (queue == NULL || owner == NULL) {
        return 0;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    size_t n = count_owner_locked(queue, owner);
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return n;
}

size_t job_queue_snapshot(job_queue_t *queue, job_snapshot_t *out, size_t max)
{
    if (queue == NULL || out == NULL || max == 0) {
        return 0;
    }
    /* Lecture pure : on n'applique pas l'aging ici (un snapshot ne doit pas
     * modifier l'état). L'ordre affiché est donc celui d'avant le prochain
     * recalcul d'aging, au pop suivant. */
    size_t n = 0;
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    for (int p = 0; p < JOB_PRIORITY_COUNT && n < max; ++p) {
        for (const job_t *j = queue->fifos[p].head; j != NULL && n < max; j = j->next) {
            job_to_snapshot(j, &out[n++]);
        }
    }
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return n;
}

pq_status_t job_queue_with_lock(job_queue_t *queue, pq_status_t (*fn)(void *ctx), void *ctx)
{
    if (queue == NULL || fn == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
    PQ_PTHREAD_CHECK(pthread_mutex_lock(&queue->lock));
    pq_status_t status = fn(ctx);
    PQ_PTHREAD_CHECK(pthread_mutex_unlock(&queue->lock));
    return status;
}
