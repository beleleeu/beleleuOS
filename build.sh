#!/usr/bin/env bash
set -euo pipefail

# beleleuOS distro linux feita pelo github:beleleeu  com ajuda do chatgpt e claude somnet 5.5(o gratis)
# feita e rodando dentro de uma maquina virtual, nao diretamente na maquina
#
# SKIP_KERNEL=1 ./build.sh  -> reaproveita out/bzImage e o BusyBox ja compilado
#                              (so refaz rootfs + GUI + initramfs)

ROOT="$(cd "$(dirname "$0")" && pwd)"
WORK="$ROOT/work"
OUT="$ROOT/out"
ROOTFS="$WORK/rootfs"
KERNEL_VERSION="${KERNEL_VERSION:-6.12.30}"
BUSYBOX_VERSION="${BUSYBOX_VERSION:-1.36.1}"
LVGL_VERSION="${LVGL_VERSION:-v9.2.2}"
SKIP_KERNEL="${SKIP_KERNEL:-0}"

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

# ------------------------------------------------------------- BusyBox
if [[ "$SKIP_KERNEL" == "1" && -x "$WORK/busybox-src/busybox" ]]; then
  echo "[beleleuOS] Reusing BusyBox build"
  cd "$WORK/busybox-src"
else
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
fi
make CONFIG_PREFIX="$ROOTFS" install

# ------------------------------------------------------------- GUI (LVGL)
echo "[beleleuOS] Preparing LVGL ${LVGL_VERSION}"
if [[ ! -f "$ROOT/lvgl/lvgl.h" ]]; then
  git clone --depth 1 --branch "$LVGL_VERSION" https://github.com/lvgl/lvgl.git "$ROOT/lvgl"
fi
grep -q "LVGL_VERSION_MAJOR 9" "$ROOT/lvgl/lv_version.h" || echo "AVISO: lvgl/ nao e 9.x"

# Patch para bug do LVGL 9.2.2 (lv_linux_drm.c, drm_dmabuf_set_plane): se o
# drmModeAtomicCommit falha, drm_dev->req continua apontando para memoria
# liberada e drm_flush_wait() faz poll() para sempre -> o programa fica
# "rodando" com a tela preta e sem nenhum log.
DRM_C="$ROOT/lvgl/src/drivers/display/drm/lv_linux_drm.c"
if ! grep -q "beleleuOS-patch" "$DRM_C"; then
  # insere "drm_dev->req = NULL;" depois de todo AtomicFree que nao tem essa linha logo abaixo
  awk '{
         if (pending && $0 !~ /drm_dev->req = NULL/) print indent "drm_dev->req = NULL; /* beleleuOS-patch */"
         pending = 0
         print
         if ($0 ~ /drmModeAtomicFree\(drm_dev->req\);/) { pending = 1; match($0, /^[ \t]*/); indent = substr($0, 1, RLENGTH) }
       }' "$DRM_C" > "$DRM_C.new"
  mv "$DRM_C.new" "$DRM_C"
  grep -q "beleleuOS-patch" "$DRM_C" || { echo "ERRO: patch do driver DRM do LVGL nao aplicado"; exit 1; }
fi

echo "[beleleuOS] Building beleleuOS_GUI"
cmake -S "$ROOT/gui" -B "$WORK/gui-build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$WORK/gui-build" -j"$(nproc)"
install -D -m 0755 "$WORK/gui-build/beleleuOS_GUI" "$ROOTFS/usr/bin/beleleuOS_GUI"
chmod 0755 "$ROOTFS/usr/bin/beleleu-session" "$ROOTFS/init" "$ROOTFS/etc/init.d/rcS"

# Bibliotecas dinamicas da GUI (glibc, libdrm, ld-linux) dentro do rootfs
echo "[beleleuOS] Copying GUI runtime libraries"
for lib in $(ldd "$WORK/gui-build/beleleuOS_GUI" | grep -o '/[^ ]*'); do
  install -D -m 0755 "$(readlink -f "$lib")" "$ROOTFS$lib"
  echo "  $lib"
done

# ------------------------------------------------------------- Kernel
if [[ "$SKIP_KERNEL" == "1" && -f "$OUT/bzImage" ]]; then
  echo "[beleleuOS] SKIP_KERNEL=1: reusing $OUT/bzImage"
else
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
  # Entrada: evdev + mouse/tablet do QEMU (usb-tablet via xHCI, virtio-tablet)
  scripts/config --enable INPUT_EVDEV
  scripts/config --enable INPUT_MOUSEDEV
  scripts/config --enable VIRTIO_INPUT
  scripts/config --enable USB_SUPPORT
  scripts/config --enable USB
  scripts/config --enable USB_XHCI_HCD
  scripts/config --enable USB_EHCI_HCD
  scripts/config --enable HID
  scripts/config --enable HID_GENERIC
  scripts/config --enable USB_HID
  # Disco persistente e boot pela ISO (BIOS + UEFI)
  scripts/config --enable VIRTIO_PCI
  scripts/config --enable VIRTIO_BLK
  scripts/config --enable EXT4_FS
  scripts/config --enable EFI
  scripts/config --enable EFI_STUB
  scripts/config --enable FB_EFI
  scripts/config --enable SYSFB_SIMPLEFB

  make olddefconfig
  grep -E '^CONFIG_(DRM_VIRTIO_GPU|INPUT_EVDEV|USB_HID|VIRTIO_INPUT|EFI_STUB)=' .config
  make -j"$(nproc)" bzImage
  cp "$WORK/linux-src/arch/x86/boot/bzImage" "$OUT/bzImage"
fi

# ------------------------------------------------------------- initramfs
echo "[beleleuOS] Creating initramfs"
cd "$ROOTFS"
find . -print0 | cpio --null -o --format=newc -R 0:0 | gzip -9 > "$OUT/initramfs.cpio.gz"

cat > "$OUT/BUILD-INFO.txt" <<INFO
beleleuOS
Linux kernel: ${KERNEL_VERSION}
BusyBox: ${BUSYBOX_VERSION}
LVGL: ${LVGL_VERSION}
Build date: $(date -u +%Y-%m-%d)
INFO

echo
echo "[beleleuOS] Build complete: $OUT"
echo "Run ./run-qemu.sh to boot, or ./make-iso.sh to build out/beleleuOS.iso."
