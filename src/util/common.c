/**
 * @file common.c
 * @brief Implémentation des utilitaires transverses (fournie, infra).
 */
#include "util/common.h"

#include <stdlib.h>
#include <string.h>

#include "util/log.h"

/* L'ordre DOIT suivre l'énumération pq_status_t. */
static const char *const STATUS_STRINGS[PQ_STATUS_COUNT] = {
    [PQ_OK]                  = "OK",
    [PQ_ERR_INVALID_ARG]     = "argument invalide",
    [PQ_ERR_NO_MEMORY]       = "mémoire insuffisante",
    [PQ_ERR_QUEUE_FULL]      = "file pleine",
    [PQ_ERR_QUEUE_CLOSED]    = "file fermée",
    [PQ_ERR_TIMEOUT]         = "délai expiré",
    [PQ_ERR_NOT_FOUND]       = "introuvable",
    [PQ_ERR_INVALID_STATE]   = "état invalide",
    [PQ_ERR_QUOTA_EXCEEDED]  = "quota utilisateur atteint",
    [PQ_ERR_LIMIT_REACHED]   = "limite atteinte",
    [PQ_ERR_THREAD]          = "erreur pthread",
    [PQ_ERR_IO]              = "erreur d'entrée/sortie",
    [PQ_ERR_NOT_IMPLEMENTED] = "non implémenté",
};

const char *pq_status_str(pq_status_t status)
{
    if ((int)status < 0 || status >= PQ_STATUS_COUNT || STATUS_STRINGS[status] == NULL) {
        return "statut inconnu";
    }
    return STATUS_STRINGS[status];
}

void pq_panic(const char *file, int line, const char *func, const char *message)
{
    log_write(LOG_LEVEL_FATAL, file, line, func, "PANIC : %s", message);
    log_flush();
    abort();
}

bool pq_strlcpy(char *dst, size_t size, const char *src)
{
    if (dst == NULL || size == 0) {
        return false;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return true;
    }
    size_t len = strlen(src);
    size_t n = len < size - 1 ? len : size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n == len;
}
