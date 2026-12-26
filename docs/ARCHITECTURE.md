# Architecture

## 1. Couches et dépendances

```mermaid
flowchart TB
    MAIN["main.c"] --> HL["headless.c"]
    MAIN --> GUI["gui/* (GTK4)"]
    HL --> SRV["core/server<br/>façade unique"]
    GUI -- "API thread-safe + snapshots" --> SRV
    SRV --> PR["core/printer"]
    SRV --> CL["core/client"]
    SRV --> JQ["core/job_queue"]
    SRV --> ST["core/stats"]
    PR --> JQ
    PR --> ST
    PR --> JOB["core/job"]
    CL --> JOB
    JQ --> JOB
    ST --> JOB
    JOB --> UTIL["util/*<br/>log, time, rng, config"]
    SRV --> UTIL
    GUI --> UTIL
```

Toutes les couches dépendent de `util/*`. Pour la lisibilité, le schéma ne montre que les
flèches principales.

Règles :

- **`core/` n'inclut jamais GTK.** Le cœur est testable sans interface, utilisable en
  console et réutilisable derrière un autre frontal (TCP par exemple).
- **`util/` ne dépend de rien d'autre dans le projet.**
- **La GUI et le mode headless ne parlent qu'à `server.h`.** Ils ne voient jamais un
  `job_t *` ni un mutex.
- **Types opaques** (`job_queue_t`, `printer_t`, `client_t`, `stats_t`, `print_server_t`) :
  la structure n'est définie que dans le `.c`. Impossible de toucher un champ protégé
  sans passer par l'API, et donc sans prendre le bon verrou.
- **Inversion de dépendance pour les clients** : `client_t` reçoit un `client_submit_fn`.
  Il ne connaît pas le serveur, ce qui évite le cycle `server.h ↔ client.h`.

## 2. Threads

| Thread | Nombre | Créé par | Boucle | Bloque sur |
|---|---|---|---|---|
| main / GTK | 1 | OS | `g_application_run` ou boucle headless | événements GTK, timer 100 ms |
| printer-i | N (1..16) | `server_start` → `printer_start` | pop → imprimer → rendre | `not_empty` (file), `wake` (pause), timedwait (page) |
| client-name | M (0..64) | `server_start` → `client_start` | attendre → tirer → soumettre | `wake` (délai), `not_full` (file pleine) |

Aucun thread n'est détaché : tous sont **joints** par `server_stop`, et l'ordre de
destruction est déterministe.

## 3. Cycle de vie d'un job

```mermaid
sequenceDiagram
    participant C as client / GUI
    participant Q as job_queue
    participant P as printer
    participant S as server
    C->>C: job_create (état CREATED)
    C->>Q: job_queue_push
    Note over Q: état QUEUED<br/>aging possible
    P->>Q: job_queue_pop
    Q->>P: handoff sous verrou de la file (état PRINTING)
    loop page 1..n
        P->>P: pthread_cond_timedwait (pause ? annulation ? arrêt ?)
    end
    P->>P: current_job = NULL (sous verrou imprimante)
    P->>S: on_done(job), hors de tout verrou
    S->>S: historique, stats, job_destroy
```

**Propriété** : un job n'a qu'un seul propriétaire à la fois. Celui qui le possède est le
seul à pouvoir le modifier ou le libérer. Les autres threads ne manipulent que des
`job_snapshot_t` (des copies).

```mermaid
flowchart LR
    CR["créateur<br/>client ou GUI"] -- "push réussi" --> FQ["file<br/>job_queue_t"]
    CR -- "push échoué :<br/>le créateur détruit le job" --> X1(("job_destroy"))
    FQ -- "pop + handoff" --> PR["imprimante<br/>printer_t"]
    FQ -- "annulation en file" --> SV
    PR -- "on_done" --> SV["serveur<br/>historique + stats"]
    SV --> X2(("job_destroy"))
```

## 4. GUI : pourquoi lire un snapshot plutôt que recevoir des événements

GTK n'est pas thread-safe. Deux façons de faire remonter l'état vers l'interface :

| | Push : `g_idle_add` à chaque événement | **Pull : snapshot toutes les 100 ms** (retenu) |
|---|---|---|
| Réactivité | immédiate | ≤ 100 ms (invisible à l'œil) |
| Charge sur la GUI | proportionnelle au débit des workers ; la boucle GTK peut saturer | bornée, quel que soit le débit |
| Mémoire | un payload alloué par événement, durée de vie à gérer | un seul buffer réutilisé |
| Cohérence | l'UI rejoue une séquence d'événements et peut dériver | l'UI reflète l'état réel |

Les logs, qui sont un flux plutôt qu'un état, passent par un **ring buffer borné**
(`log_ring`) que le même timer vide. Quand le ring est plein, les lignes les plus anciennes
sont écrasées : un worker n'est jamais ralenti par l'interface.

### L'illustration « Atelier »

La vue animée ne commande rien : elle compare chaque snapshot à ce qu'elle affichait, en
déduit les déplacements, puis les anime. Si une image est sautée, la suivante se recale
sur l'état réel.

```mermaid
flowchart LR
    SN["snapshot<br/>toutes les 100 ms"] --> SC["scene/scene.c<br/>positions, trajets, phrases<br/>sans GTK, testé seul"]
    SC --> SV["gui/scene_view.c<br/>dessin Cairo"]
    SV -- "clic sur une imprimante" --> PA["server_pause_printer<br/>server_resume_printer"]
    SV -- "clic sur +" --> AD["server_add_printer"]
```

- **Modèle et dessin séparés** : `tests/test_scene.c` vérifie les trajets et la mise en
  page (1 à 16 imprimantes, 4 tailles de fenêtre) sans ouvrir de fenêtre.
- **Cadence** : environ 30 images par seconde pendant un déplacement, 10 quand seules les
  pages avancent, aucune au repos ou quand l'onglet est caché.
- Le réglage système « réduire les animations » est respecté.

## 5. Gestion des erreurs

- Toute opération faillible renvoie un `pq_status_t`. `PQ_OK` vaut 0.
- Les constructeurs renvoient `NULL` en cas d'échec, et le détail est loggé.
- **Erreur récupérable** (file pleine, quota, timeout) : code de retour plus `LOG_WARN`.
- **Violation d'invariant** (un `pthread_mutex_lock` qui échoue, par exemple) :
  `PQ_PTHREAD_CHECK` / `pq_panic` loggent en FATAL puis appellent `abort()`.
  Continuer avec un mutex corrompu serait pire que s'arrêter.
- Aucune fonction de bibliothèque n'appelle `exit()`.

## 6. Conventions

- Préfixe par module : `job_`, `job_queue_`, `printer_`, `client_`, `stats_`, `server_`,
  `log_`, `time_`, `rng_`, `config_`, `pq_` (transverse).
- `xxx_create` / `xxx_destroy` pour les objets alloués, et `xxx_get_snapshot` pour les
  copies d'état.
- Suffixe `_locked` : la fonction **suppose** que le verrou est déjà pris par l'appelant.
- Doxygen dans les headers : rôle, utilisation, concurrence, propriété.
- Durées en `uint32_t ..._ms`, horodatages en `uint64_t ..._ms`.
- `PQ_WAIT_FOREVER` signifie une attente illimitée, `0` un essai non bloquant.

## 7. Évolutions possibles

- **Frontal réseau TCP** : un thread `accept()` plus un thread par connexion qui appelle
  `server_submit()`. Le cœur ne change pas.
- **Logger asynchrone** : un thread dédié et une file, c'est-à-dire un producteur/consommateur
  de plus.
- **Pool de ressources physiques partagées** (bacs à papier, toner) : un deuxième verrou
  par ressource et des exemples d'interblocage par ordre d'acquisition.
- **Vue `GtkColumnView`** avec un GObject `PqJobItem` quand la liste dépasse quelques
  centaines de lignes.
