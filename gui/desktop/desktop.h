/* Area de trabalho do beleleuOS (LVGL puro, sem SquareLine). */
#ifndef BELELEU_DESKTOP_H
#define BELELEU_DESKTOP_H

/* Monta a area de trabalho e carrega a tela. Chamar depois de lv_init()
 * e da criacao do display. */
void beleleu_desktop_init(void);

/* Implementado pelo main.c: pede para encerrar a interface e voltar ao
 * login em texto. */
void beleleu_request_exit(void);

#endif
