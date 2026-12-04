#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
if [[ ! -f "$ROOT/out/bzImage" || ! -f "$ROOT/out/initramfs.cpio.gz" ]]; then
  echo "Build beleleuOS first: ./build.sh"
  exit 1
fi
# APPEND extra: ./run-qemu.sh beleleu.gui=0   (boot direto no terminal)
DISK=()
[[ -f "$ROOT/disk.img" ]] && DISK=(-drive file="$ROOT/disk.img",format=raw,if=virtio)
KVM=()
[[ -w /dev/kvm ]] && KVM=(-enable-kvm -cpu host)

qemu-system-x86_64 \
  "${KVM[@]}" \
  -m 2G \
  -smp 2 \
  -kernel "$ROOT/out/bzImage" \
  -initrd "$ROOT/out/initramfs.cpio.gz" \
  -append "console=ttyS0,115200 console=tty0 rdinit=/init $*" \
  "${DISK[@]}" \
  -device virtio-vga,xres=1920,yres=1080 \
  -device qemu-xhci -device usb-tablet \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -display gtk,zoom-to-fit=on \
  -serial stdio \
  -monitor none
