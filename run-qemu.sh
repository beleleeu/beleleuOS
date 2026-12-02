#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
if [[ ! -f "$ROOT/out/bzImage" || ! -f "$ROOT/out/initramfs.cpio.gz" ]]; then
  echo "Build beleleuOS first: ./build.sh"
  exit 1
fi
qemu-system-x86_64 \
  -m 2G \
  -smp 2 \
  -kernel "$ROOT/out/bzImage" \
  -initrd "$ROOT/out/initramfs.cpio.gz" \
  -append "console=tty0 rdinit=/init" \
  -drive file="$ROOT/disk.img",format=raw,if=virtio \
  -vga virtio \
  -display gtk \
  -serial stdio \
  -monitor none
