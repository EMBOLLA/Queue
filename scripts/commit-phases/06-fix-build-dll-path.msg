fix(build): placer les DLL de la toolchain en tête du PATH au lancement

Des copies plus anciennes de GLib, Pango ou winpthread (QEMU, Anaconda)
peuvent passer avant MSYS2 dans le PATH : l'exécutable se ferme alors avec le
code 0xC0000139. make run, make headless et make test préfixent le PATH avec
le dossier du compilateur. Cause et contournement documentés dans BUILD.md.
