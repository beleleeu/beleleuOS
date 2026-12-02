#!/usr/bin/env bash
set -euo pipefail

# beleleuOS distro linux feita pelo github:beleleeu  com ajuda do chatgpt e claude somnet 5.5(o gratis)
# feita e rodando dentro de uma maquina virtual, nao diretamente na maquina

ROOT="$(cd "$(dirname "$0")" && pwd)"
WORK="$ROOT/work"
OUT="$ROOT/out"
ROOTFS="$WORK/rootfs"
KERNEL_VERSION="${KERNEL_VERSION:-6.12.30}"
BUSYBOX_VERSION="${BUSYBOX_VERSION:-1.36.1}"

mkdir -p "$WORK" "$OUT"
rm -rf "$ROOTFS"
mkdir -p "$ROOTFS"/{dev,proc,sys,run,tmp,etc,root,home,home/beleleu,var/log,var/run}
cp -a "$ROOT/rootfs/." "$ROOTFS/"

fetch_extract() {
  local url="$1" archive="$2" dest="$3"
  if [[ ! -f "$WORK/$archive" ]]; then
    wget -O "$WORK/$archive" "$url"
  fi
  rm -rf "$WORK/$dest"
  mkdir -p "$WORK/$dest"
  tar -xf "$WORK/$archive" -C "$WORK/$dest" --strip-components=1
}

echo "[beleleuOS] Fetching BusyBox ${BUSYBOX_VERSION}"
fetch_extract \
  "https://busybox.net/downloads/busybox-${BUSYBOX_VERSION}.tar.bz2" \
  "busybox-${BUSYBOX_VERSION}.tar.bz2" "busybox-src"

echo "[beleleuOS] Building BusyBox"
cd "$WORK/busybox-src"
make defconfig
# BusyBox static linking avoids needing a separate libc in this first initramfs.
sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' .config
sed -i 's/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
make -j"$(nproc)"
make CONFIG_PREFIX="$ROOTFS" install

echo "[beleleuOS] Fetching Linux ${KERNEL_VERSION}"
fetch_extract \
  "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-${KERNEL_VERSION}.tar.xz" \
  "linux-${KERNEL_VERSION}.tar.xz" "linux-src"

echo "[beleleuOS] Building Linux kernel"
cd "$WORK/linux-src"
make x86_64_defconfig
# Enable initrd/initramfs support and serial console for QEMU.
scripts/config --enable BLK_DEV_INITRD
scripts/config --enable RD_GZIP
scripts/config --enable SERIAL_8250
scripts/config --enable SERIAL_8250_CONSOLE
scripts/config --enable TTY
scripts/config --disable WERROR
scripts/config --enable VT
scripts/config --enable VT_CONSOLE
scripts/config --enable VT_HW_CONSOLE_BINDING
scripts/config --enable VGA_CONSOLE
scripts/config --enable DRM
scripts/config --enable DRM_VIRTIO_GPU
scripts/config --enable DRM_VIRTIO_GPU_KMS
scripts/config --enable DRM_FBDEV_EMULATION

make olddefconfig
make -j"$(nproc)" bzImage

echo "[beleleuOS] Creating initramfs"
cd "$ROOTFS"
find . -print0 | cpio --null -ov --format=newc -R 0:0 | gzip -9 > "$OUT/initramfs.cpio.gz"
cp "$WORK/linux-src/arch/x86/boot/bzImage" "$OUT/bzImage"

cat > "$OUT/BUILD-INFO.txt" <<INFO
beleleuOS minimal starter
Linux kernel: ${KERNEL_VERSION}
BusyBox: ${BUSYBOX_VERSION}
Build date: $(date -u +%Y-%m-%d)
INFO

echo
echo "[beleleuOS] Build complete: $OUT"
echo "Run ./run-qemu.sh to boot."
