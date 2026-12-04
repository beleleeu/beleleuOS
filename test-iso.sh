#!/usr/bin/env bash
# Teste automatico da ISO numa VM QEMU limpa e sem janela:
#  1. boota pela ISO (BIOS; e UEFI se o OVMF existir)
#  2. espera no log serial: DRM ok, primeiro flush, SquareLine carregado,
#     login de recuperacao no ttyS0
#  3. tira screenshots da tela virtual e verifica que NAO esta preta
# Resultado em out/test/ (logs + PNG/PPM). Codigo de saida 0 = passou.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
ISO="${ISO:-$ROOT/out/beleleuOS.iso}"
T="$ROOT/out/test"
mkdir -p "$T"
[[ -f "$ISO" ]] || { echo "Falta $ISO"; exit 1; }
command -v python3 >/dev/null || { echo "precisa de python3"; exit 1; }

KVM=()
[[ -w /dev/kvm ]] && KVM=(-enable-kvm -cpu host)

monitor() { # $1 = socket, $2 = comando
  python3 - "$1" "$2" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.settimeout(2)
time.sleep(0.2)
try: s.recv(4096)
except Exception: pass
s.sendall((sys.argv[2] + "\n").encode()); time.sleep(1.5)
try: s.recv(4096)
except Exception: pass
s.close()
PY
}

analyze() { # $1 = ppm -> imprime "nao_pretos% vermelhos% WxH"
  python3 - "$1" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
parts = d.split(b'\n', 3)          # P6 / W H / 255 / pixels (sem comentarios no screendump do QEMU)
w, h = map(int, parts[1].split()); px = parts[3]
n = w * h; dark = red = 0
for i in range(0, len(px) - 2, 3 * 7):     # amostra 1 de cada 7 pixels
    r, g, b = px[i], px[i+1], px[i+2]
    if r < 8 and g < 8 and b < 8: dark += 1
    if r > 180 and g < 90 and b < 90: red += 1
s = len(range(0, len(px) - 2, 21))
print(f"{100*(s-dark)/s:.1f} {100*red/s:.1f} {w}x{h}")
PY
}

wait_for() { # $1 log, $2 regex, $3 timeout s
  local i
  for ((i = 0; i < $3 * 5; i++)); do
    grep -qE "$2" "$1" 2>/dev/null && return 0
    sleep 0.2
  done
  return 1
}

FAIL=0
check() { if "$@"; then echo "  OK   $DESC"; else echo "  FALHA $DESC"; FAIL=1; fi; }

run_case() { # $1 = nome, resto = args de firmware
  local name="$1"; shift
  local log="$T/serial-$name.log" mon="$T/mon-$name.sock"
  rm -f "$log" "$mon" "$T/$name-"*.ppm
  echo "== Boot $name =="
  qemu-system-x86_64 "${KVM[@]}" "$@" -m 2G -smp 2 \
    -cdrom "$ISO" -boot d \
    -device virtio-vga,xres=1920,yres=1080 \
    -device qemu-xhci -device usb-tablet \
    -netdev user,id=n0 -device e1000,netdev=n0 \
    -display none -serial file:"$log" \
    -monitor unix:"$mon",server,nowait &
  local qpid=$!
  local tmo=90; [[ ${#KVM[@]} -eq 0 ]] && tmo=300

  DESC="kernel bootou, init/inittab iniciaram a GUI"; check wait_for "$log" "\[1/7\] beleleuOS_GUI iniciando" "$tmo"
  DESC="DRM utilizavel (virtio-gpu)";           check wait_for "$log" "DRM /dev/dri/card[0-9]: UTILIZAVEL" 60
  DESC="resolucao 1920x1080";                   check grep -q "resolucao 1920x1080" "$log"
  DESC="primeiro flush concluido (pixels no DRM)"; check wait_for "$log" "primeiro flush concluido" 30
  DESC="mouse/tablet detectado";                check grep -qE "\[5/7\] mouse" "$log"
  monitor "$mon" "screendump $T/$name-splash.ppm"
  if [[ -f "$T/$name-splash.ppm" ]]; then
    read -r nonblack red res < <(analyze "$T/$name-splash.ppm")
    echo "       splash: $res, nao-preto ${nonblack}%, vermelho ${red}%"
    DESC="tela de teste visivel (retangulo vermelho)"; check awk "BEGIN{exit !($red > 3)}"
  else
    DESC="screendump do splash"; check false
  fi
  if grep -q "compilado SEM export do SquareLine" "$log"; then
    echo "  AVISO interface SquareLine nao incluida no build (gui/squareline/ vazio)"
  else
    DESC="interface SquareLine carregada";      check wait_for "$log" "\[7/7\] Interface SquareLine" 30
    sleep 2
    monitor "$mon" "screendump $T/$name-ui.ppm"
    if [[ -f "$T/$name-ui.ppm" ]]; then
      read -r nonblack red res < <(analyze "$T/$name-ui.ppm")
      echo "       SquareLine: $res, nao-preto ${nonblack}%"
      DESC="interface SquareLine nao esta preta"; check awk "BEGIN{exit !($nonblack > 20)}"
    fi
  fi
  DESC="login de recuperacao no ttyS0";         check wait_for "$log" "login:" 20
  DESC="GUI sem erros fatais";                  check bash -c "! grep -qE 'ERRO:|drmModeAtomicCommit failed' '$log'"
  monitor "$mon" "quit" ; wait "$qpid" 2>/dev/null
  for p in "$T/$name-"*.ppm; do
    [[ -f "$p" ]] && command -v convert >/dev/null && convert "$p" "${p%.ppm}.png"
  done
}

run_case bios
OVMF=""
for f in /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd; do
  [[ -f "$f" ]] && { OVMF="$f"; break; }
done
if [[ -n "$OVMF" ]]; then
  run_case uefi -drive if=pflash,format=raw,readonly=on,file="$OVMF"
else
  echo "== UEFI pulado (sudo apt install -y ovmf) =="
fi

echo
[[ $FAIL -eq 0 ]] && echo "RESULTADO: PASSOU" || echo "RESULTADO: FALHOU (veja $T/serial-*.log)"
exit $FAIL
