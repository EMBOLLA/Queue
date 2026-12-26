feat(gui): phase 7, interface GTK4 temps réel

- timer GTK de 100 ms qui lit un snapshot du serveur et vide le ring de
  logs : aucun worker n'appelle GTK ;
- cartes d'imprimantes (progression, pause), file avec annulation,
  historique, journal coloré borné, barre de statistiques ;
- soumission non bloquante (délai 0), fermeture de la fenêtre = arrêt ABORT.

Les clics (soumettre, annuler, pause) restent à valider à la main.
