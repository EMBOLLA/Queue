feat(workers): phase 3, stats, imprimantes et clients simulés

- stats : sections critiques minimales, moyennes calculées hors verrou ;
- printer : impression page par page avec attente interruptible, pause,
  annulation coopérative, arrêt (job FAILED) ;
- client : RNG privé, délai interruptible, soumission hors verrou ;
- tests/test_workers.c : 11 tests, chaque module seul puis tous ensemble.

TSan et ASan propres sous Linux.

