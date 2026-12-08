/*
 * dialog.c - popovers (menus de contexto, menus da barra), caixas de texto e
 *            de confirmacao, notificacoes.
 *
 * So existe um popover por vez. Clique fora ou Esc fecha. O teclado vai para
 * o popover enquanto ele esta aberto e volta para a janela depois.
 */
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void wm_keyboard_restore(void);
void shell_notif_changed(void);

/* ------------------------------------------------------------ popover */

static lv_obj_t * g_catcher, * g_pop;
static lv_group_t * g_pop_group;
static ui_void_cb_t g_pop_on_close;

bool ui_popover_open(void) { return g_pop != NULL; }

void ui_popover_close(void)
{
    if(!g_pop) return;
    lv_obj_t * pop = g_pop, * cat = g_catcher;
    g_pop = g_catcher = NULL;
    ui_void_cb_t cb = g_pop_on_close;
    g_pop_on_close = NULL;
    if(U.keypad && lv_indev_get_group(U.keypad) == g_pop_group) lv_indev_set_group(U.keypad, NULL);
    if(ui_get_group() == g_pop_group) ui_set_group(NULL);
    lv_obj_delete_async(pop);
    if(cat) lv_obj_delete_async(cat);
    if(g_pop_group) {
        lv_group_delete(g_pop_group);
        g_pop_group = NULL;
    }
    wm_keyboard_restore();
    if(cb) cb(NULL);
}

void ui_popover_on_close(ui_void_cb_t cb) { g_pop_on_close = cb; }

static void catcher_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    ui_popover_close();
}

static void anim_ty(void * o, int32_t v) { lv_obj_set_style_translate_y(o, v, 0); }

lv_obj_t * ui_popover(int32_t x, int32_t y, int32_t w)
{
    ui_popover_close();
    g_catcher = ui_box(U.overlay);
    lv_obj_set_size(g_catcher, U.w, U.h);
    lv_obj_add_flag(g_catcher, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(g_catcher, catcher_cb, LV_EVENT_PRESSED, NULL);

    g_pop = ui_box(U.overlay);
    ui_glass(g_pop, S(10));
    if(ui_glass_on()) lv_obj_set_style_bg_opa(g_pop, LV_OPA_90, 0);
    lv_obj_add_flag(g_pop, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_width(g_pop, w);
    lv_obj_set_height(g_pop, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(g_pop, U.h - S(20), 0);
    lv_obj_set_style_pad_all(g_pop, S(6), 0);
    lv_obj_set_flex_flow(g_pop, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_pop, S(2), 0);
    if(ui_shadow_on()) {
        lv_obj_set_style_shadow_width(g_pop, S(20), 0);
        lv_obj_set_style_shadow_opa(g_pop, LV_OPA_40, 0);
        lv_obj_set_style_shadow_offset_y(g_pop, S(4), 0);
    }
    lv_obj_set_pos(g_pop, x, y);

    g_pop_group = lv_group_create();
    lv_group_set_wrap(g_pop_group, true);
    ui_set_group(g_pop_group);
    if(U.keypad) lv_indev_set_group(U.keypad, g_pop_group);

    uint32_t ms = ui_anim_ms(110);
    if(ms) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, g_pop);
        lv_anim_set_values(&a, -S(6), 0);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_exec_cb(&a, anim_ty);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
    }
    return g_pop;
}

/* mantem o popover inteiro na tela (chamar depois de preencher) */
void ui_popover_fit(void)
{
    if(!g_pop) return;
    lv_obj_update_layout(g_pop);
    int32_t x = lv_obj_get_x(g_pop), y = lv_obj_get_y(g_pop);
    int32_t w = lv_obj_get_width(g_pop), h = lv_obj_get_height(g_pop);
    if(x + w > U.w - S(4)) x = U.w - S(4) - w;
    if(y + h > U.h - S(4)) y = U.h - S(4) - h;
    if(x < S(4)) x = S(4);
    if(y < S(4)) y = S(4);
    lv_obj_set_pos(g_pop, x, y);
    lv_obj_t * first = lv_group_get_focused(g_pop_group);
    LV_UNUSED(first);
}

/* item de menu: linha com icone + texto */
lv_obj_t * ui_menu_row(lv_obj_t * parent, const char * icon, const char * text, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = ui_button(parent, S(6), cb, user);
    lv_obj_set_size(b, lv_pct(100), S(32));
    lv_obj_set_style_pad_hor(b, S(10), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(10), 0);
    lv_obj_t * ic = ui_label(b, icon ? icon : "", NULL, TX_DIM);
    lv_obj_set_width(ic, S(18));
    lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t * l = ui_label(b, text, NULL, TX_NORMAL);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    return b;
}

typedef struct { ui_void_cb_t cb; void * user; } menu_act_t;
static menu_act_t g_menu_acts[24];

static void menu_item_cb(lv_event_t * e)
{
    menu_act_t a = *(menu_act_t *)lv_event_get_user_data(e);
    ui_popover_close();
    if(a.cb) a.cb(a.user);
}

void ui_context_menu(int32_t x, int32_t y, const menu_item_t * items, int n)
{
    lv_obj_t * p = ui_popover(x, y, S(220));
    if(n > 24) n = 24;
    for(int i = 0; i < n; i++) {
        if(!items[i].text) {
            ui_sep(p);
            continue;
        }
        g_menu_acts[i].cb = items[i].cb;
        g_menu_acts[i].user = items[i].user;
        lv_obj_t * b = ui_menu_row(p, items[i].icon, items[i].text, menu_item_cb, &g_menu_acts[i]);
        if(items[i].danger) {
            lv_obj_t * l = lv_obj_get_child(b, 1);
            lv_obj_set_style_text_color(l, C(T()->danger), 0);
        }
    }
    ui_popover_fit();
}

/* ------------------------------------------------------- dialogos modais */

typedef struct {
    ui_text_cb_t text_cb;
    ui_void_cb_t void_cb;
    void * user;
    lv_obj_t * ta;
} dlg_t;

static lv_obj_t * g_dlg_bg;
static lv_group_t * g_dlg_group;
static dlg_t g_dlg;

static void dlg_close(void)
{
    if(!g_dlg_bg) return;
    lv_obj_t * bg = g_dlg_bg;
    g_dlg_bg = NULL;
    if(U.keypad && lv_indev_get_group(U.keypad) == g_dlg_group) lv_indev_set_group(U.keypad, NULL);
    if(ui_get_group() == g_dlg_group) ui_set_group(NULL);
    lv_obj_delete_async(bg);
    lv_group_delete(g_dlg_group);
    g_dlg_group = NULL;
    wm_keyboard_restore();
}

bool ui_dialog_open(void) { return g_dlg_bg != NULL; }
void ui_dialog_cancel(void) { dlg_close(); }

static void dlg_ok(void)
{
    dlg_t d = g_dlg;
    char text[512] = "";
    if(d.ta) snprintf(text, sizeof text, "%s", lv_textarea_get_text(d.ta));
    dlg_close();
    if(d.text_cb) d.text_cb(text, d.user);
    if(d.void_cb) d.void_cb(d.user);
}

static void dlg_ok_cb(lv_event_t * e) { LV_UNUSED(e); dlg_ok(); }
static void dlg_cancel_cb(lv_event_t * e) { LV_UNUSED(e); dlg_close(); }

static void dlg_key_cb(lv_event_t * e)
{
    uint32_t k = lv_event_get_key(e);
    if(k == LV_KEY_ESC) dlg_close();
}

static lv_obj_t * dlg_frame(const char * title)
{
    ui_popover_close();
    dlg_close();
    memset(&g_dlg, 0, sizeof g_dlg);
    g_dlg_bg = ui_box(U.overlay);
    lv_obj_set_size(g_dlg_bg, U.w, U.h);
    lv_obj_add_flag(g_dlg_bg, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    if(ui_glass_on()) {
        lv_obj_set_style_bg_color(g_dlg_bg, C(0x000000), 0);
        lv_obj_set_style_bg_opa(g_dlg_bg, LV_OPA_30, 0);
    }
    lv_obj_t * p = ui_box(g_dlg_bg);
    ui_panel(p, S(12));
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_width(p, LV_MIN(S(400), U.w - S(40)));
    lv_obj_set_height(p, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(p, S(18), 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p, S(12), 0);
    lv_obj_center(p);
    g_dlg_group = lv_group_create();
    lv_group_set_wrap(g_dlg_group, true);
    ui_set_group(g_dlg_group);
    if(U.keypad) lv_indev_set_group(U.keypad, g_dlg_group);
    ui_label(p, title, U.f_title, TX_NORMAL);
    return p;
}

static void dlg_buttons(lv_obj_t * p, const char * ok, bool danger)
{
    lv_obj_t * r = ui_row(p, S(8));
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t * c = ui_btn_text(r, NULL, "Cancelar", false, dlg_cancel_cb, NULL);
    lv_obj_add_event_cb(c, dlg_key_cb, LV_EVENT_KEY, NULL);
    lv_obj_t * b = ui_btn_text(r, NULL, ok, true, dlg_ok_cb, NULL);
    lv_obj_add_event_cb(b, dlg_key_cb, LV_EVENT_KEY, NULL);
    if(danger) {
        lv_obj_set_style_bg_color(b, C(T()->danger), 0);
        lv_obj_set_style_bg_color(b, C(T()->danger), LV_STATE_HOVERED);
        lv_obj_set_style_text_color(b, C(0xFFFFFF), 0);
    }
    if(!g_dlg.ta) lv_group_focus_obj(b);
}

static void ta_ready_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    dlg_ok();
}

void ui_prompt(const char * title, const char * initial, const char * ok, ui_text_cb_t cb, void * user)
{
    lv_obj_t * p = dlg_frame(title);
    g_dlg.text_cb = cb;
    g_dlg.user = user;
    g_dlg.ta = ui_textarea(p, true);
    lv_obj_set_width(g_dlg.ta, lv_pct(100));
    lv_textarea_set_text(g_dlg.ta, initial ? initial : "");
    lv_obj_add_event_cb(g_dlg.ta, ta_ready_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_dlg.ta, dlg_key_cb, LV_EVENT_KEY, NULL);
    dlg_buttons(p, ok, false);
    lv_group_focus_obj(g_dlg.ta);
    lv_obj_add_state(g_dlg.ta, LV_STATE_FOCUSED);
}

void ui_prompt_password(const char * title, const char * ok, ui_text_cb_t cb, void * user)
{
    ui_prompt(title, "", ok, cb, user);
    lv_textarea_set_password_mode(g_dlg.ta, true);
    lv_textarea_set_placeholder_text(g_dlg.ta, "Senha");
}

void ui_confirm(const char * title, const char * text, const char * ok, ui_void_cb_t cb, void * user)
{
    lv_obj_t * p = dlg_frame(title);
    g_dlg.void_cb = cb;
    g_dlg.user = user;
    ui_text(p, text, true);
    bool danger = ok && (strstr(ok, "Excluir") || strstr(ok, "Desligar") || strstr(ok, "Finalizar"));
    dlg_buttons(p, ok, danger);
}

/* ----------------------------------------------------------- notificacoes */

#define MAX_NOTIF 30
typedef struct { char icon[8]; char title[64]; char text[160]; char when[8]; } notif_t;
static notif_t g_notif[MAX_NOTIF];
static int g_n_notif;
static lv_obj_t * g_toasts;

int ui_notif_count(void) { return g_n_notif; }

void ui_notif_get(int i, const char ** icon, const char ** title, const char ** text, const char ** when)
{
    notif_t * n = &g_notif[g_n_notif - 1 - i];   /* mais nova primeiro */
    *icon = n->icon;
    *title = n->title;
    *text = n->text;
    *when = n->when;
}

void ui_notif_clear(void)
{
    g_n_notif = 0;
    shell_notif_changed();
}

void ui_toasts_reset(void) { g_toasts = NULL; }

static void toast_del_cb(lv_timer_t * t)
{
    lv_obj_t * o = lv_timer_get_user_data(t);
    lv_obj_set_user_data(o, NULL);      /* o timer se apaga sozinho (1 repeticao) */
    lv_obj_delete(o);
}

static void toast_deleted_cb(lv_event_t * e)
{
    lv_timer_t * t = lv_obj_get_user_data(lv_event_get_current_target(e));
    if(t) lv_timer_delete(t);
}

static void toast_click_cb(lv_event_t * e)
{
    lv_obj_delete_async(lv_event_get_current_target(e));
}

void ui_notify(const char * icon, const char * title, const char * text)
{
    if(g_n_notif == MAX_NOTIF) {
        memmove(&g_notif[0], &g_notif[1], sizeof(notif_t) * (MAX_NOTIF - 1));
        g_n_notif--;
    }
    notif_t * n = &g_notif[g_n_notif++];
    snprintf(n->icon, sizeof n->icon, "%s", icon ? icon : IC_BELL);
    snprintf(n->title, sizeof n->title, "%s", title ? title : "");
    snprintf(n->text, sizeof n->text, "%s", text ? text : "");
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    if(tm) snprintf(n->when, sizeof n->when, "%02d:%02d", tm->tm_hour, tm->tm_min);
    else n->when[0] = 0;
    shell_notif_changed();

    /* nao perturbe: fica so na central (sino), sem aviso na tela */
    if(!U.overlay || U.p.dnd) return;
    if(!g_toasts) {
        g_toasts = ui_box(U.overlay);
        lv_obj_set_size(g_toasts, S(320), LV_SIZE_CONTENT);
        lv_obj_align(g_toasts, LV_ALIGN_TOP_RIGHT, -S(10), shell_top_h() + S(8));
        lv_obj_set_flex_flow(g_toasts, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(g_toasts, S(8), 0);
    }
    if(lv_obj_get_child_count(g_toasts) >= 3) lv_obj_delete(lv_obj_get_child(g_toasts, 0));
    lv_obj_t * t = ui_box(g_toasts);
    /* cartao de vidro arredondado como as notificacoes do Mac: icone num
     * quadradinho colorido, titulo, texto e "agora" a direita */
    ui_glass(t, S(16));
    if(ui_shadow_on()) {
        lv_obj_set_style_shadow_width(t, S(22), 0);
        lv_obj_set_style_shadow_offset_y(t, S(4), 0);
        lv_obj_set_style_shadow_opa(t, U.p.theme == 1 ? LV_OPA_20 : LV_OPA_40, 0);
        lv_obj_set_style_shadow_color(t, lv_color_black(), 0);
    }
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_size(t, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(t, S(12), 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(t, S(10), 0);
    {
        uint32_t a = ui_accent();
        uint32_t a2 = (((a >> 16) & 255) * 7 / 10) << 16 | (((a >> 8) & 255) * 7 / 10) << 8 | (a & 255) * 7 / 10;
        ui_icon_tile(t, n->icon, a, a2, S(34));
    }
    lv_obj_t * col = ui_col(t, S(2));
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_width(col, 1);
    lv_obj_t * hr = ui_row(col, S(6));
    lv_obj_t * tl = ui_label(hr, n->title, U.f_semi, TX_NORMAL);
    lv_obj_set_flex_grow(tl, 1);
    lv_obj_set_width(tl, 1);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    ui_label(hr, "agora", U.f_small, TX_DIM);
    if(n->text[0]) ui_text(col, n->text, true);
    lv_timer_t * tm_ = lv_timer_create(toast_del_cb, 4500, t);
    lv_timer_set_repeat_count(tm_, 1);
    lv_obj_set_user_data(t, tm_);
    lv_obj_add_event_cb(t, toast_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(t, toast_click_cb, LV_EVENT_CLICKED, NULL);
}
