# =============================================================================
#  printq : serveur d'impression réseau multi-thread (C11 + pthread + GTK4)
# =============================================================================
#  Usage rapide :
#    make                 build debug (lib core + application)
#    make release         build optimisé (-O2, NDEBUG)
#    make test            compile et lance toutes les suites de tests
#    make run             lance l'interface GTK          (ARGS="..." pour passer des options)
#    make headless        lance la simulation en terminal (ARGS="..." idem)
#    make tsan            tests sous ThreadSanitizer      (Linux / WSL uniquement)
#    make asan            tests sous AddressSanitizer+UBSan (Linux / WSL uniquement)
#    make helgrind        test de stress sous Valgrind/Helgrind (Linux / WSL)
#    make help            liste complète des cibles
#
#  Variables utiles :
#    BUILD=debug|release|tsan|asan   profil de compilation (défaut : debug)
#    V=1                             affiche les commandes complètes
#    CC=clang                        change de compilateur
#
#  IMPORTANT (Windows) : utiliser le `make` de MSYS2 (C:\msys64\usr\bin\make),
#  pas `mingw32-make` : les recettes utilisent un shell POSIX (mkdir -p, for...).
# =============================================================================

PROJECT    := printq
VERSION    := 0.1.0

BUILD      ?= debug
SRC_DIR    := src
TEST_DIR   := tests
BUILD_ROOT := build

# -----------------------------------------------------------------------------
#  Détection de la plateforme
# -----------------------------------------------------------------------------
UNAME_S := $(shell uname -s 2>/dev/null)
ifneq (,$(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)))
  PLATFORM := windows
  EXE      := .exe
else ifeq ($(UNAME_S),Darwin)
  PLATFORM := macos
  EXE      :=
else
  PLATFORM := linux
  EXE      :=
endif

# Un dossier de build PAR PLATEFORME : Windows et WSL partagent le même dossier
# source (/mnt/c/...). Sans cette séparation, make sous WSL trouve des .o Windows
# « à jour » et tente de les lier dans un binaire Linux.
OUT_DIR    := $(BUILD_ROOT)/$(PLATFORM)/$(BUILD)
OBJ_DIR    := $(OUT_DIR)/obj

# `cc` n'existe pas toujours sous MSYS2 : on force gcc sauf si l'utilisateur
# a explicitement fourni CC (ligne de commande ou environnement).
ifeq ($(origin CC),default)
  CC := gcc
endif
PKG_CONFIG ?= pkg-config

# -----------------------------------------------------------------------------
#  Flags de compilation
# -----------------------------------------------------------------------------
CSTD     := -std=c11
WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
            -Wmissing-prototypes -Wpointer-arith -Wcast-qual -Wformat=2 \
            -Wundef -Wvla -Wnull-dereference
DEFINES  := -D_POSIX_C_SOURCE=200809L -DPQ_VERSION=\"$(VERSION)\"
INCLUDES := -I$(SRC_DIR)
DEPFLAGS  = -MMD -MP

ifeq ($(PLATFORM),windows)
  # printf C99 conforme (%zu, %llu, PRIu64) + API Windows 10 pour la console.
  DEFINES += -D__USE_MINGW_ANSI_STDIO=1 -D_WIN32_WINNT=0x0A00
  # Au lancement, les DLL de la toolchain (GLib, GTK, winpthread...) doivent
  # passer AVANT d'éventuelles copies plus anciennes ailleurs dans le PATH
  # (QEMU, Anaconda, Git...). Sinon : exit 0xC0000139 (point d'entrée introuvable).
  TOOLCHAIN_BIN := $(shell dirname "$$(command -v $(CC))" 2>/dev/null)
  RUN_ENV       := PATH="$(TOOLCHAIN_BIN):$$PATH"
else
  RUN_ENV       :=
endif

ifeq ($(BUILD),debug)
  OPTFLAGS := -O0 -g3 -DPQ_DEBUG
  SANFLAGS :=
else ifeq ($(BUILD),release)
  OPTFLAGS := -O2 -DNDEBUG
  SANFLAGS :=
else ifeq ($(BUILD),tsan)
  OPTFLAGS := -O1 -g -DPQ_DEBUG
  SANFLAGS := -fsanitize=thread
else ifeq ($(BUILD),asan)
  OPTFLAGS := -O1 -g -DPQ_DEBUG -fno-omit-frame-pointer
  SANFLAGS := -fsanitize=address,undefined
else
  $(error BUILD='$(BUILD)' inconnu : utiliser debug, release, tsan ou asan)
endif

ifneq (,$(SANFLAGS))
  ifeq ($(PLATFORM),windows)
    $(error Les sanitizers ne sont pas supportés par gcc/MinGW : lance `make $(BUILD)` sous Linux ou WSL)
  endif
endif

CFLAGS  := $(CSTD) $(WARNINGS) $(OPTFLAGS) $(SANFLAGS) -pthread $(DEFINES) $(INCLUDES)
LDFLAGS := $(SANFLAGS) -pthread
LDLIBS  :=

ifeq ($(PLATFORM),linux)
  LDLIBS += -lm
endif

# -----------------------------------------------------------------------------
#  GTK4 (uniquement pour src/gui et l'édition de liens de l'application)
#  Les -I de GTK sont convertis en -isystem : les warnings des headers GLib/GTK
#  ne polluent pas notre build en -Wpedantic.
# -----------------------------------------------------------------------------
GTK_PKG        := gtk4
GTK_CFLAGS_RAW := $(shell $(PKG_CONFIG) --cflags $(GTK_PKG) 2>/dev/null)
GTK_LIBS       := $(shell $(PKG_CONFIG) --libs $(GTK_PKG) 2>/dev/null)
GTK_CFLAGS     := $(patsubst -I%,-isystem %,$(GTK_CFLAGS_RAW))

# -----------------------------------------------------------------------------
#  Sources / objets / binaires
# -----------------------------------------------------------------------------
CORE_SRCS := $(wildcard $(SRC_DIR)/util/*.c) $(wildcard $(SRC_DIR)/core/*.c) \
             $(wildcard $(SRC_DIR)/scene/*.c)
GUI_SRCS  := $(wildcard $(SRC_DIR)/gui/*.c)
APP_SRCS  := $(SRC_DIR)/main.c $(SRC_DIR)/headless.c
TEST_SRCS := $(wildcard $(TEST_DIR)/test_*.c)

CORE_OBJS := $(CORE_SRCS:%.c=$(OBJ_DIR)/%.o)
GUI_OBJS  := $(GUI_SRCS:%.c=$(OBJ_DIR)/%.o)
APP_OBJS  := $(APP_SRCS:%.c=$(OBJ_DIR)/%.o)
TEST_OBJS := $(TEST_SRCS:%.c=$(OBJ_DIR)/%.o)
# Binaire printq-cli : headless uniquement, SANS GTK (main.c recompilé avec -DPQ_NO_GUI).
# Plan B sur une machine sans GTK, et application complète sous TSan/ASan.
CLI_MAIN_OBJ := $(OBJ_DIR)/cli/main.o
HEADLESS_OBJ := $(OBJ_DIR)/$(SRC_DIR)/headless.o

ALL_OBJS  := $(CORE_OBJS) $(GUI_OBJS) $(APP_OBJS) $(TEST_OBJS) $(CLI_MAIN_OBJ)

CORE_LIB  := $(OUT_DIR)/lib$(PROJECT)_core.a
APP_BIN   := $(OUT_DIR)/$(PROJECT)$(EXE)
CLI_BIN   := $(OUT_DIR)/$(PROJECT)-cli$(EXE)
TEST_BINS := $(TEST_SRCS:$(TEST_DIR)/%.c=$(OUT_DIR)/tests/%$(EXE))
STRESS_BIN := $(OUT_DIR)/tests/test_stress$(EXE)

# Variables ciblées : seuls les objets GUI voient les headers GTK,
# seuls les tests voient le dossier tests/ (minitest.h).
$(GUI_OBJS):  EXTRA_CFLAGS := $(GTK_CFLAGS)
$(TEST_OBJS): EXTRA_CFLAGS := -I$(TEST_DIR)

# Prérequis « order-only » : on vérifie GTK avant de compiler le moindre fichier
# GUI, sans pour autant forcer leur recompilation à chaque build.
$(GUI_OBJS): | check-gtk

ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# -----------------------------------------------------------------------------
#  Cibles principales
# -----------------------------------------------------------------------------
.PHONY: all core app cli tests test run headless release debug tsan asan helgrind \
        check-gtk compile-flags format clean distclean help info

.DEFAULT_GOAL := all

all: core app

core: $(CORE_LIB)

app: check-gtk $(APP_BIN)

cli: $(CLI_BIN)

tests: $(TEST_BINS)

# Lance toutes les suites, même si l'une échoue, puis résume.
test: $(TEST_BINS)
	@fail=0; total=0; \
	for t in $(TEST_BINS); do \
	    total=$$((total + 1)); \
	    printf '\n\033[1m==> %s\033[0m\n' "$$t"; \
	    $(RUN_ENV) ./$$t || fail=$$((fail + 1)); \
	done; \
	printf '\n'; \
	if [ $$fail -ne 0 ]; then \
	    printf '\033[31m%d/%d suite(s) en échec\033[0m\n' $$fail $$total; exit 1; \
	fi; \
	printf '\033[32m%d/%d suites OK\033[0m\n' $$total $$total

run: app
	$(RUN_ENV) ./$(APP_BIN) $(ARGS)

# Le mode console n'a pas besoin de GTK : on lance printq-cli.
headless: cli
	$(RUN_ENV) ./$(CLI_BIN) $(ARGS)

release:
	@$(MAKE) --no-print-directory BUILD=release all

debug:
	@$(MAKE) --no-print-directory BUILD=debug all

tsan:
	@$(MAKE) --no-print-directory BUILD=tsan test

asan:
	@$(MAKE) --no-print-directory BUILD=asan test

helgrind: $(STRESS_BIN)
ifeq ($(PLATFORM),windows)
	@echo "Valgrind/Helgrind n'existe pas sous Windows : lance 'make helgrind' sous WSL." && exit 1
else
	valgrind --tool=helgrind --error-exitcode=1 ./$(STRESS_BIN)
endif

# Vérifie que pkg-config sait réellement fournir les flags de GTK4, et affiche
# SA raison en cas d'échec. « GTK installé » ne suffit pas : il faut les headers
# (paquet -dev) ET un pkg-config qui accepte toute la chaîne de dépendances.
ifeq ($(PLATFORM),windows)
  GTK_HINT := echo "  MSYS2 : un paquet manque ou n'est pas à la bonne version (mise à jour partielle)."; \
              echo "          Dans le terminal MSYS2 UCRT64 : pacman -Syu  (relancer s'il le demande),"; \
              echo "          puis : pacman -S --needed mingw-w64-ucrt-x86_64-gtk4 mingw-w64-ucrt-x86_64-pkgconf";
else
  GTK_HINT := echo "  Debian / Ubuntu / Kali : sudo apt install build-essential pkg-config libgtk-4-dev"; \
              echo "  (libgtk-4-1 ou libgtk-3-0 seuls ne suffisent pas : il faut le paquet -dev)";
endif

check-gtk:
	@if ! command -v $(PKG_CONFIG) >/dev/null 2>&1; then \
	    echo "ERREUR : '$(PKG_CONFIG)' est introuvable, impossible de localiser GTK4."; \
	    $(GTK_HINT) \
	    exit 1; \
	fi; \
	if ! $(PKG_CONFIG) --exists --print-errors $(GTK_PKG); then \
	    echo ""; \
	    echo "ERREUR : pkg-config ne peut pas fournir les flags de $(GTK_PKG) (raison ci-dessus)."; \
	    $(GTK_HINT) \
	    echo "  Astuce : 'make core' et 'make test' fonctionnent sans GTK."; \
	    exit 1; \
	fi

# -----------------------------------------------------------------------------
#  Règles de construction
# -----------------------------------------------------------------------------
$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(@D)
	@printf '  AR      %s\n' "$@"
	$(Q)$(AR) rcs $@ $^

$(APP_BIN): $(APP_OBJS) $(GUI_OBJS) $(CORE_LIB)
	@mkdir -p $(@D)
	@printf '  LD      %s\n' "$@"
	$(Q)$(CC) $(LDFLAGS) -o $@ $(APP_OBJS) $(GUI_OBJS) $(CORE_LIB) $(GTK_LIBS) $(LDLIBS)

$(CLI_BIN): $(CLI_MAIN_OBJ) $(HEADLESS_OBJ) $(CORE_LIB)
	@mkdir -p $(@D)
	@printf '  LD      %s\n' "$@"
	$(Q)$(CC) $(LDFLAGS) -o $@ $(CLI_MAIN_OBJ) $(HEADLESS_OBJ) $(CORE_LIB) $(LDLIBS)

# main.c compilé une seconde fois, sans GTK : seul le mode headless existe.
$(CLI_MAIN_OBJ): $(SRC_DIR)/main.c
	@mkdir -p $(@D)
	@printf '  CC      %s (cli)\n' "$<"
	$(Q)$(CC) $(CFLAGS) -DPQ_NO_GUI $(DEPFLAGS) -c $< -o $@

# Les tests n'utilisent que la lib core : aucune dépendance à GTK.
$(OUT_DIR)/tests/%$(EXE): $(OBJ_DIR)/$(TEST_DIR)/%.o $(CORE_LIB)
	@mkdir -p $(@D)
	@printf '  LD      %s\n' "$@"
	$(Q)$(CC) $(LDFLAGS) -o $@ $< $(CORE_LIB) $(LDLIBS)

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(@D)
	@printf '  CC      %s\n' "$<"
	$(Q)$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(ALL_OBJS:.o=.d)

# Les .o des tests sont des intermédiaires d'une règle à motif : sans ceci,
# make les supprime après l'édition de liens et recompile tout à chaque fois.
.SECONDARY: $(TEST_OBJS)

# -----------------------------------------------------------------------------
#  Outillage
# -----------------------------------------------------------------------------
# Génère compile_flags.txt pour clangd (autocomplétion VS Code / Neovim).
compile-flags:
	@printf '%s\n' $(CSTD) -I$(SRC_DIR) -I$(TEST_DIR) -D_POSIX_C_SOURCE=200809L \
	    $(if $(filter windows,$(PLATFORM)),-D__USE_MINGW_ANSI_STDIO=1) \
	    $(GTK_CFLAGS_RAW) > compile_flags.txt
	@echo "compile_flags.txt généré"

format:
	clang-format -i $(CORE_SRCS) $(GUI_SRCS) $(APP_SRCS) $(TEST_SRCS) \
	    $(wildcard $(SRC_DIR)/*.h $(SRC_DIR)/*/*.h $(TEST_DIR)/*.h)

clean:
	rm -rf $(BUILD_ROOT)

distclean: clean
	rm -rf logs compile_flags.txt

info:
	@echo "Plateforme : $(PLATFORM) ($(UNAME_S))"
	@echo "Compilateur: $(CC) -> $$($(CC) --version | head -n1)"
	@echo "Profil     : $(BUILD)"
	@echo "GTK4       : $$($(PKG_CONFIG) --modversion $(GTK_PKG) 2>/dev/null || echo 'absent')"

help:
	@echo "Cibles :"
	@echo "  all (défaut)  lib core + application ($(APP_BIN))"
	@echo "  core          uniquement $(CORE_LIB) (sans GTK)"
	@echo "  test          compile et lance les tests"
	@echo "  run           lance l'UI GTK           ex: make run ARGS='--printers 4'"
	@echo "  cli           printq-cli : mode headless seul, compilé SANS GTK"
	@echo "  headless      lance printq-cli         ex: make headless ARGS='--clients 8'"
	@echo "  release       build optimisé"
	@echo "  tsan / asan   tests sous sanitizers (Linux/WSL)"
	@echo "  helgrind      test de stress sous Helgrind (Linux/WSL)"
	@echo "  compile-flags génère compile_flags.txt pour clangd"
	@echo "  format        clang-format sur tout le code"
	@echo "  info          plateforme / compilateur / GTK détectés"
	@echo "  check-gtk     diagnostique l'installation de GTK4"
	@echo "  clean         supprime build/ (toutes plateformes)"
