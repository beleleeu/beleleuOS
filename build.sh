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
  # bpkg/Loja: wget com HTTPS (TLS proprio do BusyBox), sha256sum e ipcalc (DHCP)
  for opt in FEATURE_WGET_HTTPS FEATURE_WGET_TIMEOUT SHA256SUM IPCALC FEATURE_IPCALC_LONG_OPTIONS; do
    sed -i "s/^# CONFIG_$opt is not set/CONFIG_$opt=y/" .config
  done
  yes "" | make oldconfig >/dev/null || true   # aceita o padrao das sub-opcoes novas
  make -j"$(nproc)"
fi
make CONFIG_PREFIX="$ROOTFS" install
for opt in FEATURE_WGET_HTTPS SHA256SUM IPCALC; do
  grep -q "^CONFIG_$opt=y" .config || echo "AVISO: BusyBox sem CONFIG_$opt (bpkg/Loja/rede podem falhar; rode sem SKIP_KERNEL=1)"
done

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
# Segundo patch: o driver sempre usa conn->modes[0]. Para o usuario escolher a
# resolucao em Ajustes > Tela, o modo passa a vir de beleleu_pick_mode()
# (gui/main.c), que procura o modo pedido em BELELEU_MODE e cai no [0].
if ! grep -q "beleleu_pick_mode" "$DRM_C"; then
  sed -i 's/&conn->modes\[0\], sizeof(drmModeModeInfo)/\&conn->modes[beleleu_pick_mode(conn->modes, conn->count_modes)], sizeof(drmModeModeInfo)/' "$DRM_C"
  sed -i 's/drm_dev->width = conn->modes\[0\]\.hdisplay;/drm_dev->width = drm_dev->mode.hdisplay;/' "$DRM_C"
  sed -i 's/drm_dev->height = conn->modes\[0\]\.vdisplay;/drm_dev->height = drm_dev->mode.vdisplay;/' "$DRM_C"
  sed -i '0,/#include <xf86drmMode.h>/s//#include <xf86drmMode.h>\nint beleleu_pick_mode(const drmModeModeInfo * modes, int n); \/* beleleuOS-mode *\//' "$DRM_C"
  [[ $(grep -c "beleleu_pick_mode\|drm_dev->mode.hdisplay\|drm_dev->mode.vdisplay" "$DRM_C") -ge 4 ]] \
    || { echo "ERRO: patch de escolha de resolucao do driver DRM nao aplicado"; exit 1; }
fi

echo "[beleleuOS] Building beleleuOS_GUI"
# headers que a GUI precisa (Ubuntu/Debian: libdrm-dev, libcrypt-dev)
for h in /usr/include/crypt.h /usr/include/pty.h; do
  [[ -f "$h" ]] || { echo "ERRO: falta $h - sudo apt install -y libcrypt-dev libc6-dev"; exit 1; }
done
pkg-config --exists libdrm || { echo "ERRO: falta libdrm - sudo apt install -y libdrm-dev pkg-config"; exit 1; }
ls "$ROOT"/gui/fonts/*.c >/dev/null 2>&1 || { echo "ERRO: gui/fonts vazio - rode tools/gen-fonts.sh"; exit 1; }
cmake -S "$ROOT/gui" -B "$WORK/gui-build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$WORK/gui-build" -j"$(nproc)"
install -D -m 0755 "$WORK/gui-build/beleleuOS_GUI" "$ROOTFS/usr/bin/beleleuOS_GUI"
chmod 0755 "$ROOTFS/usr/bin/beleleu-session" "$ROOTFS/usr/bin/bpkg" "$ROOTFS/usr/share/udhcpc/default.script" "$ROOTFS/init" "$ROOTFS/etc/init.d/rcS"

# Dados da interface: licencas (citadas em "Sobre"), pasta de papeis de
# parede e as pastas padrao do usuario (o rcS recria se faltarem).
install -d "$ROOTFS/usr/share/beleleu/licencas" "$ROOTFS/usr/share/beleleu/wallpapers"
install -m 0644 "$ROOT"/gui/fonts/LICENSE-*.txt "$ROOTFS/usr/share/beleleu/licencas/"
[[ -f "$ROOT/lvgl/LICENCE.txt" ]] && install -m 0644 "$ROOT/lvgl/LICENCE.txt" "$ROOTFS/usr/share/beleleu/licencas/LICENSE-LVGL.txt"
mkdir -p "$ROOTFS"/home/beleleu/{Desktop,Documentos,Imagens}   # dono ajustado pelo rcS no boot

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
  scripts/config --enable EXT4_USE_FOR_EXT2   # disco formatado com o mke2fs do BusyBox
  scripts/config --enable EFI
  scripts/config --enable EFI_STUB
  scripts/config --enable FB_EFI
  scripts/config --enable SYSFB_SIMPLEFB
  # Video alem do virtio-gpu (a GUI precisa de /dev/dri/card*):
  #  simpledrm  = framebuffer do firmware (UEFI/VESA) -> funciona em quase todo PC real
  #  vmwgfx     = VirtualBox (VMSVGA) e VMware;  vboxvideo = VirtualBox (VBoxSVGA/VBoxVGA)
  #  bochs      = QEMU -vga std
  scripts/config --enable DRM_SIMPLEDRM
  scripts/config --enable DRM_VMWGFX
  scripts/config --enable DRM_VBOXVIDEO
  scripts/config --enable DRM_BOCHS
  # Teclado/mouse PS/2 (VirtualBox, notebooks) e USB antigo (OHCI/UHCI)
  scripts/config --enable SERIO_I8042
  scripts/config --enable KEYBOARD_ATKBD
  scripts/config --enable INPUT_MOUSE
  scripts/config --enable MOUSE_PS2
  scripts/config --enable USB_OHCI_HCD
  scripts/config --enable USB_OHCI_HCD_PCI
  scripts/config --enable USB_UHCI_HCD
  # Discos SATA/IDE/USB (persistencia fora do QEMU) e rede comum
  scripts/config --enable ATA
  scripts/config --enable SATA_AHCI
  scripts/config --enable ATA_PIIX
  scripts/config --enable BLK_DEV_SD
  scripts/config --enable USB_STORAGE
  scripts/config --enable E1000
  scripts/config --enable E1000E
  scripts/config --enable R8169

  make olddefconfig
  grep -E '^CONFIG_(DRM_VIRTIO_GPU|DRM_SIMPLEDRM|DRM_VMWGFX|DRM_VBOXVIDEO|DRM_BOCHS|INPUT_EVDEV|USB_HID|VIRTIO_INPUT|MOUSE_PS2|SATA_AHCI|EFI_STUB)=' .config
  # olddefconfig descarta em silencio o que nao tiver dependencia satisfeita
  for c in DRM_SIMPLEDRM DRM_VMWGFX INPUT_EVDEV MOUSE_PS2 SATA_AHCI; do
    grep -q "^CONFIG_$c=y" .config || echo "AVISO: CONFIG_$c nao ficou ligado no kernel"
  done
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
