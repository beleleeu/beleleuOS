# Login automatico no tty1 -> modo grafico (labwc + interface do beleleuOS).
# Para nao abrir: crie o arquivo ~/.sem-interface (ou boot com beleleu.gui=0).
if [ "$(tty 2>/dev/null)" = "/dev/tty1" ] && [ -z "$WAYLAND_DISPLAY" ] && [ -z "$BELELEU_NO_GUI" ] \
   && [ ! -e "$HOME/.sem-interface" ] && ! grep -qw 'beleleu.gui=0' /proc/cmdline 2>/dev/null; then
    export BELELEU_NO_GUI=1      # nao reentra quando o labwc fechar e o shell continuar
    _bt0=$(date +%s)
    beleleu-wl-session
    # Instalado com "pedir a senha ao ligar": a interface e quem pede a senha,
    # entao ao sair dela nao pode sobrar um terminal aberto sem senha. Sai da
    # sessao; o tty1 entra de novo e a tela de senha volta. Se a interface
    # nem abriu (problema de video), espera um pouco para nao ficar num laco
    # rapido; o modo texto continua no Ctrl+Alt+F2 (com senha).
    if [ -e /etc/beleleu/pedir-senha ]; then
        if [ $(( $(date +%s) - _bt0 )) -lt 15 ]; then
            echo "A interface nao abriu. Use Ctrl+Alt+F2 para entrar no modo texto."
            sleep 20
        fi
        exit 0
    fi
    echo
    echo "Modo texto do beleleuOS. Para voltar a interface: beleleu-wl-session"
fi
