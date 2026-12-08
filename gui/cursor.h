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

/* Wayland: o compositor desenha o cursor (fica liso mesmo com a interface
 * ocupada; no VirtualBox e o cursor do host). A imagem do LVGL some. */
typedef void (*beleleu_cursor_hw_fn)(const uint32_t * argb, int w, int h, int hot_x, int hot_y);
void beleleu_cursor_use_hw(beleleu_cursor_hw_fn fn);

/* Enquanto arrasta uma janela da interface, o cursor e desenhado no mesmo
 * quadro que ela (os dois andam juntos, sem a janela ficar para tras). */
void beleleu_cursor_soft(bool on);

#endif
