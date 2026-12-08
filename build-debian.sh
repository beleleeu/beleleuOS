#!/usr/bin/env bash
# beleleuOS (base Debian) - gera out/beleleuOS-debian.iso
#
# Roda como root num Debian/Ubuntu (ex.: sudo ./build-debian.sh). Precisa de:
#   sudo apt install -y debootstrap squashfs-tools xorriso mtools \
#        grub-pc-bin grub-efi-amd64-bin grub-common git
# e de gui/fonts gerado (tools/gen-fonts.sh), como o build.sh.
#
# O que sai: Debian trixie "live" com labwc (Wayland) + a interface do
# beleleuOS por cima, Firefox, rede (NetworkManager), som (PipeWire), zram e
# earlyoom. A Loja instala apps reais (Discord, Spotify...) pelo apt.
#
# Variaveis: SUITE (trixie), MIRROR, KEEP_CHROOT=1 (nao apaga work/debian).
# O build.sh (versao BusyBox) continua separado e nao e afetado.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
WORK="$ROOT/work/debian"
CH="$WORK/chroot"
ISO="$WORK/iso"
OUT="$ROOT/out"
SUITE="${SUITE:-trixie}"
MIRROR="${MIRROR:-http://deb.debian.org/debian}"
USER_NAME=beleleu

die() { echo "ERRO: $*" >&2; exit 1; }
say() { echo "[beleleuOS-debian] $*"; }

[ "$(id -u)" -eq 0 ] || die "rode como root (sudo ./build-debian.sh)"
for c in debootstrap mksquashfs grub-mkrescue xorriso mformat git; do
    command -v "$c" >/dev/null || die "falta $c (veja o topo deste script)"
done
[ -d /usr/lib/grub/i386-pc ] || die "falta grub-pc-bin (boot BIOS)"
[ -d /usr/lib/grub/x86_64-efi ] || die "falta grub-efi-amd64-bin (boot UEFI)"
ls "$ROOT"/gui/fonts/*.c >/dev/null 2>&1 || die "gui/fonts vazio - rode tools/gen-fonts.sh"

# ------------------------------------------------------------- chroot
in_ch() { chroot "$CH" /usr/bin/env -i HOME=/root TERM=dumb LANG=C.UTF-8 \
          PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive "$@"; }

umount_all() {
    for m in dev/pts dev proc sys run; do
        mountpoint -q "$CH/$m" 2>/dev/null && umount -l "$CH/$m" || true
    done
}
trap umount_all EXIT

umount_all
rm -rf "$WORK"
mkdir -p "$CH" "$ISO/live" "$ISO/boot/grub" "$OUT"

say "debootstrap $SUITE"
debootstrap --variant=minbase --components=main,contrib,non-free,non-free-firmware \
    "$SUITE" "$CH" "$MIRROR"

mount --bind /dev "$CH/dev"
mount --bind /dev/pts "$CH/dev/pts"
mount -t proc proc "$CH/proc"
mount -t sysfs sys "$CH/sys"
mount -t tmpfs tmpfs "$CH/run"

cat > "$CH/etc/apt/sources.list" <<EOF
deb $MIRROR $SUITE main contrib non-free non-free-firmware
deb $MIRROR $SUITE-updates main contrib non-free non-free-firmware
deb http://security.debian.org/debian-security $SUITE-security main contrib non-free non-free-firmware
EOF
# so o necessario: sem "recommends" (economiza disco e RAM)
cat > "$CH/etc/apt/apt.conf.d/90beleleu" <<'EOF'
APT::Install-Recommends "false";
APT::Install-Suggests "false";
EOF
# nenhum servico sobe dentro do chroot durante o build
printf '#!/bin/sh\nexit 101\n' > "$CH/usr/sbin/policy-rc.d"
chmod 0755 "$CH/usr/sbin/policy-rc.d"

# teclado e idioma (pt-BR, ABNT2) antes de instalar, para o debconf nao perguntar
echo "$USER_NAME" > "$CH/etc/hostname"
printf '127.0.0.1\tlocalhost\n127.0.1.1\t%s\n' "$USER_NAME" > "$CH/etc/hosts"
cat > "$CH/etc/default/keyboard" <<'EOF'
XKBMODEL="abnt2"
XKBLAYOUT="br"
XKBVARIANT=""
XKBOPTIONS=""
BACKSPACE="guess"
EOF
in_ch debconf-set-selections <<'EOF'
keyboard-configuration keyboard-configuration/layoutcode string br
keyboard-configuration keyboard-configuration/modelcode string abnt2
locales locales/default_environment_locale select pt_BR.UTF-8
locales locales/locales_to_be_generated multiselect pt_BR.UTF-8 UTF-8
tzdata tzdata/Areas select America
tzdata tzdata/Zones/America select Sao_Paulo
EOF

say "pacotes do sistema"
in_ch apt-get update
PKGS=(
  # boot "live" + init
  linux-image-amd64 live-boot live-boot-initramfs-tools initramfs-tools
  systemd-sysv libpam-systemd dbus dbus-user-session polkitd udev kmod
  firmware-linux-free
  # hardware real: Wi-Fi (Intel, Realtek, Atheros, Broadcom, MediaTek), som de
  # notebook (Intel SOF), video (Intel/AMD), microcodigo da CPU
  firmware-misc-nonfree firmware-intel-graphics firmware-intel-misc firmware-amd-graphics
  firmware-iwlwifi firmware-realtek firmware-atheros firmware-brcm80211 firmware-mediatek
  firmware-intel-sound firmware-sof-signed intel-microcode amd64-microcode
  wpasupplicant wireless-regdb iw rfkill
  libgl1-mesa-dri libegl-mesa0 mesa-va-drivers intel-media-va-driver
  alsa-ucm-conf brightnessctl bluez
  # sessao grafica
  labwc xwayland xdg-desktop-portal-wlr xdg-utils
  fonts-dejavu-core fonts-noto-core fonts-inter fontconfig dmz-cursor-theme
  # navegador do beleleuOS (motor WebKit; o Firefox continua na Loja)
  libgtk-4-1 libwebkitgtk-6.0-4 glib-networking adwaita-icon-theme
  bubblewrap xdg-dbus-proxy
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav
  # video do YouTube (MSE: h264parse/vp9parse/opusparse), saida de som e GL
  gstreamer1.0-plugins-bad gstreamer1.0-gl gstreamer1.0-pulseaudio gstreamer1.0-alsa
  # captura de tela (tecla Print)
  grim slurp
  # instalador: particionar, formatar, GRUB para BIOS e UEFI
  fdisk dosfstools e2fsprogs grub-common grub2-common grub-pc-bin grub-efi-amd64-bin
  # som, rede
  pipewire pipewire-pulse wireplumber
  network-manager iproute2 iputils-ping
  # memoria (4 GB rendendo mais: zram + matar quem estoura antes de travar)
  zram-tools earlyoom
  # Loja (apt + chave do Spotify + .deb do Discord)
  sudo curl gpg ca-certificates
  # idioma, teclado, utilidades
  locales tzdata keyboard-configuration console-setup
  bash-completion less nano procps psmisc
  # bibliotecas que a interface usa em tempo de execucao
  libdrm2 libwayland-client0 libcrypt1
)
in_ch apt-get install -y "${PKGS[@]}"

echo 'LANG=pt_BR.UTF-8' > "$CH/etc/default/locale"
grep -q '^pt_BR.UTF-8' "$CH/etc/locale.gen" 2>/dev/null || echo 'pt_BR.UTF-8 UTF-8' >> "$CH/etc/locale.gen"
in_ch locale-gen
ln -sf /usr/share/zoneinfo/America/Sao_Paulo "$CH/etc/localtime"
echo America/Sao_Paulo > "$CH/etc/timezone"

# ------------------------------------------------------------- interface
say "LVGL + interface (compilada dentro do chroot, contra as libs do Debian)"
bash "$ROOT/tools/prep-lvgl.sh"
BUILD_DEPS=(build-essential cmake pkg-config libdrm-dev libcrypt-dev libwayland-dev wayland-protocols
            libgtk-4-dev libwebkitgtk-6.0-dev)
in_ch apt-get install -y "${BUILD_DEPS[@]}"
SRC="$CH/usr/src/beleleu"
mkdir -p "$SRC"
cp -a "$ROOT/gui" "$ROOT/lvgl" "$ROOT/navegador" "$SRC/"
rm -rf "$SRC/gui/build"
in_ch cmake -S /usr/src/beleleu/gui -B /usr/src/beleleu/build -DCMAKE_BUILD_TYPE=Release
in_ch cmake --build /usr/src/beleleu/build -j"$(nproc)"
grep -qa wl_display_connect "$SRC/build/beleleuOS_GUI" \
    || die "a interface compilou sem suporte a Wayland (faltou libwayland-dev/wayland-protocols?)"
install -D -m 0755 "$SRC/build/beleleuOS_GUI" "$CH/usr/bin/beleleuOS_GUI"
in_ch sh -c 'cc -O2 -Wall /usr/src/beleleu/navegador/navegador.c -o /usr/src/beleleu/beleleu-navegador               $(pkg-config --cflags --libs gtk4 webkitgtk-6.0)'     || die "o navegador nao compilou"
install -D -m 0755 "$SRC/beleleu-navegador" "$CH/usr/bin/beleleu-navegador"
install -d "$CH/usr/share/beleleu/licencas" "$CH/usr/share/beleleu/wallpapers"
install -m 0644 "$ROOT"/gui/fonts/LICENSE-*.txt "$CH/usr/share/beleleu/licencas/"
[ -f "$ROOT/lvgl/LICENCE.txt" ] && install -m 0644 "$ROOT/lvgl/LICENCE.txt" "$CH/usr/share/beleleu/licencas/LICENSE-LVGL.txt"
rm -rf "$SRC"
in_ch apt-get purge -y --autoremove "${BUILD_DEPS[@]}"
# a interface ainda precisa achar todas as libs depois de tirar as de compilar
in_ch ldd /usr/bin/beleleuOS_GUI | grep -q 'not found' && die "faltou biblioteca para beleleuOS_GUI"
in_ch ldd /usr/bin/beleleu-navegador | grep -q 'not found' && die "faltou biblioteca para o navegador"

# ------------------------------------------------------------- arquivos do beleleuOS
say "overlay (sessao labwc, Loja)"
cp -a "$ROOT/debian/overlay/." "$CH/"
chmod 0755 "$CH/usr/bin/bpkg" "$CH/usr/bin/beleleu-wl-session" "$CH/usr/bin/beleleu-desktop-loop" \
           "$CH/usr/lib/beleleu/beleleu-pkg" "$CH/usr/lib/beleleu/beleleu-instalar" \
           "$CH/usr/lib/beleleu/beleleu-print" "$CH/usr/share/beleleu/labwc/autostart"
chmod 0644 "$CH/etc/profile.d/beleleu-session.sh" "$CH/etc/fonts/local.conf" \
           "$CH/etc/firefox/policies/policies.json" \
           "$CH/etc/systemd/journald.conf.d/90-beleleu.conf"
chmod -R a+rX "$CH/usr/share/themes/beleleu"
# so os arquivos do overlay, caso o checkout tenha virado CRLF no Windows
(cd "$ROOT/debian/overlay" && find . -type f) | while read -r f; do
    sed -i 's/\r$//' "$CH/${f#./}"
done
for r in beleleu-loja beleleu-instalar; do
    chown root:root "$CH/etc/sudoers.d/$r"
    chmod 0440 "$CH/etc/sudoers.d/$r"
    in_ch visudo -cf "/etc/sudoers.d/$r" || die "regra do sudo invalida: $r"
done
chmod -R a+rX "$CH/usr/share/icons/hicolor/scalable"
# cache velho de icones esconderia o icone novo do navegador
rm -f "$CH/usr/share/icons/hicolor/icon-theme.cache"

in_ch fc-cache -f >/dev/null
# links abertos por outros apps (xdg-open, x-www-browser) vao para o navegador do beleleuOS
in_ch update-alternatives --install /usr/bin/x-www-browser x-www-browser /usr/bin/beleleu-navegador 90
in_ch update-desktop-database -q /usr/share/applications 2>/dev/null || true

# ------------------------------------------------------------- usuario
say "usuario $USER_NAME (entra sozinho no tty1)"
mkdir -p "$CH"/etc/skel/{Desktop,Documentos,Imagens,Downloads,Musicas} \
         "$CH"/etc/skel/.config/gtk-3.0 "$CH"/etc/skel/.config/gtk-4.0 "$CH"/etc/skel/.icons/default
# apps GTK (Firefox, GIMP...) no tema escuro, com a mesma fonte e cursor da interface
for v in 3.0 4.0; do
cat > "$CH/etc/skel/.config/gtk-$v/settings.ini" <<'EOF'
[Settings]
gtk-application-prefer-dark-theme=1
gtk-font-name=Inter 10
gtk-cursor-theme-name=DMZ-Black
gtk-cursor-theme-size=24
gtk-enable-animations=false
gtk-decoration-layout=close,minimize,maximize:
EOF
done
printf '[Icon Theme]\nInherits=DMZ-Black\n' > "$CH/etc/skel/.icons/default/index.theme"
GROUPS_OK=$(for g in sudo audio video input render netdev bluetooth; do
    if in_ch getent group "$g" >/dev/null; then printf '%s,' "$g"; fi; done)
in_ch useradd -m -s /bin/bash -G "${GROUPS_OK%,}" "$USER_NAME"
# senha do sistema "live" (para sudo no terminal); troque com: passwd
echo "$USER_NAME:$USER_NAME" | in_ch chpasswd
mkdir -p "$CH/etc/systemd/system/getty@tty1.service.d"
cat > "$CH/etc/systemd/system/getty@tty1.service.d/autologin.conf" <<EOF
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin $USER_NAME --noclear %I \$TERM
EOF

# Loja: pastas que o bpkg/Loja usam, donas do usuario
in_ch install -d -o "$USER_NAME" -g "$USER_NAME" /opt/bpkg /opt/apps
in_ch runuser -u "$USER_NAME" -- /usr/bin/bpkg update --local

# ------------------------------------------------------------- memoria
say "zram + earlyoom"
cat > "$CH/etc/default/zramswap" <<'EOF'
# RAM comprimida como swap: com 4 GB cabe bem mais coisa aberta antes de travar.
ALGO=zstd
PERCENT=60
PRIORITY=100
EOF
cat > "$CH/etc/sysctl.d/90-beleleu.conf" <<'EOF'
# swap e so a zram (rapida): usar cedo e melhor que travar sem memoria
vm.swappiness=180
vm.page-cluster=0
vm.watermark_boost_factor=0
vm.watermark_scale_factor=125
EOF
cat > "$CH/etc/default/earlyoom" <<'EOF'
# fecha o programa que mais come memoria antes do sistema travar;
# nunca a sessao grafica (labwc) nem a interface do beleleuOS.
EARLYOOM_ARGS="-m 4 -s 10 -r 0 --avoid ^(labwc|beleleuOS_GUI|Xwayland|systemd|pipewire|wireplumber)$"
EOF
in_ch systemctl enable NetworkManager zramswap earlyoom
# nada de tarefas pesadas em segundo plano num sistema "live" de 4 GB
in_ch systemctl mask apt-daily.timer apt-daily-upgrade.timer man-db.timer e2scrub_all.timer \
                    fstrim.timer >/dev/null 2>&1 || true

# ------------------------------------------------------------- limpeza
say "limpando"
rm -f "$CH/usr/sbin/policy-rc.d"
in_ch apt-get clean
rm -rf "$CH"/var/lib/apt/lists/* "$CH"/tmp/* "$CH"/var/tmp/*
: > "$CH/etc/machine-id"
rm -f "$CH/var/lib/dbus/machine-id"
in_ch update-initramfs -u -k all
umount_all

# ------------------------------------------------------------- ISO
say "squashfs"
KVER=$(ls "$CH/boot" | sed -n 's/^vmlinuz-//p' | sort -V | tail -1)
[ -n "$KVER" ] || die "kernel nao encontrado em /boot"
cp "$CH/boot/vmlinuz-$KVER" "$ISO/live/vmlinuz"
cp "$CH/boot/initrd.img-$KVER" "$ISO/live/initrd.img"
mksquashfs "$CH" "$ISO/live/filesystem.squashfs" -comp zstd -Xcompression-level 19 -noappend \
    -e boot/vmlinuz-"$KVER" -e boot/initrd.img-"$KVER"

cat > "$ISO/boot/grub/grub.cfg" <<'EOF'
set timeout=3
set default=0
set color_normal=light-gray/black
set menu_color_normal=light-gray/black
set menu_color_highlight=white/blue
menuentry "beleleuOS" {
    linux /live/vmlinuz boot=live persistence persistence-label=BELELEU_DATA quiet loglevel=3 rd.udev.log_level=3 systemd.show_status=auto
    initrd /live/initrd.img
}
menuentry "beleleuOS (sem salvar nada)" {
    linux /live/vmlinuz boot=live quiet loglevel=3 rd.udev.log_level=3 systemd.show_status=auto
    initrd /live/initrd.img
}
menuentry "beleleuOS - recuperacao (modo texto)" {
    linux /live/vmlinuz boot=live persistence persistence-label=BELELEU_DATA beleleu.gui=0 systemd.show_status=1
    initrd /live/initrd.img
}
EOF

say "ISO"
grub-mkrescue -o "$OUT/beleleuOS-debian.iso" "$ISO" -- -volid BELELEU_DEBIAN
[ "${KEEP_CHROOT:-0}" = 1 ] || rm -rf "$CH"
ls -lh "$OUT/beleleuOS-debian.iso"
say "pronto. Teste numa VM (>= 2 GB de RAM, de preferencia 4 GB)."
say "Para salvar arquivos/apps entre boots: crie uma particao ext4 com rotulo"
say "BELELEU_DATA e um arquivo persistence.conf nela contendo: / union"
