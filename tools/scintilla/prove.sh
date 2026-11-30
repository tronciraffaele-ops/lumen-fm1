#!/bin/bash
# SCINTILLA: le prove dei suoni cambiati, sul Mac (lo stesso codice dell'FM-1, senza FMA).
#   tools/scintilla/prove.sh batteria     la batteria nuova contro quella di noctis 3.9.1 (git fa41b0f): ogni kit e voce
#   tools/scintilla/prove.sh costo        istruzioni per campione della batteria, prima e dopo, kit per kit
#   tools/scintilla/prove.sh basso DIR    volumi dei modelli del basso, costo, e le linee acide in WAV in DIR
set -e
cd "$(dirname "$0")/../.."
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
F=(-O2 -std=c99 -w -ffp-contract=off -fno-vectorize -fno-slp-vectorize -DPLAT_HOST -Ibase/include -Iengine/dsp)
git show fa41b0f:engine/dsp/ikeda.c > "$W/ikeda_old.c"
instr() { /usr/bin/time -l "$@" 2>&1 >/dev/null | awk '/instructions retired/ {print $1}'; }
case "$1" in
batteria)
    cc "${F[@]}" -Dikeda_init=old_init -Dikeda_trigger_voice=old_trigger -Dikeda_render=old_render \
       -Dikeda_load_pattern=old_load -Dikeda_generate=old_gen -Dikeda_evolve_once=old_evolve -Dikeda_on_step=old_step \
       -c "$W/ikeda_old.c" -o "$W/old.o"
    cc "${F[@]}" -c engine/dsp/ikeda.c -o "$W/new.o"
    cc "${F[@]}" tools/scintilla/batteria_confronto.c "$W/old.o" "$W/new.o" -o "$W/t" -lm && "$W/t" ;;
costo)
    cc "${F[@]}" -o "$W/o" tools/scintilla/batteria_costo.c "$W/ikeda_old.c" -lm
    cc "${F[@]}" -o "$W/n" tools/scintilla/batteria_costo.c engine/dsp/ikeda.c -lm
    for kit in 0 1 2 3 4 5 6 7 8 9; do
        o=$(( $(instr "$W/o" $kit 10 12) - $(instr "$W/o" $kit 0 12) )); n=$(( $(instr "$W/n" $kit 10 12) - $(instr "$W/n" $kit 0 12) ))
        echo "kit $kit, 12 voci insieme: prima $((o / 441000)), dopo $((n / 441000)) istruzioni per campione"
    done ;;
basso)
    cc -O2 -std=c99 -w -ffp-contract=off -DPLAT_HOST -DFRASIL_FS_CONST -DFRS_LEAD=1 -Iengine/dsp -o "$W/b" \
       tools/scintilla/basso.c engine/dsp/bass.c -lm
    "$W/b" livelli
    for m in 3 8 9 10; do echo "modello $m: $(( ($(instr "$W/b" costo $m 10) - $(instr "$W/b" costo $m 0)) / 441000 )) istruzioni per campione"; done
    [ -n "$2" ] && mkdir -p "$2" && "$W/b" wav "$2" && echo "WAV in $2" ;;
*) echo "uso: prove.sh batteria | costo | basso [DIR]"; exit 2 ;;
esac
