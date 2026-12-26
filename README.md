# printq : serveur d'impression multi-thread

Exposé de **programmation système** : un serveur d'impression réseau simulé qui reçoit
les demandes de plusieurs utilisateurs dans une **file d'attente bornée à priorités**,
les traite **simultanément** avec plusieurs imprimantes (threads POSIX) et **synchronise**
l'accès aux ressources partagées (mutex, variables de condition, atomiques).

- **Langage** : C11
- **Concurrence** : `pthread` (mutex, condition variables) + `<stdatomic.h>`
- **Interface** : GTK4 (et un mode console `--headless`)
- **Plateformes** : Linux, WSL, Windows (MSYS2 UCRT64)

```mermaid
flowchart LR
    subgraph PROD["Producteurs"]
        C1["client #1 (thread)"]
        CM["client #M (thread)"]
        GUI["GUI (thread principal)"]
    end
    subgraph SHARED["Ressource partagée"]
        Q["job_queue_t bornée<br/>mutex + not_empty / not_full<br/>3 FIFO : HAUTE, NORMALE, BASSE"]
    end
    subgraph CONS["Consommateurs"]
        P1["printer #1 (thread)"]
        P2["printer #2 (thread)"]
        PN["printer #N (thread)"]
    end
    C1 -- submit --> Q
    CM -- submit --> Q
    GUI -- "submit (non bloquant)" --> Q
    Q -- pop --> P1
    Q -- pop --> P2
    Q -- pop --> PN
    Q -. "server_get_snapshot()<br/>copie sous verrous" .-> TICK["Timer GTK 100 ms<br/>seul thread qui touche aux widgets"]
```

## Démarrage rapide

```sh
make            # build debug : lib core + application
make test       # compile et lance toutes les suites de tests
make run        # interface GTK
make headless   # simulation console, sans GTK  ex: make headless ARGS="-p 4 -c 8 --capacity 4"
make help       # toutes les cibles
```

Sous Windows, voir [docs/BUILD.md](docs/BUILD.md) : il faut lancer le `make` de MSYS2
depuis le terminal **MSYS2 UCRT64** ou depuis PowerShell, mais **pas depuis Git Bash**.

## Fonctionnalités

| Fonctionnalité | Notion système illustrée |
|---|---|
| File bornée, producteurs bloqués quand elle est pleine | Producteur/consommateur, backpressure, `pthread_cond_wait` |
| 3 niveaux de priorité + *aging* | Ordonnancement, famine (*starvation*) |
| N imprimantes en parallèle | Threads consommateurs, `pthread_create` / `pthread_join` |
| M clients simulés | Threads producteurs, RNG par thread |
| Pause / reprise d'une imprimante | Attente interruptible (`pthread_cond_timedwait`) |
| Annulation d'un job (en file ou en cours) | Annulation coopérative, fenêtre de course (*handoff*) |
| Quota par utilisateur | Partage équitable d'une ressource |
| Arrêt `drain` / `abort` | Arrêt propre sans `pthread_cancel` |
| Logs horodatés par thread | Entrelacement observable, logger thread-safe |
| GUI temps réel | Thread-safety de GTK, snapshot vs push |
| Vue animée « Atelier » : chaque job avance dans la file puis rejoint l'imprimante qui le prend | Les consommateurs tirent le travail, personne ne le distribue |
| Ajout d'imprimantes à chaud (jusqu'à 16) | Création de thread en cours d'exécution, publication *release* / *acquire* |

## Arborescence

```mermaid
flowchart LR
    ROOT["printq/"] --> MK["Makefile<br/>build debug, release, tsan, asan"]
    ROOT --> DOCS["docs/"]
    ROOT --> SRC["src/"]
    ROOT --> TESTS["tests/"]

    DOCS --> D1["ARCHITECTURE.md<br/>modules, threads, flux"]
    DOCS --> D2["CONCURRENCY.md<br/>verrous, invariants, pièges"]
    DOCS --> D3["BUILD.md<br/>MSYS2, Linux, WSL"]
    DOCS --> D4["ROADMAP.md<br/>étapes jusqu'à l'exposé"]

    SRC --> MAIN["main.c<br/>config, logger, GUI ou headless"]
    SRC --> HL["headless.[ch]<br/>mode console"]
    SRC --> UTIL["util/<br/>infrastructure"]
    SRC --> CORE["core/<br/>métier, zéro dépendance GTK"]
    SRC --> GUIDIR["gui/<br/>GTK4, thread principal uniquement"]

    UTIL --> U1["common.[ch] : pq_status_t, macros"]
    UTIL --> U2["log.[ch] : logger thread-safe"]
    UTIL --> U3["log_ring.[ch] : logs workers vers GUI"]
    UTIL --> U4["time_utils.[ch] : horloges, échéances"]
    UTIL --> U5["rng.[ch] : PRNG par thread"]
    UTIL --> U6["config.[ch] : défauts + getopt_long"]

    CORE --> K1["job.[ch] : job, cycle de vie"]
    CORE --> K2["job_queue.[ch] : file bornée à priorités"]
    CORE --> K3["printer.[ch] : thread consommateur"]
    CORE --> K4["client.[ch] : thread producteur"]
    CORE --> K5["stats.[ch] : métriques"]
    CORE --> K6["server.[ch] : façade"]

    SRC --> SCN["scene/<br/>modèle de la vue animée, sans GTK"]

    GUIDIR --> G4["scene_view.[ch] : dessin de l'Atelier"]
    GUIDIR --> G1["app.[ch], main_window.[ch]"]
    GUIDIR --> G2["job_list_view.[ch], printer_panel.[ch]"]
    GUIDIR --> G3["submit_dialog.[ch], log_view.[ch]"]

    TESTS --> T0["minitest.h : micro-framework"]
    TESTS --> T1["test_util.c : infra fournie"]
    TESTS --> T2["test_job.c, test_job_queue.c"]
    TESTS --> T3["test_stress.c : 8 prod. x 4 cons."]
    TESTS --> T5["test_workers.c : stats, imprimante, client"]
    TESTS --> T6["test_scene.c : trajets et géométrie"]
    TESTS --> T4["test_server.c : intégration"]
```

## Ce qui est fourni / ce qui reste à implémenter

| Fourni et fonctionnel | À implémenter (stubs documentés, `PQ_ERR_NOT_IMPLEMENTED`) |
|---|---|
| `util/*` : logger, log_ring, time_utils, rng, config | `core/*` : job, job_queue, stats, printer, client, server |
| `main.c`, Makefile, tests | `headless.c`, `gui/*` |

Chaque header contient le rôle de chaque type et de chaque fonction, son mode d'utilisation,
ses règles de concurrence et de propriété. Chaque `.c` à implémenter commence par des
indications et le pseudo-code des fonctions statiques à écrire.

L'ordre d'implémentation, les critères de validation de chaque étape et la préparation de
l'exposé sont dans la **[roadmap](docs/ROADMAP.md)**.

## Documentation

- [Roadmap](docs/ROADMAP.md)
- [Architecture et choix techniques](docs/ARCHITECTURE.md)
- [Concurrence : verrous, invariants, pièges](docs/CONCURRENCY.md)
- [Compilation et environnement](docs/BUILD.md)
