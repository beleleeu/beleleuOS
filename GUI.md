# Interface grafica do beleleuOS

Interface propria feita com **LVGL 9.2.2**, desenhada pelo processador direto no
DRM (sem X11, sem Wayland, sem 3D). Alvo: rodar em 512 MB de RAM e 1 CPU.

## Estado real (leia antes de testar)

| O que | Situacao |
|---|---|
| Codigo C da interface (`gui/`) | checado contra os headers do Linux x86_64 (glibc) com `-Wall -Wextra`: sem erros nem avisos |
| Funcionamento das telas | rodado numa previa no Windows (LVGL em memoria, mouse/teclado simulados): todos os apps abrem, editam, fecham, sem travar |
| Compilacao real com cmake + gcc no Linux | **nao testada** |
| Boot da ISO (QEMU, VirtualBox ou PC real) | **nao testado** |
| Driver DRM, mouse/teclado evdev, terminal (forkpty), login com senha | so funcionam no Linux de verdade, **nao testados** nesta versao |

Ou seja: compila e desenha na previa, mas ninguem ainda ligou esta versao numa maquina.
O roteiro de teste abaixo existe para isso.

## Compilar e gerar a ISO (Ubuntu/Debian 22.04 ou mais novo)

```sh
sudo apt install -y git build-essential bc bison flex libssl-dev libelf-dev cpio gzip \
  wget xz-utils perl cmake pkg-config libdrm-dev libcrypt-dev python3 \
  grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools qemu-system-x86 ovmf
cd beleleuOS
./build.sh                  # 1a vez: baixa e compila kernel, BusyBox, LVGL e a GUI (demora)
SKIP_KERNEL=1 ./build.sh    # depois: so rootfs + GUI (rapido)
./make-iso.sh               # gera out/beleleuOS.iso (BIOS + UEFI)
```

Se o kernel ja tinha sido compilado antes desta versao, rode **sem** `SKIP_KERNEL`
uma vez: foram ligados drivers novos (video do VirtualBox/PC real, PS/2, SATA).
No fim do build o script avisa se algum driver importante nao ficou ligado.

## Testar

### QEMU (automatico)

```sh
./test-iso.sh       # boota a ISO sem janela (BIOS e, com ovmf, UEFI) e confere o log serial
```

Ele espera: GUI iniciando, placa DRM utilizavel, tela 1920x1080, primeiro quadro,
mouse/tablet detectado, interface carregada, tela nao preta, login no ttyS0 e nenhum
`ERRO:`. Logs e capturas ficam em `out/test/`. Codigo 0 = passou.

### QEMU (na janela)

```sh
./run-iso.sh            # BIOS
./run-iso.sh uefi       # UEFI
```

### VirtualBox

1. Nova VM: tipo Linux / Other Linux (64-bit), **512 MB** de RAM, 1 CPU.
2. Tela: controladora grafica **VMSVGA**, 16 MB ou mais. Sem aceleracao 3D.
3. Armazenamento: coloque `out/beleleuOS.iso` no CD.
4. (Opcional) EFI: Sistema > Habilitar EFI, para testar o boot UEFI.
5. Ligue. No GRUB escolha "beleleuOS".

Se a tela ficar preta ou cair em texto: veja "Problemas" abaixo.

### PC real

Grave a ISO num pendrive (`sudo dd if=out/beleleuOS.iso of=/dev/sdX bs=4M status=progress`,
com o `sdX` do **pendrive**; confira com `lsblk`, isso apaga o pendrive). Em PC sem driver
de video proprio no kernel, a imagem vem do framebuffer do firmware (simpledrm), na
resolucao que o GRUB/UEFI deixar.

## Login e senhas

- Usuarios de fabrica: `beleleu` e `root`, senha **`123`** (troque com `passwd` no Terminal).
- Por padrao a GUI entra direto como `beleleu`. Desligar: Ajustes > Sessao.

## Persistencia (o que sobrevive ao desligar)

A ISO roda da RAM. Para guardar `/home` e `/etc`, o sistema monta um disco ext4/ext2:

1. com o rotulo **`BELELEU_DATA`** (qualquer disco: virtio, SATA, USB); ou
2. `/dev/vda` sem rotulo (QEMU, como antes: `DISK=disk.img ./run-iso.sh`).

Discos sem esse rotulo nunca sao montados, para nao mexer em outros sistemas.

Criar o disco no QEMU, no Linux de fora:

```sh
truncate -s 1G disk.img && mkfs.ext4 -L BELELEU_DATA disk.img
DISK=disk.img ./run-iso.sh
```

No VirtualBox: adicione um disco virtual novo e vazio, boote o beleleuOS, abra o Terminal
como root e rode `mke2fs -L BELELEU_DATA /dev/sdb` (**confira o nome com `cat /proc/partitions`;
isso apaga o disco**). Reinicie. Em Ajustes/Sobre aparece "Persistencia: ligada".

## Usar

- **Barra superior**: menu `beleleuOS` (apps, busca, fixar na dock, energia), app ativo,
  rede, notificacoes, relogio, energia.
- **Dock** embaixo (cresce e encolhe conforme os apps fixados e abertos); area de trabalho mostra `~/Desktop` (selecionar, arrastar, abrir,
  menu do botao direito).
- **Apps**: Arquivos, Terminal, Bloco de notas, Calculadora, Imagens, Monitor do sistema,
  Tarefas, Ajustes, Sobre este computador.
- **Ajustes**: tema (Escuro/Claro/Hacker), cor de destaque, papel de parede, tamanho de
  icones e dock, animacoes, **modo de desempenho**, resolucao e escala, layout de teclado,
  login automatico. Tudo salvo em `/etc/beleleu/` (persiste se houver disco).
- **Desempenho**:
  - *Ultra Leve*: sem transparencia, sombras nem animacoes (sugerido para 512 MB / 1 CPU).
  - *Equilibrado*: transparencia leve e animacoes curtas, sem sombras.
  - *Bonito*: sombras nas janelas e todas as animacoes (2 nucleos e 2 GB ou mais).
  O sistema sugere um modo pela RAM/CPU/video detectados; a escolha manual prevalece.
- **Vidro** (Ajustes > Aparencia, so fora do Ultra leve): *Desligado*, *So desfoque*
  (papel de parede desfocado atras de barra, dock, menus e janelas, com tinta lisa) ou
  *Completo* (padrao: cores mais vivas, brilho no alto, reflexo e borda clara).
  O desfoque e calculado uma vez quando o fundo muda
  (`gui/desktop/liquid.c`); a cada quadro e so uma copia de pixels. Limites honestos:
  so o papel de parede aparece desfocado (nao as janelas de tras), usa ~4 MB de RAM a
  1366x768 (~8 MB a 1920x1080) e nao faz nada com fundo de cor solida.
  A tela so e redesenhada onde algo muda; parada, a interface nao gasta CPU.

### Atalhos

| Tecla | Acao |
|---|---|
| Super | menu de aplicativos |
| Alt+Tab | alternar janelas |
| Alt+F4 | fechar janela (o Bloco de notas pergunta se ha texto nao salvo) |
| Ctrl+Alt+T / Super+E | Terminal / Arquivos |
| Super+D | mostrar a area de trabalho |
| Tab / Shift+Tab, setas, Enter | navegar e ativar controles sem mouse |
| Ctrl+S, Ctrl+Shift+S, Ctrl+O, Ctrl+N | Bloco de notas: salvar, salvar como, abrir, novo |
| Setas, Home/End, + / - / 0 / 1 | Imagens: anterior/proxima, primeira/ultima, zoom, ajustar, 100% |
| Ctrl+Alt+Backspace | sair da interface para o login em texto |

## Recuperacao (nunca fica sem terminal)

- `tty2` e a serial `ttyS0` sempre tem login em texto. Enquanto a GUI roda ela desliga o
  teclado do console (para a senha nao vazar para o tty), entao Ctrl+Alt+F2 so funciona
  depois de sair dela com Ctrl+Alt+Backspace.
- GRUB: "terminal de recuperacao" boota com `beleleu.gui=0` (sem interface).
- `/usr/bin/beleleu-session` (tty1) le o codigo de saida da GUI:
  `0` usuario saiu (nao reabre neste boot), `2` sem placa DRM, `3` nenhum quadro em 5 s,
  `10` reiniciar a GUI (troca de resolucao; reabre sozinha, no maximo 5 vezes).
  Depois de 3 falhas o tty1 vira login em texto.
- Resolucao que a placa nao aceita: a GUI volta para a automatica sozinha.
  Forcar pelo terminal: `BELELEU_MODE=1024x768 beleleuOS_GUI`.

## Problemas

| Sintoma | Onde olhar |
|---|---|
| Caiu no login em texto | `cat /var/log/beleleu-gui.log` (ultimas linhas tem o motivo e o codigo) |
| Qual placa/entrada foi vista | `beleleuOS_GUI --info` (lista placas DRM, conectores, modos e dispositivos de entrada) |
| "nenhuma placa DRM utilizavel" | `ls /dev/dri`; no VirtualBox use VMSVGA; em PC real confira se o GRUB deixou modo grafico |
| Mouse nao mexe | `--info` mostra as entradas; forcar: `BELELEU_INPUT=/dev/input/eventN` |
| Placa errada | `BELELEU_DRM=/dev/dri/card1 beleleuOS_GUI` |
| Log pela serial | todas as mensagens `[gui ...]` tambem vao para `ttyS0` |

## Arquivos

| Arquivo | Funcao |
|---|---|
| `gui/main.c` | abre o DRM (escolha de placa e de resolucao), laco principal com `poll()`, codigos de saida |
| `gui/desktop/` | shell (barra, dock, menu, area de trabalho), janelas (`wm.c`), login, temas (`ui.c`), apps (`app_*.c`), entrada evdev (`input.c`) |
| `gui/fonts/` | fontes Inter, Cascadia Mono e icones Font Awesome geradas por `tools/gen-fonts.sh` (com acentos) |
| `gui/cursor.c` | cursor do mouse |
| `gui/lv_conf.h` | LVGL: 32 bits, fontes proprias, PNG/JPG/BMP, so os widgets usados |
| `build.sh` | kernel + BusyBox + LVGL (com 2 patches no driver DRM) + GUI + rootfs + initramfs |
| `make-iso.sh`, `run-iso.sh`, `test-iso.sh` | gera, roda e testa a ISO |
| `rootfs/etc/init.d/rcS` | monta /proc, /sys, /dev, /dev/pts, persistencia e pastas do usuario |
| `rootfs/usr/bin/beleleu-session` | tty1: roda a GUI e cai no login em texto se ela falhar |

## Historico: por que a tela ficava preta (versao antiga)

1. `lv_linux_drm_set_file()` nao abria a placa, entao nenhum buffer DRM existia
   (o "800x480" era so o tamanho padrao do display).
2. `LV_COLOR_DEPTH 16` pedia plano RGB565; o virtio-gpu so tem XRGB8888.
3. Bug do LVGL 9.2.2: se `drmModeAtomicCommit` falha, `drm_dev->req` fica apontando para
   memoria liberada e `drm_flush_wait()` espera para sempre. O `build.sh` corrige
   (`beleleuOS-patch`). Um segundo patch (`beleleu_pick_mode`) permite escolher a resolucao.
