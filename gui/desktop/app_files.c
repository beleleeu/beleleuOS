/*
 * app_files.c - gerenciador de arquivos
 *
 *  barra com voltar/subir/pasta pessoal/caminho, lugares na lateral, lista com
 *  nome/tamanho/data, selecao (clique, Ctrl+clique, setas), clique duplo ou
 *  Enter abre, menu de contexto (abrir, recortar, copiar, colar, renomear,
 *  excluir, nova pasta, novo documento, terminal aqui), Ctrl+C/X/V/A/H, Delete.
 *
 * Operacoes de arquivo (fileops.c) rodam como o usuario logado.
 */
#include "ui.h"
#include "fileops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define MAX_ROWS 3000      /* pastas enormes: mostra as primeiras */
#define HIST 16

typedef struct {
    ui_win_t * w;
    char cwd[FS_PATH];
    char back[HIST][FS_PATH];
    int n_back;
    fs_ent_t * ents;
    int n;
    bool * sel;
    lv_obj_t ** rows;
    int cursor;
    bool hidden;
    time_t dir_mtime;
    char pending[FS_PATH];   /* alvo do renomear */
    lv_obj_t * list, * path_lbl, * status, * side;
    lv_timer_t * timer;
} files_t;

static void load(files_t * f, const char * dir, bool push);

/* ------------------------------------------------------------ utilidades */

static void ent_path(files_t * f, int i, char * out, size_t n) { fs_join(out, n, f->cwd, f->ents[i].name); }

static time_t dir_mtime(const char * p)
{
    struct stat st;
    return stat(p, &st) == 0 ? st.st_mtime : 0;
}

static int n_selected(files_t * f)
{
    int k = 0;
    for(int i = 0; i < f->n; i++) k += f->sel[i];
    return k;
}

static void update_status(files_t * f)
{
    char t[160];
    int k = n_selected(f);
    if(k == 1) {
        int i = 0;
        while(!f->sel[i]) i++;
        if(f->ents[i].is_dir) snprintf(t, sizeof t, "\"%s\" selecionada  ·  %d itens", f->ents[i].name, f->n);
        else {
            char sz[32];
            human_size(f->ents[i].size, sz, sizeof sz);
            snprintf(t, sizeof t, "\"%s\" (%s)  ·  %d itens", f->ents[i].name, sz, f->n);
        }
    }
    else if(k > 1) snprintf(t, sizeof t, "%d de %d itens selecionados", k, f->n);
    else snprintf(t, sizeof t, "%d itens%s", f->n, f->n > MAX_ROWS ? " (mostrando os primeiros 3000)" : "");
    lv_label_set_text(f->status, t);
}

static void paint(files_t * f, int i)
{
    if(i < 0 || i >= f->n || i >= MAX_ROWS || !f->rows[i]) return;
    if(f->sel[i]) lv_obj_add_style(f->rows[i], ui_st_sel(), 0);
    else lv_obj_remove_style(f->rows[i], ui_st_sel(), 0);
}

static void select_only(files_t * f, int i)
{
    for(int k = 0; k < f->n; k++)
        if(f->sel[k]) { f->sel[k] = false; paint(f, k); }
    if(i >= 0 && i < f->n) {
        f->sel[i] = true;
        paint(f, i);
        f->cursor = i;
        if(i < MAX_ROWS && f->rows[i]) lv_obj_scroll_to_view(f->rows[i], LV_ANIM_OFF);
    }
    update_status(f);
}

/* --------------------------------------------------------------- abrir */

static void open_index(files_t * f, int i)
{
    if(i < 0 || i >= f->n) return;
    char p[FS_PATH];
    ent_path(f, i, p, sizeof p);
    if(f->ents[i].is_dir) load(f, p, true);
    else open_path(p);
}

static void open_selected(void * u)
{
    files_t * f = u;
    int first = -1, k = 0;
    for(int i = 0; i < f->n; i++)
        if(f->sel[i]) { if(first < 0) first = i; k++; }
    if(first < 0) return;
    if(f->ents[first].is_dir) { open_index(f, first); return; }
    for(int i = 0; i < f->n; i++)
        if(f->sel[i] && !f->ents[i].is_dir) {
            char p[FS_PATH];
            ent_path(f, i, p, sizeof p);
            open_path(p);
        }
    LV_UNUSED(k);
}

/* ------------------------------------------------------------ operacoes */

static void reload(files_t * f) { char d[FS_PATH]; snprintf(d, sizeof d, "%s", f->cwd); load(f, d, false); }

static void op_copy(files_t * f, bool cut)
{
    int k = n_selected(f);
    if(!k) return;
    const char ** paths = malloc(sizeof(char *) * k);
    char (*buf)[FS_PATH] = malloc((size_t)k * FS_PATH);
    if(!paths || !buf) { free(paths); free(buf); return; }
    int n = 0;
    for(int i = 0; i < f->n; i++)
        if(f->sel[i]) { ent_path(f, i, buf[n], FS_PATH); paths[n] = buf[n]; n++; }
    fs_clip_set(paths, n, cut);
    free(paths);
    free(buf);
    char t[64];
    snprintf(t, sizeof t, "%d %s", n, n == 1 ? "item" : "itens");
    ui_notify(cut ? IC_CUT : IC_COPY, cut ? "Recortado" : "Copiado", t);
}

static void m_copy(void * u) { op_copy(u, false); }
static void m_cut(void * u) { op_copy(u, true); }

static void m_paste(void * u)
{
    files_t * f = u;
    if(!fs_clip_has()) return;
    fs_clip_paste(f->cwd);
    reload(f);
}

static void delete_now(void * u)
{
    files_t * f = u;
    int fail = 0;
    for(int i = 0; i < f->n; i++)
        if(f->sel[i]) {
            char p[FS_PATH];
            ent_path(f, i, p, sizeof p);
            if(!fs_delete(p)) fail++;
        }
    if(fail) ui_notify(IC_WARN, "Alguns itens não foram excluídos", "Verifique as permissões.");
    reload(f);
}

static void m_delete(void * u)
{
    files_t * f = u;
    int k = n_selected(f);
    if(!k) return;
    char t[320];
    if(k == 1) {
        int i = 0;
        while(!f->sel[i]) i++;
        snprintf(t, sizeof t, "\"%s\" será apagado definitivamente.", f->ents[i].name);
    }
    else snprintf(t, sizeof t, "%d itens serão apagados definitivamente.", k);
    ui_confirm("Excluir?", t, "Excluir", delete_now, f);
}

static void rename_done(const char * text, void * u)
{
    files_t * f = u;
    if(text && text[0] && strcmp(text, path_base(f->pending)) != 0) {
        if(strchr(text, '/')) ui_notify(IC_WARN, "Nome inválido", "O nome não pode conter \"/\".");
        else if(!fs_rename(f->pending, text)) ui_notify(IC_WARN, "Não foi possível renomear", text);
    }
    reload(f);
}

static void m_rename(void * u)
{
    files_t * f = u;
    for(int i = 0; i < f->n; i++)
        if(f->sel[i]) {
            ent_path(f, i, f->pending, sizeof f->pending);
            ui_prompt("Renomear", f->ents[i].name, "Renomear", rename_done, f);
            return;
        }
}

static void m_new_folder(void * u)
{
    files_t * f = u;
    if(fs_new_folder(f->cwd, f->pending, sizeof f->pending)) {
        reload(f);
        ui_prompt("Nome da nova pasta", path_base(f->pending), "Criar", rename_done, f);
    }
    else ui_notify(IC_WARN, "Não foi possível criar a pasta", f->cwd);
}

static void m_new_file(void * u)
{
    files_t * f = u;
    if(fs_new_file(f->cwd, f->pending, sizeof f->pending)) {
        reload(f);
        ui_prompt("Nome do novo documento", path_base(f->pending), "Criar", rename_done, f);
    }
    else ui_notify(IC_WARN, "Não foi possível criar o documento", f->cwd);
}

static void m_terminal(void * u) { files_t * f = u; ui_open_app("terminal", f->cwd); }
static void m_reload(void * u) { reload(u); }
static void m_hidden(void * u) { files_t * f = u; f->hidden = !f->hidden; reload(f); }

static void m_select_all(void * u)
{
    files_t * f = u;
    for(int i = 0; i < f->n; i++) { f->sel[i] = true; paint(f, i); }
    update_status(f);
}

/* -------------------------------------------------------------- eventos */

static void row_click_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    lv_obj_t * r = lv_event_get_current_target(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(r);
    if(ui_double_click(r)) { select_only(f, i); open_index(f, i); return; }
    if(input_mods() & MOD_CTRL) {
        f->sel[i] = !f->sel[i];
        paint(f, i);
        f->cursor = i;
        update_status(f);
    }
    else if(input_mods() & MOD_SHIFT) {
        int a = LV_MIN(f->cursor, i), b = LV_MAX(f->cursor, i);
        for(int k = 0; k < f->n; k++) { bool s = k >= a && k <= b; if(f->sel[k] != s) { f->sel[k] = s; paint(f, k); } }
        update_status(f);
    }
    else select_only(f, i);
}

static void row_ctx_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    if(!f->sel[i]) select_only(f, i);
    lv_point_t * pt = lv_event_get_param(e);
    static menu_item_t items[8];
    items[0] = (menu_item_t){ IC_FOLDER_OPEN, "Abrir", open_selected, f, false };
    items[1] = (menu_item_t){ NULL, NULL, NULL, NULL, false };
    items[2] = (menu_item_t){ IC_CUT, "Recortar", m_cut, f, false };
    items[3] = (menu_item_t){ IC_COPY, "Copiar", m_copy, f, false };
    items[4] = (menu_item_t){ IC_PEN, "Renomear", m_rename, f, false };
    items[5] = (menu_item_t){ NULL, NULL, NULL, NULL, false };
    items[6] = (menu_item_t){ IC_TRASH, "Excluir", m_delete, f, true };
    ui_context_menu(pt->x, pt->y, items, 7);
}

static void bg_ctx_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    if(lv_event_get_target(e) != lv_event_get_current_target(e)) return;   /* veio de uma linha */
    select_only(f, -1);
    lv_point_t * pt = lv_event_get_param(e);
    static menu_item_t items[10];
    int n = 0;
    items[n++] = (menu_item_t){ IC_FILE_TEXT, "Novo documento", m_new_file, f, false };
    items[n++] = (menu_item_t){ IC_FOLDER_PLUS, "Nova pasta", m_new_folder, f, false };
    if(fs_clip_has()) items[n++] = (menu_item_t){ IC_PASTE, "Colar", m_paste, f, false };
    items[n++] = (menu_item_t){ NULL, NULL, NULL, NULL, false };
    items[n++] = (menu_item_t){ IC_SYNC, "Atualizar", m_reload, f, false };
    items[n++] = (menu_item_t){ IC_DOTS, f->hidden ? "Esconder ocultos" : "Mostrar ocultos", m_hidden, f, false };
    items[n++] = (menu_item_t){ IC_TERMINAL, "Abrir terminal aqui", m_terminal, f, false };
    ui_context_menu(pt->x, pt->y, items, n);
}

static void bg_click_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    if(lv_event_get_target(e) == lv_event_get_current_target(e)) select_only(f, -1);
}

static void back_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    if(f->n_back <= 0) return;
    char d[FS_PATH];
    snprintf(d, sizeof d, "%s", f->back[--f->n_back]);
    load(f, d, false);
}

static void up_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    if(!strcmp(f->cwd, "/")) return;
    char d[FS_PATH];
    snprintf(d, sizeof d, "%s", f->cwd);
    fs_parent(d);
    load(f, d, true);
}

static void place_cb(lv_event_t * e)
{
    files_t * f = lv_event_get_user_data(e);
    const char * p = lv_obj_get_user_data(lv_event_get_current_target(e));
    load(f, p, true);
}

static void newdir_cb(lv_event_t * e) { m_new_folder(lv_event_get_user_data(e)); }

static void timer_cb(lv_timer_t * t)
{
    files_t * f = lv_timer_get_user_data(t);
    if(f->w->minimized || ui_dialog_open()) return;
    time_t m = dir_mtime(f->cwd);
    if(m && m != f->dir_mtime) {
        /* preserva a selecao pelo nome */
        int k = n_selected(f);
        char keep[FS_PATH] = "";
        if(k == 1) for(int i = 0; i < f->n; i++) if(f->sel[i]) snprintf(keep, sizeof keep, "%s", f->ents[i].name);
        reload(f);
        if(keep[0]) for(int i = 0; i < f->n; i++) if(!strcmp(f->ents[i].name, keep)) { select_only(f, i); break; }
    }
}

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    files_t * f = w->data;
    if(mods & MOD_CTRL) {
        char c = utf8 && utf8[0] && !utf8[1] ? (char)(utf8[0] | 0x20) : 0;
        if(c == 'c') { m_copy(f); return true; }
        if(c == 'x') { m_cut(f); return true; }
        if(c == 'v') { m_paste(f); return true; }
        if(c == 'a') { m_select_all(f); return true; }
        if(c == 'h') { m_hidden(f); return true; }
        if(c == 'n') { m_new_folder(f); return true; }
        if(c == 'r') { reload(f); return true; }
        return false;
    }
    if(mods & (MOD_ALT | MOD_SUPER)) return false;
    switch(key) {
        case LV_KEY_DOWN: case LV_KEY_RIGHT:
            if(f->n) select_only(f, LV_MIN(f->cursor + 1, LV_MIN(f->n, MAX_ROWS) - 1));
            return true;
        case LV_KEY_UP: case LV_KEY_LEFT:
            if(f->n) select_only(f, LV_MAX(f->cursor - 1, 0));
            return true;
        case LV_KEY_HOME: if(f->n) select_only(f, 0); return true;
        case LV_KEY_END: if(f->n) select_only(f, LV_MIN(f->n, MAX_ROWS) - 1); return true;
        case LV_KEY_ENTER: open_selected(f); return true;
        case LV_KEY_BACKSPACE: {
            if(strcmp(f->cwd, "/")) {
                char d[FS_PATH];
                snprintf(d, sizeof d, "%s", f->cwd);
                fs_parent(d);
                load(f, d, true);
            }
            return true;
        }
        case LV_KEY_DEL: m_delete(f); return true;
        default: break;
    }
    /* digitar a inicial pula para o primeiro item com ela */
    if(utf8 && utf8[0] && !utf8[1] && utf8[0] > ' ') {
        char c = (char)(utf8[0] | 0x20);
        for(int k = 1; k <= f->n && k <= MAX_ROWS; k++) {
            int i = (f->cursor + k) % LV_MIN(f->n, MAX_ROWS);
            if((char)(f->ents[i].name[0] | 0x20) == c) { select_only(f, i); break; }
        }
        return true;
    }
    return false;
}

static void on_close(ui_win_t * w)
{
    files_t * f = w->data;
    if(f->timer) lv_timer_delete(f->timer);
    free(f->ents);
    free(f->sel);
    free(f->rows);
    free(f);
}

/* ------------------------------------------------------------- listagem */

static lv_obj_t * make_row(files_t * f, int i)
{
    fs_ent_t * en = &f->ents[i];
    lv_obj_t * r = ui_button(f->list, S(6), row_click_cb, f);
    lv_obj_set_size(r, lv_pct(100), S(30));
    lv_obj_set_user_data(r, (void *)(intptr_t)i);
    lv_obj_add_flag(r, NO_HOVER);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(r, S(8), 0);
    lv_obj_set_style_pad_column(r, S(10), 0);
    lv_obj_add_event_cb(r, row_ctx_cb, UI_EVENT_CONTEXT, f);

    const char * ic = en->is_dir ? IC_FOLDER : is_image_name(en->name) ? IC_IMAGE
                      : is_text_name(en->name) ? IC_FILE_TEXT : IC_FILE;
    lv_obj_t * il = ui_label(r, ic, NULL, en->is_dir ? TX_ACCENT : TX_DIM);
    lv_obj_set_width(il, S(18));

    lv_obj_t * nl = ui_label(r, en->name, NULL, TX_NORMAL);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(nl, 1);

    char sz[32] = "";
    if(!en->is_dir) human_size(en->size, sz, sizeof sz);
    lv_obj_t * sl = ui_label(r, sz, U.f_small, TX_DIM);
    lv_obj_set_width(sl, S(70));
    lv_obj_set_style_text_align(sl, LV_TEXT_ALIGN_RIGHT, 0);

    char dt[32] = "";
    struct tm tmv;
    time_t mt = en->mtime;
#ifdef _WIN32
    localtime_s(&tmv, &mt);
#else
    localtime_r(&mt, &tmv);
#endif
    strftime(dt, sizeof dt, "%d/%m/%Y %H:%M", &tmv);
    lv_obj_t * dl = ui_label(r, dt, U.f_small, TX_DIM);
    lv_obj_set_width(dl, S(110));
    lv_obj_set_style_text_align(dl, LV_TEXT_ALIGN_RIGHT, 0);
    return r;
}

static void load(files_t * f, const char * dir, bool push)
{
    fs_ent_t * ents = NULL;
    int n = fs_list(dir, &ents, f->hidden);
    if(n < 0) {
        ui_notify(IC_WARN, "Não foi possível abrir a pasta", dir);
        return;
    }
    if(push && strcmp(dir, f->cwd) != 0 && f->cwd[0]) {
        if(f->n_back == HIST) { memmove(f->back[0], f->back[1], (HIST - 1) * FS_PATH); f->n_back--; }
        snprintf(f->back[f->n_back++], FS_PATH, "%s", f->cwd);
    }
    bool same = !strcmp(dir, f->cwd);
    snprintf(f->cwd, sizeof f->cwd, "%s", dir);
    free(f->ents);
    free(f->sel);
    free(f->rows);
    f->ents = ents;
    f->n = n;
    f->sel = calloc((size_t)n + 1, sizeof(bool));
    f->rows = calloc((size_t)LV_MIN(n, MAX_ROWS) + 1, sizeof(lv_obj_t *));
    if(!same) f->cursor = 0;
    if(f->cursor >= n) f->cursor = n ? n - 1 : 0;
    f->dir_mtime = dir_mtime(dir);

    int32_t sy = same ? lv_obj_get_scroll_y(f->list) : 0;
    lv_obj_clean(f->list);
    /* linhas fora do grupo de teclado: as setas sao tratadas em on_key */
    lv_group_t * g = ui_get_group();
    ui_set_group(NULL);
    for(int i = 0; i < n && i < MAX_ROWS; i++) f->rows[i] = make_row(f, i);
    ui_set_group(g);
    if(!n) {
        lv_obj_t * l = ui_label(f->list, "Pasta vazia", NULL, TX_DIM);
        lv_obj_set_style_pad_all(l, S(12), 0);
    }
    lv_obj_update_layout(f->list);
    if(sy) lv_obj_scroll_to_y(f->list, sy, LV_ANIM_OFF);

    lv_label_set_text(f->path_lbl, f->cwd);
    char title[300];
    snprintf(title, sizeof title, "%s", strcmp(f->cwd, "/") ? path_base(f->cwd) : "/");
    if(!strcmp(f->cwd, U.home)) snprintf(title, sizeof title, "Pasta pessoal");
    wm_set_title(f->w, title);
    /* destaca o lugar atual na barra lateral, como no Finder */
    uint32_t nside = lv_obj_get_child_count(f->side);
    for(uint32_t i = 0; i < nside; i++) {
        lv_obj_t * b = lv_obj_get_child(f->side, (int32_t)i);
        const char * bp = lv_obj_check_type(b, &lv_label_class) ? NULL : lv_obj_get_user_data(b);
        if(bp && !strcmp(bp, f->cwd)) lv_obj_add_state(b, LV_STATE_CHECKED);
        else lv_obj_remove_state(b, LV_STATE_CHECKED);
    }
    update_status(f);
}

static void side_head(files_t * f, const char * t)
{
    lv_obj_t * l = ui_label(f->side, t, U.f_small, TX_DIM);
    lv_obj_set_style_pad_left(l, S(8), 0);
    lv_obj_set_style_pad_top(l, S(8), 0);
    lv_obj_set_style_pad_bottom(l, S(2), 0);
}

static void add_place(files_t * f, const char * icon, const char * name, const char * path)
{
    static char store[24][FS_PATH];
    static int n_store;
    if(!fs_is_dir(path)) return;
    char * p = store[n_store++ % 24];
    snprintf(p, FS_PATH, "%s", path);
    lv_obj_t * b = ui_button(f->side, S(6), place_cb, f);
    lv_obj_set_size(b, lv_pct(100), S(28));
    lv_obj_set_user_data(b, p);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(b, S(8), 0);
    lv_obj_set_style_pad_column(b, S(8), 0);
    ui_label(b, icon, NULL, TX_ACCENT);
    lv_obj_t * l = ui_label(b, name, NULL, TX_NORMAL);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
}

void app_files(ui_win_t * w, const char * arg)
{
    files_t * f = calloc(1, sizeof *f);
    f->w = w;
    w->data = f;
    w->on_key = on_key;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

    /* barra de ferramentas */
    lv_obj_t * tb = ui_row(body, S(4));
    lv_obj_set_style_pad_all(tb, S(6), 0);
    ui_icon_btn(tb, IC_ARROW_LEFT, back_cb, f);
    ui_icon_btn(tb, IC_ARROW_UP, up_cb, f);
    lv_obj_t * path_box = ui_box(tb);
    lv_obj_add_style(path_box, ui_st_field(), 0);
    lv_obj_set_height(path_box, S(30));
    lv_obj_set_style_pad_ver(path_box, 0, 0);
    lv_obj_set_flex_grow(path_box, 1);
    f->path_lbl = ui_label(path_box, "", NULL, TX_NORMAL);
    lv_label_set_long_mode(f->path_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(f->path_lbl, lv_pct(100));
    lv_obj_align(f->path_lbl, LV_ALIGN_LEFT_MID, 0, 0);
    ui_icon_btn(tb, IC_FOLDER_PLUS, newdir_cb, f);
    ui_sep(body);

    lv_obj_t * mid = ui_box(body);
    lv_obj_set_width(mid, lv_pct(100));
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);

    f->side = ui_box(mid);
    lv_obj_set_size(f->side, S(170), lv_pct(100));
    lv_obj_add_flag(f->side, LV_OBJ_FLAG_SCROLLABLE);
    ui_scroll_style(f->side);
    lv_obj_set_flex_flow(f->side, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(f->side, S(6), 0);
    lv_obj_set_style_pad_row(f->side, S(2), 0);
    lv_obj_add_style(f->side, ui_st_field(), 0);
    lv_obj_set_style_radius(f->side, 0, 0);
    lv_obj_set_style_border_side(f->side, LV_BORDER_SIDE_RIGHT, 0);
    side_head(f, "Favoritos");
    char p[FS_PATH];
    add_place(f, IC_HOME, U.user, U.home);
    fs_join(p, sizeof p, U.home, "Desktop");
    add_place(f, IC_DESKTOP, "Mesa", p);
    fs_join(p, sizeof p, U.home, "Documentos");
    add_place(f, IC_FILE_TEXT, "Documentos", p);
    fs_join(p, sizeof p, U.home, "Downloads");
    add_place(f, IC_DOWNLOAD, "Downloads", p);
    fs_join(p, sizeof p, U.home, "Imagens");
    add_place(f, IC_IMAGE, "Imagens", p);
    fs_join(p, sizeof p, U.home, "Músicas");
    add_place(f, IC_PLAY, "Músicas", p);
    fs_join(p, sizeof p, U.home, "Vídeos");
    add_place(f, IC_PLAY, "Vídeos", p);
    side_head(f, "Locais");
    add_place(f, IC_DESKTOP, "Computador", "/");
    add_place(f, IC_DISK, "Dados", "/data");
    add_place(f, IC_CLOCK, "Temporários", "/tmp");
    fs_join(p, sizeof p, U.home, ".local/share/Trash/files");
    add_place(f, IC_TRASH, "Lixeira", p);

    f->list = ui_box(mid);
    lv_obj_set_height(f->list, lv_pct(100));
    lv_obj_set_flex_grow(f->list, 1);
    lv_obj_add_flag(f->list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_set_flex_flow(f->list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(f->list, S(6), 0);
    lv_obj_set_style_pad_row(f->list, S(1), 0);
    ui_scroll_style(f->list);
    lv_obj_add_event_cb(f->list, bg_ctx_cb, UI_EVENT_CONTEXT, f);
    lv_obj_add_event_cb(f->list, bg_click_cb, LV_EVENT_CLICKED, f);

    ui_sep(body);
    f->status = ui_label(body, "", U.f_small, TX_DIM);
    lv_obj_set_style_pad_hor(f->status, S(10), 0);
    lv_obj_set_style_pad_ver(f->status, S(5), 0);
    lv_label_set_long_mode(f->status, LV_LABEL_LONG_DOT);
    lv_obj_set_width(f->status, lv_pct(100));

    const char * start = arg && fs_is_dir(arg) ? arg : U.home;
    load(f, start, false);
    if(!f->cwd[0]) load(f, "/", false);
    f->timer = lv_timer_create(timer_cb, 2000, f);
}
