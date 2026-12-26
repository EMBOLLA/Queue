build: un dossier de build par plateforme et un diagnostic GTK explicite

- build/<plateforme>/<profil> : Windows et WSL partagent le dossier source,
  make sous WSL ne réutilise plus les .o compilés pour Windows.
- check-gtk réactivé : affiche la vraie raison donnée par pkg-config (paquet
  -dev manquant, mise à jour MSYS2 partielle) et la commande à lancer. Il est
  vérifié avant toute compilation de src/gui (prérequis order-only).
- BUILD.md : causes et solutions correspondantes.

