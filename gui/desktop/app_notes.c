/*
 * app_notes.c - Bloco de notas
 *
 * Abre o arquivo pedido (arg) ou comeca vazio. Ctrl+S salva, Ctrl+Shift+S
 * salva como, Ctrl+O abre, Ctrl+N nova janela. O titulo mostra "•" quando ha
 * mudancas nao salvas e fechar pede confirmacao.
 * Ler e gravar acontece com as permissoes do usuario logado (seteuid), nunca
 * como root. Arquivos acima de 1 MB nao sao abertos (o editor ficaria lento).
 */
#include "ui.h"
#include "fileops.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <unistd.h>
#endif

#define MAX_FILE (1024 * 1024)

typedef struct {
    ui_win_t * w;
    lv_obj_t * ta, * status;
    char path[FS_PATH];
    bool dirty, loading;
} notes_t;

/* ------------------------------------------------ permissoes do usuario */

static void as_user(bool on)
{
#ifdef __linux__
    if(geteuid() != 0 && on) return;
    if(U.uid <= 0) return;
    if(on) {
        if(setegid((gid_t)U.gid) != 0 || seteuid((uid_t)U.uid) != 0) LV_LOG_WARN("seteuid falhou");
    }
    else {
        if(seteuid(0) != 0 || setegid(0) != 0) LV_LOG_WARN("voltar a root falhou");
    }
#else
    LV_UNUSED(on);
#endif
}

/* ------------------------------------------------------------- estado */

static void set_title(notes_t * n)
{
    char t[FS_PATH + 16];
    snprintf(t, sizeof t, "%s%s", n->dirty ? "• " : "", n->path[0] ? path_base(n->path) : "Sem título");
    wm_set_title(n->w, t);
}

static void set_status(notes_t * n, const char * msg)
{
    char t[FS_PATH + 64];
    const char * txt = lv_textarea_get_text(n->ta);
    size_t len = strlen(txt);
    int lines = 1;
    for(const char * c = txt; *c; c++) if(*c == '\n') lines++;
    snprintf(t, sizeof t, "%s%s%d linhas  ·  %zu bytes%s%s", msg ? msg : "", msg ? "  ·  " : "", lines, len,
             n->path[0] ? "  ·  " : "", n->path[0] ? n->path : "");
    lv_label_set_text(n->status, t);
}

static bool load_file(notes_t * n, const char * path)
{
    as_user(true);
    FILE * f = fopen(path, "rb");
    int err = errno;
    as_user(false);
    if(!f) {
        ui_notify(IC_WARN, "Não foi possível abrir", err == EACCES ? "Sem permissão para ler o arquivo." : path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if(sz > MAX_FILE) {
        fclose(f);
        ui_notify(IC_WARN, "Arquivo grande demais", "O Bloco de notas abre arquivos de até 1 MB. Use o Terminal (vi).");
        return false;
    }
    char * buf = malloc((size_t)sz + 1);
    size_t r = buf ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if(!buf) return false;
    buf[r] = 0;
    for(size_t i = 0; i < r; i++) if(buf[i] == 0 || buf[i] == '\r') buf[i] = buf[i] == '\r' ? ' ' : '?';
    n->loading = true;
    lv_textarea_set_text(n->ta, buf);
    lv_textarea_set_cursor_pos(n->ta, 0);
    n->loading = false;
    free(buf);
    snprintf(n->path, sizeof n->path, "%s", path);
    n->dirty = false;
    set_title(n);
    set_status(n, NULL);
    return true;
}

static bool save_to(notes_t * n, const char * path)
{
    const char * txt = lv_textarea_get_text(n->ta);
    size_t len = strlen(txt);
    bool existed = fs_exists(path);
    as_user(true);
    FILE * f = fopen(path, "wb");
    int err = errno;
    bool ok = f && fwrite(txt, 1, len, f) == len;
    if(f && fclose(f) != 0) ok = false;
    as_user(false);
    if(!ok) {
        ui_notify(IC_WARN, "Não foi possível salvar", err == EACCES ? "Sem permissão nesta pasta ou arquivo." : path);
        return false;
    }
#ifdef __linux__
    sync();
#endif
    LV_UNUSED(existed);
    snprintf(n->path, sizeof n->path, "%s", path);
    n->dirty = false;
    set_title(n);
    set_status(n, "Salvo");
    shell_desktop_refresh();
    return true;
}

/* ------------------------------------------------------------- acoes */

static void save_as_done(const char * text, void * u)
{
    notes_t * n = u;
    if(!text || !text[0]) return;
    char p[FS_PATH];
    if(text[0] == '/') snprintf(p, sizeof p, "%s", text);
    else if(text[0] == '~' && text[1] == '/') fs_join(p, sizeof p, U.home, text + 2);
    else {
        char d[FS_PATH];
        fs_join(d, sizeof d, U.home, "Documentos");
        if(!fs_is_dir(d)) snprintf(d, sizeof d, "%s", U.home);
        fs_join(p, sizeof p, d, text);
    }
    save_to(n, p);
}

static void save_as(notes_t * n)
{
    char init[FS_PATH];
    if(n->path[0]) snprintf(init, sizeof init, "%s", n->path);
    else {
        char d[FS_PATH];
        fs_join(d, sizeof d, U.home, "Documentos");
        if(!fs_is_dir(d)) snprintf(d, sizeof d, "%s", U.home);
        fs_join(init, sizeof init, d, "nota.txt");
    }
    ui_prompt("Salvar como (caminho completo)", init, "Salvar", save_as_done, n);
}

static void save(notes_t * n)
{
    if(n->path[0]) save_to(n, n->path);
    else save_as(n);
}

static void open_done(const char * text, void * u)
{
    notes_t * n = u;
    if(!text || !text[0]) return;
    char p[FS_PATH];
    if(text[0] == '~' && text[1] == '/') fs_join(p, sizeof p, U.home, text + 2);
    else snprintf(p, sizeof p, "%s", text);
    if(fs_is_dir(p)) { ui_open_app("arquivos", p); return; }
    if(n->dirty || n->path[0]) ui_open_app("notas", p);    /* nao perde o texto atual */
    else load_file(n, p);
}

static void open_ask(notes_t * n)
{
    char init[FS_PATH];
    snprintf(init, sizeof init, "%s/", U.home);
    ui_prompt("Abrir arquivo (caminho completo)", init, "Abrir", open_done, n);
}

static void save_cb(lv_event_t * e) { save(lv_event_get_user_data(e)); }
static void save_as_cb(lv_event_t * e) { save_as(lv_event_get_user_data(e)); }
static void open_cb(lv_event_t * e) { open_ask(lv_event_get_user_data(e)); }
static void new_cb(lv_event_t * e) { LV_UNUSED(e); ui_open_app("notas", "nova"); }

static void changed_cb(lv_event_t * e)
{
    notes_t * n = lv_event_get_user_data(e);
    if(n->loading) return;
    if(!n->dirty) { n->dirty = true; set_title(n); }
}

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    notes_t * n = w->data;
    LV_UNUSED(key);
    if(!(mods & MOD_CTRL) || !utf8 || !utf8[0] || utf8[1]) return false;
    char c = (char)(utf8[0] | 0x20);
    if(c == 's') { if(mods & MOD_SHIFT) save_as(n); else save(n); return true; }
    if(c == 'o') { open_ask(n); return true; }
    if(c == 'n') { ui_open_app("notas", "nova"); return true; }
    return false;
}

/* fechar com texto nao salvo: pergunta antes */
static void close_anyway(void * u) { wm_close(u); }

static void on_close(ui_win_t * w)
{
    free(w->data);
    w->data = NULL;
}

static bool can_close(ui_win_t * w)
{
    notes_t * n = w->data;
    if(!n || !n->dirty) return true;
    char t[FS_PATH + 64];
    snprintf(t, sizeof t, "\"%s\" tem mudanças não salvas que serão perdidas.", n->path[0] ? path_base(n->path) : "Sem título");
    ui_confirm("Fechar sem salvar?", t, "Fechar sem salvar", close_anyway, w);
    return false;
}

static lv_obj_t * tool(lv_obj_t * p, const char * icon, const char * txt, lv_event_cb_t cb, void * u)
{
    lv_obj_t * b = ui_btn_text(p, icon, txt, false, cb, u);
    lv_obj_set_height(b, S(28));
    return b;
}

void app_notes(ui_win_t * w, const char * arg)
{
    notes_t * n = calloc(1, sizeof *n);
    n->w = w;
    w->data = n;
    w->on_key = on_key;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

    lv_obj_t * tb = ui_row(body, S(6));
    lv_obj_set_style_pad_all(tb, S(6), 0);
    tool(tb, IC_FILE, "Novo", new_cb, n);
    tool(tb, IC_FOLDER_OPEN, "Abrir", open_cb, n);
    tool(tb, IC_SAVE, "Salvar", save_cb, n);
    tool(tb, IC_PEN, "Salvar como", save_as_cb, n);
    ui_sep(body);

    n->ta = ui_textarea(body, false);
    lv_obj_set_width(n->ta, lv_pct(100));
    lv_obj_set_flex_grow(n->ta, 1);
    lv_obj_set_style_radius(n->ta, 0, 0);
    lv_obj_set_style_border_width(n->ta, 0, 0);
    lv_obj_set_style_text_font(n->ta, U.f_mono, 0);
    lv_textarea_set_placeholder_text(n->ta, "Escreva aqui...");
    lv_obj_add_event_cb(n->ta, changed_cb, LV_EVENT_VALUE_CHANGED, n);
    w->key_target = n->ta;

    ui_sep(body);
    n->status = ui_label(body, "", U.f_small, TX_DIM);
    lv_obj_set_style_pad_hor(n->status, S(10), 0);
    lv_obj_set_style_pad_ver(n->status, S(5), 0);
    lv_obj_set_width(n->status, lv_pct(100));
    lv_label_set_long_mode(n->status, LV_LABEL_LONG_DOT);

    w->can_close = can_close;

    if(arg && arg[0]) {
        if(fs_exists(arg)) load_file(n, arg);
        else snprintf(n->path, sizeof n->path, "%s", arg);
    }
    set_title(n);
    set_status(n, NULL);
}
