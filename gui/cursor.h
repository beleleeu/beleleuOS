#ifndef BELELEU_CURSOR_H
#define BELELEU_CURSOR_H
#include "lvgl.h"

/* Cria o cursor (seta / mao / mao clicando) para lv_indev_set_cursor(). */
lv_obj_t * beleleu_cursor_create(void);

/* Chamar a cada volta do loop principal: troca a forma do cursor e
 * aplica LV_STATE_HOVERED no objeto clicavel sob o ponteiro. */
void beleleu_cursor_update(lv_indev_t * indev);

/* Wayland: o ponteiro saiu/entrou na janela da interface (o compositor
 * desenha o cursor dele fora dela). */
void beleleu_cursor_show(bool show);

#endif
