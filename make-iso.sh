#!/usr/bin/env bash
# Gera out/beleleuOS.iso (BIOS + UEFI) a partir de out/bzImage e
# out/initramfs.cpio.gz. Rode ./build.sh antes.
#
# Dependencias (Ubuntu):
#   sudo apt install -y grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
OUT="$ROOT/out"
ISO_DIR="$ROOT/work/iso"
ISO="$OUT/beleleuOS.iso"

for f in bzImage initramfs.cpio.gz; do
  [[ -f "$OUT/$f" ]] || { echo "Falta $OUT/$f - rode ./build.sh"; exit 1; }
done
for t in grub-mkrescue xorriso mformat; do
  command -v "$t" >/dev/null || {
    echo "Falta $t: sudo apt install -y grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools"
    exit 1
  }
done
[[ -d /usr/lib/grub/i386-pc ]] || echo "AVISO: grub-pc-bin ausente - ISO sem boot BIOS"
[[ -d /usr/lib/grub/x86_64-efi ]] || echo "AVISO: grub-efi-amd64-bin ausente - ISO sem boot UEFI"

rm -rf "$ISO_DIR"
mkdir -p "$ISO_DIR/boot/grub"
cp "$OUT/bzImage" "$ISO_DIR/boot/bzImage"
cp "$OUT/initramfs.cpio.gz" "$ISO_DIR/boot/initramfs.cpio.gz"
[[ -f "$OUT/BUILD-INFO.txt" ]] && cp "$OUT/BUILD-INFO.txt" "$ISO_DIR/"

cat > "$ISO_DIR/boot/grub/grub.cfg" <<'CFG'
set timeout=3
set default=0
insmod all_video
insmod gzio

# gfxpayload: o kernel herda um framebuffer do firmware; e dele que o
# simpledrm cria /dev/dri/card0 em PCs sem driver de video proprio.
menuentry "beleleuOS" {
  set gfxpayload=1024x768x32,1024x768,auto
  linux /boot/bzImage rdinit=/init console=ttyS0,115200 console=tty0 loglevel=3
  initrd /boot/initramfs.cpio.gz
}
menuentry "beleleuOS (compatibilidade: sem IO-APIC, para VM e PCs com panico de timer)" {
  set gfxpayload=1024x768x32,1024x768,auto
  linux /boot/bzImage rdinit=/init console=ttyS0,115200 console=tty0 loglevel=3 noapic
  initrd /boot/initramfs.cpio.gz
}
menuentry "beleleuOS (terminal de recuperacao, sem interface grafica)" {
  linux /boot/bzImage rdinit=/init console=ttyS0,115200 console=tty0 beleleu.gui=0
  initrd /boot/initramfs.cpio.gz
}
CFG

mkdir -p "$OUT"
grub-mkrescue -o "$ISO" "$ISO_DIR" -- -volid BELELEUOS
ls -lh "$ISO"
xorriso -indev "$ISO" -report_el_torito plain 2>/dev/null | grep -iE 'boot|platform' || true
echo "ISO pronta: $ISO   (teste: ./test-iso.sh   ou   ./run-iso.sh)"
