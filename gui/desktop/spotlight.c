/*
 * spotlight.c - busca rapida (Ctrl+Espaco, Super+Espaco ou a lupa da barra)
 *
 * Um campo grande no meio da tela. Enquanto digita aparecem:
 *   - o resultado de uma conta ("12*3+4", "2^10", "15% de 80" nao: so aritmetica)
 *   - aplicativos
 *   - paginas dos Ajustes (por palavras: "wifi" nao, "papel de parede" sim...)
 *   - arquivos e pastas da pasta pessoal (um nivel: ~, Desktop, Documentos,
 *     Downloads, Imagens), se a opcao estiver ligada nos Ajustes
 *   - "Buscar na web", se o Firefox estiver instalado
 * Setas escolhem, Enter abre, Esc fecha.
 *
 * Os nomes de arquivos sao lidos so quando a busca abre (nada fica rodando).
 */
#include "ui.h"
#include "fileops.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ui_popover_on_close(ui_void_cb_t cb);
void ui_popover_fit(void);

#define MAX_RES   10
#define MAX_FILES 600

typedef enum { R_CALC, R_APP, R_SET, R_FILE, R_WEB } rkind_t;

typedef struct {
    rkind_t kind;
    int app;                  /* R_APP */
    const char * arg;         /* R_SET: secao dos Ajustes */
    char path[FS_PATH];       /* R_FILE */
    char title[128];
    char sub[64];
    lv_obj_t * row;
} res_t;

typedef struct { char name[96]; char dir[24]; bool is_dir; } fidx_t;

static struct {
    lv_obj_t * pop, * ta, * list;
    res_t res[MAX_RES];
    int n, sel;
    fidx_t * files;
    int n_files;
    char web_q[200];
} SP;

/* paginas dos Ajustes: palavras-chave separadas por '|' */
static const struct { const char * title, * arg, * keys; } SETTINGS[] = {
    { "Aparência", "aparencia", "aparencia|tema|escuro|claro|cor|destaque|vidro|transparencia|fonte" },
    { "Papel de parede", "aparencia", "papel de parede|fundo|wallpaper|imagem de fundo" },
    { "Mesa e Dock", "dock", "dock|mesa|icones|area de trabalho|ampliacao|ocultar" },
    { "Barra de menus e relógio", "relogio", "relogio|hora|24|segundos|data|barra de menus" },
    { "Janelas", "janelas", "janela|titulo|clique duplo|animacao|minimizar" },
    { "Notificações", "notificacoes", "notificacao|nao perturbe|silencio|alerta" },
    { "Busca", "busca", "busca|spotlight|pesquisa|procurar" },
    { "Desempenho", "desempenho", "desempenho|memoria|ram|leve|rapido|ultra" },
    { "Tela", "tela", "tela|resolucao|monitor|escala|tamanho" },
    { "Teclado", "teclado", "teclado|abnt|layout|atalho" },
    { "Sessão e usuários", "sessao", "sessao|usuario|login|entrada automatica|senha|sair" },
};

/* --------------------------------------------------------------- texto */

/* minusculas e sem acento (so o que a fonte tem: Latin-1 em UTF-8) */
static void fold(const char * in, char * out, size_t n)
{
    size_t o = 0;
    for(const unsigned char * p = (const unsigned char *)in; *p && o + 1 < n; p++) {
        unsigned char c = *p;
        if(c == 0xC3 && p[1]) {
            unsigned char d = p[1] | 0x20;   /* maiuscula -> minuscula no Latin-1 */
            char r = 0;
            if(d >= 0xA0 && d <= 0xA5) r = 'a';
            else if(d == 0xA7) r = 'c';
            else if(d >= 0xA8 && d <= 0xAB) r = 'e';
            else if(d >= 0xAC && d <= 0xAF) r = 'i';
            else if(d == 0xB1) r = 'n';
            else if(d >= 0xB2 && d <= 0xB6) r = 'o';
            else if(d >= 0xB9 && d <= 0xBC) r = 'u';
            if(r) { out[o++] = r; p++; continue; }
        }
        out[o++] = (char)tolower(c);
    }
    out[o] = 0;
}

static bool has(const char * hay, const char * needle_folded)
{
    char h[256];
    fold(hay, h, sizeof h);
    return strstr(h, needle_folded) != NULL;
}

/* ----------------------------------------------------------- calculadora
 * expr := termo (('+'|'-') termo)* ; termo := pot (('*'|'/'|'%') pot)* ;
 * pot := unario ('^' pot)? ; unario := '-' unario | '(' expr ')' | numero */

static const char * g_p;
static bool g_err;

static void skip(void) { while(*g_p == ' ') g_p++; }
static double c_expr(void);

static double c_unary(void)
{
    skip();
    if(*g_p == '-') { g_p++; return -c_unary(); }
    if(*g_p == '+') { g_p++; return c_unary(); }
    if(*g_p == '(') {
        g_p++;
        double v = c_expr();
        skip();
        if(*g_p == ')') g_p++;
        else g_err = true;
        return v;
    }
    char buf[48];
    int n = 0;
    while((isdigit((unsigned char)*g_p) || *g_p == '.' || *g_p == ',') && n < 46) {
        buf[n++] = *g_p == ',' ? '.' : *g_p;
        g_p++;
    }
    buf[n] = 0;
    if(!n) { g_err = true; return 0; }
    return strtod(buf, NULL);
}

static double c_pow(void)
{
    double b = c_unary();
    skip();
    if(*g_p == '^') { g_p++; return pow(b, c_pow()); }
    return b;
}

static double c_term(void)
{
    double v = c_pow();
    for(;;) {
        skip();
        char op = *g_p;
        if(op != '*' && op != 'x' && op != '/' && op != '%') return v;
        g_p++;
        double r = c_pow();
        if(op == '*' || op == 'x') v *= r;
        else if(r == 0) { g_err = true; return 0; }
        else if(op == '/') v /= r;
        else v = fmod(v, r);
    }
}

static double c_expr(void)
{
    double v = c_term();
    for(;;) {
        skip();
        if(*g_p == '+') { g_p++; v += c_term(); }
        else if(*g_p == '-') { g_p++; v -= c_term(); }
        else return v;
    }
}

/* so vira conta se tiver um operador e so caracteres de conta */
static bool calc(const char * q, char * out, size_t n)
{
    bool op = false, digit = false;
    for(const char * s = q; *s; s++) {
        if(isdigit((unsigned char)*s)) digit = true;
        else if(strchr("+-*/%^x", *s)) op = true;
        else if(!strchr(" ().,", *s)) return false;
    }
    if(!op || !digit) return false;
    g_p = q;
    g_err = false;
    double v = c_expr();
    skip();
    if(g_err || *g_p || isnan(v) || isinf(v)) return false;
    if(fabs(v - llround(v)) < 1e-9 && fabs(v) < 1e15) snprintf(out, n, "%lld", (long long)llround(v));
    else {
        snprintf(out, n, "%.10g", v);
        for(char * c = out; *c; c++) if(*c == '.') *c = ',';   /* virgula decimal */
    }
    return true;
}

/* ------------------------------------------------------- indice de arquivos */

static void index_dir(const char * sub)
{
    char dir[FS_PATH];
    if(sub[0]) snprintf(dir, sizeof dir, "%s/%s", U.home, sub);
    else snprintf(dir, sizeof dir, "%s", U.home);
    fs_ent_t * ents = NULL;
    int n = fs_list(dir, &ents, false);
    for(int i = 0; i < n && SP.n_files < MAX_FILES; i++) {
        /* as pastas padrao ja aparecem pelo proprio nome so na pasta pessoal */
        fidx_t * f = &SP.files[SP.n_files++];
        snprintf(f->name, sizeof f->name, "%s", ents[i].name);
        snprintf(f->dir, sizeof f->dir, "%s", sub);
        f->is_dir = ents[i].is_dir;
    }
    free(ents);
}

static void index_files(void)
{
    free(SP.files);
    SP.files = NULL;
    SP.n_files = 0;
    if(!U.p.spot_files || !U.home[0]) return;
    SP.files = malloc(sizeof(fidx_t) * MAX_FILES);
    if(!SP.files) return;
    static const char * DIRS[] = { "", "Desktop", "Documentos", "Downloads", "Imagens" };
    for(size_t i = 0; i < sizeof DIRS / sizeof DIRS[0]; i++) index_dir(DIRS[i]);
}

/* ------------------------------------------------------------- resultados */

static void sel_paint(void)
{
    for(int i = 0; i < SP.n; i++) {
        if(!SP.res[i].row) continue;
        bool on = i == SP.sel;
        lv_obj_set_style_bg_color(SP.res[i].row, C(ui_accent()), 0);
        lv_obj_set_style_bg_opa(SP.res[i].row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        uint32_t nch = lv_obj_get_child_count(SP.res[i].row);
        for(uint32_t k = 1; k < nch; k++) {
            lv_obj_t * l = lv_obj_get_child(SP.res[i].row, (int32_t)k);
            if(on) lv_obj_set_style_text_color(l, C(ui_on_accent()), 0);
            else lv_obj_remove_local_style_prop(l, LV_STYLE_TEXT_COLOR, 0);
        }
    }
    if(SP.sel >= 0 && SP.sel < SP.n && SP.res[SP.sel].row)
        lv_obj_scroll_to_view(SP.res[SP.sel].row, LV_ANIM_OFF);
}

/* navegador para a busca na web: o do beleleuOS, ou o Firefox se so ele existir */
static int web_app(void)
{
    const char * ids[] = { "navegador", "firefox" };
    for(int k = 0; k < 2; k++) {
        int i = ui_app_index(ids[k]);
        if(i >= 0 && ui_apps[i].exec) return i;
    }
    return -1;
}

static void activate(int i)
{
    if(i < 0 || i >= SP.n) return;
    res_t r = SP.res[i];          /* o popover vai sumir */
    char q[200];
    snprintf(q, sizeof q, "%s", SP.web_q);
    spotlight_toggle();
    switch(r.kind) {
        case R_CALC: ui_open_app("calc", NULL); break;
        case R_APP: ui_open_app(ui_apps[r.app].id, NULL); break;
        case R_SET: ui_open_app("ajustes", r.arg); break;
        case R_FILE: open_path(r.path); break;
        case R_WEB: {
            int ff = web_app();
            if(ff < 0) break;
            char url[700] = "https://duckduckgo.com/?q=";
            size_t o = strlen(url);
            for(const unsigned char * s = (const unsigned char *)q; *s && o + 4 < sizeof url; s++) {
                if(isalnum(*s) || strchr("-_.~", *s)) url[o++] = (char)*s;
                else if(*s == ' ') url[o++] = '+';
                else o += (size_t)snprintf(url + o, sizeof url - o, "%%%02X", *s);
            }
            url[o] = 0;
            char * argv[] = { (char *)ui_apps[ff].exec, url, NULL };
            if(run_argv(argv, false) != 0) ui_notify(IC_WARN, "Busca", "Não foi possível abrir o navegador.");
            break;
        }
    }
}

static void row_cb(lv_event_t * e) { activate((int)(intptr_t)lv_event_get_user_data(e)); }

static res_t * add(rkind_t k)
{
    if(SP.n >= MAX_RES) return NULL;
    res_t * r = &SP.res[SP.n++];
    memset(r, 0, sizeof *r);
    r->kind = k;
    r->app = -1;
    return r;
}

static void section(const char * t)
{
    lv_obj_t * l = ui_label(SP.list, t, U.f_small, TX_DIM);
    lv_obj_set_style_pad_left(l, S(10), 0);
    lv_obj_set_style_pad_top(l, S(6), 0);
}

static void make_row(int i, const char * icon, uint32_t c1, uint32_t c2)
{
    res_t * r = &SP.res[i];
    lv_obj_t * b = ui_button(SP.list, S(8), row_cb, (void *)(intptr_t)i);
    lv_group_remove_obj(b);
    lv_obj_set_size(b, lv_pct(100), S(40));
    lv_obj_set_style_pad_hor(b, S(8), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(10), 0);
    if(r->kind == R_APP) ui_app_tile(b, r->app, S(28));
    else ui_icon_tile(b, icon, c1, c2, S(28));
    lv_obj_t * t = ui_label(b, r->title, U.f_base, TX_NORMAL);
    lv_obj_set_flex_grow(t, 1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if(r->sub[0]) ui_label(b, r->sub, U.f_small, TX_DIM);
    r->row = b;
}

static void refill(void)
{
    lv_obj_clean(SP.list);
    SP.n = 0;
    SP.sel = 0;
    const char * raw = lv_textarea_get_text(SP.ta);
    while(*raw == ' ') raw++;
    snprintf(SP.web_q, sizeof SP.web_q, "%s", raw);
    char q[128];
    fold(raw, q, sizeof q);
    size_t ql = strlen(q);
    while(ql && q[ql - 1] == ' ') q[--ql] = 0;
    if(!ql) {
        lv_obj_add_flag(SP.list, LV_OBJ_FLAG_HIDDEN);
        ui_popover_fit();
        return;
    }
    lv_obj_remove_flag(SP.list, LV_OBJ_FLAG_HIDDEN);

    /* conta */
    char val[64];
    if(calc(raw, val, sizeof val)) {
        res_t * r = add(R_CALC);
        snprintf(r->title, sizeof r->title, "= %s", val);
        snprintf(r->sub, sizeof r->sub, "Calculadora");
        section("Conta");
        make_row(SP.n - 1, IC_CALC, 0xFF9F5A, 0xE8590C);
    }

    /* apps (comecando pelo nome tem prioridade) */
    int first = SP.n;
    for(int pass = 0; pass < 2; pass++)
        for(int a = 0; a < ui_n_apps && SP.n < first + 5; a++) {
            if(!ui_apps[a].in_menu && !wm_count_app(a)) continue;
            char nm[128];
            fold(ui_apps[a].name, nm, sizeof nm);
            bool pre = !strncmp(nm, q, ql);
            if(pass == 0 ? !pre : (pre || !strstr(nm, q))) continue;
            res_t * r = add(R_APP);
            if(!r) break;
            r->app = a;
            snprintf(r->title, sizeof r->title, "%s", ui_apps[a].name);
            snprintf(r->sub, sizeof r->sub, "%s", wm_count_app(a) ? "Aberto" : "Aplicativo");
        }
    if(SP.n > first) {
        section("Aplicativos");
        for(int i = first; i < SP.n; i++) make_row(i, NULL, 0, 0);
    }

    /* ajustes */
    first = SP.n;
    for(size_t i = 0; i < sizeof SETTINGS / sizeof SETTINGS[0] && SP.n < first + 3; i++) {
        bool hit = has(SETTINGS[i].title, q);
        const char * k = SETTINGS[i].keys;
        while(!hit && k && *k) {
            const char * e = strchr(k, '|');
            size_t len = e ? (size_t)(e - k) : strlen(k);
            /* a palavra digitada comeca uma palavra-chave, ou a contem inteira */
            if(len >= ql && !strncmp(k, q, ql)) hit = true;
            else if(ql >= 3 && len <= ql && len >= 3) {
                char kw[48];
                snprintf(kw, sizeof kw, "%.*s", (int)len, k);
                hit = strstr(q, kw) != NULL;
            }
            k = e ? e + 1 : NULL;
        }
        if(!hit) continue;
        bool dup = false;
        for(int j = first; j < SP.n; j++) if(SP.res[j].arg == SETTINGS[i].arg) dup = true;
        if(dup) continue;
        res_t * r = add(R_SET);
        if(!r) break;
        r->arg = SETTINGS[i].arg;
        snprintf(r->title, sizeof r->title, "%s", SETTINGS[i].title);
        snprintf(r->sub, sizeof r->sub, "Ajustes");
    }
    if(SP.n > first) {
        section("Ajustes do Sistema");
        for(int i = first; i < SP.n; i++) make_row(i, IC_SLIDERS, 0xA7B0BE, 0x5B6575);
    }

    /* arquivos */
    first = SP.n;
    if(ql >= 2)
        for(int i = 0; i < SP.n_files && SP.n < MAX_RES - 1 && SP.n < first + 5; i++) {
            if(!has(SP.files[i].name, q)) continue;
            res_t * r = add(R_FILE);
            if(!r) break;
            if(SP.files[i].dir[0]) snprintf(r->path, sizeof r->path, "%s/%s/%s", U.home, SP.files[i].dir, SP.files[i].name);
            else snprintf(r->path, sizeof r->path, "%s/%s", U.home, SP.files[i].name);
            snprintf(r->title, sizeof r->title, "%s", SP.files[i].name);
            snprintf(r->sub, sizeof r->sub, "%s", SP.files[i].dir[0] ? SP.files[i].dir : "Pasta pessoal");
        }
    if(SP.n > first) {
        section("Arquivos");
        for(int i = first; i < SP.n; i++) {
            const fidx_t * f = NULL;
            for(int k = 0; k < SP.n_files; k++)
                if(!strcmp(SP.files[k].name, SP.res[i].title)) { f = &SP.files[k]; break; }
            bool dir = f && f->is_dir;
            bool img = !dir && is_image_name(SP.res[i].title);
            make_row(i, dir ? IC_FOLDER : img ? IC_IMAGE : IC_FILE, dir ? 0x5AA9FF : img ? 0xFF7EB6 : 0xC9D1DC,
                     dir ? 0x1F6FEB : img ? 0xD6336C : 0x7D8896);
        }
    }

    /* web */
    int ff = web_app();
    if(ff >= 0) {
        res_t * r = add(R_WEB);
        if(r) {
            snprintf(r->title, sizeof r->title, "Buscar \"%s\" na web", SP.web_q);
            snprintf(r->sub, sizeof r->sub, "%s", ui_apps[ff].name);
            section("Web");
            make_row(SP.n - 1, IC_SEARCH, 0x7DB4FF, 0x1A62D8);
        }
    }

    if(!SP.n) {
        lv_obj_t * l = ui_label(SP.list, "Nada encontrado.", U.f_base, TX_DIM);
        lv_obj_set_style_pad_all(l, S(10), 0);
    }
    sel_paint();
    ui_popover_fit();
}

static void ta_cb(lv_event_t * e) { LV_UNUSED(e); refill(); }
static void ta_ready_cb(lv_event_t * e) { LV_UNUSED(e); activate(SP.sel); }

static void closed(void * u)
{
    LV_UNUSED(u);
    SP.pop = SP.ta = SP.list = NULL;
    SP.n = 0;
    free(SP.files);       /* o indice so vive enquanto a busca esta aberta */
    SP.files = NULL;
    SP.n_files = 0;
}

bool spotlight_open(void) { return SP.pop != NULL; }

/* setas: chamada pelo ui_key_hook antes do campo de texto */
bool spotlight_key(uint32_t key)
{
    if(!SP.pop || !SP.n) return false;
    if(key == LV_KEY_DOWN) { SP.sel = (SP.sel + 1) % SP.n; sel_paint(); return true; }
    if(key == LV_KEY_UP) { SP.sel = (SP.sel + SP.n - 1) % SP.n; sel_paint(); return true; }
    return false;
}

void spotlight_toggle(void)
{
    if(SP.pop) {
        ui_popover_close();
        return;
    }
    int32_t w = U.w > S(760) ? S(640) : U.w - S(40);
    SP.pop = ui_popover((U.w - w) / 2, U.h / 5, w);
    ui_popover_on_close(closed);
    lv_obj_set_style_radius(SP.pop, S(14), 0);
    lv_obj_set_style_pad_all(SP.pop, S(8), 0);
    lv_obj_set_style_pad_row(SP.pop, S(4), 0);

    lv_obj_t * head = ui_row(SP.pop, S(10));
    lv_obj_set_style_pad_hor(head, S(8), 0);
    lv_obj_t * ic = ui_label(head, IC_SEARCH, NULL, TX_DIM);
    LV_UNUSED(ic);
    SP.ta = ui_textarea(head, true);
    lv_obj_set_flex_grow(SP.ta, 1);
    lv_obj_set_style_text_font(SP.ta, U.f_big, 0);
    lv_obj_set_style_bg_opa(SP.ta, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(SP.ta, 0, 0);
    lv_obj_set_style_border_width(SP.ta, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_width(SP.ta, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_shadow_width(SP.ta, 0, LV_STATE_FOCUSED);
    lv_textarea_set_placeholder_text(SP.ta, "Buscar apps, ajustes, arquivos ou fazer uma conta");
    lv_obj_add_event_cb(SP.ta, ta_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(SP.ta, ta_ready_cb, LV_EVENT_READY, NULL);

    SP.list = ui_col(SP.pop, S(1));
    lv_obj_set_width(SP.list, lv_pct(100));
    lv_obj_set_height(SP.list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(SP.list, U.h / 2, 0);
    lv_obj_add_flag(SP.list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(SP.list, LV_DIR_VER);
    ui_scroll_style(SP.list);
    lv_obj_set_style_border_side(SP.list, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(SP.list, 1, 0);
    lv_obj_set_style_border_color(SP.list, C(T()->sep), 0);
    lv_obj_set_style_pad_top(SP.list, S(6), 0);
    lv_obj_add_flag(SP.list, LV_OBJ_FLAG_HIDDEN);

    index_files();
    lv_group_focus_obj(SP.ta);
    lv_obj_add_state(SP.ta, LV_STATE_FOCUSED);
    ui_popover_fit();
}

/* abre ja com um texto (usado pelo preview e pelos testes) */
void spotlight_query(const char * q)
{
    if(!SP.pop) spotlight_toggle();
    lv_textarea_set_text(SP.ta, q);
    refill();
}
