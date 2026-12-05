/* tela.h - terminal em modo bruto para os jogos do repositorio do beleleuOS.
 * So ANSI basico (o Terminal do beleleuOS nao tem cores): posicionar o
 * cursor, limpar, tela alternativa e esconder o cursor. */
#ifndef TELA_H
#define TELA_H

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum { K_NADA = 0, K_CIMA = 1000, K_BAIXO, K_ESQ, K_DIR, K_ENTER, K_SAIR };

static struct termios tela_orig;
static int tela_ativa;

static void tela_fim(void)
{
    if(!tela_ativa) return;
    tela_ativa = 0;
    fputs("\x1b[0m\x1b[?25h\x1b[2J\x1b[H\x1b[?1049l", stdout);
    fflush(stdout);
    tcsetattr(0, TCSAFLUSH, &tela_orig);
}

static void tela_sinal(int s)
{
    (void)s;
    tela_fim();
    _exit(0);
}

static void tela_inicio(void)
{
    if(!isatty(0)) { fputs("rode no Terminal\n", stderr); exit(1); }
    tcgetattr(0, &tela_orig);
    struct termios t = tela_orig;
    t.c_lflag &= ~(ICANON | ECHO | ISIG);
    t.c_iflag &= ~(IXON | ICRNL);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    tcsetattr(0, TCSAFLUSH, &t);
    tela_ativa = 1;
    atexit(tela_fim);
    signal(SIGTERM, tela_sinal);
    signal(SIGHUP, tela_sinal);
    fputs("\x1b[?1049h\x1b[?25l\x1b[2J", stdout);
    fflush(stdout);
}

static void tela_tamanho(int * cols, int * rows)
{
    struct winsize ws;
    *cols = 80; *rows = 24;
    if(ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) { *cols = ws.ws_col; *rows = ws.ws_row; }
}

static inline long tela_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int tela_byte(int espera_ms)
{
    fd_set f;
    FD_ZERO(&f);
    FD_SET(0, &f);
    struct timeval tv = { espera_ms / 1000, (espera_ms % 1000) * 1000 };
    if(select(1, &f, NULL, NULL, espera_ms < 0 ? NULL : &tv) <= 0) return -1;
    unsigned char c;
    return read(0, &c, 1) == 1 ? c : -1;
}

/* le uma tecla; espera_ms < 0 = espera para sempre */
static int tela_tecla(int espera_ms)
{
    int c = tela_byte(espera_ms);
    if(c < 0) return K_NADA;
    if(c == 27) {
        int a = tela_byte(30);
        if(a < 0) return K_SAIR;
        if(a == '[' || a == 'O') {
            int b = tela_byte(30);
            switch(b) {
                case 'A': return K_CIMA;
                case 'B': return K_BAIXO;
                case 'C': return K_DIR;
                case 'D': return K_ESQ;
            }
        }
        return K_NADA;
    }
    if(c == 3 || c == 'q' || c == 'Q') return K_SAIR;
    if(c == '\r' || c == '\n' || c == ' ') return K_ENTER;
    switch(c) {
        case 'w': case 'W': case 'k': return K_CIMA;
        case 's': case 'S': case 'j': return K_BAIXO;
        case 'a': case 'A': case 'h': return K_ESQ;
        case 'd': case 'D': case 'l': return K_DIR;
    }
    return c;
}

static void tela_ir(int x, int y) { printf("\x1b[%d;%dH", y + 1, x + 1); }

#endif
