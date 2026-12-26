feat(job_queue): phase 2, file bornée à priorités thread-safe

- 3 FIFO intrusives : push et pop en O(1), aucune allocation sous verrou ;
- mutex + not_empty / not_full, attentes dans des while, délai via
  pthread_cond_timedwait, close() en double broadcast ;
- quota par utilisateur, aging sans état (initiale - attente / seuil) ;
- handoff sous le verrou de la file : annulation sans fenêtre de course ;
- invariants vérifiés en debug après chaque opération.

test_job_queue (13/13) et test_stress (20 000 jobs) passent, TSan et ASan
propres.

