#!/usr/bin/env bash
# =============================================================================
#  commit-phases.sh : commite le travail phase par phase, un message par phase.
# =============================================================================
#  Chaque phase est un patch (NN-nom.patch) accompagné de son message de commit
#  (NN-nom.msg, conventional commits). Pour chaque phase, le script :
#    1. affiche le titre, le message et les fichiers touchés ;
#    2. demande confirmation ;
#    3. applique le patch à l'INDEX uniquement (git apply --cached) ;
#    4. commite avec le message.
#  Tes fichiers ne sont jamais modifiés : le script ne touche qu'à l'index.
#
#  Reprise : une phase dont le titre de commit existe déjà dans l'historique
#  est sautée. On peut donc quitter (q) à tout moment et relancer plus tard
#  (ne pas modifier la 1re ligne d'un .msg entre deux lancements).
#
#  Usage (depuis la racine du dépôt) :
#    bash scripts/commit-phases/commit-phases.sh            # interactif
#    bash scripts/commit-phases/commit-phases.sh --dry-run  # affiche sans rien faire
#    bash scripts/commit-phases/commit-phases.sh --yes      # tout commiter sans question
#
#  Les messages sont modifiables : il suffit d'éditer les fichiers .msg avant
#  de lancer le script (première ligne = titre du commit).
# =============================================================================
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$DIR" rev-parse --show-toplevel)"
cd "$ROOT"

YES=0
DRY=0

usage() {
    sed -n '2,24p' "${BASH_SOURCE[0]}" | sed 's/^#  \{0,1\}//'
}

for arg in "$@"; do
    case "$arg" in
    -y | --yes) YES=1 ;;
    -n | --dry-run) DRY=1 ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        echo "Option inconnue : $arg (voir --help)" >&2
        exit 2
        ;;
    esac
done

if [ -t 1 ]; then
    BOLD=$'\033[1m' DIM=$'\033[2m' GREEN=$'\033[32m' YELLOW=$'\033[33m' RED=$'\033[31m' RESET=$'\033[0m'
else
    BOLD="" DIM="" GREEN="" YELLOW="" RED="" RESET=""
fi

# Sous Windows, `bash` dans PowerShell peut être celui de WSL, avec un git sans
# identité : on vérifie avant de commencer plutôt que d'échouer au 1er commit.
if [ "$DRY" -eq 0 ] && [ -z "$(git config user.email || true)" ]; then
    echo "${RED}git n'a pas d'identité ici (user.email vide).${RESET}"
    echo "Sous Windows, lance le script avec le bash de Git for Windows :"
    echo "  & \"C:\\Program Files\\Git\\bin\\bash.exe\" scripts/commit-phases/commit-phases.sh"
    exit 1
fi

# Un index déjà chargé se mélangerait au premier commit : on refuse.
if ! git diff --cached --quiet; then
    echo "${RED}Des changements sont déjà indexés.${RESET}"
    echo "Lance 'git reset' (tes fichiers ne bougent pas), puis relance ce script."
    exit 1
fi

# Dry-run : les patchs dépendent les uns des autres, on les applique donc sur
# une COPIE de l'index (jamais commitée, supprimée à la fin).
if [ "$DRY" -eq 1 ]; then
    TMP_INDEX="$(mktemp)"
    cp "$(git rev-parse --git-path index)" "$TMP_INDEX"
    export GIT_INDEX_FILE="$TMP_INDEX"
    trap 'rm -f "$TMP_INDEX"' EXIT
fi

shopt -s nullglob
patches=("$DIR"/[0-9][0-9]-*.patch)
if [ ${#patches[@]} -eq 0 ]; then
    echo "Aucun patch trouvé dans $DIR" >&2
    exit 1
fi

total=${#patches[@]}
done_count=0
index=0

for patch in "${patches[@]}"; do
    index=$((index + 1))
    name="$(basename "$patch" .patch)"
    msg="$DIR/$name.msg"
    if [ ! -f "$msg" ]; then
        echo "${RED}Message manquant : $msg${RESET}" >&2
        exit 1
    fi
    title="$(head -n 1 "$msg")"

    echo
    echo "${BOLD}[$index/$total] $title${RESET}"

    # Déjà commitée ? (un commit porte déjà ce titre dans l'historique)
    if git log --format=%s | grep -Fxq -- "$title"; then
        echo "${DIM}  déjà commitée, phase sautée${RESET}"
        done_count=$((done_count + 1))
        continue
    fi
    if ! git apply --cached --check "$patch" 2>/dev/null; then
        echo "${RED}  Ce patch ne s'applique pas sur le HEAD actuel.${RESET}"
        echo "  Les phases doivent être commitées dans l'ordre, à partir du commit"
        echo "  de mise en place du dépôt. Détail :"
        git apply --cached --check "$patch" || true
        exit 1
    fi

    echo "${DIM}--- message ---${RESET}"
    sed 's/^/  /' "$msg"
    echo "${DIM}--- fichiers ---${RESET}"
    git apply --cached --stat "$patch" | sed 's/^/ /'

    if [ "$DRY" -eq 1 ]; then
        git apply --cached "$patch" # index temporaire : prépare la phase suivante
        echo "${YELLOW}  (dry-run : rien n'est commité)${RESET}"
        continue
    fi

    if [ "$YES" -eq 0 ]; then
        while true; do
            read -r -p "Commiter cette phase ? [o]ui / [q]uitter : " answer
            case "$answer" in
            o | O | y | Y | oui) break ;;
            q | Q)
                echo "Arrêt. Relance le script pour reprendre à cette phase."
                exit 0
                ;;
            *) echo "Réponds o ou q (les phases dépendent les unes des autres)." ;;
            esac
        done
    fi

    git apply --cached "$patch"
    git commit -q -F "$msg"
    echo "${GREEN}  commit $(git log -1 --format='%h')${RESET}"
    done_count=$((done_count + 1))
done

echo
if [ "$DRY" -eq 1 ]; then
    echo "Dry-run terminé : $total phase(s) examinée(s), aucun commit créé."
    exit 0
fi
echo "${BOLD}$done_count/$total phase(s) commitée(s).${RESET}"
git log --oneline -n "$total"

# Ce qui reste dans tes fichiers (hors ce dossier de scripts) après les commits.
leftover="$(git status --porcelain -- . ':(exclude)scripts/commit-phases')"
if [ -z "$leftover" ]; then
    echo "${GREEN}Tes fichiers correspondent exactement au dernier commit.${RESET}"
else
    echo "${YELLOW}Modifications encore présentes dans tes fichiers (non commitées) :${RESET}"
    echo "$leftover"
fi
echo "Le dossier scripts/commit-phases n'est pas commité : supprime-le ou commite-le, au choix."
