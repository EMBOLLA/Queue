 # Roadmap

Ce document décrit les étapes, de l'état actuel (scaffold qui compile) jusqu'à l'exposé.
Chaque phase a un **critère de sortie vérifiable** : on ne passe pas à la suivante tant
qu'il n'est pas rempli.

## Vue d'ensemble

```mermaid
flowchart TB
    P0["Phase 0 : scaffold<br/>FAIT"]:::done --> P1["Phase 1 : job<br/>FAIT"]:::done
    P1 --> P2["Phase 2 : file d'attente<br/>FAIT"]:::done
    P2 --> P3["Phase 3 : stats, imprimantes, clients<br/>FAIT"]:::done
    P3 --> P4["Phase 4 : serveur<br/>FAIT"]:::done
    P4 --> P5["Phase 5 : mode headless<br/>FAIT"]:::done
    P4 --> P7["Phase 7 : interface GTK<br/>FAIT, clics à valider"]:::done
    P5 --> P6["Phase 6 : validation Linux / WSL<br/>TSan, ASan, Helgrind"]
    P6 --> P8["Phase 8 : préparation de l'exposé"]
    P7 --> P7B["Phase 7 bis : vue Atelier<br/>et imprimantes à chaud<br/>FAIT"]:::done
    P7B --> P8
    P8 -. "si le temps le permet" .-> P9["Phase 9 : extensions"]

    classDef done fill:#2e7d32,color:#fff,stroke:#1b5e20
```

## Suivi

| Phase | Contenu | Critère de sortie | État |
|---|---|---|---|
| 0 | Repo, Makefile, infra `util/*`, stubs, tests, docs | `make` sans warning, `test_util` 11/11 | fait |
| 1 | `core/job.c` | `test_job` passe | fait (Windows + Linux, TSan propre) |
| 2 | `core/job_queue.c` | `test_job_queue` et `test_stress` passent | fait (Windows + Linux, TSan et ASan propres) |
| 3 | `core/stats.c`, `core/printer.c`, `core/client.c` | `test_workers` passe, sans warning | fait (Windows + Linux, TSan et ASan propres) |
| 4 | `core/server.c` | `test_server` passe, `make test` entièrement vert | fait (6/6 suites, Windows + Linux, TSan et ASan propres) |
| 5 | `headless.c` | `make headless` déroule une simulation complète, Ctrl+C propre | fait (Windows + Linux, `printq-cli` sous TSan et ASan propre) |
| 6 | Validation sous Linux / WSL | `make tsan`, `make asan`, `make helgrind` sans rapport | à faire |
| 7 | `gui/*` | `make run` : soumettre, annuler, mettre en pause, fermer sans gel | fait sous Windows (affichage et fermeture vérifiés, clics à valider à la main) |
| 7 bis | Vue animée « Atelier », `server_add_printer` | `test_scene` et `test_server` passent, TSan et ASan propres | fait |
| 8 | Slides, scénarios de démo, répétition | démo chronométrée, plan B headless prêt | à faire |
| 9 | Extensions optionnelles | voir la liste en fin de document | optionnel |

## Phase 1 : job

Fichier : [src/core/job.c](../src/core/job.c)

- [x] `job_create` : validation des arguments, `calloc`, id via `atomic_fetch_add`
- [x] `job_destroy`, `job_request_cancel`, `job_is_cancel_requested`
- [x] `job_to_snapshot`, `job_state_is_terminal`, libellés, `job_snapshot_wait_ms`

**Sortie** : `make test` montre `test_job` en vert, y compris `test_ids_unique_across_threads`.
Validé : 6/6 sous Windows et sous Linux (WSL), 50 exécutions d'affilée sans échec, aucun
rapport de ThreadSanitizer.

**Pour l'exposé** : remplacer temporairement `atomic_fetch_add` par `g_next_id++` et
relancer le test d'unicité. Des doublons apparaissent (pas à chaque fois, d'où l'intérêt de
TSan). C'est une démonstration en direct d'une data race.

## Phase 2 : file d'attente

Fichier : [src/core/job_queue.c](../src/core/job_queue.c)

- [x] Helpers FIFO intrusifs : `fifo_push_back`, `fifo_pop_front`, `fifo_remove_id`
- [x] `job_queue_create` / `destroy` (initialisation et nettoyage partiels corrects)
- [x] `job_queue_push` : boucle `while`, timeout, quota, fermeture
- [x] `job_queue_pop` : boucle `while`, aging, handoff, vidage après fermeture
- [x] `close` (double broadcast), `take_all`, `remove`, `remove_locked`, `with_lock`
- [x] `snapshot`, `size`, `count_by_owner`, `promotion_count`
- [x] `check_invariants_locked` sous `#ifdef PQ_DEBUG`, appelée à la fin de chaque opération

**Sortie** : `test_job_queue` (13 tests) et `test_stress` (20 000 jobs) passent, plusieurs
fois de suite. Validé sous Linux (WSL) : 20 répétitions sans échec, aucun rapport de
ThreadSanitizer ni d'AddressSanitizer/UBSan.

Choix d'implémentation à connaître pour l'oral :

- le **quota** est une politique de refus, pas de backpressure : il est testé avant
  l'attente (inutile de bloquer un producteur qui sera refusé), puis re-testé après ;
- l'**aging** ne modifie jamais `enqueued_at_ms` : la priorité effective se recalcule à
  chaque pop, en O(n) avec n ≤ capacité ;
- `snapshot` est une lecture pure : il n'applique pas l'aging, l'ordre affiché est celui
  d'avant le prochain pop ;
- `signal` après un push ou un pop (un seul thread utile), `broadcast` après `close` et
  `take_all` (tout le monde doit réévaluer).

**Pour l'exposé** : remplacer un `while` par un `if` dans `pop` et relancer `test_stress`.
On obtient des pops sur une file vide ou un crash : c'est le piège du réveil intempestif.

## Phase 3 : stats, imprimantes, clients

Fichiers : [stats.c](../src/core/stats.c), [printer.c](../src/core/printer.c),
[client.c](../src/core/client.c)

- [x] `stats.c` : compteurs sous verrou, moyennes calculées hors verrou
- [x] `printer.c` : `printer_thread_main`, `printer_handoff`, `print_job` avec attente
      interruptible page par page
- [x] `printer.c` : pause, reprise, annulation, arrêt
- [x] `client.c` : `client_thread_main`, délai interruptible, tirage pages et priorité
- [x] `client.c` : `submit` appelé **hors** du verrou du client
- [x] Suite dédiée [tests/test_workers.c](../tests/test_workers.c) (11 tests) : chaque module
      est testé seul (imprimante branchée sur une vraie file, client sur un faux `submit`),
      puis clients et imprimantes ensemble, sans `server.c`

**Sortie** : tout compile sans warning et `test_workers` passe. Validé : 10 exécutions sous
Windows et 15 sous Linux sans échec ; TSan et ASan/UBSan propres sur `test_job`,
`test_job_queue`, `test_stress` et `test_workers`.

Choix d'implémentation à connaître pour l'oral :

- une page interrompue par une pause est **recommencée** à la reprise : `pages_printed` ne
  compte que des pages complètes ;
- l'arrêt (`printer_request_stop`) n'est pas une annulation : le job passe `FAILED`, pas
  `CANCELLED`, ce qui permet de distinguer les deux dans les stats ;
- `current_job` repasse à `NULL` **sous le verrou** avant l'appel de `on_done` : une fois le
  job rendu, `printer_cancel_job` ne peut plus le trouver, donc plus d'accès à un job libéré ;
- `client_start` met `running = true` **avant** `pthread_create`, sinon un
  `client_is_running` appelé juste après pourrait voir `false` ;
- les stats d'une page sont enregistrées après avoir relâché le verrou de l'imprimante.

## Phase 4 : serveur

Fichier : [src/core/server.c](../src/core/server.c)

- [x] `server_create` avec nettoyage complet en cas d'échec (`goto fail`)
- [x] `server_start` : imprimantes d'abord, puis clients
- [x] `server_submit` : lire l'id **avant** le push
- [x] `server_cancel_job` via `job_queue_with_lock`
- [x] `on_job_finished`, historique circulaire
- [x] `server_stop` en respectant la séquence documentée (DRAIN et ABORT)
- [x] `server_get_snapshot`, `server_wait_idle`

**Sortie** : `make test` affiche `6/6 suites OK` (la suite `test_workers` de la phase 3
s'ajoute aux 5 prévues). Validé : 15 exécutions de `test_server` sous Windows et 15 sous
Linux sans échec ; TSan (y compris la détection d'inversion d'ordre de verrous) et
ASan/UBSan propres sur les 6 suites.

Choix d'implémentation à connaître pour l'oral :

- `server_start` passe en `RUNNING` **avant** de lancer les clients, sinon leur première
  soumission verrait `CREATED` et serait refusée ;
- `server_submit` lit la phase puis relâche **immédiatement** `lifecycle_lock` avant le push,
  qui peut bloquer ; si un arrêt survient entre les deux, le push voit la file fermée ;
- en mode DRAIN, `server_stop` **relance les imprimantes en pause** : sinon elles ne videraient
  jamais la file et leur `pthread_join` bloquerait pour toujours ;
- en mode ABORT, un dernier `take_all` après les `join` rattrape un job poussé par un client
  entre le premier `take_all` et la fermeture de la file ;
- un job annulé en file est finalisé **après** avoir relâché le verrou de la file : seules la
  recherche et le retrait se font sous ce verrou.

## Phase 5 : mode headless

Fichier : [src/headless.c](../src/headless.c)

- [x] Handler SIGINT qui ne pose qu'un `volatile sig_atomic_t`
- [x] Ligne de progression toutes les secondes
- [x] Rapport final des statistiques
- [x] Cible `make cli` : binaire `printq-cli` **sans GTK** (headless seul), utilisé par
      `make headless`. Plan B sur une machine sans GTK, et application complète sous TSan/ASan

**Sortie** : les trois commandes suivantes se terminent proprement (ajouter
`--log-level warn` pour ne garder que la progression).

```sh
make headless
make headless ARGS="-p 1 -c 8 --capacity 2"          # backpressure visible
make headless ARGS="-j 0 --duration 10 --shutdown abort"
```

Validé : les trois scénarios sous Windows et Linux. En ABORT le compte est exact
(soumis = terminés + annulés en file + interrompus en impression). Sous Linux, un Ctrl+C
arrête proprement (code 0, rapport affiché) et un second Ctrl+C force l'arrêt (code 130).
`printq-cli` tourne sous TSan et ASan sans rapport, en ABORT comme en DRAIN. Le Ctrl+C n'a
pas été testé sous Windows (impossible de l'envoyer depuis l'outillage) : à vérifier à la main.

Choix d'implémentation à connaître pour l'oral :

- le gestionnaire de signal ne fait qu'une affectation : printf, malloc, les mutex et les
  logs y sont interdits (non async-signal-safe), la boucle principale fait le vrai travail ;
- `sigaction` sous POSIX, `signal()` sous MinGW (qui n'a pas `sigaction`) ;
- `SA_RESETHAND` : un second Ctrl+C reprend le comportement par défaut, ce qui donne un
  arrêt forcé si le vidage (DRAIN) est trop long. Sous Windows, `signal()` se comporte
  déjà ainsi ;
- progression et rapport sur stdout, logs sur stderr : on peut filtrer l'un ou l'autre.

## Phase 6 : validation Linux / WSL

- [ ] Installer les dépendances (voir [BUILD.md](BUILD.md))
- [ ] `make clean && make && make test`
- [ ] `make tsan` : aucune data race
- [ ] `make asan` : aucune fuite, aucun use-after-free
- [ ] `make helgrind` : aucune violation d'ordre de verrous

**Sortie** : les cinq commandes passent sans rapport. Les sorties propres sont à garder
comme preuves pour les slides.

## Phase 7 : interface GTK

Fichiers : [src/gui/](../src/gui/)

- [x] `log_view` (le plus simple, utile pour déboguer le reste)
- [x] `job_list_view` (file et historique, bouton annuler)
- [x] `printer_panel` (cartes, progression, pause)
- [x] `submit_dialog` (soumission **non bloquante**)
- [x] `main_window` puis `app` (timer de rafraîchissement, arrêt propre)

**Sortie** : soumettre, annuler en file, annuler pendant l'impression, mettre en pause,
fermer la fenêtre pendant une simulation chargée. Aucun gel, aucun crash.

Vérifié automatiquement sous Windows : compilation sans warning, fenêtre affichée sans
aucun avertissement GTK/GLib, rafraîchissement en direct (cartes, file, historique, logs,
promotions par aging visibles « haute ↑ »), fermeture sous charge en environ 400 ms avec
le code de sortie 0. **Reste à valider à la main** (pas de clic possible depuis l'outillage) :

- [ ] « Nouveau job » : soumission OK, puis file pleine (`--capacity 2 -p 1`) : message d'erreur, aucun gel
- [ ] « Annuler » sur un job en file, puis sur un job long en cours d'impression
- [ ] « Pause » / « Reprendre » sur une imprimante en cours d'impression
- [ ] Compilation et lancement sous Linux une fois `libgtk-4-dev` installé

Choix d'implémentation à connaître pour l'oral :

- **pull, pas push** : un timer GTK de 100 ms lit un snapshot ; les workers n'appellent
  jamais GTK et ne connaissent pas la GUI ;
- les logs passent par le `log_ring` vidé par le même timer : un worker n'attend jamais la GUI ;
- `job_list_view` ne reconstruit la liste que si sa **signature** (hash FNV-1a du contenu
  affiché) change : au repos, un tick ne coûte presque rien ;
- le bouton Annuler ne connaît que l'**id** du job (copié), jamais un pointeur ;
- la fenêtre de soumission appelle `server_submit` avec `timeout_ms = 0` : file pleine =
  message, jamais d'attente dans le thread GTK ;
- **fermer la fenêtre = arrêt ABORT**, quel que soit `--shutdown` : un DRAIN imprimerait toute
  la file avec un processus encore vivant mais sans fenêtre.

## Phase 7 bis : vue « Atelier » et imprimantes à chaud

Fichiers : [src/scene/](../src/scene/), [scene_view.c](../src/gui/scene_view.c),
[server.c](../src/core/server.c)

- [x] File à lacets : une place dessinée par slot, liasse plus épaisse si plus de pages,
      couleur selon la priorité, flèche si promue par l'aging
- [x] Trajet animé file → guichet (mutex) → imprimante, avec une phrase qui explique
      **pourquoi** cette imprimante a pris ce job
- [x] Clic sur une imprimante : pause ou reprise. Emplacement « + » et menu du haut
      (rapide, normale, lente) : ajout d'une imprimante, jusqu'à 16
- [x] `server_add_printer` : vrai thread consommateur lancé pendant que le serveur tourne

**Sortie** : `test_scene` (9 tests) et `test_server` (7 tests, dont un ajout sous charge par
deux threads) passent sous Windows et Linux, TSan et ASan propres.

**Pour l'exposé** : commencer avec une seule imprimante. La file se remplit, les clients
attendent. Ajouter des imprimantes en direct et regarder la file se vider. Insister sur un
point : personne ne distribue les jobs, chaque imprimante libre vient chercher le premier.

## Phase 8 : préparation de l'exposé

### Plan proposé

```mermaid
flowchart LR
    S1["1. Problème<br/>N utilisateurs,<br/>M imprimantes"] --> S2["2. Modèle<br/>producteur /<br/>consommateur"]
    S2 --> S3["3. Synchronisation<br/>mutex, conditions,<br/>atomiques"]
    S3 --> S4["4. Pièges<br/>et parades"]
    S4 --> S5["5. Démo<br/>en direct"]
    S5 --> S6["6. Mesures<br/>et preuves"]
    S6 --> S7["7. Limites<br/>et extensions"]
```

### Scénarios de démo

| Scénario | Commande | Ce qu'on montre |
|---|---|---|
| Fonctionnement nominal | `make run` | threads en parallèle, logs entrelacés |
| Backpressure | `make run ARGS="-p 1 -c 8 --capacity 2"` | clients bloqués sur file pleine |
| Famine sans aging | `make headless ARGS="--aging 0 --high-pct 70 -p 1"` | les jobs BASSE attendent très longtemps |
| Famine corrigée | `make headless ARGS="--aging 2000 --high-pct 70 -p 1"` | promotions, attente max réduite |
| Passage à l'échelle | `make run ARGS="-p 1 -c 6 -j 0"`, puis ajouter des imprimantes une à une | la file pleine se vide à mesure que des threads s'ajoutent |
| Annulation pendant l'impression | GUI, bouton annuler sur un job long | arrêt entre deux pages, attente interruptible |
| Arrêt ABORT sous charge | `make headless ARGS="-j 0 --duration 5 --shutdown abort"` | aucun thread bloqué, arrêt immédiat |

### Mesures à présenter

- [ ] Débit (jobs/min) et attente moyenne pour 1, 2, 4 et 8 imprimantes, à charge égale
- [ ] Attente maximale des jobs BASSE avec et sans aging
- [ ] Captures TSan / Helgrind propres, et une capture TSan **avec** la data race volontaire
      de la phase 1

### Checklist finale

- [ ] Répétition chronométrée
- [ ] Plan B : démo en headless si GTK pose problème sur la machine de présentation
- [ ] Vérifier la compilation sur la machine (ou l'OS) du correcteur

## Phase 9 : extensions (optionnelles)

- Frontal réseau TCP : un thread `accept()` et un thread par connexion qui appellent
  `server_submit()`, avec un petit client en ligne de commande.
- Logger asynchrone : un thread dédié et une file, soit un troisième producteur/consommateur.
- Ressources physiques partagées (bacs à papier, toner) pour illustrer un interblocage
  par ordre d'acquisition, puis sa correction.
- `GtkColumnView` avec un GObject par ligne si la liste devient longue.
