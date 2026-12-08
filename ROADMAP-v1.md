# beleleuOS v1 — o que falta

Ordem de prioridade. Cada item so conta como feito depois de testado na VM
(beleleu-teste), nao so compilado.

## Achado no teste de 07/12 (build 05a3c16) — fazer primeiro

- **YouTube nao toca**: a pagina abre, mas o video fica parado no play e o
  resto da pagina fica em esqueleto. Ver o log do WebKit/GStreamer no live
  (codecs: falta `gstreamer1.0-plugins-bad`? MSE/VP9/AV1? sandbox?).
- **Barra de endereco vazia** quando o navegador abre com uma URL.
- **Apps do sistema demoram ~1,8 s para abrir** (um quadro de 1812 ms no log).
- Arrasto medido: 60 quadros/s estaveis, ~1 ms por quadro, maior intervalo
  ~21 ms (um pico de 40 ms). Do nosso lado esta leve; falta o usuario confirmar.

## Essencial

1. **Instalador** — app da interface que instala no disco: escolher disco,
   particionar (UEFI e BIOS), copiar o sistema, instalar o GRUB, criar usuario,
   fuso. Sem isso tudo some ao reiniciar.
2. **Usuario e senha proprios** — hoje o live entra como `beleleu`/`beleleu`.
   O instalador cria o usuario; o login e o sudo usam a senha escolhida.
3. **Atualizacoes** — "Atualizar sistema" na Loja/Ajustes (apt), aviso de
   atualizacoes de seguranca.

## Qualidade de uso

4. **Arrasto/animacoes 100% lisos** — ler o log `[wl] quadros/s` do build
   05a3c16. Se ainda engasgar: cada app do sistema vira uma janela propria do
   compositor (como a do navegador, que ja e fluida).
5. **Wi-Fi, som, bateria** — testar ponta a ponta os controles da barra
   (NetworkManager, PipeWire, upower).
6. **Navegador** — favoritos, historico com sugestoes na barra, restaurar
   abas, bloqueador de anuncios leve, painel de downloads, icone proprio.
7. **Hardware real** — PC com placa de video, Wi-Fi, notebook com touchpad,
   suspender/acordar.

## Acabamento

8. Tela de boot (GRUB) e de login com a identidade do beleleuOS.
9. Icones proprios do navegador e dos apps no menu.
10. Apps que faltam: visualizador de PDF, player de video/musica, captura de tela.
