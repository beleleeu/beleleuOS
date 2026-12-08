/*
 * cursor.c - cursor do beleleuOS e estado de "hover"
 *
 * Tres formas desenhadas em pixel art (sem arquivos de imagem):
 *   seta          - normal
 *   mao           - sobre algo clicavel
 *   mao clicando  - botao do mouse apertado sobre algo clicavel
 *
 * O LVGL 9.2 nao aplica LV_STATE_HOVERED com mouse; isso e feito aqui,
 * so quando o ponteiro se move (barato).
 */
#include "cursor.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* '#' contorno, '.' preenchimento, ' ' transparente */
static const char * const ARROW[] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.........# ",
    "#......#####",
    "#...#..#    ",
    "#..# #..#   ",
    "#.#  #..#   ",
    "##    #..#  ",
    "#     #..#  ",
    "       ##   ",
};

static const char * const HAND[] = {
    "     ##          ",
    "    #..#         ",
    "    #..#         ",
    "    #..#         ",
    "    #..#         ",
    "    #..###       ",
    "    #..#..###    ",
    "    #..#..#..##  ",
    " ## #..#..#..#.# ",
    "#..##........#.# ",
    "#...#..........# ",
    " #..#..........# ",
    "  #............# ",
    "  #...........#  ",
    "   #..........#  ",
    "   #.........#   ",
    "    #........#   ",
    "    #........#   ",
    "    ##########   ",
};

/* dedo dobrado: mesma mao, indicador mais curto */
static const char * const HAND_CLICK[] = {
    "                 ",
    "                 ",
    "                 ",
    "     ##          ",
    "    #..###       ",
    "    #..#..###    ",
    "    #..#..#..##  ",
    "    #..#..#..#.# ",
    " ## #..#..#..#.# ",
    "#..##........#.# ",
    "#...#..........# ",
    " #..#..........# ",
    "  #............# ",
    "  #...........#  ",
    "   #..........#  ",
    "   #.........#   ",
    "    #........#   ",
    "    #........#   ",
    "    ##########   ",
};

typedef struct {
    lv_image_dsc_t dsc;
    int hot_x, hot_y;
} shape_t;

enum { SH_ARROW, SH_HAND, SH_CLICK, SH_COUNT };
static shape_t g_shape[SH_COUNT];
static lv_obj_t * g_img;
static int g_cur = -1;
static beleleu_cursor_hw_fn g_hw;
static bool g_soft;              /* arrastando: cursor desenhado junto com a janela */

static void make_shape(shape_t * s, const char * const * rows, int nrows, int hx, int hy, int scale)
{
    int w = (int)strlen(rows[0]) * scale, h = nrows * scale;
    uint32_t * px = calloc((size_t)w * h, sizeof(uint32_t));
    for(int y = 0; y < h; y++)
        for(int x = 0; x < w; x++) {
            const char * r = rows[y / scale];
            int cx = x / scale;
            char c = cx < (int)strlen(r) ? r[cx] : ' ';
            px[y * w + x] = c == '#' ? 0xFF101215u : c == '.' ? 0xFFFFFFFFu : 0u;
        }
    memset(&s->dsc, 0, sizeof s->dsc);
    s->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    s->dsc.header.w = (uint32_t)w;
    s->dsc.header.h = (uint32_t)h;
    s->dsc.header.stride = (uint32_t)w * 4;
    s->dsc.data_size = (uint32_t)(w * h * 4);
    s->dsc.data = (const uint8_t *)px;
    s->hot_x = hx * scale;
    s->hot_y = hy * scale;
}

#define ROWS(a) (int)(sizeof(a) / sizeof(a[0]))

static void set_shape(int i)
{
    if(i == g_cur) return;
    g_cur = i;
    if(g_hw && !g_soft) g_hw((const uint32_t *)g_shape[i].dsc.data, (int)g_shape[i].dsc.header.w,
                      (int)g_shape[i].dsc.header.h, g_shape[i].hot_x, g_shape[i].hot_y);
    lv_image_set_src(g_img, &g_shape[i].dsc);
    /* o LVGL posiciona o cursor na ponta do mouse; o hotspot e compensado
     * com translate (redesenho correto, sem objeto extra) */
    lv_obj_set_style_translate_x(g_img, -g_shape[i].hot_x, 0);
    lv_obj_set_style_translate_y(g_img, -g_shape[i].hot_y, 0);
}

lv_obj_t * beleleu_cursor_create(void)
{
    int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
    int scale = w >= 2500 ? 2 : 1;
    make_shape(&g_shape[SH_ARROW], ARROW, ROWS(ARROW), 0, 0, scale);
    make_shape(&g_shape[SH_HAND], HAND, ROWS(HAND), 5, 0, scale);
    make_shape(&g_shape[SH_CLICK], HAND_CLICK, ROWS(HAND_CLICK), 5, 3, scale);

    g_img = lv_image_create(lv_layer_sys());
    lv_obj_remove_flag(g_img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    if(g_hw) lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);
    set_shape(SH_ARROW);
    return g_img;
}

/* objeto clicavel "de verdade" sob o ponteiro (ignora tela e NO_HOVER) */
static lv_obj_t * hover_target(lv_point_t * p)
{
    lv_obj_t * o = lv_indev_search_obj(lv_screen_active(), p);
    while(o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
    if(!o || lv_obj_get_parent(o) == NULL) return NULL;          /* a propria tela */
    if(lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1)) return NULL;      /* fundo de janela etc. */
    return o;
}

void beleleu_cursor_use_hw(beleleu_cursor_hw_fn fn)
{
    g_hw = fn;
    if(!g_img) return;           /* beleleu_cursor_create aplica depois */
    lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);
    int cur = g_cur;
    g_cur = -1;
    if(cur >= 0) set_shape(cur);
}

void beleleu_cursor_soft(bool on)
{
    if(!g_hw || !g_img || on == g_soft) return;
    g_soft = on;
    if(on) {
        g_hw(NULL, 0, 0, 0, 0);                  /* some o do compositor... */
        lv_obj_remove_flag(g_img, LV_OBJ_FLAG_HIDDEN);   /* ...e o nosso anda no mesmo quadro da janela */
    }
    else {
        lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);
        int cur = g_cur;
        g_cur = -1;
        if(cur >= 0) set_shape(cur);
    }
}

void beleleu_cursor_show(bool show)
{
    if(!g_img || (g_hw && !g_soft)) return;   /* com o cursor do compositor a imagem fica escondida */
    if(show) lv_obj_remove_flag(g_img, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);
}

void beleleu_cursor_update(lv_indev_t * indev)
{
    static lv_point_t last = { INT32_MIN, INT32_MIN };
    static lv_obj_t * hov;
    static lv_obj_t * last_scr;
    if(!indev || !g_img) return;

    lv_point_t p;
    lv_indev_get_point(indev, &p);
    bool pressed = lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED;

    /* recalcula ao mover, ao trocar de tela ou depois de soltar o botao */
    static bool was_pressed;
    if(p.x != last.x || p.y != last.y || lv_screen_active() != last_scr || was_pressed != pressed) {
        last = p;
        last_scr = lv_screen_active();
        was_pressed = pressed;
        lv_obj_t * o = hover_target(&p);
        if(o != hov) {
            if(hov && lv_obj_is_valid(hov)) lv_obj_remove_state(hov, LV_STATE_HOVERED);
            if(o) lv_obj_add_state(o, LV_STATE_HOVERED);
            hov = o;
        }
    }
    if(hov && !lv_obj_is_valid(hov)) hov = NULL;
    set_shape(hov ? (pressed ? SH_CLICK : SH_HAND) : SH_ARROW);
}
