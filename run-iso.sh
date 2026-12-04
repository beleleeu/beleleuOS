#!/usr/bin/env bash
# Inicia a ISO no QEMU como uma maquina limpa (sem -kernel/-initrd).
#   ./run-iso.sh          BIOS
#   ./run-iso.sh uefi     UEFI (precisa do pacote ovmf)
#   DISK=disk.img ./run-iso.sh   anexa o disco persistente (/home, /etc)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
ISO="${ISO:-$ROOT/out/beleleuOS.iso}"
[[ -f "$ISO" ]] || { echo "Falta $ISO - rode ./make-iso.sh"; exit 1; }

FW=()
if [[ "${1:-}" == "uefi" ]]; then
  OVMF=""
  for f in /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd; do
    [[ -f "$f" ]] && { OVMF="$f"; break; }
  done
  [[ -n "$OVMF" ]] || { echo "OVMF nao encontrado: sudo apt install -y ovmf"; exit 1; }
  FW=(-drive if=pflash,format=raw,readonly=on,file="$OVMF")
fi
DRIVES=()
[[ -n "${DISK:-}" ]] && DRIVES=(-drive file="$DISK",format=raw,if=virtio)
KVM=()
[[ -w /dev/kvm ]] && KVM=(-enable-kvm -cpu host)

exec qemu-system-x86_64 \
  "${KVM[@]}" "${FW[@]}" \
  -m 2G -smp 2 \
  -cdrom "$ISO" -boot d \
  "${DRIVES[@]}" \
  -device virtio-vga,xres=1920,yres=1080 \
  -device qemu-xhci -device usb-tablet \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -display gtk,zoom-to-fit=on \
  -serial stdio -monitor none
