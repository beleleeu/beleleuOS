#!/usr/bin/env bash
# Gera o repositorio de pacotes do bpkg/Loja em repo/ (index + pkgs/*.tar.gz).
#
#   tools/build-repo.sh
#
# Os programas sao compilados estaticos (nao dependem de nenhuma biblioteca do
# beleleuOS). Compilador: CC (padrao "gcc -static"; com zig: CC="zig cc -target
# x86_64-linux-musl"). Depois de rodar, faca commit de repo/ e push: o bpkg
# baixa direto do GitHub (raw.githubusercontent.com).
#
# Para adicionar um pacote: crie a pasta em $WORK/pkg/NOME (bin/, LICENSE...)
# e chame "empacota" abaixo com versao, categoria, comando, titulo e descricao.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/packages/src"
WORK="${WORK:-$ROOT/work/repo}"
OUT="$ROOT/repo"
CC="${CC:-gcc -static}"
CFLAGS="${CFLAGS:--O2 -s}"
LUA_VERSION=5.4.7
LUA_SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30   # conferido em lua.org/ftp
SQLITE_YEAR=2026
SQLITE_VERSION=3540100   # 3.54.1 (sha3-256 conferido no sqlite.org)
SQLITE_SHA256=0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9

mkdir -p "$WORK/dl" "$OUT/pkgs"
rm -rf "$WORK/pkg"
: > "$WORK/index"

baixa() { # url arquivo sha256
  local f="$WORK/dl/$2"
  [[ -f "$f" ]] || curl -fsSL -o "$f.part" "$1" && { [[ -f "$f" ]] || mv "$f.part" "$f"; }
  echo "$3  $f" | sha256sum -c --quiet - || { echo "ERRO: $2 nao confere (sha256)"; rm -f "$f"; exit 1; }
}

cc() { # saida fontes...
  local out=$1; shift
  # shellcheck disable=SC2086
  $CC $CFLAGS -o "$out" "$@"
}

empacota() { # nome versao categoria comando titulo descricao
  local n=$1 v=$2 dir="$WORK/pkg/$1"
  local tgz="$OUT/pkgs/$n-$v.tar.gz"
  chmod 0755 "$dir"/bin/* 2>/dev/null || true
  # tar deterministico: mesmo conteudo = mesmo sha256 (nao suja o git a toa)
  ( cd "$dir" && find . -mindepth 1 -print | LC_ALL=C sort |
      tar --no-recursion --owner=0 --group=0 --numeric-owner --mtime='2024-01-01 00:00Z' \
          -cf - -T - ) | gzip -n -9 > "$tgz.tmp"
  mv "$tgz.tmp" "$tgz"
  local size sum
  size=$(wc -c < "$tgz" | tr -d ' ')
  sum=$(sha256sum "$tgz" | cut -d' ' -f1)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$n" "$v" "$size" "$sum" "$3" "$4" "$5" "$6" >> "$WORK/index"
  echo "  $n $v ($size bytes)"
}

novo() { mkdir -p "$WORK/pkg/$1/bin"; }

echo "[repo] jogos e utilitarios do beleleuOS"
for j in cobrinha 2048 campo-minado; do
  novo "$j"
  cc "$WORK/pkg/$j/bin/$j" "$SRC/$j.c"
  cp "$ROOT/packages/LICENSE-beleleuOS.txt" "$WORK/pkg/$j/LICENSE"
done
empacota cobrinha 1.0 Jogos cobrinha "Cobrinha" "Jogo da cobrinha: coma as frutas sem bater na parede"
empacota 2048 1.0 Jogos 2048 "2048" "Junte numeros iguais ate chegar a 2048 (com desfazer)"
empacota campo-minado 1.0 Jogos "campo-minado medio" "Campo minado" "Ache as bombas: facil, medio ou dificil"

for s in beleleufetch clima; do
  novo "$s"
  install -m 0755 "$SRC/$s" "$WORK/pkg/$s/bin/$s"
  cp "$ROOT/packages/LICENSE-beleleuOS.txt" "$WORK/pkg/$s/LICENSE"
done
empacota beleleufetch 1.0 Sistema beleleufetch "beleleufetch" "Mostra o sistema, memoria, IP e pacotes ao lado do logo"
empacota clima 1.0 Internet clima "Clima" "Previsao do tempo no terminal (wttr.in): clima Sao Paulo"

echo "[repo] Lua $LUA_VERSION"
baixa "https://www.lua.org/ftp/lua-$LUA_VERSION.tar.gz" "lua-$LUA_VERSION.tar.gz" "$LUA_SHA256"
rm -rf "$WORK/lua"; mkdir -p "$WORK/lua"
tar -xzf "$WORK/dl/lua-$LUA_VERSION.tar.gz" -C "$WORK/lua" --strip-components=1
novo lua
LUA_CORE=$(ls "$WORK"/lua/src/*.c | grep -v -e '/lua\.c$' -e '/luac\.c$')
# shellcheck disable=SC2086
cc "$WORK/pkg/lua/bin/lua" -DLUA_USE_POSIX $LUA_CORE "$WORK/lua/src/lua.c" -lm
# shellcheck disable=SC2086
cc "$WORK/pkg/lua/bin/luac" -DLUA_USE_POSIX $LUA_CORE "$WORK/lua/src/luac.c" -lm
sed -n '/^\* Copyright (C)/,/SOFTWARE\./p' "$WORK/lua/src/lua.h" | sed 's/^\* \{0,1\}//' > "$WORK/pkg/lua/LICENSE"
[[ -s "$WORK/pkg/lua/LICENSE" ]] || { echo "ERRO: licenca do Lua nao encontrada"; exit 1; }
empacota lua "$LUA_VERSION" Programacao lua "Lua" "Linguagem Lua $LUA_VERSION (lua e luac): leve, rapida, otima para aprender"

echo "[repo] SQLite"
baixa "https://www.sqlite.org/$SQLITE_YEAR/sqlite-amalgamation-$SQLITE_VERSION.zip" \
      "sqlite-$SQLITE_VERSION.zip" "$SQLITE_SHA256"
rm -rf "$WORK/sqlite"; mkdir -p "$WORK/sqlite"
unzip -q -j "$WORK/dl/sqlite-$SQLITE_VERSION.zip" -d "$WORK/sqlite"
novo sqlite
cc "$WORK/pkg/sqlite/bin/sqlite3" -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION \
   -DSQLITE_DQS=0 "$WORK/sqlite/shell.c" "$WORK/sqlite/sqlite3.c" -lm
echo "SQLite e de dominio publico: https://www.sqlite.org/copyright.html" > "$WORK/pkg/sqlite/LICENSE"
SQV="${SQLITE_VERSION:0:1}.$((10#${SQLITE_VERSION:1:2})).$((10#${SQLITE_VERSION:3:2}))"
empacota sqlite "$SQV" Programacao sqlite3 "SQLite" "Banco de dados SQL num arquivo so (sqlite3 $SQV)"

{
  echo "# repositorio do beleleuOS - gerado por tools/build-repo.sh"
  echo "# nome	versao	bytes	sha256	categoria	comando	titulo	descricao"
  LC_ALL=C sort "$WORK/index"
} > "$OUT/index"

# pacotes de versoes que sairam do indice
for f in "$OUT"/pkgs/*.tar.gz; do
  b=$(basename "$f" .tar.gz)
  awk -F'\t' -v b="$b" '$1 "-" $2 == b { f = 1 } END { exit !f }' "$OUT/index" || { echo "  removendo $b"; rm -f "$f"; }
done
echo "[repo] pronto: $OUT/index ($(grep -vc '^#' "$OUT/index") pacotes)"
