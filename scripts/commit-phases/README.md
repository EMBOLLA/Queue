# Commiter le travail phase par phase

Ce dossier contient un patch et un message de commit par phase. Le script les
rejoue dans l'ordre, en demandant confirmation avant chaque commit.

| Fichier | Commit |
|---|---|
| `00-build-dossiers-par-plateforme` | `build:` dossiers de build par plateforme, diagnostic GTK |
| `01-phase-1-job` | `feat(job):` phase 1 |
| `02-phase-2-job-queue` | `feat(job_queue):` phase 2 |
| `03-phase-3-workers` | `feat(workers):` phase 3 |
| `04-phase-4-server` | `feat(server):` phase 4 |
| `05-phase-5-headless` | `feat(headless):` phase 5 |
| `06-fix-build-dll-path` | `fix(build):` DLL MSYS2 en tête du PATH |
| `07-phase-7-gui` | `feat(gui):` phase 7 |

## Utilisation

Depuis la racine du dépôt.

**PowerShell** : utilise le bash de Git for Windows. Un simple `bash` lance celui de
WSL, dont le git n'a pas ton identité (le script le détecte et s'arrête).

```powershell
& "C:\Program Files\Git\bin\bash.exe" scripts/commit-phases/commit-phases.sh --dry-run
```

```powershell
& "C:\Program Files\Git\bin\bash.exe" scripts/commit-phases/commit-phases.sh
```

**Git Bash, MSYS2 ou Linux** :

```sh
bash scripts/commit-phases/commit-phases.sh --dry-run   # voir ce qui sera fait
bash scripts/commit-phases/commit-phases.sh             # commiter, avec confirmation
```

- `o` commite la phase affichée, `q` arrête ; relancer le script reprend là où tu
  t'es arrêté (les phases déjà commitées sont sautées).
- `--yes` commite tout sans poser de question.
- Pour changer un message, modifie le fichier `.msg` correspondant avant de lancer
  le script (la première ligne est le titre du commit).
- Le script n'applique les patchs qu'à l'**index** (`git apply --cached`) : tes fichiers
  ne sont jamais modifiés.

Une fois tout commité, ce dossier peut être supprimé.
