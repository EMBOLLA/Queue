/**
 * @file config.c
 * @brief Valeurs par défaut et parsing getopt_long (fourni, infra).
 */
#include "util/config.h"

#include <errno.h>
#include <getopt.h>
#include <stdlib.h>
#include <string.h>

#include "util/time_utils.h"

/* Identifiants des options longues sans équivalent court. */
enum {
    OPT_CAPACITY = 1000,
    OPT_QUOTA,
    OPT_AGING,
    OPT_SUBMIT_TIMEOUT,
    OPT_SHUTDOWN,
    OPT_PAGE_MS,
    OPT_MIN_PAGES,
    OPT_MAX_PAGES,
    OPT_MIN_DELAY,
    OPT_MAX_DELAY,
    OPT_HIGH_PCT,
    OPT_LOW_PCT,
    OPT_SEED,
    OPT_DURATION,
    OPT_LOG_FILE,
    OPT_NO_LOG_FILE,
    OPT_NO_COLOR,
};

void config_set_defaults(pq_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof *cfg);
    cfg->queue_capacity = 16;
    cfg->per_user_quota = 0;
    cfg->aging_threshold_ms = 5000;
    cfg->submit_timeout_ms = PQ_WAIT_FOREVER;
    cfg->shutdown_mode = PQ_SHUTDOWN_DRAIN;

    cfg->printer_count = 3;
    cfg->ms_per_page = 150;

    cfg->client_count = 4;
    cfg->jobs_per_client = 8;
    cfg->client_min_delay_ms = 200;
    cfg->client_max_delay_ms = 1500;
    cfg->min_pages = 1;
    cfg->max_pages = 20;
    cfg->high_priority_pct = 15;
    cfg->low_priority_pct = 25;
    cfg->seed = 0;

    cfg->headless = false;
    cfg->duration_s = 0;

    cfg->log_level = LOG_LEVEL_INFO;
    cfg->log_colors = true;
    pq_strlcpy(cfg->log_file, sizeof cfg->log_file, "logs/printq.log");
}

/** strtoull strict : refuse vide, signe, caractères résiduels et dépassement. */
static bool parse_u64(const char *text, uint64_t max, uint64_t *out)
{
    if (text == NULL || *text == '\0' || *text == '-' || *text == '+') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || v > max) {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

static bool parse_u32(const char *text, uint32_t *out)
{
    uint64_t v;
    if (!parse_u64(text, UINT32_MAX, &v)) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static bool parse_size(const char *text, size_t *out)
{
    uint64_t v;
    if (!parse_u64(text, SIZE_MAX, &v)) {
        return false;
    }
    *out = (size_t)v;
    return true;
}

pq_status_t config_parse_args(pq_config_t *cfg, int argc, char **argv)
{
    if (cfg == NULL || argv == NULL) {
        return PQ_ERR_INVALID_ARG;
    }

    static const struct option LONG_OPTS[] = {
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'V'},
        {"headless", no_argument, NULL, 'H'},
        {"printers", required_argument, NULL, 'p'},
        {"clients", required_argument, NULL, 'c'},
        {"jobs", required_argument, NULL, 'j'},
        {"log-level", required_argument, NULL, 'l'},
        {"capacity", required_argument, NULL, OPT_CAPACITY},
        {"quota", required_argument, NULL, OPT_QUOTA},
        {"aging", required_argument, NULL, OPT_AGING},
        {"submit-timeout", required_argument, NULL, OPT_SUBMIT_TIMEOUT},
        {"shutdown", required_argument, NULL, OPT_SHUTDOWN},
        {"page-ms", required_argument, NULL, OPT_PAGE_MS},
        {"min-pages", required_argument, NULL, OPT_MIN_PAGES},
        {"max-pages", required_argument, NULL, OPT_MAX_PAGES},
        {"min-delay", required_argument, NULL, OPT_MIN_DELAY},
        {"max-delay", required_argument, NULL, OPT_MAX_DELAY},
        {"high-pct", required_argument, NULL, OPT_HIGH_PCT},
        {"low-pct", required_argument, NULL, OPT_LOW_PCT},
        {"seed", required_argument, NULL, OPT_SEED},
        {"duration", required_argument, NULL, OPT_DURATION},
        {"log-file", required_argument, NULL, OPT_LOG_FILE},
        {"no-log-file", no_argument, NULL, OPT_NO_LOG_FILE},
        {"no-color", no_argument, NULL, OPT_NO_COLOR},
        {NULL, 0, NULL, 0},
    };

    optind = 1; /* permet un second appel (tests) */
    opterr = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "hVHp:c:j:l:", LONG_OPTS, NULL)) != -1) {
        bool ok = true;
        switch (opt) {
        case 'h': cfg->show_help = true; break;
        case 'V': cfg->show_version = true; break;
        case 'H': cfg->headless = true; break;
        case 'p': ok = parse_size(optarg, &cfg->printer_count); break;
        case 'c': ok = parse_size(optarg, &cfg->client_count); break;
        case 'j': ok = parse_u32(optarg, &cfg->jobs_per_client); break;
        case 'l': ok = log_level_from_str(optarg, &cfg->log_level); break;
        case OPT_CAPACITY: ok = parse_size(optarg, &cfg->queue_capacity); break;
        case OPT_QUOTA: ok = parse_u32(optarg, &cfg->per_user_quota); break;
        case OPT_AGING: ok = parse_u32(optarg, &cfg->aging_threshold_ms); break;
        case OPT_SUBMIT_TIMEOUT:
            if (strcmp(optarg, "forever") == 0) {
                cfg->submit_timeout_ms = PQ_WAIT_FOREVER;
            } else {
                ok = parse_u32(optarg, &cfg->submit_timeout_ms);
            }
            break;
        case OPT_SHUTDOWN:
            if (strcmp(optarg, "drain") == 0) {
                cfg->shutdown_mode = PQ_SHUTDOWN_DRAIN;
            } else if (strcmp(optarg, "abort") == 0) {
                cfg->shutdown_mode = PQ_SHUTDOWN_ABORT;
            } else {
                ok = false;
            }
            break;
        case OPT_PAGE_MS: ok = parse_u32(optarg, &cfg->ms_per_page); break;
        case OPT_MIN_PAGES: ok = parse_u32(optarg, &cfg->min_pages); break;
        case OPT_MAX_PAGES: ok = parse_u32(optarg, &cfg->max_pages); break;
        case OPT_MIN_DELAY: ok = parse_u32(optarg, &cfg->client_min_delay_ms); break;
        case OPT_MAX_DELAY: ok = parse_u32(optarg, &cfg->client_max_delay_ms); break;
        case OPT_HIGH_PCT: ok = parse_u32(optarg, &cfg->high_priority_pct); break;
        case OPT_LOW_PCT: ok = parse_u32(optarg, &cfg->low_priority_pct); break;
        case OPT_SEED: ok = parse_u64(optarg, UINT64_MAX, &cfg->seed); break;
        case OPT_DURATION: ok = parse_u32(optarg, &cfg->duration_s); break;
        case OPT_LOG_FILE: ok = pq_strlcpy(cfg->log_file, sizeof cfg->log_file, optarg); break;
        case OPT_NO_LOG_FILE: cfg->log_file[0] = '\0'; break;
        case OPT_NO_COLOR: cfg->log_colors = false; break;
        default: return PQ_ERR_INVALID_ARG; /* getopt a déjà affiché l'erreur */
        }
        if (!ok) {
            fprintf(stderr, "%s : valeur invalide pour l'option '%s' : '%s'\n", argv[0],
                    argv[optind - 1], optarg != NULL ? optarg : "");
            return PQ_ERR_INVALID_ARG;
        }
    }
    if (optind < argc) {
        fprintf(stderr, "%s : argument inattendu '%s'\n", argv[0], argv[optind]);
        return PQ_ERR_INVALID_ARG;
    }
    return PQ_OK;
}

pq_status_t config_validate(const pq_config_t *cfg)
{
    if (cfg == NULL) {
        return PQ_ERR_INVALID_ARG;
    }
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "configuration invalide : %s\n", (msg));           \
            return PQ_ERR_INVALID_ARG;                                         \
        }                                                                      \
    } while (0)

    CHECK(cfg->queue_capacity >= 1 && cfg->queue_capacity <= PQ_MAX_QUEUE_CAPACITY,
          "--capacity doit être dans [1, 1024]");
    CHECK(cfg->printer_count >= 1 && cfg->printer_count <= PQ_MAX_PRINTERS,
          "--printers doit être dans [1, 16]");
    CHECK(cfg->client_count <= PQ_MAX_CLIENTS, "--clients doit être dans [0, 64]");
    CHECK(cfg->ms_per_page >= 1, "--page-ms doit être >= 1");
    CHECK(cfg->min_pages >= 1 && cfg->min_pages <= cfg->max_pages,
          "il faut 1 <= --min-pages <= --max-pages");
    CHECK(cfg->client_min_delay_ms <= cfg->client_max_delay_ms,
          "il faut --min-delay <= --max-delay");
    CHECK(cfg->high_priority_pct + cfg->low_priority_pct <= 100,
          "--high-pct + --low-pct doit être <= 100");
    CHECK(!(cfg->headless && cfg->jobs_per_client == 0 && cfg->duration_s == 0 &&
            cfg->client_count > 0),
          "en headless avec --jobs 0 (infini), préciser --duration");
#undef CHECK
    return PQ_OK;
}

void config_print_usage(FILE *out, const char *program_name)
{
    if (out == NULL) {
        return;
    }
    const char *prog = program_name != NULL ? program_name : "printq";
    fprintf(out,
            "Usage : %s [options]\n"
            "\n"
            "Serveur d'impression multi-thread (producteurs/consommateurs, pthread + GTK4).\n"
            "\n"
            "Mode :\n"
            "  -H, --headless           simulation console, sans interface graphique\n"
            "      --duration S         (headless) arrêt forcé après S secondes\n"
            "\n"
            "Serveur :\n"
            "      --capacity N         places dans la file             (défaut 16)\n"
            "      --quota N            jobs max en file par utilisateur (0 = illimité)\n"
            "      --aging MS           promotion de priorité après MS ms (0 = désactivé, défaut 5000)\n"
            "      --submit-timeout MS  attente max d'un client si file pleine ('forever' par défaut)\n"
            "      --shutdown MODE      'drain' (défaut) ou 'abort'\n"
            "\n"
            "Imprimantes (consommateurs) :\n"
            "  -p, --printers N         nombre d'imprimantes            (défaut 3, max 16)\n"
            "      --page-ms MS         durée d'impression d'une page   (défaut 150)\n"
            "\n"
            "Clients simulés (producteurs) :\n"
            "  -c, --clients N          nombre de clients               (défaut 4, max 64)\n"
            "  -j, --jobs N             jobs par client (0 = infini)    (défaut 8)\n"
            "      --min-delay MS       délai min entre deux jobs       (défaut 200)\n"
            "      --max-delay MS       délai max entre deux jobs       (défaut 1500)\n"
            "      --min-pages N        pages min par document          (défaut 1)\n"
            "      --max-pages N        pages max par document          (défaut 20)\n"
            "      --high-pct P         %% de jobs priorité HAUTE        (défaut 15)\n"
            "      --low-pct P          %% de jobs priorité BASSE        (défaut 25)\n"
            "      --seed N             graine aléatoire (0 = horloge)\n"
            "\n"
            "Logs :\n"
            "  -l, --log-level L        trace|debug|info|warn|error|fatal|off (défaut info)\n"
            "      --log-file PATH      fichier de log (défaut logs/printq.log)\n"
            "      --no-log-file        pas de fichier de log\n"
            "      --no-color           pas de couleurs sur la console\n"
            "\n"
            "  -h, --help               affiche cette aide\n"
            "  -V, --version            affiche la version\n",
            prog);
}

void config_log(const pq_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    LOG_INFO("config : mode=%s, file=%zu places, quota=%u, aging=%u ms, arrêt=%s",
             cfg->headless ? "headless" : "gui", cfg->queue_capacity, cfg->per_user_quota,
             cfg->aging_threshold_ms, config_shutdown_mode_str(cfg->shutdown_mode));
    LOG_INFO("config : %zu imprimante(s) à %u ms/page, %zu client(s) x %u job(s), "
             "délai %u..%u ms, %u..%u pages, seed=%llu",
             cfg->printer_count, cfg->ms_per_page, cfg->client_count, cfg->jobs_per_client,
             cfg->client_min_delay_ms, cfg->client_max_delay_ms, cfg->min_pages, cfg->max_pages,
             (unsigned long long)cfg->seed);
}

const char *config_shutdown_mode_str(pq_shutdown_mode_t mode)
{
    return mode == PQ_SHUTDOWN_ABORT ? "abort" : "drain";
}
