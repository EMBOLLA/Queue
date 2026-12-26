feat(job): phase 1, cycle de vie des jobs et identifiants atomiques

job_create attribue les ids avec atomic_fetch_add et initialise le flag
d'annulation avec atomic_init ; en debug, job_destroy refuse un job encore
chaîné dans une file. test_job passe (6/6) sous Windows et Linux, TSan propre.

