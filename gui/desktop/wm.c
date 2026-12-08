/*
 * wm.c - gerenciador de janelas
 *
 *  titulo arrastavel (clique duplo maximiza), minimizar, maximizar, fechar,
 *  redimensionar pelas bordas direita/inferior e pelo canto, foco por clique,
 *  Alt+Tab, varias janelas por app, grupo de teclado por janela.
 *
 * As janelas sao solidas: o LVGL nao desenha o que fica coberto por elas.
 */
#include "ui.h"

#include <stdio.h>
#include <time.h>
#include "src/misc/lv_area_private.h"   /* lv_area_is_point_on */
#include <stdlib.h>
#include <string.h>

#define MAX_WINS 32

static ui_win_t * g_wins[MAX_WINS];
static int g_n;
static ui_win_t * g_active;
static int g_cascade;

void shell_set_keyboard_desktop(void);

/* ------------------------------------------------------- clique duplo */

bool ui_double_click(lv_obj_t * obj)
{
    static lv_obj_t * last;
    static uint32_t t;
    uint32_t now = lv_tick_get();
    bool dbl = last == obj && now - t < 450;
    last = dbl ? NULL : obj;
    t = now;
    return dbl;
}

/* ------------------------------------------------------------- consulta */

ui_win_t * wm_active(void) { return g_active; }

int wm_list(ui_win_t ** out, int max)
{
    int n = 0;
    for(int i = 0; i < g_n && n < max; i++) out[n++] = g_wins[i];
    return n;
}

ui_win_t * wm_find_app(int app)
{
    /* a mais de cima (ultimo filho de U.wins) */
    ui_win_t * best = NULL;
    int32_t best_idx = -1;
    for(int i = 0; i < g_n; i++)
        if(g_wins[i]->app == app) {
            int32_t idx = lv_obj_get_index(g_wins[i]->obj);
            if(idx > best_idx) { best_idx = idx; best = g_wins[i]; }
        }
    return best;
}

int wm_count_app(int app)
{
    if(ui_app_external(app)) return ui_ext_windows(app);   /* janelas do compositor */
    int n = 0;
    for(int i = 0; i < g_n; i++) if(g_wins[i]->app == app) n++;
    return n;
}

static ui_win_t * top_visible(ui_win_t * except)
{
    ui_win_t * best = NULL;
    int32_t best_idx = -1;
    for(int i = 0; i < g_n; i++) {
        ui_win_t * w = g_wins[i];
        if(w == except || w->minimized) continue;
        int32_t idx = lv_obj_get_index(w->obj);
        if(idx > best_idx) { best_idx = idx; best = w; }
    }
    return best;
}

/* ------------------------------------------------------------ geometria */

static void work_area(lv_area_t * a)
{
    a->x1 = 0;
    a->y1 = shell_top_h();
    a->x2 = U.w - 1;
    a->y2 = U.h - 1 - shell_bottom_reserved();
}

static void clamp_pos(ui_win_t * w, int32_t * x, int32_t * y)
{
    lv_area_t a;
    work_area(&a);
    int32_t ww = lv_obj_get_width(w->obj);
    int32_t keep = S(90);
    if(*x > a.x2 - keep) *x = a.x2 - keep;
    if(*x < a.x1 + keep - ww) *x = a.x1 + keep - ww;
    if(*y < a.y1) *y = a.y1;
    if(*y > U.h - S(60)) *y = U.h - S(60);
}

/* ------------------------------------------------- botoes do titulo (Mac) */

/* fechar, minimizar, zoom: bolinhas coloridas a esquerda; o simbolo so
 * aparece com o mouse em cima do grupo, e janela sem foco fica cinza */
static const uint32_t TL_COL[3] = { 0xFF5F57, 0xFEBC2E, 0x28C840 };
static const uint32_t TL_EDGE[3] = { 0xE0443E, 0xDEA123, 0x1AAB29 };
static const char * const TL_SYM[3] = { "\xC3\x97", "\xE2\x80\x93", "+" };   /* x  -  + */

static bool theme_light(void)
{
    uint32_t c = T()->window;
    return ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255) > 384;
}

static void tl_paint(lv_obj_t * grp, bool active, bool hover)
{
    if(!grp) return;
    for(int i = 0; i < 3; i++) {
        lv_obj_t * b = lv_obj_get_child(grp, i);
        if(!b) return;
        bool col = active || hover;
        uint32_t off = theme_light() ? 0xCDCDD1 : 0x4A4A4F;
        lv_obj_set_style_bg_color(b, C(col ? TL_COL[i] : off), 0);
        lv_obj_set_style_border_color(b, C(col ? TL_EDGE[i] : off), 0);
        lv_obj_t * l = lv_obj_get_child(b, 0);
        if(l) {
            if(hover) lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void set_active_look(ui_win_t * w, bool active)
{
    if(!w || !w->title_lbl) return;
    if(active) lv_obj_remove_style(w->title_lbl, ui_st_dim(), 0);
    else lv_obj_add_style(w->title_lbl, ui_st_dim(), 0);
    tl_paint(w->btn_max ? lv_obj_get_parent(w->btn_max) : NULL, active, false);
}

static void keyboard_to(ui_win_t * w)
{
    if(!U.keypad) return;
    if(!w) {
        shell_set_keyboard_desktop();
        return;
    }
    lv_indev_set_group(U.keypad, w->group);
    if(w->key_target) lv_group_focus_obj(w->key_target);
}

void wm_focus(ui_win_t * w)
{
    if(!w) return;
    if(w->minimized) {
        w->minimized = false;
        lv_obj_remove_flag(w->obj, LV_OBJ_FLAG_HIDDEN);
        shell_dock_refresh();
    }
    if(g_active != w) {
        set_active_look(g_active, false);
        g_active = w;
        set_active_look(w, true);
    }
    lv_obj_move_foreground(w->obj);
    keyboard_to(w);
}

void wm_pointer_down(lv_obj_t * target)
{
    for(lv_obj_t * o = target; o; o = lv_obj_get_parent(o)) {
        if(lv_obj_get_parent(o) == U.wins) {
            for(int i = 0; i < g_n; i++)
                if(g_wins[i]->obj == o) {
                    if(g_active != g_wins[i] || lv_obj_get_index(o) != (int32_t)lv_obj_get_child_count(U.wins) - 1)
                        wm_focus(g_wins[i]);
                    return;
                }
        }
    }
}

void wm_cycle(void)
{
    if(g_n == 0) return;
    /* a janela mais de baixo vem para cima: percorre todas em ciclo */
    ui_win_t * bottom = NULL;
    int32_t best = 1 << 30;
    for(int i = 0; i < g_n; i++) {
        int32_t idx = lv_obj_get_index(g_wins[i]->obj);
        if(idx < best) { best = idx; bottom = g_wins[i]; }
    }
    wm_focus(bottom);
}

/* --------------------------------------------------- minimizar/maximizar */

static void hide_ready_cb(lv_anim_t * a)
{
    lv_obj_t * o = a->var;
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_translate_y(o, 0, 0);
    lv_obj_set_style_opa(o, LV_OPA_COVER, 0);
}

static void anim_ty(void * o, int32_t v) { lv_obj_set_style_translate_y(o, v, 0); }
static void anim_opa(void * o, int32_t v) { lv_obj_set_style_opa(o, (lv_opa_t)v, 0); }

void wm_minimize(ui_win_t * w)
{
    if(!w || w->minimized) return;
    w->minimized = true;
    uint32_t ms = ui_anim_ms(160);
    if(ms) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, w->obj);
        lv_anim_set_values(&a, 0, S(40));
        lv_anim_set_duration(&a, ms);
        lv_anim_set_exec_cb(&a, anim_ty);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
        lv_anim_set_completed_cb(&a, hide_ready_cb);
        lv_anim_start(&a);
    }
    else {
        lv_obj_add_flag(w->obj, LV_OBJ_FLAG_HIDDEN);
    }
    if(g_active == w) {
        set_active_look(w, false);
        g_active = NULL;
        ui_win_t * next = top_visible(w);
        if(next) wm_focus(next);
        else keyboard_to(NULL);
    }
    shell_dock_refresh();
}

static void apply_max(ui_win_t * w)
{
    lv_area_t a;
    work_area(&a);
    lv_obj_set_pos(w->obj, a.x1, a.y1);
    lv_obj_set_size(w->obj, lv_area_get_width(&a), lv_area_get_height(&a));
    lv_obj_set_style_radius(w->obj, 0, 0);
}

void wm_toggle_max(ui_win_t * w)
{
    if(!w) return;
    if(!w->maximized) {
        lv_obj_get_coords(w->obj, &w->saved);
        w->maximized = true;
        apply_max(w);
    }
    else {
        w->maximized = false;
        lv_obj_set_pos(w->obj, w->saved.x1, w->saved.y1);
        lv_obj_set_size(w->obj, lv_area_get_width(&w->saved), lv_area_get_height(&w->saved));
        lv_obj_set_style_radius(w->obj, S(12), 0);
    }
    lv_obj_update_layout(w->obj);
    if(w->on_resize) w->on_resize(w);
}

void wm_relayout(void)
{
    for(int i = 0; i < g_n; i++) {
        ui_win_t * w = g_wins[i];
        if(w->maximized) {
            apply_max(w);
            if(w->on_resize) w->on_resize(w);
        }
        else {
            int32_t x = lv_obj_get_x(w->obj), y = lv_obj_get_y(w->obj);
            clamp_pos(w, &x, &y);
            lv_obj_set_pos(w->obj, x, y);
        }
    }
}

/* ------------------------------------------------------------- eventos */

static ui_win_t * win_of(lv_event_t * e) { return lv_event_get_user_data(e); }

void beleleu_cursor_soft(bool on);   /* cursor.c */

/* onde o ponteiro pegou a janela: ela segue o ponteiro pela posicao absoluta
 * (somar deslocamentos deixava a janela escorregar ao bater na borda) */
static lv_point_t g_grab;

static void title_press_cb(lv_event_t * e)
{
    ui_win_t * w = win_of(e);
    wm_focus(w);
    lv_indev_t * indev = lv_indev_active();
    if(indev) {
        lv_point_t p;
        lv_indev_get_point(indev, &p);
        g_grab.x = p.x - lv_obj_get_x(w->obj);
        g_grab.y = p.y - lv_obj_get_y(w->obj);
    }
}

static void drag_end_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    beleleu_cursor_soft(false);
}

static void title_click_cb(lv_event_t * e)
{
    ui_win_t * w = win_of(e);
    if(!ui_double_click(lv_event_get_current_target(e))) return;
    if(U.p.title_dbl == 0) wm_toggle_max(w);         /* Ajustes > Janelas */
    else if(U.p.title_dbl == 1) wm_minimize(w);
}

static void title_drag_cb(lv_event_t * e)
{
    ui_win_t * w = win_of(e);
    lv_indev_t * indev = lv_indev_active();
    if(!indev) return;
    lv_point_t v;
    lv_indev_get_vect(indev, &v);
    if(v.x == 0 && v.y == 0) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    beleleu_cursor_soft(true);
    if(w->maximized) {
        /* arrastar uma janela maximizada a restaura sob o ponteiro */
        int32_t ow = lv_area_get_width(&w->saved);
        wm_toggle_max(w);
        lv_obj_set_pos(w->obj, p.x - ow / 2, lv_obj_get_y(w->obj));
        g_grab.x = ow / 2;
        g_grab.y = p.y - lv_obj_get_y(w->obj);
        return;
    }
    int32_t x = p.x - g_grab.x;
    int32_t y = p.y - g_grab.y;
    clamp_pos(w, &x, &y);
    if(x == lv_obj_get_x(w->obj) && y == lv_obj_get_y(w->obj)) return;
    lv_obj_set_pos(w->obj, x, y);
}

enum { RS_RIGHT = 1, RS_BOTTOM = 2 };

static void resize_cb(lv_event_t * e)
{
    lv_obj_t * h = lv_event_get_current_target(e);
    ui_win_t * w = win_of(e);
    int mode = (int)(intptr_t)lv_obj_get_user_data(h);
    lv_indev_t * indev = lv_indev_active();
    if(!indev || w->maximized) return;
    lv_point_t v;
    lv_indev_get_vect(indev, &v);
    if(v.x == 0 && v.y == 0) return;
    beleleu_cursor_soft(true);
    int32_t nw = lv_obj_get_width(w->obj) + ((mode & RS_RIGHT) ? v.x : 0);
    int32_t nh = lv_obj_get_height(w->obj) + ((mode & RS_BOTTOM) ? v.y : 0);
    nw = LV_CLAMP(S(280), nw, U.w);
    nh = LV_CLAMP(S(180), nh, U.h - shell_top_h());
    lv_obj_set_size(w->obj, nw, nh);
}

static void resize_end_cb(lv_event_t * e)
{
    ui_win_t * w = win_of(e);
    beleleu_cursor_soft(false);
    lv_obj_update_layout(w->obj);
    if(w->on_resize) w->on_resize(w);
}

/* fechar pedido pelo usuario (X, Alt+F4, menu da dock): o app pode perguntar */
bool wm_request_close(ui_win_t * w)
{
    if(!w) return false;
    if(w->can_close && !w->can_close(w)) return false;
    wm_close(w);
    return true;
}

static void btn_close_cb(lv_event_t * e) { wm_request_close(win_of(e)); }
static void btn_min_cb(lv_event_t * e) { wm_minimize(win_of(e)); }
static void btn_max_cb(lv_event_t * e) { wm_toggle_max(win_of(e)); }

static void tl_hover_cb(lv_event_t * e)
{
    ui_win_t * w = win_of(e);
    lv_obj_t * grp = w->btn_max ? lv_obj_get_parent(w->btn_max) : NULL;
    if(!grp) return;
    bool in = lv_event_get_code(e) == LV_EVENT_HOVER_OVER;
    if(!in) {
        /* saiu de uma bolinha: ainda dentro do grupo? */
        lv_indev_t * id = lv_indev_active();
        lv_point_t p;
        lv_area_t a;
        if(id) {
            lv_indev_get_point(id, &p);
            lv_obj_get_coords(grp, &a);
            in = lv_area_is_point_on(&a, &p, 0);
        }
    }
    tl_paint(grp, w == wm_active() || in, in);
}

static lv_obj_t * title_btn(lv_obj_t * parent, int kind, lv_event_cb_t cb, ui_win_t * w)
{
    lv_obj_t * b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    int32_t d = S(13);
    lv_obj_set_size(b, d, d);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_bg_color(b, C(TL_COL[kind]), 0);
    lv_obj_set_style_border_color(b, C(TL_EDGE[kind]), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(b, S(4));
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, w);
    lv_obj_add_event_cb(b, tl_hover_cb, LV_EVENT_HOVER_OVER, w);
    lv_obj_add_event_cb(b, tl_hover_cb, LV_EVENT_HOVER_LEAVE, w);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, TL_SYM[kind]);
    lv_obj_set_style_text_font(l, U.f_small, 0);
    lv_obj_set_style_text_color(l, C(kind == 0 ? 0x4C0002 : kind == 1 ? 0x7A4A00 : 0x0A5A12), 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -1);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return b;
}

static lv_obj_t * resize_handle(ui_win_t * w, int mode)
{
    lv_obj_t * h = ui_box(w->obj);
    lv_obj_add_flag(h, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_FLOATING | NO_HOVER);
    lv_obj_set_user_data(h, (void *)(intptr_t)mode);
    int32_t t = S(7);
    if(mode == RS_RIGHT) { lv_obj_set_size(h, t, lv_pct(100)); lv_obj_align(h, LV_ALIGN_TOP_RIGHT, 0, 0); }
    else if(mode == RS_BOTTOM) { lv_obj_set_size(h, lv_pct(100), t); lv_obj_align(h, LV_ALIGN_BOTTOM_LEFT, 0, 0); }
    else { lv_obj_set_size(h, S(18), S(18)); lv_obj_align(h, LV_ALIGN_BOTTOM_RIGHT, 0, 0); }
    lv_obj_add_event_cb(h, resize_cb, LV_EVENT_PRESSING, w);
    lv_obj_add_event_cb(h, resize_end_cb, LV_EVENT_RELEASED, w);
    lv_obj_add_event_cb(h, drag_end_cb, LV_EVENT_PRESS_LOST, w);
    lv_obj_add_event_cb(h, title_press_cb, LV_EVENT_PRESSED, w);
    return h;
}

/* --------------------------------------------------------- abrir/fechar */

ui_win_t * wm_open(int app, const char * title)
{
    if(g_n >= MAX_WINS) {
        ui_notify(IC_WARN, "Muitas janelas abertas", "Feche alguma janela antes de abrir outra.");
        return NULL;
    }
    ui_win_t * w = calloc(1, sizeof *w);
    if(!w) return NULL;
    w->app = app;
    g_wins[g_n++] = w;

    lv_area_t wa;
    work_area(&wa);
    int32_t ww = LV_MIN(S(ui_apps[app].w), lv_area_get_width(&wa) - S(20));
    int32_t wh = LV_MIN(S(ui_apps[app].h), lv_area_get_height(&wa) - S(20));
    int32_t x = (U.w - ww) / 2 - S(80) + g_cascade * S(26);
    int32_t y = wa.y1 + (lv_area_get_height(&wa) - wh) / 2 - S(30) + g_cascade * S(26);
    g_cascade = (g_cascade + 1) % 6;

    lv_obj_t * o = ui_box(U.wins);
    w->obj = o;
    lv_obj_set_size(o, ww, wh);
    ui_panel(o, S(12));
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    clamp_pos(w, &x, &y);
    lv_obj_set_pos(o, x, y);

    w->group = lv_group_create();
    lv_group_set_wrap(w->group, true);

    /* barra de titulo no estilo do Mac: fechar/minimizar/zoom a esquerda,
     * titulo centralizado, sem icone */
    lv_obj_t * tb = ui_box(o);
    lv_obj_set_size(tb, lv_pct(100), S(38));
    lv_obj_add_flag(tb, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(tb, title_press_cb, LV_EVENT_PRESSED, w);
    lv_obj_add_event_cb(tb, title_drag_cb, LV_EVENT_PRESSING, w);
    lv_obj_add_event_cb(tb, title_click_cb, LV_EVENT_CLICKED, w);
    lv_obj_add_event_cb(tb, drag_end_cb, LV_EVENT_RELEASED, w);
    lv_obj_add_event_cb(tb, drag_end_cb, LV_EVENT_PRESS_LOST, w);
    ui_set_group(NULL);
    lv_obj_t * grp = ui_box(tb);
    lv_obj_set_size(grp, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(grp, S(8), 0);
    lv_obj_set_style_pad_all(grp, S(3), 0);
    lv_obj_add_flag(grp, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(grp, tl_hover_cb, LV_EVENT_HOVER_OVER, w);
    lv_obj_add_event_cb(grp, tl_hover_cb, LV_EVENT_HOVER_LEAVE, w);
    lv_obj_add_flag(grp, LV_OBJ_FLAG_FLOATING);
    lv_obj_align(grp, LV_ALIGN_LEFT_MID, S(10) - S(78), 0);
    title_btn(grp, 0, btn_close_cb, w);
    title_btn(grp, 1, btn_min_cb, w);
    w->btn_max = title_btn(grp, 2, btn_max_cb, w);
    w->title_lbl = ui_label(tb, title ? title : ui_apps[app].name, U.f_semi, TX_NORMAL);
    lv_label_set_long_mode(w->title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(w->title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_hor(tb, S(78), 0);     /* titulo centrado sem cobrir as bolinhas */
    lv_obj_set_width(w->title_lbl, lv_pct(100));
    lv_obj_align(w->title_lbl, LV_ALIGN_LEFT_MID, 0, 0);
    ui_sep(o);

    w->body = ui_box(o);
    lv_obj_set_width(w->body, lv_pct(100));
    lv_obj_set_flex_grow(w->body, 1);

    resize_handle(w, RS_RIGHT);
    resize_handle(w, RS_BOTTOM);
    resize_handle(w, RS_RIGHT | RS_BOTTOM);

    uint32_t ms = ui_anim_ms(150);
    if(ms) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, o);
        lv_anim_set_values(&a, S(14), 0);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_exec_cb(&a, anim_ty);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
        if(ui_shadow_on()) {   /* opacidade da janela inteira so no modo Bonito */
            lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
            lv_anim_set_exec_cb(&a, anim_opa);
            lv_anim_start(&a);
        }
    }

    ui_set_group(w->group);
    return w;
}

void wm_set_title(ui_win_t * w, const char * title)
{
    if(w && w->title_lbl) lv_label_set_text(w->title_lbl, title);
}

static void free_win(ui_win_t * w)
{
    for(int i = 0; i < g_n; i++)
        if(g_wins[i] == w) {
            memmove(&g_wins[i], &g_wins[i + 1], (size_t)(g_n - i - 1) * sizeof g_wins[0]);
            g_n--;
            break;
        }
    free(w);
}

void wm_close(ui_win_t * w)
{
    if(!w) return;
    if(w->on_close) w->on_close(w);
    bool was_active = g_active == w;
    if(was_active) g_active = NULL;
    if(U.keypad && lv_indev_get_group(U.keypad) == w->group) lv_indev_set_group(U.keypad, NULL);
    if(ui_get_group() == w->group) ui_set_group(NULL);
    lv_anim_delete(w->obj, NULL);
    lv_obj_delete(w->obj);
    lv_group_delete(w->group);
    free_win(w);
    if(was_active) {
        ui_win_t * next = top_visible(NULL);
        if(next) wm_focus(next);
        else keyboard_to(NULL);
    }
    shell_dock_refresh();
}

void wm_close_all(void)
{
    while(g_n > 0) wm_close(g_wins[g_n - 1]);
    g_cascade = 0;
}

/* Abre o app. Apps de janela unica so ganham foco (o arg e repassado ao
 * app via build so na primeira vez); apps "multi" abrem nova janela quando
 * recebem um arg (um arquivo, uma pasta, "nova") ou quando nao ha nenhuma. */
void ui_open_app(const char * id, const char * arg)
{
    int app = ui_app_index(id);
    if(app < 0) return;
    if(ui_app_external(app)) {          /* Firefox, Discord...: processo proprio */
        ui_popover_close();
        if(arg && !strcmp(arg, "nova")) ui_ext_launch(app);
        else ui_ext_click(app, false);
        return;
    }
    ui_win_t * cur = wm_find_app(app);
    if(cur && (!ui_apps[app].multi || !arg)) {
        wm_focus(cur);
        return;
    }
    if(arg && !strcmp(arg, "nova")) arg = NULL;
    ui_popover_close();
#ifdef __linux__
    struct timespec t0, t1, t2;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#endif
    ui_win_t * w = wm_open(app, NULL);
    if(!w) return;
#ifdef __linux__
    clock_gettime(CLOCK_MONOTONIC, &t1);
#endif
    ui_apps[app].build(w, arg);
#ifdef __linux__
    clock_gettime(CLOCK_MONOTONIC, &t2);
    double ms_win = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    double ms_app = (double)(t2.tv_sec - t1.tv_sec) * 1e3 + (double)(t2.tv_nsec - t1.tv_nsec) / 1e6;
    fprintf(stderr, "[abrir] %s: janela %.1f ms, app %.1f ms\n", ui_apps[app].id, ms_win, ms_app);
#endif
    ui_set_group(NULL);
    set_active_look(g_active, false);
    g_active = NULL;
    wm_focus(w);
    shell_dock_refresh();
}
