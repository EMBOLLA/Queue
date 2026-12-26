feat(server): phase 4, orchestration et arrêt DRAIN / ABORT

Ordre des verrous respecté sur tous les chemins ; phase RUNNING avant le
lancement des clients ; annulation atomique « en file ou en impression » ;
l'arrêt ferme la file avant les join, relance les imprimantes en pause en
DRAIN et rattrape les jobs tardifs en ABORT.

make test : 6/6 suites sous Windows et Linux, TSan et ASan propres.

