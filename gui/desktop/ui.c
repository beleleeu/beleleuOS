/*
 * ui.c - tema, estilos compartilhados, preferencias, deteccao de hardware,
 *        modos de desempenho, fontes e utilidades.
 *
 * Desempenho: todos os objetos usam os MESMOS estilos (lv_style_t estaticos).
 * Trocar tema/cor/modo so muda os valores desses estilos e avisa o LVGL; nada e
 * recriado e os apps abertos (ex.: terminal) continuam vivos.
 */
#include "ui.h"
#include "../fonts/fonts.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#else
#include <direct.h>
#endif

ui_t U;
uint32_t UI_EVENT_CONTEXT;

/* ---------------------------------------------------------------- temas */

static const theme_t THEMES[] = {
    {   "escuro", "Escuro",
        0x080B24, 0x15123A, 0x3A5BFF, 0x8A36B4,
        0x1C1C1F, 205,
        0x1E1E21, 0x2A2A2E,
        0x3A3A3F,
        0xF2F2F7, 0x98989F,
        0x0A84FF, 0xFFFFFF,
        0x333338, 0x303035,
        0xFF453A,
    },
    {   "claro", "Claro",
        0xF4F7FD, 0xE2E9F7, 0xA9C6FF, 0xF1B3CD,
        0xF6F6F8, 210,
        0xF5F5F7, 0xFFFFFF,
        0xD2D2D7,
        0x1D1D1F, 0x6E6E73,
        0x007AFF, 0xFFFFFF,
        0xE5E5EA, 0xE3E3E8,
        0xFF3B30,
    },
    {   "hacker", "Hacker",
        0x000000, 0x010A04, 0x062A12, 0x031A0B,
        0x020905, 215,
        0x010603, 0x020D06,
        0x1A6631,
        0x44F07A, 0x23A04B,
        0x44F07A, 0x001A08,
        0x0A2613, 0x0F3A1C,
        0xFF5F56,
    },
};
#define N_THEMES ((int)(sizeof(THEMES) / sizeof(THEMES[0])))
const int ui_n_themes = N_THEMES;
const theme_t * ui_theme_at(int i) { return &THEMES[i]; }

/* cores de destaque escolhiveis (alem da do tema) */
const uint32_t ui_accents[] = { 0x86B3FF, 0x0A84FF, 0x44F07A, 0xF2A33A, 0xE5484D, 0xB57CFF, 0x2EC4B6, 0xF06FA8 };
const char * const ui_accent_names[] = { "Azul claro", "Azul", "Verde", "Laranja", "Vermelho", "Roxo", "Turquesa", "Rosa" };
const int ui_n_accents = (int)(sizeof(ui_accents) / sizeof(ui_accents[0]));

const theme_t * T(void)
{
    return &THEMES[(U.p.theme >= 0 && U.p.theme < N_THEMES) ? U.p.theme : 0];
}

uint32_t ui_accent(void)
{
    if(U.p.accent >= 0 && U.p.accent < ui_n_accents) return ui_accents[U.p.accent];
    return T()->accent;
}

uint32_t ui_on_accent(void)
{
    uint32_t c = ui_accent();
    int lum = (int)(((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114) / 1000;
    return lum > 150 ? 0x0B1117 : 0xFFFFFF;
}

/* ------------------------------------------------------------- escala */

int32_t S(int32_t v)
{
    /* projeto em 1366x768; telas maiores crescem, menores encolhem ate 85% */
    int32_t num = U.w > 0 ? U.w : 1366, den = 1366;
    if(num < den * 85 / 100) num = den * 85 / 100;
    int32_t sc = U.p.scale >= 75 && U.p.scale <= 200 ? U.p.scale : 100;
    int64_t r = (int64_t)v * num * sc;
    int64_t d = (int64_t)den * 100;
    return (int32_t)((r + (r >= 0 ? d / 2 : -d / 2)) / d);
}

uint32_t ui_anim_ms(uint32_t base)
{
    if(U.p.perf == PERF_ULTRA) return 0;
    switch(U.p.anim_speed) {
        case 0: return 0;
        case 1: return base * 6 / 10;
        case 3: return base * 16 / 10;
        default: return base;
    }
}

bool ui_glass_on(void) { return U.p.perf != PERF_ULTRA; }
bool ui_shadow_on(void) { return U.p.perf == PERF_PRETTY; }

/* --------------------------------------------------- estilos compartilhados */

static bool g_styles_inited;
static lv_style_t st_root, st_glass, st_panel, st_field, st_field_focus, st_btn, st_btn_hover,
       st_btn_press, st_btn_checked, st_primary, st_primary_press, st_pill, st_pill_on, st_sep,
       st_dim, st_accent_txt, st_danger_txt, st_focus, st_scroll, st_sw_main, st_sw_ind,
       st_sw_knob, st_ta_cursor, st_ta_sel, st_sel;

lv_style_t * ui_st_dim(void) { return &st_dim; }
lv_style_t * ui_st_accent(void) { return &st_accent_txt; }
lv_style_t * ui_st_sel(void) { return &st_sel; }
lv_style_t * ui_st_field(void) { return &st_field; }
lv_style_t * ui_st_panel(void) { return &st_panel; }
lv_style_t * ui_st_glass(void) { return &st_glass; }
lv_style_t * ui_st_scroll(void) { return &st_scroll; }

void ui_styles_apply(void)
{
    const theme_t * t = T();
    uint32_t acc = ui_accent(), on = ui_on_accent();
    bool glass = ui_glass_on();

    if(!g_styles_inited) {
        lv_style_t * all[] = { &st_root, &st_glass, &st_panel, &st_field, &st_field_focus, &st_btn,
                               &st_btn_hover, &st_btn_press, &st_btn_checked, &st_primary, &st_primary_press,
                               &st_pill, &st_pill_on, &st_sep, &st_dim, &st_accent_txt, &st_danger_txt,
                               &st_focus, &st_scroll, &st_sw_main, &st_sw_ind, &st_sw_knob, &st_ta_cursor,
                               &st_ta_sel, &st_sel };
        for(size_t i = 0; i < sizeof all / sizeof all[0]; i++) lv_style_init(all[i]);
        g_styles_inited = true;
    }

    lv_style_set_text_color(&st_root, C(t->text));
    lv_style_set_text_font(&st_root, U.f_base);
    lv_style_set_bg_color(&st_root, C(t->wall_a));
    lv_style_set_bg_opa(&st_root, LV_OPA_COVER);

    lv_style_set_bg_color(&st_glass, C(t->glass));
    /* com vidro liquido o fundo fica opaco aqui (o LVGL nao redesenha o que esta
     * atras e a sombra nao passa por baixo) e liquid.c pinta por cima o papel de
     * parede desfocado + a tinta translucida */
    {
        int go = t->glass_opa * (U.p.glass_opa < 40 ? 40 : U.p.glass_opa > 100 ? 100 : U.p.glass_opa) / 80;
        if(go > 250) go = 250;
        lv_style_set_bg_opa(&st_glass, glass && !ui_liquid_on() ? (lv_opa_t)go : LV_OPA_COVER);
    }
    lv_style_set_border_color(&st_glass, C(t->edge));
    lv_style_set_border_width(&st_glass, 1);

    lv_style_set_bg_color(&st_panel, C(t->window));
    lv_style_set_bg_opa(&st_panel, LV_OPA_COVER);
    lv_style_set_border_color(&st_panel, C(t->edge));
    lv_style_set_border_width(&st_panel, 1);
    lv_style_set_shadow_width(&st_panel, ui_shadow_on() ? S(28) : 0);
    lv_style_set_shadow_offset_y(&st_panel, ui_shadow_on() ? S(6) : 0);
    lv_style_set_shadow_color(&st_panel, C(0x000000));
    lv_style_set_shadow_opa(&st_panel, U.p.theme == 1 ? LV_OPA_20 : LV_OPA_50);

    lv_style_set_bg_color(&st_field, C(t->window_alt));
    lv_style_set_bg_opa(&st_field, LV_OPA_COVER);
    lv_style_set_border_color(&st_field, C(t->edge));
    lv_style_set_border_width(&st_field, 1);
    lv_style_set_radius(&st_field, S(6));
    lv_style_set_pad_hor(&st_field, S(10));
    lv_style_set_pad_ver(&st_field, S(7));
    lv_style_set_text_color(&st_field, C(t->text));
    lv_style_set_border_color(&st_field_focus, C(acc));

    lv_style_set_bg_color(&st_btn, C(t->hover));
    lv_style_set_bg_opa(&st_btn, LV_OPA_TRANSP);
    lv_style_set_bg_opa(&st_btn_hover, LV_OPA_COVER);
    lv_style_set_bg_color(&st_btn_hover, C(t->hover));
    lv_style_set_bg_color(&st_btn_press, C(acc));
    lv_style_set_bg_opa(&st_btn_press, LV_OPA_40);
    lv_style_set_bg_opa(&st_btn_checked, LV_OPA_COVER);
    lv_style_set_bg_color(&st_btn_checked, C(t->hover));

    lv_style_set_bg_color(&st_primary, C(acc));
    lv_style_set_bg_opa(&st_primary, LV_OPA_COVER);
    lv_style_set_text_color(&st_primary, C(on));
    lv_style_set_bg_opa(&st_primary_press, LV_OPA_70);

    lv_style_set_border_width(&st_pill, 1);
    lv_style_set_border_color(&st_pill, C(t->edge));
    lv_style_set_border_opa(&st_pill, U.p.theme == 1 ? LV_OPA_COVER : LV_OPA_50);
    lv_style_set_bg_color(&st_pill, C(U.p.theme == 1 ? 0xFFFFFF : t->hover));
    lv_style_set_bg_opa(&st_pill, U.p.theme == 2 ? LV_OPA_TRANSP : LV_OPA_COVER);
    lv_style_set_bg_color(&st_pill_on, C(acc));
    lv_style_set_bg_opa(&st_pill_on, LV_OPA_COVER);
    lv_style_set_border_color(&st_pill_on, C(acc));
    lv_style_set_text_color(&st_pill_on, C(on));

    lv_style_set_bg_color(&st_sep, C(t->sep));
    lv_style_set_bg_opa(&st_sep, LV_OPA_COVER);

    lv_style_set_text_color(&st_dim, C(t->dim));
    lv_style_set_text_color(&st_accent_txt, C(acc));
    lv_style_set_text_color(&st_danger_txt, C(t->danger));

    lv_style_set_outline_color(&st_focus, C(acc));
    lv_style_set_outline_width(&st_focus, 2);
    lv_style_set_outline_pad(&st_focus, 1);

    lv_style_set_bg_color(&st_scroll, C(t->dim));
    lv_style_set_bg_opa(&st_scroll, LV_OPA_50);
    lv_style_set_width(&st_scroll, S(5));
    lv_style_set_radius(&st_scroll, S(3));
    lv_style_set_pad_right(&st_scroll, S(2));

    lv_style_set_bg_color(&st_sw_main, C(t->edge));
    lv_style_set_bg_opa(&st_sw_main, LV_OPA_COVER);
    lv_style_set_radius(&st_sw_main, LV_RADIUS_CIRCLE);
    lv_style_set_bg_color(&st_sw_ind, C(acc));
    lv_style_set_bg_opa(&st_sw_ind, LV_OPA_COVER);
    lv_style_set_radius(&st_sw_ind, LV_RADIUS_CIRCLE);
    lv_style_set_bg_color(&st_sw_knob, C(0xFFFFFF));
    lv_style_set_bg_opa(&st_sw_knob, LV_OPA_COVER);
    lv_style_set_radius(&st_sw_knob, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&st_sw_knob, -S(3));

    lv_style_set_border_color(&st_ta_cursor, C(acc));
    lv_style_set_border_width(&st_ta_cursor, 2);
    lv_style_set_border_side(&st_ta_cursor, LV_BORDER_SIDE_LEFT);
    lv_style_set_pad_left(&st_ta_cursor, -1);
    lv_style_set_bg_color(&st_ta_sel, C(acc));
    lv_style_set_bg_opa(&st_ta_sel, LV_OPA_40);

    lv_style_set_bg_color(&st_sel, C(acc));
    lv_style_set_bg_opa(&st_sel, U.p.theme == 1 ? LV_OPA_30 : LV_OPA_40);

    lv_obj_report_style_change(NULL);
}

void ui_root_style(lv_obj_t * scr)
{
    lv_obj_add_style(scr, &st_root, 0);
}

/* ------------------------------------------------------------- grupos */

static lv_group_t * g_group;
void ui_set_group(lv_group_t * g) { g_group = g; }
lv_group_t * ui_get_group(void) { return g_group; }
void ui_add_to_group(lv_obj_t * o) { if(g_group) lv_group_add_obj(g_group, o); }

void ui_focus_style(lv_obj_t * o)
{
    lv_obj_add_style(o, &st_focus, LV_STATE_FOCUS_KEY);
}

void ui_scroll_style(lv_obj_t * o)
{
    lv_obj_add_style(o, &st_scroll, LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
}

/* ------------------------------------------------------------ helpers */

lv_obj_t * ui_box(lv_obj_t * parent)
{
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE);
    return o;
}

/* Icone de app no estilo "vidro": quadrado arredondado (raio 26% do lado) com
 * degrade vertical, borda clara de 1 px e, fora do modo Ultra leve, um brilho
 * na metade de cima. O simbolo e branco com 52% do lado. Nao e clicavel: quem
 * usa poe dentro de um botao. */
lv_obj_t * ui_icon_tile(lv_obj_t * parent, const char * icon, uint32_t c1, uint32_t c2, int32_t size)
{
    lv_obj_t * t = ui_box(parent);
    int32_t r = size * 26 / 100;
    lv_obj_set_size(t, size, size);
    lv_obj_set_style_radius(t, r, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, C(c1), 0);
    lv_obj_set_style_bg_grad_color(t, C(c2), 0);
    lv_obj_set_style_bg_grad_dir(t, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, lv_color_white(), 0);
    lv_obj_set_style_border_opa(t, LV_OPA_20, 0);
    lv_obj_set_style_clip_corner(t, false, 0);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(t, LV_OBJ_FLAG_EVENT_BUBBLE);
    if(ui_glass_on() && size >= S(28)) {
        lv_obj_t * sh = ui_box(t);
        lv_obj_set_size(sh, size - 2, size / 2);
        lv_obj_set_pos(sh, 0, 0);
        lv_obj_set_style_radius(sh, r - 1, 0);
        lv_obj_set_style_bg_opa(sh, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(sh, lv_color_white(), 0);
        lv_obj_set_style_bg_main_opa(sh, 46, 0);
        lv_obj_set_style_bg_grad_opa(sh, 0, 0);
        lv_obj_set_style_bg_grad_dir(sh, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_grad_color(sh, lv_color_white(), 0);
        lv_obj_add_flag(sh, LV_OBJ_FLAG_EVENT_BUBBLE);
    }
    if(ui_shadow_on() && size >= S(28)) {
        lv_obj_set_style_shadow_width(t, size / 4, 0);
        lv_obj_set_style_shadow_offset_y(t, size / 16, 0);
        lv_obj_set_style_shadow_color(t, C(c2), 0);
        lv_obj_set_style_shadow_opa(t, LV_OPA_40, 0);
    }
    lv_obj_t * l = lv_label_create(t);
    lv_label_set_text(l, icon);
    lv_obj_set_style_text_font(l, ui_font_icon(size * 52 / 100), 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
    return t;
}

lv_obj_t * ui_app_tile(lv_obj_t * parent, int app, int32_t size)
{
    if(app < 0 || app >= ui_n_apps) return ui_icon_tile(parent, IC_BOX, 0x8A94A6, 0x4B5563, size);
    return ui_icon_tile(parent, ui_apps[app].icon, ui_apps[app].c1, ui_apps[app].c2, size);
}

void ui_glass(lv_obj_t * o, int32_t radius)
{
    lv_obj_add_style(o, &st_glass, 0);
    lv_obj_set_style_radius(o, radius, 0);
    ui_liquid_attach(o, false);
}

void ui_panel(lv_obj_t * o, int32_t radius)
{
    lv_obj_add_style(o, &st_panel, 0);
    lv_obj_set_style_radius(o, radius, 0);
    ui_liquid_attach(o, true);
}

lv_obj_t * ui_label(lv_obj_t * parent, const char * txt, const lv_font_t * f, int role)
{
    lv_obj_t * l = lv_label_create(parent);
    lv_label_set_text(l, txt ? txt : "");
    if(f) lv_obj_set_style_text_font(l, f, 0);
    if(role == TX_DIM) lv_obj_add_style(l, &st_dim, 0);
    else if(role == TX_ACCENT) lv_obj_add_style(l, &st_accent_txt, 0);
    else if(role == TX_DANGER) lv_obj_add_style(l, &st_danger_txt, 0);
    return l;
}

lv_obj_t * ui_text(lv_obj_t * parent, const char * txt, bool dim)
{
    lv_obj_t * l = ui_label(parent, txt, NULL, dim ? TX_DIM : TX_NORMAL);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

lv_obj_t * ui_button(lv_obj_t * parent, int32_t radius, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = ui_box(parent);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_add_style(b, &st_btn, 0);
    lv_obj_add_style(b, &st_btn_hover, LV_STATE_HOVERED);
    lv_obj_add_style(b, &st_btn_checked, LV_STATE_CHECKED);
    lv_obj_add_style(b, &st_btn_press, LV_STATE_PRESSED);
    ui_focus_style(b);
    if(cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    ui_add_to_group(b);
    return b;
}

lv_obj_t * ui_btn_text(lv_obj_t * parent, const char * icon, const char * txt, bool primary,
                       lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = ui_button(parent, S(7), cb, user);
    lv_obj_set_size(b, LV_SIZE_CONTENT, S(32));
    lv_obj_set_style_pad_hor(b, S(14), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(8), 0);
    if(primary) {
        lv_obj_add_style(b, &st_primary, 0);
        lv_obj_add_style(b, &st_primary, LV_STATE_HOVERED);
        lv_obj_add_style(b, &st_primary_press, LV_STATE_PRESSED);
    }
    else {
        lv_obj_add_style(b, &st_pill, 0);
    }
    if(icon) ui_label(b, icon, NULL, TX_NORMAL);
    if(txt) ui_label(b, txt, NULL, TX_NORMAL);
    return b;
}

lv_obj_t * ui_icon_btn(lv_obj_t * parent, const char * icon, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = ui_button(parent, S(6), cb, user);
    lv_obj_set_size(b, S(30), S(30));
    lv_obj_t * l = ui_label(b, icon, NULL, TX_NORMAL);
    lv_obj_center(l);
    return b;
}

lv_obj_t * ui_pill(lv_obj_t * parent, const char * txt, bool active, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = ui_button(parent, S(8), cb, user);
    lv_obj_set_size(b, LV_SIZE_CONTENT, S(28));
    lv_obj_set_style_pad_hor(b, S(12), 0);
    lv_obj_add_style(b, &st_pill, 0);
    lv_obj_add_style(b, &st_pill_on, LV_STATE_USER_1);
    lv_obj_add_style(b, &st_pill_on, LV_STATE_USER_1 | LV_STATE_HOVERED);
    lv_obj_t * l = ui_label(b, txt, U.f_small, TX_NORMAL);
    lv_obj_center(l);
    ui_pill_set(b, active);
    return b;
}

void ui_pill_set(lv_obj_t * pill, bool active)
{
    if(active) lv_obj_add_state(pill, LV_STATE_USER_1);
    else lv_obj_remove_state(pill, LV_STATE_USER_1);
}

lv_obj_t * ui_sep(lv_obj_t * parent)
{
    lv_obj_t * s = ui_box(parent);
    lv_obj_set_size(s, lv_pct(100), 1);
    lv_obj_add_style(s, &st_sep, 0);
    return s;
}

lv_obj_t * ui_col(lv_obj_t * parent, int32_t gap)
{
    lv_obj_t * c = ui_box(parent);
    lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, gap, 0);
    return c;
}

lv_obj_t * ui_row(lv_obj_t * parent, int32_t gap)
{
    lv_obj_t * r = ui_box(parent);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, gap, 0);
    return r;
}

lv_obj_t * ui_spacer(lv_obj_t * parent)
{
    lv_obj_t * s = ui_box(parent);
    lv_obj_set_size(s, 1, 1);
    lv_obj_set_flex_grow(s, 1);
    return s;
}

lv_obj_t * ui_textarea(lv_obj_t * parent, bool one_line)
{
    lv_obj_t * ta = lv_textarea_create(parent);
    lv_obj_remove_style_all(ta);
    lv_obj_add_style(ta, &st_field, 0);
    lv_obj_add_style(ta, &st_field_focus, LV_STATE_FOCUSED);
    lv_obj_add_style(ta, &st_ta_cursor, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_add_style(ta, &st_ta_sel, LV_PART_SELECTED);
    lv_obj_add_style(ta, &st_dim, LV_PART_TEXTAREA_PLACEHOLDER);
    ui_scroll_style(ta);
    lv_textarea_set_one_line(ta, one_line);
    lv_obj_add_flag(ta, NO_HOVER);
    ui_add_to_group(ta);
    return ta;
}

lv_obj_t * ui_switch(lv_obj_t * parent, bool on, lv_event_cb_t cb, void * user)
{
    lv_obj_t * sw = lv_switch_create(parent);
    lv_obj_remove_style_all(sw);
    lv_obj_set_size(sw, S(40), S(22));
    lv_obj_add_style(sw, &st_sw_main, 0);
    lv_obj_add_style(sw, &st_sw_ind, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_style(sw, &st_sw_knob, LV_PART_KNOB);
    ui_focus_style(sw);
    if(on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    if(cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, user);
    ui_add_to_group(sw);
    return sw;
}

/* ----------------------------------------------------------- aplicativos */

const app_t ui_builtin_apps[] = {
    { "arquivos",  "Arquivos",              IC_FOLDER,   app_files,    640, 420, true,  true, 0x5AA9FF, 0x1F6FEB },
    { "terminal",  "Terminal",              IC_TERMINAL, app_terminal, 680, 420, true,  true, 0x4A5565, 0x1A1F27 },
    { "notas",     "Bloco de notas",        IC_NOTE,     app_notes,    600, 420, true,  true, 0xFFD15C, 0xF29D0A },
    { "calc",      "Calculadora",           IC_CALC,     app_calc,     280, 470, false, true, 0xFF9F5A, 0xE8590C },
    { "imagens",   "Imagens",               IC_IMAGE,    app_viewer,   640, 460, true,  true, 0xFF7EB6, 0xD6336C },
    { "monitor",   "Monitor do sistema",    IC_CHART,    app_monitor,  560, 420, false, true, 0x3EE0B5, 0x0F9D7A },
    { "tarefas",   "Tarefas",               IC_TASKS,    app_tasks,    600, 440, false, true, 0xFF7A7A, 0xD9363E },
    { "ajustes",   "Ajustes",               IC_SLIDERS,  app_settings, 720, 540, false, true, 0xA7B0BE, 0x5B6575 },
    { "loja",      "Loja",                  IC_STORE,    app_store,    720, 500, false, true, 0xB98CFF, 0x6E3FE0 },
    { "sobre",     "Sobre este computador", IC_INFO,     app_about,    520, 540, false, true, 0x5CD0FF, 0x0A84C8 },
    /* so aparece no menu quando roda do live (apps_ext.c) */
    { "instalar",  "Instalar beleleuOS",    IC_DISK,     app_install,  600, 620, false, true, 0x7DE3A0, 0x1E9E58 },
};
const int ui_n_builtin_apps = (int)(sizeof(ui_builtin_apps) / sizeof(ui_builtin_apps[0]));


/* ---------------------------------------------------------- preferencias */

const char * ui_conf_dir(void)
{
    const char * d = getenv("BELELEU_CONF_DIR");
    return d && *d ? d : "/etc/beleleu";
}

static void mkdir_p(const char * dir)
{
#ifdef _WIN32
    _mkdir(dir);
#else
    mkdir(dir, 0755);
#endif
}

static void prefs_defaults(void)
{
    memset(&U.p, 0, sizeof U.p);
    U.p.theme = 0;
    U.p.accent = -1;
    U.p.wallpaper = WALL_GRADIENT;
    U.p.icon_size = 1;
    U.p.dock_size = 1;
    U.p.dock_mag = 1;
    U.p.glass_opa = 80;
    U.p.anim_speed = 2;
    U.p.liquid = LIQUID_FULL; /* so vale fora do Ultra leve */
    U.p.scale = 100;
    U.p.perf = PERF_BALANCED;
    U.p.keymap = 1;          /* teclado brasileiro */
    U.p.autologin = true;
    U.p.clock_24h = true;
    U.p.clock_weekday = true;
    U.p.clock_date = true;
    U.p.spot_files = true;
    snprintf(U.p.autologin_user, sizeof U.p.autologin_user, "beleleu");
    const char * def[] = { "arquivos", "terminal", "loja", "notas", "monitor", "ajustes" };
    for(int i = 0; i < 6; i++) {
        snprintf(U.p.pins[U.p.n_pins++], sizeof U.p.pins[0], "%s", def[i]);
        /* navegador instalado (Debian): logo depois de Arquivos */
        if(i == 0) {
            const char * web = ui_app_index("navegador") >= 0 ? "navegador" :
                               ui_app_index("firefox") >= 0 ? "firefox" : NULL;
            if(web) snprintf(U.p.pins[U.p.n_pins++], sizeof U.p.pins[0], "%s", web);
        }
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void prefs_load(void)
{
    char path[300], line[300];
    ui_apps_init();          /* os pinos so valem para apps que existem */
    prefs_defaults();
    snprintf(path, sizeof path, "%s/ui.conf", ui_conf_dir());
    FILE * f = fopen(path, "r");
    if(!f) {
        /* versao anterior: arquivos "tema" e "dock" */
        snprintf(path, sizeof path, "%s/tema", ui_conf_dir());
        read_line(path, line, sizeof line, "");
        for(int i = 0; i < N_THEMES; i++) if(!strcmp(line, THEMES[i].id)) U.p.theme = i;
        return;
    }
    bool pins_seen = false;
    while(fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char * eq = strchr(line, '=');
        if(!eq || line[0] == '#') continue;
        *eq = 0;
        const char * k = line, * v = eq + 1;
        int n = atoi(v);
        if(!strcmp(k, "tema")) {
            for(int i = 0; i < N_THEMES; i++) if(!strcmp(v, THEMES[i].id)) U.p.theme = i;
        }
        else if(!strcmp(k, "destaque")) U.p.accent = clampi(n, -1, ui_n_accents - 1);
        else if(!strcmp(k, "fundo")) U.p.wallpaper = clampi(n, 0, 2);
        else if(!strcmp(k, "fundo_imagem")) snprintf(U.p.wall_path, sizeof U.p.wall_path, "%s", v);
        else if(!strcmp(k, "icones")) U.p.icon_size = clampi(n, 0, 2);
        else if(!strcmp(k, "dock")) U.p.dock_size = clampi(n, 0, 2);
        else if(!strcmp(k, "dock_auto")) U.p.dock_autohide = n != 0;
        else if(!strcmp(k, "dock_ampliar")) U.p.dock_mag = clampi(n, 0, 2);
        else if(!strcmp(k, "vidro_opacidade")) U.p.glass_opa = clampi(n, 40, 100);
        else if(!strcmp(k, "vidro")) U.p.liquid = clampi(n, LIQUID_OFF, LIQUID_FULL);
        else if(!strcmp(k, "vidro_liquido")) U.p.liquid = n ? LIQUID_FULL : LIQUID_OFF; /* chave antiga */
        else if(!strcmp(k, "animacao")) U.p.anim_speed = clampi(n, 0, 3);
        else if(!strcmp(k, "escala")) U.p.scale = (n == 125 || n == 150 || n == 175) ? n : 100;
        else if(!strcmp(k, "desempenho")) { U.p.perf = clampi(n, 0, PERF_N - 1); U.p.perf_chosen = true; }
        else if(!strcmp(k, "resolucao")) snprintf(U.p.mode, sizeof U.p.mode, "%s", v);
        else if(!strcmp(k, "teclado")) U.p.keymap = clampi(n, 0, 1);
        else if(!strcmp(k, "login_auto")) U.p.autologin = n != 0;
        else if(!strcmp(k, "relogio_24h")) U.p.clock_24h = n != 0;
        else if(!strcmp(k, "relogio_dia")) U.p.clock_weekday = n != 0;
        else if(!strcmp(k, "relogio_data")) U.p.clock_date = n != 0;
        else if(!strcmp(k, "relogio_segundos")) U.p.clock_seconds = n != 0;
        else if(!strcmp(k, "titulo_duplo")) U.p.title_dbl = clampi(n, 0, 2);
        else if(!strcmp(k, "nao_perturbe")) U.p.dnd = n != 0;
        else if(!strcmp(k, "busca_arquivos")) U.p.spot_files = n != 0;
        else if(!strcmp(k, "login_usuario")) snprintf(U.p.autologin_user, sizeof U.p.autologin_user, "%s", v);
        else if(!strcmp(k, "fixados")) {
            pins_seen = true;
            U.p.n_pins = 0;
            char buf[300];
            snprintf(buf, sizeof buf, "%s", v);
            for(char * tok = strtok(buf, ","); tok && U.p.n_pins < MAX_APPS; tok = strtok(NULL, ","))
                if(ui_app_index(tok) >= 0)
                    snprintf(U.p.pins[U.p.n_pins++], sizeof U.p.pins[0], "%s", tok);
        }
    }
    (void)pins_seen;
    fclose(f);
}

void prefs_save(void)
{
    char path[300], tmp[310];
    mkdir_p(ui_conf_dir());
    snprintf(path, sizeof path, "%s/ui.conf", ui_conf_dir());
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    if(!f) {
        LV_LOG_WARN("nao foi possivel salvar %s: %s", path, strerror(errno));
        return;
    }
    fprintf(f, "# preferencias da interface do beleleuOS (editadas pelo app Ajustes)\n");
    fprintf(f, "tema=%s\n", T()->id);
    fprintf(f, "destaque=%d\n", U.p.accent);
    fprintf(f, "fundo=%d\n", U.p.wallpaper);
    fprintf(f, "fundo_imagem=%s\n", U.p.wall_path);
    fprintf(f, "icones=%d\n", U.p.icon_size);
    fprintf(f, "dock=%d\n", U.p.dock_size);
    fprintf(f, "dock_auto=%d\n", U.p.dock_autohide);
    fprintf(f, "dock_ampliar=%d\n", U.p.dock_mag);
    fprintf(f, "vidro_opacidade=%d\n", U.p.glass_opa);
    fprintf(f, "vidro=%d\n", U.p.liquid);
    fprintf(f, "animacao=%d\n", U.p.anim_speed);
    fprintf(f, "escala=%d\n", U.p.scale);
    if(U.p.perf_chosen) fprintf(f, "desempenho=%d\n", U.p.perf);
    fprintf(f, "resolucao=%s\n", U.p.mode);
    fprintf(f, "teclado=%d\n", U.p.keymap);
    fprintf(f, "login_auto=%d\n", U.p.autologin);
    fprintf(f, "login_usuario=%s\n", U.p.autologin_user);
    fprintf(f, "relogio_24h=%d\nrelogio_dia=%d\nrelogio_data=%d\nrelogio_segundos=%d\n",
            U.p.clock_24h, U.p.clock_weekday, U.p.clock_date, U.p.clock_seconds);
    fprintf(f, "titulo_duplo=%d\nnao_perturbe=%d\nbusca_arquivos=%d\n", U.p.title_dbl, U.p.dnd, U.p.spot_files);
    fprintf(f, "fixados=");
    for(int i = 0; i < U.p.n_pins; i++) fprintf(f, "%s%s", i ? "," : "", U.p.pins[i]);
    fprintf(f, "\n");
    if(fclose(f) != 0) return;
#ifdef _WIN32
    remove(path);
#endif
    if(rename(tmp, path) != 0) LV_LOG_WARN("rename %s: %s", path, strerror(errno));
#ifndef _WIN32
    sync();
#endif
}

bool ui_is_pinned(const char * id)
{
    for(int i = 0; i < U.p.n_pins; i++) if(!strcmp(U.p.pins[i], id)) return true;
    return false;
}

void ui_toggle_pin(const char * id)
{
    for(int i = 0; i < U.p.n_pins; i++)
        if(!strcmp(U.p.pins[i], id)) {
            memmove(U.p.pins[i], U.p.pins[i + 1], (size_t)(U.p.n_pins - i - 1) * sizeof U.p.pins[0]);
            U.p.n_pins--;
            prefs_save();
            return;
        }
    if(U.p.n_pins < MAX_APPS) {
        snprintf(U.p.pins[U.p.n_pins++], sizeof U.p.pins[0], "%s", id);
        prefs_save();
    }
}

/* --------------------------------------------------- deteccao de hardware */

void hw_detect(void)
{
    char line[256];
    memset(&U.hw, 0, sizeof U.hw);
    U.hw.cpus = 0;
    FILE * f = fopen("/proc/cpuinfo", "r");
    if(f) {
        while(fgets(line, sizeof line, f)) {
            if(!strncmp(line, "processor", 9)) U.hw.cpus++;
            else if(!U.hw.cpu_model[0] && !strncmp(line, "model name", 10)) {
                char * c = strchr(line, ':');
                if(c) {
                    c++;
                    while(*c == ' ') c++;
                    c[strcspn(c, "\n")] = 0;
                    snprintf(U.hw.cpu_model, sizeof U.hw.cpu_model, "%s", c);
                }
            }
        }
        fclose(f);
    }
    if(U.hw.cpus <= 0) U.hw.cpus = 1;
    f = fopen("/proc/meminfo", "r");
    if(f) {
        long kb = 0;
        while(fgets(line, sizeof line, f))
            if(sscanf(line, "MemTotal: %ld", &kb) == 1) break;
        fclose(f);
        U.hw.ram_mb = kb / 1024;
    }
#ifndef _WIN32
    char link[256];
    ssize_t n = readlink("/sys/class/drm/card0/device/driver", link, sizeof link - 1);
    if(n > 0) {
        link[n] = 0;
        snprintf(U.hw.gpu, sizeof U.hw.gpu, "%s", path_base(link));
    }
#endif
    if(!U.hw.gpu[0]) snprintf(U.hw.gpu, sizeof U.hw.gpu, "desconhecido");

    /* sem aceleracao 3D tudo e desenhado pela CPU: a sugestao olha CPU, RAM e
     * tamanho da tela (pixels a desenhar) */
    long px = (long)U.w * U.h;
    if(U.hw.ram_mb > 0 && U.hw.ram_mb < 1200) U.hw.suggested = PERF_ULTRA;
    else if(U.hw.cpus <= 1) U.hw.suggested = PERF_ULTRA;
    else if(U.hw.ram_mb < 2400 || U.hw.cpus <= 2 || px > 1920L * 1200) U.hw.suggested = PERF_BALANCED;
    else U.hw.suggested = PERF_PRETTY;
    if(!U.p.perf_chosen) U.p.perf = U.hw.suggested;
}

/* ------------------------------------------------------------- fontes */

static const lv_font_t * pick(const lv_font_t * const * fonts, const int * sizes, int n, int32_t want)
{
    const lv_font_t * best = fonts[0];
    for(int i = 0; i < n; i++) if(sizes[i] <= want) best = fonts[i];
    return best;
}

static const lv_font_t * F_REG[] = { &bl_inter_12, &bl_inter_13, &bl_inter_14, &bl_inter_16, &bl_inter_18,
                                     &bl_inter_20, &bl_inter_24, &bl_inter_28 };
static const int Z_REG[] = { 12, 13, 14, 16, 18, 20, 24, 28 };
static const lv_font_t * F_SEMI[] = { &bl_inter_semi_14, &bl_inter_semi_16, &bl_inter_semi_18,
                                      &bl_inter_semi_20, &bl_inter_semi_24, &bl_inter_semi_28 };
static const int Z_SEMI[] = { 14, 16, 18, 20, 24, 28 };
static const lv_font_t * F_ICON[] = { &bl_icons_16, &bl_icons_20, &bl_icons_24, &bl_icons_28, &bl_icons_32,
                                      &bl_icons_40, &bl_icons_48 };
static const int Z_ICON[] = { 16, 20, 24, 28, 32, 40, 48 };
static const lv_font_t * F_MONO[] = { &bl_mono_13, &bl_mono_15, &bl_mono_18 };
static const int Z_MONO[] = { 13, 15, 18 };
#define PICK(arr, z, want) pick(arr, z, (int)(sizeof(z) / sizeof(z[0])), want)

const lv_font_t * ui_font_reg(int32_t px) { return PICK(F_REG, Z_REG, px); }
const lv_font_t * ui_font_icon(int32_t px) { return PICK(F_ICON, Z_ICON, px); }

void ui_fonts_pick(void)
{
    U.f_small = PICK(F_REG, Z_REG, S(12));
    U.f_base = PICK(F_REG, Z_REG, S(14));
    U.f_big = PICK(F_REG, Z_REG, S(16));
    U.f_title = PICK(F_SEMI, Z_SEMI, S(18));
    U.f_huge = PICK(F_SEMI, Z_SEMI, S(28));
    U.f_semi = PICK(F_SEMI, Z_SEMI, S(14));
    static const int dock_px[] = { 22, 26, 32 }, desk_px[] = { 28, 34, 42 };
    U.f_icon = PICK(F_ICON, Z_ICON, S(dock_px[U.p.dock_size]));
    U.f_icon_big = PICK(F_ICON, Z_ICON, S(desk_px[U.p.icon_size]));
    U.f_mono = PICK(F_MONO, Z_MONO, S(14));
}

/* ------------------------------------------------------------- utilidades */

void read_line(const char * path, char * out, size_t n, const char * fallback)
{
    FILE * f = fopen(path, "r");
    snprintf(out, n, "%s", fallback);
    if(!f) return;
    if(fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0;
    fclose(f);
}

long read_long(const char * path, long fallback)
{
    char b[64];
    read_line(path, b, sizeof b, "");
    if(!b[0]) return fallback;
    return strtol(b, NULL, 10);
}

int run_argv(char * const argv[], bool wait)
{
#ifndef _WIN32
    pid_t pid = fork();
    if(pid < 0) return -1;
    if(pid == 0) {
        if(!wait) setsid();
        execvp(argv[0], argv);
        _exit(127);
    }
    if(!wait) return 0;
    int st = 0;
    while(waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#else
    LV_UNUSED(argv);
    LV_UNUSED(wait);
    return 0;
#endif
}

void human_size(unsigned long long b, char * out, size_t n)
{
    const char * u[] = { "B", "KB", "MB", "GB", "TB" };
    double v = (double)b;
    int i = 0;
    while(v >= 1024 && i < 4) { v /= 1024; i++; }
    if(i == 0) snprintf(out, n, "%llu B", b);
    else snprintf(out, n, v < 10 ? "%.1f %s" : "%.0f %s", v, u[i]);
}

const char * path_base(const char * p)
{
    const char * s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static bool has_ext(const char * name, const char * const * exts)
{
    const char * dot = strrchr(name, '.');
    if(!dot) return false;
    for(int i = 0; exts[i]; i++) {
        const char * a = dot + 1, * b = exts[i];
        while(*a && *b && tolower((unsigned char)*a) == *b) { a++; b++; }
        if(!*a && !*b) return true;
    }
    return false;
}

bool is_image_name(const char * name)
{
    static const char * const e[] = { "png", "bmp", "jpg", "jpeg", NULL };
    return has_ext(name, e);
}

bool is_text_name(const char * name)
{
    static const char * const e[] = { "txt", "md", "conf", "cfg", "ini", "sh", "c", "h", "log", "json",
                                       "csv", "py", "xml", "html", "css", "js", NULL };
    return has_ext(name, e) || !strchr(name, '.');
}

void open_path(const char * path)
{
    struct stat st;
    if(stat(path, &st) != 0) {
        ui_notify(IC_WARN, "Não foi possível abrir", path);
        return;
    }
    /* PDF, video e musica: o navegador (WebKit) mostra e toca */
    static const char * const media[] = { "pdf", "mp4", "webm", "mkv", "mov", "ogv", "mp3", "ogg", "oga",
                                          "opus", "flac", "wav", "m4a", "aac", "gif", "webp", "svg", NULL };
    if(S_ISDIR(st.st_mode)) ui_open_app("arquivos", path);
    else if(is_image_name(path)) ui_open_app("imagens", path);
#ifdef __linux__
    else if(has_ext(path, media) && access("/usr/bin/beleleu-navegador", X_OK) == 0) {
        char * argv[] = { "beleleu-navegador", (char *)path, NULL };
        run_argv(argv, false);
    }
#endif
    else ui_open_app("notas", path);
}
