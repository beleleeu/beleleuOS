/*
 * desktop.c - area de trabalho do beleleuOS
 *
 *  - barra superior de vidro: botao "beleleuOS" (abre o menu) e relogio
 *  - menu beleleuOS: aplicativos, fixar na dock, tema, sair/reiniciar/desligar
 *  - dock inferior larga com os aplicativos que o usuario fixou
 *  - janelas arrastaveis com botao de fechar
 *  - temas: Escuro, Claro, Hacker (salvos em /etc/beleleu, que e persistente)
 *
 * Feita para maquina fraca: sem blur, sem sombras, sem animacoes; o vidro e
 * so cor translucida + borda de 1 px sobre um fundo estatico. Nada e
 * redesenhado enquanto a tela esta parada.
 *
 * Os textos sao ASCII de proposito: as fontes Montserrat embutidas no LVGL
 * so tem 0x20-0x7F (acentos sairiam como quadrados).
 */
#include "desktop.h"
#include "lvgl.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

/* ------------------------------------------------------------- temas */

typedef struct {
    const char * id;
    const char * name;
    uint32_t wall_a, wall_b;    /* degrade vertical do fundo */
    uint32_t blob_a, blob_b;    /* formas suaves atras do vidro */
    uint32_t glass;             /* cor do vidro */
    lv_opa_t glass_opa;
    uint32_t window;            /* fundo das janelas (mais opaco) */
    uint32_t edge;              /* borda de 1 px do vidro */
    uint32_t text, dim;
    uint32_t accent, on_accent;
    uint32_t hover, sep;
} theme_t;

static const theme_t THEMES[] = {
    {
        "escuro", "Escuro",
        0x0F1216, 0x1D232C,
        0x23344F, 0x3A2E44,
        0x1A1F26, 200,
        0x171B21,
        0x3A424E,
        0xE8EBEF, 0x8D96A2,
        0x86B3FF, 0x0B1424,
        0x2A313B, 0x2C333D,
    },
    {
        "claro", "Claro",
        0xF1F3F6, 0xD5DCE5,
        0xBFD0E6, 0xE2D3DF,
        0xFBFCFD, 205,
        0xF7F8FA,
        0xC4CCD7,
        0x1A1E23, 0x5C6570,
        0x2A64D6, 0xFFFFFF,
        0xE4E8EE, 0xDCE1E8,
    },
    {
        "hacker", "Hacker",
        0x000000, 0x010A04,
        0x062A12, 0x031A0B,
        0x020905, 215,
        0x010603,
        0x1A6631,
        0x44F07A, 0x219E48,
        0x44F07A, 0x001A08,
        0x0A2613, 0x0F3A1C,
    },
};
#define N_THEMES ((int)(sizeof(THEMES) / sizeof(THEMES[0])))

/* ------------------------------------------------------- aplicativos */

typedef struct {
    const char * id;
    const char * name;
    const char * icon;      /* simbolo da fonte (FontAwesome embutido), nao emoji */
} app_t;

static const app_t APPS[] = {
    { "terminal", "Terminal", LV_SYMBOL_KEYBOARD },
    { "arquivos", "Arquivos", LV_SYMBOL_DIRECTORY },
    { "rede",     "Rede",     LV_SYMBOL_WIFI },
    { "ajustes",  "Ajustes",  LV_SYMBOL_SETTINGS },
    { "sobre",    "Sobre",    LV_SYMBOL_LIST },
};
#define N_APPS ((int)(sizeof(APPS) / sizeof(APPS[0])))

/* ------------------------------------------------------------ estado */

static struct {
    int32_t w, h;
    int theme;
    bool pin[N_APPS];

    const lv_font_t * f_small;
    const lv_font_t * f_base;
    const lv_font_t * f_title;
    const lv_font_t * f_icon;

    lv_obj_t * scr;
    lv_obj_t * desk;        /* camada das janelas */
    lv_obj_t * bar;
    lv_obj_t * start;
    lv_obj_t * clock;
    lv_obj_t * dock;
    lv_obj_t * dock_ind[N_APPS];
    lv_obj_t * menu;
    lv_obj_t * catcher;
    lv_obj_t * win[N_APPS];
    int cascade;
    char clock_txt[32];
} U;

static const theme_t * T(void)
{
    return &THEMES[U.theme];
}

/* tamanhos pensados para 1366x768; crescem em telas maiores */
static int32_t S(int32_t v)
{
    int32_t base = U.w > 1366 ? U.w : 1366;
    return (v * base + 683) / 1366;
}

#define C(hex) lv_color_hex(hex)
#define NO_HOVER LV_OBJ_FLAG_USER_1     /* clicavel, mas sem mao no cursor */

static void build_dock_items(void);
static void open_app(int i);
static void close_menu(void);

/* ----------------------------------------------------- configuracao */

static const char * conf_dir(void)
{
    const char * d = getenv("BELELEU_CONF_DIR");
    return d && *d ? d : "/etc/beleleu";
}

static void load_settings(void)
{
    char path[256], line[64];
    FILE * f;

    U.theme = 0;
    snprintf(path, sizeof path, "%s/tema", conf_dir());
    if((f = fopen(path, "r"))) {
        if(fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            for(int i = 0; i < N_THEMES; i++)
                if(!strcmp(line, THEMES[i].id)) U.theme = i;
        }
        fclose(f);
    }

    snprintf(path, sizeof path, "%s/dock", conf_dir());
    if((f = fopen(path, "r"))) {
        for(int i = 0; i < N_APPS; i++) U.pin[i] = false;
        while(fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            for(int i = 0; i < N_APPS; i++)
                if(!strcmp(line, APPS[i].id)) U.pin[i] = true;
        }
        fclose(f);
    }
    else {
        U.pin[0] = U.pin[1] = U.pin[3] = U.pin[4] = true;   /* padrao */
    }
}

static void save_settings(void)
{
    char path[256];
    FILE * f;
    MKDIR(conf_dir());

    snprintf(path, sizeof path, "%s/tema", conf_dir());
    if((f = fopen(path, "w"))) {
        fprintf(f, "%s\n", T()->id);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/dock", conf_dir());
    if((f = fopen(path, "w"))) {
        for(int i = 0; i < N_APPS; i++)
            if(U.pin[i]) fprintf(f, "%s\n", APPS[i].id);
        fclose(f);
    }
}

/* ---------------------------------------------------- estilo/helpers */

static lv_obj_t * box(lv_obj_t * parent)
{
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void glass(lv_obj_t * o, int32_t radius)
{
    lv_obj_set_style_bg_color(o, C(T()->glass), 0);
    lv_obj_set_style_bg_opa(o, T()->glass_opa, 0);
    lv_obj_set_style_border_color(o, C(T()->edge), 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_radius(o, radius, 0);
}

static lv_obj_t * label(lv_obj_t * parent, const char * txt, const lv_font_t * font, uint32_t color)
{
    lv_obj_t * l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, C(color), 0);
    return l;
}

/* botao "fantasma": transparente, realce no hover, mais forte no clique */
static lv_obj_t * button(lv_obj_t * parent, int32_t radius, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = box(parent);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_set_style_bg_color(b, C(T()->hover), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_HOVERED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(b, C(T()->accent), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_30, LV_STATE_PRESSED);
    if(cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

/* pilula de selecao (temas, fixar) */
static lv_obj_t * pill(lv_obj_t * parent, const char * txt, bool active, lv_event_cb_t cb, void * user)
{
    lv_obj_t * b = button(parent, S(8), cb, user);
    lv_obj_set_size(b, LV_SIZE_CONTENT, S(28));
    lv_obj_set_style_pad_hor(b, S(12), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, C(active ? T()->accent : T()->edge), 0);
    if(active) {
        lv_obj_set_style_bg_color(b, C(T()->accent), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_HOVERED);
        lv_obj_set_style_bg_color(b, C(T()->accent), LV_STATE_HOVERED);
    }
    lv_obj_t * l = label(b, txt, U.f_small, active ? T()->on_accent : T()->text);
    lv_obj_center(l);
    return b;
}

static lv_obj_t * separator(lv_obj_t * parent)
{
    lv_obj_t * s = box(parent);
    lv_obj_set_size(s, lv_pct(100), 1);
    lv_obj_set_style_bg_color(s, C(T()->sep), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    return s;
}

static lv_obj_t * column(lv_obj_t * parent, int32_t gap)
{
    lv_obj_t * c = box(parent);
    lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, gap, 0);
    return c;
}

static lv_obj_t * row(lv_obj_t * parent, int32_t gap)
{
    lv_obj_t * r = box(parent);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, gap, 0);
    return r;
}

static void read_line(const char * path, char * out, size_t n, const char * fallback)
{
    FILE * f = fopen(path, "r");
    snprintf(out, n, "%s", fallback);
    if(!f) return;
    if(fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0;
    fclose(f);
}

static void run_cmd(const char * cmd)
{
#ifndef _WIN32
    if(system(cmd) != 0) LV_LOG_WARN("comando falhou: %s", cmd);
#else
    LV_UNUSED(cmd);
#endif
}

/* ------------------------------------------------------------ relogio */

static void clock_tick(lv_timer_t * t)
{
    LV_UNUSED(t);
    static const char * days[] = { "Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sab" };
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    char txt[32];
    if(!tm) return;
    snprintf(txt, sizeof txt, "%s %02d/%02d   %02d:%02d", days[tm->tm_wday], tm->tm_mday,
             tm->tm_mon + 1, tm->tm_hour, tm->tm_min);
    /* so redesenha quando o texto muda (1x por minuto) */
    if(U.clock && strcmp(txt, U.clock_txt) != 0) {
        snprintf(U.clock_txt, sizeof U.clock_txt, "%s", txt);
        lv_label_set_text(U.clock, txt);
    }
}

/* ------------------------------------------------------------ janelas */

static void focus_window(lv_obj_t * win)
{
    lv_obj_move_foreground(win);
}

static void update_dock_indicators(void)
{
    for(int i = 0; i < N_APPS; i++)
        if(U.dock_ind[i]) {
            if(U.win[i]) lv_obj_remove_flag(U.dock_ind[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(U.dock_ind[i], LV_OBJ_FLAG_HIDDEN);
        }
}

static void win_close_cb(lv_event_t * e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if(!U.win[i]) return;
    lv_obj_delete_async(U.win[i]);
    U.win[i] = NULL;
    update_dock_indicators();
}

static void win_press_cb(lv_event_t * e)
{
    focus_window(lv_event_get_user_data(e));
}

static void bubble_presses(lv_obj_t * o)
{
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    for(uint32_t i = 0; i < lv_obj_get_child_count(o); i++) bubble_presses(lv_obj_get_child(o, i));
}

static void win_drag_cb(lv_event_t * e)
{
    lv_obj_t * win = lv_event_get_user_data(e);
    lv_indev_t * indev = lv_indev_active();
    if(!indev) return;
    lv_point_t v;
    lv_indev_get_vect(indev, &v);
    if(v.x == 0 && v.y == 0) return;
    int32_t x = lv_obj_get_x(win) + v.x;
    int32_t y = lv_obj_get_y(win) + v.y;
    int32_t ww = lv_obj_get_width(win);
    x = LV_CLAMP(S(80) - ww, x, U.w - S(80));
    y = LV_CLAMP(0, y, U.h - S(120));
    lv_obj_set_pos(win, x, y);
}

static lv_obj_t * text_block(lv_obj_t * parent, const char * txt, bool dim)
{
    lv_obj_t * l = label(parent, txt, U.f_base, dim ? T()->dim : T()->text);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

static void primary_btn_style(lv_obj_t * b)
{
    lv_obj_set_style_bg_color(b, C(T()->accent), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_HOVERED);
    lv_obj_set_style_bg_color(b, C(T()->accent), LV_STATE_HOVERED);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
}

static void exit_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    beleleu_request_exit();
}

static void reboot_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    run_cmd("sync; reboot &");
}

static void poweroff_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    run_cmd("sync; poweroff &");
}

/* -- conteudo de cada aplicativo -- */

static void app_terminal(lv_obj_t * body)
{
    text_block(body, "O console de texto do beleleuOS fica por baixo desta interface.", false);
    text_block(body, "Atalho a qualquer momento: Ctrl + Alt + Backspace.", true);
    lv_obj_t * b = button(body, S(8), exit_cb, NULL);
    primary_btn_style(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, S(34));
    lv_obj_set_style_pad_hor(b, S(16), 0);
    lv_obj_t * l = label(b, "Abrir o terminal", U.f_base, T()->on_accent);
    lv_obj_center(l);
}

static void app_files(lv_obj_t * body)
{
    const char * dir = getenv("BELELEU_FILES_DIR");
    if(!dir || !*dir) dir = "/home";
    char hdr[300];
    snprintf(hdr, sizeof hdr, "%s", dir);
    label(body, hdr, U.f_small, T()->dim);

    DIR * d = opendir(dir);
    if(!d) {
        text_block(body, "Nao foi possivel abrir a pasta.", true);
        return;
    }
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    struct dirent * e;
    int n = 0;
    while((e = readdir(d)) && n < 200) {
        if(e->d_name[0] == '.') continue;
        char path[600];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        bool is_dir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        lv_obj_t * r = row(body, S(10));
        label(r, is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE, U.f_base, is_dir ? T()->accent : T()->dim);
        label(r, e->d_name, U.f_base, T()->text);
        n++;
    }
    closedir(d);
    if(n == 0) text_block(body, "Pasta vazia.", true);
}

static void app_network(lv_obj_t * body)
{
    DIR * d = opendir("/sys/class/net");
    int n = 0;
    if(d) {
        struct dirent * e;
        while((e = readdir(d))) {
            if(e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue;
            char path[300], state[32], mac[40];
            snprintf(path, sizeof path, "/sys/class/net/%s/operstate", e->d_name);
            read_line(path, state, sizeof state, "?");
            snprintf(path, sizeof path, "/sys/class/net/%s/address", e->d_name);
            read_line(path, mac, sizeof mac, "");
            bool up = !strcmp(state, "up");

            lv_obj_t * r = row(body, S(10));
            lv_obj_t * dot = box(r);
            lv_obj_set_size(dot, S(8), S(8));
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, C(up ? T()->accent : T()->dim), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            label(r, e->d_name, U.f_base, T()->text);
            label(r, up ? "conectada" : "desconectada", U.f_base, T()->dim);
            label(body, mac, U.f_small, T()->dim);
            n++;
        }
        closedir(d);
    }
    if(n == 0) text_block(body, "Nenhuma interface de rede encontrada.", true);
}

static void theme_cb(lv_event_t * e);
static void pin_cb(lv_event_t * e);

static void theme_pills(lv_obj_t * parent)
{
    lv_obj_t * r = row(parent, S(6));
    for(int i = 0; i < N_THEMES; i++)
        pill(r, THEMES[i].name, i == U.theme, theme_cb, (void *)(intptr_t)i);
}

static void app_settings(lv_obj_t * body)
{
    label(body, "Tema", U.f_small, T()->dim);
    theme_pills(body);
    lv_obj_t * gap = box(body);
    lv_obj_set_size(gap, 1, S(4));
    label(body, "Dock", U.f_small, T()->dim);
    for(int i = 0; i < N_APPS; i++) {
        lv_obj_t * r = row(body, S(10));
        lv_obj_t * name = label(r, APPS[i].name, U.f_base, T()->text);
        lv_obj_set_flex_grow(name, 1);
        pill(r, U.pin[i] ? "Na dock" : "Fixar", U.pin[i], pin_cb, (void *)(intptr_t)i);
    }
}

static void app_about(lv_obj_t * body)
{
    char kernel[64], mem[64], line[128];
    read_line("/proc/sys/kernel/osrelease", kernel, sizeof kernel, "?");
    read_line("/proc/meminfo", mem, sizeof mem, "");
    long kb = 0;
    sscanf(mem, "MemTotal: %ld", &kb);

    label(body, "beleleuOS", U.f_title, T()->text);
    snprintf(line, sizeof line, "Kernel Linux %s", kernel);
    text_block(body, line, true);
    text_block(body, "Interface LVGL 9.2.2", true);
    snprintf(line, sizeof line, "Tela %" LV_PRId32 " x %" LV_PRId32, U.w, U.h);
    text_block(body, line, true);
    if(kb > 0) {
        snprintf(line, sizeof line, "RAM %ld MB", kb / 1024);
        text_block(body, line, true);
    }
    text_block(body, "Uma distro Linux independente, feita do zero.", false);
}

static void open_app(int i)
{
    close_menu();
    if(U.win[i]) {
        focus_window(U.win[i]);
        return;
    }
    int32_t ww = S(500), wh = S(340);
    int32_t x = (U.w - ww) / 2 - S(120) + U.cascade * S(28);
    int32_t y = (U.h - wh) / 2 - S(60) + U.cascade * S(28);
    U.cascade = (U.cascade + 1) % 6;

    lv_obj_t * win = box(U.desk);
    U.win[i] = win;
    lv_obj_set_size(win, ww, wh);
    lv_obj_set_pos(win, x, y);
    glass(win, S(12));
    lv_obj_set_style_bg_color(win, C(T()->window), 0);
    lv_obj_set_style_bg_opa(win, LV_OPA_COVER, 0);   /* solida: nada vaza e o LVGL pula o que fica coberto */
    lv_obj_add_flag(win, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(win, win_press_cb, LV_EVENT_PRESSED, win);

    /* barra de titulo: arrasta a janela */
    lv_obj_t * title = box(win);
    lv_obj_set_size(title, lv_pct(100), S(38));
    lv_obj_add_flag(title, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(title, win_drag_cb, LV_EVENT_PRESSING, win);
    lv_obj_add_event_cb(title, win_press_cb, LV_EVENT_PRESSED, win);
    lv_obj_t * ic = label(title, APPS[i].icon, U.f_base, T()->accent);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, S(14), 0);
    lv_obj_t * tl = label(title, APPS[i].name, U.f_base, T()->text);
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, S(38), 0);

    lv_obj_t * x_btn = button(title, S(6), win_close_cb, (void *)(intptr_t)i);
    lv_obj_set_size(x_btn, S(28), S(24));
    lv_obj_align(x_btn, LV_ALIGN_RIGHT_MID, -S(8), 0);
    lv_obj_set_style_bg_color(x_btn, C(0xD9454B), LV_STATE_HOVERED);
    lv_obj_set_style_bg_color(x_btn, C(0xB53338), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(x_btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t * xl = label(x_btn, LV_SYMBOL_CLOSE, U.f_small, T()->dim);
    lv_obj_center(xl);

    lv_obj_t * line = separator(win);
    lv_obj_set_pos(line, 0, S(38));

    lv_obj_t * body = column(win, S(10));
    lv_obj_set_size(body, lv_pct(100), wh - S(39));
    lv_obj_set_pos(body, 0, S(39));
    lv_obj_set_style_pad_all(body, S(18), 0);

    if(!strcmp(APPS[i].id, "terminal")) app_terminal(body);
    else if(!strcmp(APPS[i].id, "arquivos")) app_files(body);
    else if(!strcmp(APPS[i].id, "rede")) app_network(body);
    else if(!strcmp(APPS[i].id, "ajustes")) app_settings(body);
    else app_about(body);
    bubble_presses(body);   /* clique em qualquer parte traz a janela para frente */

    update_dock_indicators();
}

/* -------------------------------------------------------------- dock */

static void dock_click_cb(lv_event_t * e)
{
    open_app((int)(intptr_t)lv_event_get_user_data(e));
}

static void build_dock_items(void)
{
    lv_obj_clean(U.dock);
    for(int i = 0; i < N_APPS; i++) U.dock_ind[i] = NULL;

    int pinned = 0;
    for(int i = 0; i < N_APPS; i++) {
        if(!U.pin[i]) continue;
        pinned++;
        lv_obj_t * b = button(U.dock, S(10), dock_click_cb, (void *)(intptr_t)i);
        lv_obj_set_size(b, S(48), S(44));
        lv_obj_t * ic = label(b, APPS[i].icon, U.f_icon, T()->text);
        lv_obj_align(ic, LV_ALIGN_CENTER, 0, -S(2));
        lv_obj_t * ind = box(b);
        lv_obj_set_size(ind, S(14), S(3));
        lv_obj_set_style_radius(ind, S(2), 0);
        lv_obj_set_style_bg_color(ind, C(T()->accent), 0);
        lv_obj_set_style_bg_opa(ind, LV_OPA_COVER, 0);
        lv_obj_align(ind, LV_ALIGN_BOTTOM_MID, 0, -S(2));
        U.dock_ind[i] = ind;
    }
    if(!pinned) label(U.dock, "Fixe aplicativos pelo menu beleleuOS", U.f_small, T()->dim);
    update_dock_indicators();
}

/* -------------------------------------------------------------- menu */

static void close_menu(void)
{
    if(U.menu) lv_obj_delete_async(U.menu);
    if(U.catcher) lv_obj_delete_async(U.catcher);
    U.menu = U.catcher = NULL;
    if(U.start) lv_obj_remove_state(U.start, LV_STATE_CHECKED);
}

static void catcher_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    close_menu();
}

static void menu_app_cb(lv_event_t * e)
{
    open_app((int)(intptr_t)lv_event_get_user_data(e));
}

static void pin_cb(lv_event_t * e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    U.pin[i] = !U.pin[i];
    save_settings();
    build_dock_items();

    /* atualiza a pilula clicada sem reconstruir o menu inteiro */
    lv_obj_t * b = lv_event_get_current_target(e);
    lv_obj_t * l = lv_obj_get_child(b, 0);
    lv_label_set_text(l, U.pin[i] ? "Na dock" : "Fixar");
    lv_obj_set_style_text_color(l, C(U.pin[i] ? T()->on_accent : T()->text), 0);
    lv_obj_set_style_border_color(b, C(U.pin[i] ? T()->accent : T()->edge), 0);
    lv_obj_set_style_bg_color(b, C(U.pin[i] ? T()->accent : T()->hover), 0);
    lv_obj_set_style_bg_opa(b, U.pin[i] ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(b, C(U.pin[i] ? T()->accent : T()->hover), LV_STATE_HOVERED);
}

static void menu_action(lv_obj_t * parent, const char * icon, const char * txt, lv_event_cb_t cb)
{
    lv_obj_t * b = button(parent, S(8), cb, NULL);
    lv_obj_set_size(b, lv_pct(100), S(34));
    lv_obj_set_style_pad_hor(b, S(10), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(12), 0);
    lv_obj_t * ic = label(b, icon, U.f_base, T()->dim);
    lv_obj_set_width(ic, S(18));
    label(b, txt, U.f_base, T()->text);
}

static void open_menu(void)
{
    U.catcher = box(U.scr);
    lv_obj_set_size(U.catcher, U.w, U.h);
    lv_obj_add_flag(U.catcher, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(U.catcher, catcher_cb, LV_EVENT_PRESSED, NULL);

    lv_obj_t * m = box(U.scr);
    U.menu = m;
    glass(m, S(12));
    lv_obj_set_style_bg_opa(m, LV_MIN(255, T()->glass_opa + 30), 0);
    lv_obj_add_flag(m, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);   /* clique dentro nao fecha */
    lv_obj_set_width(m, S(320));
    lv_obj_set_height(m, LV_SIZE_CONTENT);
    lv_obj_set_pos(m, S(6), S(36));
    lv_obj_set_style_pad_all(m, S(10), 0);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(m, S(2), 0);

    lv_obj_t * head = column(m, S(2));
    lv_obj_set_style_pad_all(head, S(6), 0);
    label(head, "beleleuOS", U.f_title, T()->text);
    label(head, "Aplicativos", U.f_small, T()->dim);

    for(int i = 0; i < N_APPS; i++) {
        lv_obj_t * r = button(m, S(8), menu_app_cb, (void *)(intptr_t)i);
        lv_obj_set_size(r, lv_pct(100), S(38));
        lv_obj_set_style_pad_hor(r, S(10), 0);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, S(12), 0);
        lv_obj_t * ic = label(r, APPS[i].icon, U.f_base, T()->accent);
        lv_obj_set_width(ic, S(18));
        lv_obj_t * nm = label(r, APPS[i].name, U.f_base, T()->text);
        lv_obj_set_flex_grow(nm, 1);
        pill(r, U.pin[i] ? "Na dock" : "Fixar", U.pin[i], pin_cb, (void *)(intptr_t)i);
    }

    separator(m);
    lv_obj_t * th = column(m, S(6));
    lv_obj_set_style_pad_all(th, S(6), 0);
    label(th, "Tema", U.f_small, T()->dim);
    theme_pills(th);
    separator(m);

    menu_action(m, LV_SYMBOL_LEFT, "Sair para o terminal", exit_cb);
    menu_action(m, LV_SYMBOL_REFRESH, "Reiniciar", reboot_cb);
    menu_action(m, LV_SYMBOL_POWER, "Desligar", poweroff_cb);

    lv_obj_add_state(U.start, LV_STATE_CHECKED);
}

static void start_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    if(U.menu) close_menu();
    else open_menu();
}

/* -------------------------------------------------------------- tela */

/* Papel de parede procedural: degrade vertical + dois brilhos suaves.
 * Calculado uma unica vez por tema em XRGB8888 (o formato da tela); depois o
 * redesenho e so copia de memoria. Dithering ordenado evita faixas. */
static int ch(uint32_t c, int sh) { return (int)((c >> sh) & 255); }

static lv_image_dsc_t * make_wallpaper(int32_t w, int32_t h, const theme_t * t)
{
    lv_image_dsc_t * d = calloc(1, sizeof *d);
    uint32_t * px = malloc((size_t)w * h * 4);
    if(!d || !px) { free(d); free(px); return NULL; }

    static const uint8_t BAYER[4][4] = { {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5} };
    /* brilho 1: canto inferior esquerdo; brilho 2: canto superior direito */
    const float g1x = w * 0.10f, g1y = h * 1.10f, g1r = w * 0.75f, a1 = 0.85f;
    const float g2x = w * 0.95f, g2y = h * -0.10f, g2r = w * 0.50f, a2 = 0.70f;

    for(int32_t y = 0; y < h; y++) {
        float fy = (float)y / (float)(h > 1 ? h - 1 : 1);
        float br = ch(t->wall_a, 16) + (ch(t->wall_b, 16) - ch(t->wall_a, 16)) * fy;
        float bg = ch(t->wall_a, 8) + (ch(t->wall_b, 8) - ch(t->wall_a, 8)) * fy;
        float bb = ch(t->wall_a, 0) + (ch(t->wall_b, 0) - ch(t->wall_a, 0)) * fy;
        float dy1 = (y - g1y) / g1r, dy2 = (y - g2y) / g2r;
        dy1 *= dy1; dy2 *= dy2;
        uint32_t * line = px + (size_t)y * w;
        for(int32_t x = 0; x < w; x++) {
            float dx1 = (x - g1x) / g1r, dx2 = (x - g2x) / g2r;
            float k1 = 1.0f - (dx1 * dx1 + dy1);
            float k2 = 1.0f - (dx2 * dx2 + dy2);
            k1 = k1 > 0 ? k1 * k1 * a1 : 0;
            k2 = k2 > 0 ? k2 * k2 * a2 : 0;
            float r = br + (ch(t->blob_a, 16) - br) * k1;
            float g = bg + (ch(t->blob_a, 8) - bg) * k1;
            float b = bb + (ch(t->blob_a, 0) - bb) * k1;
            r += (ch(t->blob_b, 16) - r) * k2;
            g += (ch(t->blob_b, 8) - g) * k2;
            b += (ch(t->blob_b, 0) - b) * k2;
            float dz = (BAYER[y & 3][x & 3] - 7.5f) / 16.0f;
            int ri = (int)(r + dz + 0.5f), gi = (int)(g + dz + 0.5f), bi = (int)(b + dz + 0.5f);
            ri = LV_CLAMP(0, ri, 255);
            gi = LV_CLAMP(0, gi, 255);
            bi = LV_CLAMP(0, bi, 255);
            line[x] = 0xFF000000u | (uint32_t)ri << 16 | (uint32_t)gi << 8 | (uint32_t)bi;
        }
    }
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_XRGB8888;
    d->header.w = (uint32_t)w;
    d->header.h = (uint32_t)h;
    d->header.stride = (uint32_t)w * 4;
    d->data_size = (uint32_t)w * h * 4;
    d->data = (const uint8_t *)px;
    return d;
}

static void wall_free_cb(lv_event_t * e)
{
    lv_image_dsc_t * d = lv_event_get_user_data(e);
    lv_image_cache_drop(d);
    free((void *)d->data);
    free(d);
}

static void build_screen(void)
{
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    U.scr = scr;
    U.menu = U.catcher = NULL;
    for(int i = 0; i < N_APPS; i++) U.win[i] = NULL;

    /* fundo: imagem gerada uma vez (ver make_wallpaper); depois e so copia */
    lv_obj_set_style_bg_color(scr, C(T()->wall_a), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_t * wall = lv_image_create(scr);
    lv_obj_remove_flag(wall, LV_OBJ_FLAG_CLICKABLE);
    lv_image_dsc_t * dsc = make_wallpaper(U.w, U.h, T());
    if(dsc) {
        lv_image_set_src(wall, dsc);
        lv_obj_add_event_cb(wall, wall_free_cb, LV_EVENT_DELETE, dsc);
    }

    /* camada das janelas (abaixo da barra e da dock) */
    U.desk = box(scr);
    lv_obj_set_size(U.desk, U.w, U.h);

    /* barra superior */
    U.bar = box(scr);
    lv_obj_set_size(U.bar, U.w, S(30));
    glass(U.bar, 0);
    lv_obj_set_style_border_side(U.bar, LV_BORDER_SIDE_BOTTOM, 0);

    U.start = button(U.bar, S(6), start_cb, NULL);
    lv_obj_set_size(U.start, LV_SIZE_CONTENT, S(24));
    lv_obj_set_style_pad_hor(U.start, S(10), 0);
    lv_obj_align(U.start, LV_ALIGN_LEFT_MID, S(4), 0);
    lv_obj_t * sl = label(U.start, "beleleuOS", U.f_base, T()->text);
    lv_obj_center(sl);

    U.clock = label(U.bar, "", U.f_base, T()->text);
    lv_obj_align(U.clock, LV_ALIGN_RIGHT_MID, -S(14), 0);
    U.clock_txt[0] = 0;
    clock_tick(NULL);

    /* dock: larga, embaixo, icones centralizados */
    U.dock = box(scr);
    lv_obj_set_size(U.dock, U.w - 2 * S(12), S(56));
    lv_obj_align(U.dock, LV_ALIGN_BOTTOM_MID, 0, -S(10));
    glass(U.dock, S(14));
    lv_obj_set_flex_flow(U.dock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(U.dock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(U.dock, S(6), 0);
    build_dock_items();
}

static void apply_theme(int t)
{
    if(t == U.theme) return;
    bool was_open[N_APPS];
    for(int i = 0; i < N_APPS; i++) was_open[i] = U.win[i] != NULL;

    U.theme = t;
    save_settings();
    lv_obj_t * old = U.scr;
    build_screen();
    lv_screen_load(U.scr);
    lv_obj_delete_async(old);
    U.cascade = 0;
    for(int i = 0; i < N_APPS; i++)
        if(was_open[i]) open_app(i);
}

static void theme_cb(lv_event_t * e)
{
    apply_theme((int)(intptr_t)lv_event_get_user_data(e));
}

void beleleu_desktop_init(void)
{
    lv_display_t * d = lv_display_get_default();
    U.w = lv_display_get_horizontal_resolution(d);
    U.h = lv_display_get_vertical_resolution(d);

    bool big = U.w >= 1700;
    U.f_small = big ? &lv_font_montserrat_16 : &lv_font_montserrat_12;
    U.f_base  = big ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
    U.f_title = big ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    U.f_icon  = big ? &lv_font_montserrat_28 : &lv_font_montserrat_20;

    load_settings();
    build_screen();
    lv_screen_load(U.scr);
    lv_timer_create(clock_tick, 2000, NULL);
}
