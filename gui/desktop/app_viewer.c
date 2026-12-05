/*
 * app_viewer.c - Visualizador de imagens
 *
 * Decodifica uma vez (img_decode), guarda os pixels originais e gera uma copia
 * ja no tamanho de exibicao (img_scale). Assim o LVGL so copia pixels a cada
 * quadro, sem escalar em tempo real - importante sem aceleracao 3D.
 * Teclas: Esquerda/Direita (anterior/proxima da pasta), + / - (zoom),
 * 0 (ajustar a janela), 1 (100%), Home/End (primeira/ultima).
 */
#include "ui.h"
#include "fileops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PIXELS (6 * 1024 * 1024)   /* limite da copia ampliada (~24 MB) */

typedef struct {
    ui_win_t * w;
    lv_obj_t * area, * img, * info, * zoom_lbl, * msg;
    char path[FS_PATH];
    uint32_t * px;          /* original, ARGB8888 */
    int32_t pw, ph;
    float zoom;             /* 0 = ajustar a janela */
    char ** list;           /* imagens da mesma pasta */
    int n_list, idx;
} viewer_t;

/* ------------------------------------------------------------ lista */

static void list_free(viewer_t * v)
{
    for(int i = 0; i < v->n_list; i++) free(v->list[i]);
    free(v->list);
    v->list = NULL;
    v->n_list = 0;
    v->idx = -1;
}

static int cmp_str(const void * a, const void * b)
{
    const char * x = *(char * const *)a, * y = *(char * const *)b;
    for(;; x++, y++) {
        int cx = (*x >= 'A' && *x <= 'Z') ? *x + 32 : *x;
        int cy = (*y >= 'A' && *y <= 'Z') ? *y + 32 : *y;
        if(cx != cy || !cx) return cx - cy;
    }
}

static void list_build(viewer_t * v)
{
    list_free(v);
    char dir[FS_PATH];
    snprintf(dir, sizeof dir, "%s", v->path);
    fs_parent(dir);
    fs_ent_t * ents = NULL;
    int n = fs_list(dir, &ents, false);
    if(n <= 0) { free(ents); return; }
    v->list = calloc((size_t)n, sizeof(char *));
    for(int i = 0; i < n && v->list; i++) {
        if(ents[i].is_dir || !is_image_name(ents[i].name)) continue;
        char p[FS_PATH];
        fs_join(p, sizeof p, dir, ents[i].name);
        v->list[v->n_list++] = strdup(p);
    }
    free(ents);
    if(v->n_list > 1) qsort(v->list, (size_t)v->n_list, sizeof(char *), cmp_str);
    for(int i = 0; i < v->n_list; i++)
        if(strcmp(v->list[i], v->path) == 0) v->idx = i;
}

/* --------------------------------------------------------- exibicao */

static float fit_zoom(viewer_t * v)
{
    lv_obj_update_layout(v->area);
    int32_t aw = lv_obj_get_content_width(v->area);
    int32_t ah = lv_obj_get_content_height(v->area);
    if(aw < 16 || ah < 16 || !v->pw || !v->ph) return 1.0f;
    float z = LV_MIN((float)aw / (float)v->pw, (float)ah / (float)v->ph);
    return z > 1.0f ? 1.0f : z;   /* imagem pequena nao e esticada */
}

static void render(viewer_t * v)
{
    if(v->img) { lv_obj_delete(v->img); v->img = NULL; }
    if(!v->px) return;
    float z = v->zoom > 0 ? v->zoom : fit_zoom(v);
    int32_t dw = (int32_t)((float)v->pw * z + 0.5f);
    int32_t dh = (int32_t)((float)v->ph * z + 0.5f);
    if(dw < 1) dw = 1;
    if(dh < 1) dh = 1;
    if((int64_t)dw * dh > MAX_PIXELS) {
        float k = (float)MAX_PIXELS / ((float)dw * (float)dh);
        float s = 1.0f;
        while(s * s > k) s -= 0.02f;
        dw = (int32_t)((float)dw * s);
        dh = (int32_t)((float)dh * s);
        z = (float)dw / (float)v->pw;
        if(v->zoom > 0) v->zoom = z;
    }
    uint32_t * px = (dw == v->pw && dh == v->ph) ? NULL : img_scale(v->px, v->pw, v->ph, dw, dh);
    if(!px) {
        if(dw != v->pw || dh != v->ph) { lv_label_set_text(v->zoom_lbl, "sem memória"); return; }
        px = malloc((size_t)dw * (size_t)dh * 4);
        if(!px) { lv_label_set_text(v->zoom_lbl, "sem memória"); return; }
        memcpy(px, v->px, (size_t)dw * (size_t)dh * 4);
    }
    lv_image_dsc_t * d = img_dsc_wrap(px, dw, dh, true);
    if(!d) { free(px); return; }
    v->img = lv_image_create(v->area);
    img_attach(v->img, d);
    lv_obj_center(v->img);

    char t[32];
    snprintf(t, sizeof t, "%d%%", (int)(z * 100.0f + 0.5f));
    lv_label_set_text(v->zoom_lbl, t);
}

static void show_info(viewer_t * v, const char * err)
{
    char t[FS_PATH + 96];
    if(err) snprintf(t, sizeof t, "%s", err);
    else if(v->n_list > 1)
        snprintf(t, sizeof t, "%d × %d  ·  %d de %d  ·  %s", (int)v->pw, (int)v->ph, v->idx + 1, v->n_list, v->path);
    else snprintf(t, sizeof t, "%d × %d  ·  %s", (int)v->pw, (int)v->ph, v->path);
    lv_label_set_text(v->info, t);
}

static void load(viewer_t * v, const char * path, bool rebuild_list)
{
    free(v->px);
    v->px = NULL;
    v->pw = v->ph = 0;
    snprintf(v->path, sizeof v->path, "%s", path);
    wm_set_title(v->w, path_base(path));
    if(rebuild_list) list_build(v);

    char err[128] = "";
    v->px = img_decode(path, &v->pw, &v->ph, err, sizeof err);
    if(!v->px) {
        if(v->img) { lv_obj_delete(v->img); v->img = NULL; }
        lv_label_set_text(v->msg, err[0] ? err : "Não foi possível abrir esta imagem.");
        lv_obj_remove_flag(v->msg, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(v->zoom_lbl, "");
        show_info(v, path);
        return;
    }
    lv_obj_add_flag(v->msg, LV_OBJ_FLAG_HIDDEN);
    v->zoom = 0;
    render(v);
    show_info(v, NULL);
}

static void go(viewer_t * v, int delta, bool absolute)
{
    if(v->n_list < 1) return;
    int i = absolute ? delta : v->idx + delta;
    if(i < 0) i = v->n_list - 1;
    if(i >= v->n_list) i = 0;
    if(i == v->idx && !absolute) return;
    v->idx = i;
    load(v, v->list[i], false);
}

static void set_zoom(viewer_t * v, float z)
{
    if(!v->px) return;
    if(z > 0) z = LV_CLAMP(0.05f, z, 8.0f);
    v->zoom = z;
    render(v);
}

static void zoom_step(viewer_t * v, bool in)
{
    float cur = v->zoom > 0 ? v->zoom : fit_zoom(v);
    static const float steps[] = { 0.1f, 0.25f, 0.33f, 0.5f, 0.67f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f };
    int n = (int)(sizeof steps / sizeof steps[0]);
    float z = cur;
    if(in) { for(int i = 0; i < n; i++) if(steps[i] > cur + 0.01f) { z = steps[i]; break; } }
    else { for(int i = n - 1; i >= 0; i--) if(steps[i] < cur - 0.01f) { z = steps[i]; break; } }
    set_zoom(v, z);
}

/* ------------------------------------------------------------ eventos */

static void prev_cb(lv_event_t * e) { go(lv_event_get_user_data(e), -1, false); }
static void next_cb(lv_event_t * e) { go(lv_event_get_user_data(e), +1, false); }
static void zin_cb(lv_event_t * e) { zoom_step(lv_event_get_user_data(e), true); }
static void zout_cb(lv_event_t * e) { zoom_step(lv_event_get_user_data(e), false); }
static void fit_cb(lv_event_t * e) { set_zoom(lv_event_get_user_data(e), 0); }
static void one_cb(lv_event_t * e) { set_zoom(lv_event_get_user_data(e), 1.0f); }

static void folder_cb(lv_event_t * e)
{
    viewer_t * v = lv_event_get_user_data(e);
    char dir[FS_PATH];
    snprintf(dir, sizeof dir, "%s", v->path[0] ? v->path : U.home);
    if(v->path[0]) fs_parent(dir);
    ui_open_app("arquivos", dir);
}

static void dbl_cb(lv_event_t * e)
{
    viewer_t * v = lv_event_get_user_data(e);
    if(ui_double_click(v->area)) set_zoom(v, v->zoom > 0 ? 0 : 1.0f);
}

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    viewer_t * v = w->data;
    if(mods & (MOD_CTRL | MOD_ALT)) return false;
    if(mods & MOD_SUPER) {   /* roda do mouse fora de area rolavel */
        if(key == LV_KEY_UP) { zoom_step(v, true); return true; }
        if(key == LV_KEY_DOWN) { zoom_step(v, false); return true; }
        return false;
    }
    switch(key) {
        case LV_KEY_LEFT: go(v, -1, false); return true;
        case LV_KEY_RIGHT: go(v, +1, false); return true;
        case LV_KEY_HOME: go(v, 0, true); return true;
        case LV_KEY_END: go(v, v->n_list - 1, true); return true;
        default: break;
    }
    if(utf8 && utf8[0] && !utf8[1]) {
        switch(utf8[0]) {
            case '+': case '=': zoom_step(v, true); return true;
            case '-': zoom_step(v, false); return true;
            case '0': set_zoom(v, 0); return true;
            case '1': set_zoom(v, 1.0f); return true;
            default: break;
        }
    }
    return false;
}

static void on_resize(ui_win_t * w)
{
    viewer_t * v = w->data;
    if(v->zoom <= 0) render(v);
}

static void on_close(ui_win_t * w)
{
    viewer_t * v = w->data;
    list_free(v);
    free(v->px);
    free(v);
    w->data = NULL;
}

static lv_obj_t * tool(lv_obj_t * p, const char * icon, lv_event_cb_t cb, void * u)
{
    lv_obj_t * b = ui_icon_btn(p, icon, cb, u);
    return b;
}

void app_viewer(ui_win_t * w, const char * arg)
{
    viewer_t * v = calloc(1, sizeof *v);
    v->w = w;
    v->idx = -1;
    w->data = v;
    w->on_key = on_key;
    w->on_close = on_close;
    w->on_resize = on_resize;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

    v->area = ui_box(body);
    lv_obj_set_width(v->area, lv_pct(100));
    lv_obj_set_flex_grow(v->area, 1);
    lv_obj_set_style_bg_color(v->area, C(0x0B0D12), 0);
    lv_obj_set_style_bg_opa(v->area, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(v->area, S(8), 0);
    lv_obj_add_flag(v->area, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_scrollbar_mode(v->area, LV_SCROLLBAR_MODE_AUTO);
    ui_scroll_style(v->area);
    lv_obj_add_event_cb(v->area, dbl_cb, LV_EVENT_CLICKED, v);

    v->msg = ui_label(v->area, "", U.f_base, TX_DIM);
    lv_obj_center(v->msg);
    lv_obj_add_flag(v->msg, LV_OBJ_FLAG_HIDDEN);

    ui_sep(body);
    lv_obj_t * bar = ui_row(body, S(4));
    lv_obj_set_width(bar, lv_pct(100));
    lv_obj_set_style_pad_all(bar, S(6), 0);
    tool(bar, IC_CHEV_LEFT, prev_cb, v);
    tool(bar, IC_CHEV_RIGHT, next_cb, v);
    v->info = ui_label(bar, "", U.f_small, TX_DIM);
    lv_label_set_long_mode(v->info, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(v->info, 1);
    lv_obj_set_style_pad_left(v->info, S(6), 0);
    tool(bar, IC_ZOOM_OUT, zout_cb, v);
    v->zoom_lbl = ui_label(bar, "", U.f_small, TX_NORMAL);
    lv_obj_set_width(v->zoom_lbl, S(44));
    lv_obj_set_style_text_align(v->zoom_lbl, LV_TEXT_ALIGN_CENTER, 0);
    tool(bar, IC_ZOOM_IN, zin_cb, v);
    lv_obj_t * b = ui_btn_text(bar, IC_COMPRESS, "Ajustar", false, fit_cb, v);
    lv_obj_set_height(b, S(28));
    b = ui_btn_text(bar, NULL, "100%", false, one_cb, v);
    lv_obj_set_height(b, S(28));
    tool(bar, IC_FOLDER_OPEN, folder_cb, v);

    if(arg && arg[0]) load(v, arg, true);
    else {
        lv_label_set_text(v->msg, "Abra uma imagem pelo app Arquivos (PNG, JPG ou BMP).");
        lv_obj_remove_flag(v->msg, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(v->info, "Nenhuma imagem aberta");
    }
}
