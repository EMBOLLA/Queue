# Concurrence : ressources partagées, verrous, invariants, pièges

Ce document sert de base aux slides de l'exposé.

## 1. Ressources partagées et protections

| Ressource | Accédée par | Protection | Conflit évité |
|---|---|---|---|
| File de jobs (`job_queue_t`) | clients, GUI, imprimantes, serveur | 1 mutex + cond `not_empty` + cond `not_full` | job dépilé deux fois, job perdu, attente active |
| État d'une imprimante | son thread, GUI (pause), serveur (cancel, snapshot) | 1 mutex + cond `wake` par imprimante | lecture incohérente du job courant, pause ignorée |
| État d'un client | son thread, serveur (stop, snapshot) | 1 mutex + cond `wake` par client | arrêt non vu, compteurs déchirés |
| Historique des jobs terminés | imprimantes (callback), GUI | `history_lock` | écrasement concurrent dans le ring |
| Statistiques | tous | mutex interne | moyennes calculées sur des compteurs incohérents |
| Logger | tous | mutex interne (feuille) | lignes mélangées |
| Ring de logs pour la GUI | logger, GUI | mutex interne (feuille absolue) | perte silencieuse de lignes |
| Liste des imprimantes (elle ne fait que grandir) | GUI, serveur, annulation | écriture sous `lifecycle`, nombre publié en *release*, lu en *acquire* | lecture d'une case pas encore remplie |
| Compteur d'id de job | `job_create` (tout thread) | `atomic_fetch_add` | ids dupliqués |
| Flag d'annulation d'un job | serveur, imprimante | `atomic_bool` | lecture déchirée sans verrou |
| Seuil de log | tous | `atomic_int` | aucun verrou pour filtrer un message |

## 2. Ordre global des verrous (anti-interblocage)

```mermaid
flowchart LR
    LC["server.lifecycle"] --> Q["queue"]
    Q --> P0["printer[0]"] --> P1["printer[1]"] --> PN["printer[N-1]"]
    PN --> C["client[i]"]
    C --> H["server.history"]
    H --> S["stats"]
    S --> LG["log"]
    LG --> LR["log_ring"]
```

**Règle** : un thread qui tient le verrou X ne peut demander qu'un verrou situé **après**
X dans cette liste. Le graphe « attend après » ne peut donc pas contenir de cycle, et
l'interblocage (*deadlock*) est impossible : la condition d'attente circulaire de
Coffman est cassée.

Où l'imbrication se produit réellement :

| Chemin | Verrous imbriqués |
|---|---|
| `job_queue_pop` → handoff | queue → printer[i] |
| `server_cancel_job` (via `job_queue_with_lock`) | queue → printer[0..N-1] |
| `server_add_printer` | lifecycle → queue → printer[N] |
| `LOG_*` sous n'importe quel verrou | X → log → log_ring |

Corollaires :

- **Aucun callback « utilisateur » n'est appelé sous verrou**, à une exception près :
  le handoff, qui est interne et documenté. `on_done` est appelé hors de tout verrou.
- Un **sink de log ne logge jamais**, et `log_ring` ne logge jamais : le mutex du logger
  n'est pas récursif, ce serait un auto-deadlock.
- `server_stop` **relâche** `lifecycle` avant les `pthread_join`. Sinon un client bloqué
  dans `server_submit`, qui lit la phase, ne se terminerait jamais.

## 3. Invariants de la file

Ils sont vrais chaque fois que le mutex est relâché :

1. `size == len(fifo[HIGH]) + len(fifo[NORMAL]) + len(fifo[LOW])`
2. `0 <= size <= capacity`
3. tout job présent a `state == QUEUED` et `priority ==` l'indice de sa FIFO
4. `closed` ne repasse jamais à `false`
5. **avec le handoff** : sous le verrou de la file, tout job non terminé est soit dans une
   FIFO, soit dans exactement un `printer->current_job`

Pour le débogage, une fonction `static void check_invariants_locked(q)` appelée sous
`#ifdef PQ_DEBUG` à la fin de chaque push/pop attrape les bugs au plus près.

### Ajouter une imprimante sans casser l'invariant 5

`server_add_printer` lance un nouveau thread pendant que le serveur tourne. L'ordre
« lancer, puis publier » ouvre une fenêtre de course : le thread peut prendre un job alors
que `server_cancel_job` ne connaît pas encore son imprimante, et répond « introuvable ».
Les deux étapes se font donc **sous le verrou de la file** :

```mermaid
sequenceDiagram
    participant G as GUI
    participant S as serveur
    participant Q as verrou de la file
    participant T as nouveau thread
    G->>S: server_add_printer
    S->>S: lock(lifecycle), phase RUNNING ?
    S->>Q: lock(queue)
    S->>T: pthread_create
    T->>Q: job_queue_pop : attend le verrou
    S->>S: case N remplie, puis nombre = N + 1 (release)
    S->>Q: unlock(queue)
    Q-->>T: verrou obtenu, l'imprimante est déjà visible
    S->>S: unlock(lifecycle)
```

- `lifecycle` est tenu de bout en bout : un arrêt ne peut pas s'intercaler, donc
  `server_stop` n'oublie jamais de joindre la nouvelle imprimante.
- Les lecteurs ne prennent **aucun verrou** : une lecture *acquire* du nombre garantit que
  les cases correspondantes sont entièrement écrites.
- Il n'y a pas de suppression : retirer une case pendant qu'un autre thread la lit
  demanderait un mécanisme de récupération (compteur de références, par exemple).

## 4. Schémas canoniques

### Attendre une condition

```c
pthread_mutex_lock(&q->lock);
while (q->size == 0 && !q->closed) {      // WHILE : réveils intempestifs + concurrence
    pthread_cond_wait(&q->not_empty, &q->lock);
}
/* ici : prédicat vrai ET verrou détenu */
```

### Changer l'état puis signaler

```c
pthread_mutex_lock(&q->lock);
fifo_push_back(&q->fifos[job->priority], job);
q->size++;
pthread_cond_signal(&q->not_empty);       // signal : un seul consommateur suffit
pthread_mutex_unlock(&q->lock);
```

### Attente avec délai, interruptible

```c
struct timespec deadline;
time_deadline_from_now(&deadline, ms);    // calculé UNE fois, avant la boucle
while (!p->stop_requested && !job_is_cancel_requested(job)) {
    int rc = pthread_cond_timedwait(&p->wake, &p->lock, &deadline);
    if (rc == ETIMEDOUT) break;           // code de retour, pas errno
}
```

### `signal` ou `broadcast` ?

- `signal` : un seul thread peut progresser. Exemple : un job ajouté, donc un seul consommateur utile.
- `broadcast` : l'état change pour tout le monde (`close`, `take_all`), ou plusieurs
  prédicats différents attendent sur la même condition.

## 5. Les pièges, et où le projet les évite

| Piège | Symptôme | Parade dans le projet |
|---|---|---|
| `if` au lieu de `while` autour de `cond_wait` | pop sur une file vide, crash aléatoire | `while` systématique (voir `job_queue.h`) |
| Réveil perdu (*lost wakeup*) | thread endormi pour toujours | état modifié **sous le verrou**, puis signal |
| Interblocage (*deadlock*) | tout se fige | ordre global des verrous, aucun callback sous verrou |
| Famine (*starvation*) | les jobs BASSE ne passent jamais | *aging* : priorité effective = initiale − ⌊attente / seuil⌋ |
| Fenêtre de course pop → imprimante | annulation « introuvable » d'un job qui va pourtant s'imprimer | callback de handoff exécuté sous le verrou de la file |
| Use-after-free entre threads | crash dans la GUI | la GUI ne reçoit que des snapshots, propriété unique des jobs |
| `pthread_cancel` | mutex jamais rendu, fuites | arrêt coopératif : flags, `close()`, broadcast, `join` |
| `sleep()` dans un worker | pause et annulation ignorées pendant N secondes | `pthread_cond_timedwait` sur la condition `wake` |
| Appel GTK hors du thread principal | crash non reproductible | snapshot lu par un timer GTK, `log_ring` |
| `rand()`, `localtime()`, `strtok()` | data race sur un état global caché | `rng_t` par thread, `localtime_r`/`localtime_s` |
| `printf`/`malloc`/`lock` dans un handler de signal | interblocage si le signal arrive pendant un lock | le handler SIGINT pose un `volatile sig_atomic_t` et rien d'autre |
| Compteur `id++` non atomique | ids en double | `atomic_fetch_add` (`test_ids_unique_across_threads`) |
| Bloquer le thread GTK (`submit` en attente illimitée) | interface gelée | `server_submit(..., timeout_ms = 0)` depuis la GUI |

## 6. Séquence d'arrêt

```mermaid
flowchart TB
    A["server_stop(mode)"] --> B["lock(lifecycle) ; phase = STOPPING ; unlock"]
    B --> C["client_request_stop() x M<br/>réveille les clients qui attendent leur délai"]
    C --> D{"mode ?"}
    D -- ABORT --> E["job_queue_take_all()<br/>jobs restants CANCELLED et finalisés"]
    E --> F["printer_request_stop() x N<br/>impression interrompue entre deux pages (FAILED)"]
    F --> G
    D -- DRAIN --> R["printer_resume() des imprimantes en pause<br/>sinon la file ne se viderait jamais"]
    R --> G["job_queue_close()<br/>broadcast : débloque les push (file pleine) ET les pop"]
    G --> H["client_join() x M"]
    H --> I["printer_join() x N<br/>en DRAIN, les imprimantes ont vidé la file"]
    I --> K["job_queue_take_all() final<br/>job poussé pendant l'arrêt : CANCELLED"]
    K --> J["lock(lifecycle) ; phase = STOPPED ; unlock"]
```

Pourquoi fermer la file **avant** de joindre les clients ? Un client peut être bloqué dans
`job_queue_push` sur une file pleine, avec une attente illimitée. Seul `close()` le
réveille, puisque `client_request_stop` ne signale que la condition propre au client.

## 7. Sémaphores ou variables de condition ?

Avec des sémaphores POSIX, la version « classique » s'écrirait ainsi :

```c
sem_wait(&empty_slots); lock(m); insert(job); unlock(m); sem_post(&full_slots);   // producteur
sem_wait(&full_slots);  lock(m); job = remove(); unlock(m); sem_post(&empty_slots); // consommateur
```

| | Sémaphores | Mutex + conditions (retenu) |
|---|---|---|
| Ce qu'ils expriment | un **compteur** | un **prédicat quelconque** (`size == 0 && !closed`) |
| Fermeture de la file | il faut poster N jetons « factices » | `closed = true` + broadcast |
| Priorités, quota, aging | non (comptent sans regarder le contenu) | oui, le prédicat est libre |
| Timeout | `sem_timedwait` (absent sur macOS) | `pthread_cond_timedwait` |
| Portabilité | `sem_init` déprécié sur macOS | partout |

## 8. Comment prouver que ça marche

1. **Tests unitaires** (`test_job_queue`) : comportement mono-thread et réveils.
2. **Test de stress** (`test_stress`) : 20 000 jobs, 8 producteurs, 4 consommateurs, une
   capacité de 4. Aucun job ne doit être perdu ni dupliqué, et le test doit se terminer.
3. **ThreadSanitizer** (`make tsan`, Linux/WSL) : détecte les accès concurrents non
   synchronisés, même quand le test passe « par chance ».
4. **Helgrind** (`make helgrind`) : détecte les violations d'ordre de verrous, c'est-à-dire
   les interblocages potentiels, même s'ils ne se sont pas produits pendant l'exécution.
5. **Logs à `--log-level debug`** : ils montrent l'entrelacement réel des threads, ce qui
   donne de bonnes captures pour les slides.
