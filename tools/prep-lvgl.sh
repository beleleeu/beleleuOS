#!/usr/bin/env bash
# Baixa o LVGL (se faltar) e aplica os patches do driver DRM que a GUI precisa.
# Usado pelo build.sh (BusyBox) e pelo build-debian.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LVGL_VERSION="${LVGL_VERSION:-v9.2.2}"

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
