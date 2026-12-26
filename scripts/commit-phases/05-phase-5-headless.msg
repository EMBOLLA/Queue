feat(headless): phase 5, mode console, Ctrl+C et binaire printq-cli sans GTK

- progression chaque seconde et rapport final aligné (largeur UTF-8) ;
- SIGINT : le gestionnaire ne pose qu'un volatile sig_atomic_t ; sigaction
  sous POSIX, signal() sous MinGW ; un second Ctrl+C force l'arrêt ;
- make cli : printq-cli compilé sans GTK (main.c avec -DPQ_NO_GUI), utilisé
  par make headless.

