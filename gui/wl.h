/*
 * wl.h - a interface como cliente Wayland (sessao Debian com labwc)
 *
 * Sem Wayland (BusyBox, tty1) a interface continua usando DRM + evdev em
 * main.c; isto so e compilado com BELELEU_WAYLAND (CMake acha libwayland).
 */
#ifndef BELELEU_WL_H
#define BELELEU_WL_H

#include "lvgl.h"
#include <stdbool.h>

#ifdef BELELEU_WAYLAND
bool wlb_connect(int32_t * w, int32_t * h);   /* conecta e cria a janela; tamanho da tela */
lv_display_t * wlb_display_create(void);
int wlb_fd(void);
void wlb_before_poll(void);                   /* despacha o que ja chegou e envia o pendente */
void wlb_after_poll(bool readable);           /* le eventos e entrega teclado/mouse/janelas */
int wlb_timeout(int ms);                      /* encurta o poll para a repeticao de tecla */
bool wlb_lost(void);                          /* o compositor fechou a conexao */
#endif

#endif
