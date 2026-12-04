# Interface grafica e ISO do beleleuOS

## Por que a tela ficava preta

Analisando o driver `lvgl/src/drivers/display/drm/lv_linux_drm.c` da 9.2.2:

1. **`lv_linux_drm_set_file()` nao era chamado (ou falhava).** `lv_linux_drm_create()`
   so cria um display 800x480 sem abrir a placa. Quem abre `/dev/dri/cardN`, escolhe
   conector/CRTC/plano, cria os dumb buffers e chama `lv_display_set_buffers()` e o
   `lv_linux_drm_set_file()`. A "resolucao detectada de 800x480" e exatamente o valor
   padrao do `lv_display_create(800, 480)`, sinal de que a placa nunca foi aberta.
   Forcar `lv_display_set_resolution(1920,1080)` nao cria buffers DRM, entao nenhum
   pixel chegava a tela.
2. **`LV_COLOR_DEPTH 16`** (padrao do `lv_conf_template.h`) faz o driver pedir um plano
   `RGB565`. O virtio-gpu so oferece `XRGB8888/ARGB8888`, entao o driver para em
   "Cannot find plane". Com `LV_USE_LOG 0` esse erro nao aparecia.
3. **Bug do LVGL 9.2.2:** quando `drmModeAtomicCommit` falha, `drm_dev->req` e liberado
   mas nao zerado; `drm_flush_wait()` faz `poll()` para sempre. O programa fica "rodando"
   com tela preta e sem log. O `build.sh` aplica um patch de uma linha (`beleleuOS-patch`).
4. A resolucao: o driver usa o primeiro modo do conector (no QEMU sem opcoes, 1280x800).
   Para 1920x1080 o QEMU agora usa `-device virtio-vga,xres=1920,yres=1080`; o programa
   nao muda mais a resolucao por conta propria (em modo DIRECT ela tem que ser a do DRM).

## Arquivos

| Arquivo | Funcao |
|---|---|
| `gui/main.c` | sessao grafica: diagnostico DRM/entrada, tela de teste, SquareLine, contadores de frames |
| `gui/lv_conf.h` | 32 bits, malloc da libc, logs, DRM + evdev, fontes Montserrat |
| `gui/CMakeLists.txt` | compila LVGL (`../lvgl`) + `gui/squareline/**/*.c` |
| `gui/squareline/` | **coloque aqui o export do SquareLine** |
| `rootfs/usr/bin/beleleu-session` | tty1: tenta a GUI, cai no login em texto se falhar |
| `rootfs/etc/inittab` | tty1 = GUI, tty2 e ttyS0 = login de recuperacao |
| `build.sh` | + LVGL 9.2.2, patch, GUI, libs, configs de kernel (evdev, USB HID, EFI) |
| `make-iso.sh` / `run-iso.sh` / `test-iso.sh` | gera, roda e testa a ISO |

## Atualizar a copia da VM Ubuntu

O `main.c`, `CMakeLists.txt` e `lv_conf.h` antigos nao estavam no git. Guarde-os antes:

```sh
cd ~/Downloads/beleleuOS
mkdir -p ../beleleuOS-backup && cp -a gui lv_conf.h ../beleleuOS-backup/ 2>/dev/null
mv gui gui.bak            # libera o caminho para o git
git pull
cp -a gui.bak/squareline/. gui/squareline/   # export original do SquareLine
```

Se o seu `lvgl/` local nao for a 9.2.2 limpa, apague-o: o `build.sh` baixa a tag `v9.2.2`.

## Compilar, testar e gerar a ISO

```sh
sudo apt install -y build-essential bc bison flex libssl-dev libelf-dev cpio gzip wget \
  xz-utils perl git cmake pkg-config libdrm-dev qemu-system-x86 \
  grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools ovmf python3
./build.sh                  # primeira vez (kernel ~ demora)
SKIP_KERNEL=1 ./build.sh    # depois: so rootfs + GUI
./run-qemu.sh               # janela do QEMU (kernel direto)
./make-iso.sh               # out/beleleuOS.iso
./test-iso.sh               # boot automatico BIOS+UEFI, logs e screenshots em out/test/
./run-iso.sh                # ISO na janela (./run-iso.sh uefi para UEFI)
```

## Uso

- A GUI abre sozinha no tty1. Splash de 3 s (retangulo vermelho), depois o SquareLine.
- **Ctrl+Alt+Backspace**: sai da GUI e mostra o login em texto (nao reabre neste boot).
- Se a GUI falhar 3 vezes ou nao houver DRM, o tty1 vira login em texto.
- Login de recuperacao tambem no terminal do QEMU (`-serial stdio`, ttyS0).
- GRUB: entrada "terminal de recuperacao" boota com `beleleu.gui=0`.
- Log da GUI: `/var/log/beleleu-gui.log`. Diagnostico manual: `beleleuOS_GUI --info`
  e `beleleuOS_GUI --test`.
- Mouse: escolhido pelas capacidades (tablet absoluto > mouse relativo), nao pelo numero
  do `eventN`. Forcar: `BELELEU_INPUT=/dev/input/eventN`.

## Limitacoes da ISO live

- O sistema roda do initramfs (RAM). Persistencia de `/home` e `/etc` so existe se houver
  um disco ext4 em `/dev/vda` (`DISK=disk.img ./run-iso.sh`), como antes.
- Ainda nao ha instalador.
