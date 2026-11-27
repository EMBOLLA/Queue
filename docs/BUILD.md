# Compilation

## Windows : MSYS2 UCRT64

1. Installer [MSYS2](https://www.msys2.org/), puis dans le terminal **MSYS2 UCRT64** :

   ```sh
   pacman -S --needed make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf \
                      mingw-w64-ucrt-x86_64-gtk4 mingw-w64-ucrt-x86_64-gdb
   ```

2. Compiler, au choix :
   - depuis le terminal **MSYS2 UCRT64** : `make` ;
   - depuis **PowerShell**, avec MSYS2 en tête du PATH :

     ```powershell
     $env:PATH = "C:\msys64\ucrt64\bin;C:\msys64\usr\bin;" + $env:PATH
     make
     ```

### Pièges connus sous Windows

| Symptôme | Cause | Solution |
|---|---|---|
| `Cannot create temporary file in C:\WINDOWS\` | `make` lancé depuis **Git Bash** : le runtime MSYS de Git et celui de MSYS2 se mélangent, gcc perd `TMP` | Utiliser le terminal UCRT64 ou PowerShell |
| `mkdir: syntaxe incorrecte`, `for` inconnu | `mingw32-make` utilise `cmd.exe` | Utiliser `make` (`C:\msys64\usr\bin\make.exe`) |
| `libgtk-4-1.dll introuvable` au lancement | `C:\msys64\ucrt64\bin` absent du PATH | L'ajouter au PATH (ou lancer depuis UCRT64) |
| `make tsan` / `make asan` refusés | gcc/MinGW ne supporte pas les sanitizers | Utiliser WSL |

## Linux / WSL (Debian, Ubuntu)

```sh
sudo apt install build-essential pkg-config libgtk-4-dev gdb valgrind
make && make test
make tsan        # ThreadSanitizer : détecte les data races à l'exécution
make asan        # AddressSanitizer + UBSan : fuites, use-after-free, UB
make helgrind    # Valgrind/Helgrind sur le test de stress
```

> Il faut valider sous Linux avant le rendu : si le correcteur compile sous Linux, c'est
> `pthread` natif (NPTL) qui s'exécutera, pas winpthreads.

## Cibles du Makefile

| Cible | Effet |
|---|---|
| `make` / `make all` | lib `libprintq_core.a` + `printq` (profil debug) |
| `make core` | uniquement la lib core (sans GTK) |
| `make test` | compile et lance toutes les suites, puis affiche le bilan |
| `make run ARGS="..."` | lance l'interface GTK |
| `make headless ARGS="..."` | lance la simulation console |
| `make release` | build `-O2 -DNDEBUG` dans `build/release/` |
| `make tsan` / `make asan` | tests sous sanitizers (Linux/WSL) |
| `make helgrind` | test de stress sous Helgrind (Linux/WSL) |
| `make compile-flags` | génère `compile_flags.txt` pour clangd |
| `make format` | `clang-format` sur tout le code |
| `make info` | plateforme, compilateur et version de GTK détectés |
| `make clean` | supprime `build/` |

Variables : `BUILD=debug|release|tsan|asan`, `V=1` (commandes complètes), `CC=clang`.

## Organisation du build

- Build hors des sources : `build/<profil>/obj/...`, dépendances d'en-têtes automatiques (`-MMD -MP`).
- `src/util` et `src/core` sont compilés en **bibliothèque statique** : les tests s'y lient
  **sans GTK**.
- Les flags GTK ne sont appliqués qu'à `src/gui/*`. Les `-I` de GTK deviennent des
  `-isystem`, pour que les warnings des en-têtes GLib n'apparaissent pas en `-Wpedantic`.
- Warnings : `-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes
  -Wformat=2 -Wvla ...`. L'objectif est **zéro warning**.
