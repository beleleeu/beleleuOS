#!/bin/sh
# Gera as fontes da interface em gui/fonts/ (arquivos .c do LVGL).
#
#   Inter (SIL OFL)         texto, com acentos (Latin-1) + icones
#   Cascadia Mono (SIL OFL) terminal
#   Font Awesome 5 Free     icones (ja vem no LVGL: scripts/built_in_font)
#
# Os .c gerados ficam no repositorio, entao o build normal NAO precisa disto.
# Uso: tools/gen-fonts.sh   (precisa de node/npx, curl e unzip)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/gui/fonts"
WORK=${WORK:-"$ROOT/work/fonts"}
mkdir -p "$OUT" "$WORK"
cd "$WORK"

[ -f Inter-4.1.zip ] || curl -fsSL -o Inter-4.1.zip https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip
[ -f Cascadia.zip ] || curl -fsSL -o Cascadia.zip https://github.com/microsoft/cascadia-code/releases/download/v2407.24/CascadiaCode-2407.24.zip
unzip -o -q Inter-4.1.zip -d inter
unzip -o -q Cascadia.zip -d cascadia
FA=${FA:-"$ROOT/lvgl/scripts/built_in_font/FontAwesome5-Solid+Brands+Regular.woff"}
[ -f "$FA" ] || { echo "falta $FA (rode ./build.sh antes para baixar o LVGL)"; exit 1; }

REG=inter/extras/ttf/Inter-Regular.ttf
SEMI=inter/extras/ttf/Inter-SemiBold.ttf
MONO=cascadia/ttf/static/CascadiaMono-Regular.ttf
CONV="npx --yes lv_font_conv@1.5.2"

# Latin-1 + pontuacao tipografica usada nos textos
TEXT=0x20-0x7E,0xA0-0xFF,0x2013,0x2014,0x2018,0x2019,0x201C,0x201D,0x2022,0x2026,0x2192
# icones (Font Awesome 5 solid) - mesma lista de gui/desktop/icons.h
ICONS=0xF120,0xF07B,0xF07C,0xF15B,0xF15C,0xF03E,0xF013,0xF1DE,0xF1EC,0xF249,0xF044,0xF201,0xF0AE,0xF05A,0xF108,0xF1EB,0xF6FF,0xF240,0xF242,0xF243,0xF244,0xF0E7,0xF0F3,0xF011,0xF01E,0xF2F5,0xF023,0xF002,0xF00D,0xF2D1,0xF2D0,0xF2D2,0xF067,0xF068,0xF060,0xF062,0xF015,0xF1F8,0xF0C5,0xF0EA,0xF0C4,0xF304,0xF0C7,0xF00C,0xF053,0xF054,0xF021,0xF11C,0xF007,0xF2DB,0xF538,0xF0A0,0xF017,0xF133,0xF53F,0xF3FD,0xF065,0xF066,0xF00E,0xF010,0xF141,0xF028,0xF65E,0xF061,0xF071,0xF0C9,0xF54E,0xF11B,0xF019,0xF466,0xF186,0xF185,0xF06C,0xF294,0xF043,0xF6A9,0xF269,0xF392,0xF1BC,0xF268,0xF04B,0xF1FC,0xF1B6,0xF121,0xF0AC

gen() { # nome tamanho args...
    name=$1; size=$2; shift 2
    $CONV --no-compress --no-prefilter --bpp 4 --size "$size" --format lvgl \
        --lv-include lvgl.h -o "$OUT/$name.c" "$@"
    # LVGL 9: a fonte e sempre const (LV_FONT_DECLARE) e o caminho local nao interessa
    sed -i -e 's/^lv_font_t \(bl_[a-z0-9_]*\) = {/const lv_font_t \1 = {/' \
        -e 's| -o [^ ]*/gui/fonts/| -o gui/fonts/|' \
        -e 's| --font [^ ]*/\([^/ ]*\.woff\)| --font \1|' "$OUT/$name.c"
    echo "  $name"
}

for s in 12 13 14 16 18 20 24 28; do
    gen bl_inter_$s $s --font $REG -r $TEXT --font "$FA" -r $ICONS
done
for s in 14 16 18 20 24 28; do
    gen bl_inter_semi_$s $s --font $SEMI -r $TEXT
done
for s in 16 20 24 28 32 40 48; do
    gen bl_icons_$s $s --font "$FA" -r $ICONS
done
for s in 13 15 18; do
    gen bl_mono_$s $s --font $MONO -r 0x20-0x7E,0xA0-0xFF,0x2500-0x257F,0x2580-0x259F
done

cp inter/LICENSE.txt "$OUT/LICENSE-Inter.txt"
curl -fsSL -o "$OUT/LICENSE-CascadiaMono.txt" https://raw.githubusercontent.com/microsoft/cascadia-code/main/LICENSE
cat > "$OUT/LICENSE-FontAwesome.txt" <<'EOF'
Font Awesome Free 5 (icones), distribuido com o LVGL.
Fontes: SIL OFL 1.1 - https://fontawesome.com/license/free
EOF
echo "fontes em $OUT"
