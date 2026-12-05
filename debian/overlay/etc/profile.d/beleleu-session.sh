# Login automatico no tty1 -> modo grafico (labwc + interface do beleleuOS).
# Para nao abrir: crie o arquivo ~/.sem-interface (ou boot com beleleu.gui=0).
if [ "$(tty 2>/dev/null)" = "/dev/tty1" ] && [ -z "$WAYLAND_DISPLAY" ] && [ -z "$BELELEU_NO_GUI" ] \
   && [ ! -e "$HOME/.sem-interface" ] && ! grep -qw 'beleleu.gui=0' /proc/cmdline 2>/dev/null; then
    export BELELEU_NO_GUI=1      # nao reentra quando o labwc fechar e o shell continuar
    beleleu-wl-session
    echo
    echo "Modo texto do beleleuOS. Para voltar a interface: beleleu-wl-session"
fi
