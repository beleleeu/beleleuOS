/*
 * ui.h - nucleo da interface do beleleuOS (compartilhado por todos os modulos)
 *
 *  ui.c      tema, preferencias (persistentes), modos de desempenho, fontes, helpers
 *  wm.c      janelas: mover, redimensionar, minimizar, maximizar, foco, Alt+Tab
 *  shell.c   barra superior, menu, dock, area de trabalho, notificacoes
 *  login.c   tela de entrada (opcional; login automatico por padrao)
 *  dialog.c  menus de contexto, caixas de texto/confirmacao
 *  app_*.c   aplicativos
 */
#ifndef BELELEU_UI_H
#define BELELEU_UI_H

#include "lvgl.h"
#include "icons.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* ------------------------------------------------------------- tema */

typedef struct {
    const char * id;
    const char * name;
    uint32_t wall_a, wall_b;    /* degrade do papel de parede */
    uint32_t glow_a, glow_b;    /* brilhos suaves do papel de parede */
    uint32_t glass;             /* barras, dock, menus */
    lv_opa_t glass_opa;
    uint32_t window, window_alt;/* fundo das janelas / campos */
    uint32_t edge;              /* bordas de 1 px */
    uint32_t text, dim;
    uint32_t accent, on_accent; /* destaque padrao do tema */
    uint32_t hover, sep;
    uint32_t danger;
} theme_t;

enum { PERF_ULTRA, PERF_BALANCED, PERF_PRETTY, PERF_N };
enum { WALL_GRADIENT, WALL_SOLID, WALL_IMAGE };
/* vidro: desligado | so desfoque (fosco, discreto) | completo (liquido: cores
 * mais vivas, brilho no alto, reflexo e borda clara) */
enum { LIQUID_OFF, LIQUID_BLUR, LIQUID_FULL };

#define MAX_APPS 32

typedef struct {
    int theme;
    int accent;              /* -1 = do tema, senao indice em ui_accents */
    int wallpaper;           /* WALL_* */
    char wall_path[256];
    int icon_size;           /* 0 pequeno, 1 medio, 2 grande */
    int dock_size;           /* 0 pequeno, 1 medio, 2 grande */
    bool dock_autohide;
    int dock_mag;            /* ampliacao ao passar o mouse: 0 nao, 1 sutil, 2 forte */
    int glass_opa;           /* opacidade do vidro em % (40..100) */
    int liquid;              /* LIQUID_*: vidro com o fundo desfocado atras */
    int anim_speed;         /* 0 desligada, 1 rapida, 2 normal, 3 lenta */
    int scale;               /* 100, 125, 150 */
    int perf;                /* PERF_* */
    bool perf_chosen;        /* usuario escolheu (senao segue a sugestao) */
    char mode[32];           /* resolucao pedida "1280x720" ou "" (automatica) */
    int keymap;              /* 0 us, 1 br-abnt2 */
    bool autologin;
    char autologin_user[32];
    char pins[MAX_APPS][16]; /* ids dos apps na dock, na ordem */
    int n_pins;
    /* barra de menus: relogio */
    bool clock_24h, clock_weekday, clock_date, clock_seconds;
    int title_dbl;           /* clique duplo no titulo: 0 maximiza, 1 minimiza, 2 nada */
    bool dnd;                /* nao perturbe: notificacoes vao so para a central */
    bool spot_files;         /* Spotlight procura arquivos da pasta pessoal */
} prefs_t;

typedef struct {
    int cpus;
    long ram_mb;
    char cpu_model[96];
    char gpu[64];            /* driver DRM */
    int suggested;           /* PERF_* sugerido pela deteccao */
} hw_t;

/* ---------------------------------------------------------- aplicativos */

typedef struct ui_win ui_win_t;

typedef struct {
    const char * id;
    const char * name;
    const char * icon;
    void (*build)(ui_win_t * w, const char * arg);  /* monta o conteudo */
    int32_t w, h;            /* tamanho inicial (escala 1366) */
    bool multi;              /* varias janelas */
    bool in_menu;
    uint32_t c1, c2;         /* degrade do icone (de cima para baixo) */
    /* apps externos (Firefox, Discord...): build == NULL */
    const char * exec;       /* comando para abrir; NULL = so janela vista (nao da para abrir) */
    const char * wl_ids;     /* app_id das janelas Wayland, separados por '|' */
} app_t;

extern app_t ui_apps[];      /* internos + externos instalados (ui_apps_init) */
extern int ui_n_apps;
void ui_apps_init(void);     /* apps_ext.c: monta a lista (chamada por prefs_load) */
bool ui_apps_rescan(void);           /* acha apps recem-instalados; true = entrou algum */
/* icone/cores de um app do catalogo, instalado ou nao (para a Loja) */
bool ui_ext_catalog(const char * id, const char ** name, const char ** icon, uint32_t * c1, uint32_t * c2);
int ui_app_index(const char * id);
void ui_open_app(const char * id, const char * arg);   /* abre ou traz para frente */

/* ---- apps externos (apps_ext.c) ----
 * As janelas deles vem do compositor (labwc) pelo protocolo
 * wlr-foreign-toplevel; sem ele (DRM puro) so da para abrir. */
static inline bool ui_app_external(int app) { return app >= 0 && app < ui_n_apps && !ui_apps[app].build; }
int ui_ext_windows(int app);           /* quantas janelas abertas */
bool ui_ext_active(int app);           /* alguma em foco */
bool ui_ext_all_minimized(int app);
void ui_ext_launch(int app);
void ui_ext_click(int app, bool toggle); /* foca (toggle: ou minimiza se em foco) ou abre */
void ui_ext_close(int app);            /* pede para fechar todas as janelas */
const char * ui_ext_active_name(void); /* nome do app externo em foco ou NULL */
void ui_ext_minimize_others(int keep); /* "Ocultar os outros" */
void ui_ext_show_all(void);            /* "Mostrar todos" */

/* chamadas pelo backend Wayland (wl.c) */
typedef struct {
    void (*activate)(void * h);
    void (*minimize)(void * h);
    void (*close)(void * h);
} ui_xw_ops_t;
void ui_xw_set_ops(const ui_xw_ops_t * ops);
void ui_xw_update(void * h, const char * app_id, const char * title, bool active, bool minimized);
void ui_xw_closed(void * h);

/* ------------------------------------------------------- estado global */

typedef struct {
    int32_t w, h;            /* tela */
    prefs_t p;
    hw_t hw;

    const lv_font_t * f_small, * f_base, * f_big, * f_title, * f_huge;
    const lv_font_t * f_semi;      /* base em semibold */
    const lv_font_t * f_icon, * f_icon_big;   /* dock / area de trabalho */
    const lv_font_t * f_mono;

    lv_obj_t * scr;
    lv_obj_t * wall;         /* papel de parede */
    lv_obj_t * desk;         /* icones da area de trabalho */
    lv_obj_t * wins;         /* camada das janelas */
    lv_obj_t * overlay;      /* menus, popovers, dialogos (acima de tudo) */

    lv_indev_t * pointer;
    lv_indev_t * keypad;

    char user[32];           /* usuario logado */
    int uid, gid;
    char home[128];

    /* lista de modos da placa (preenchida por main.c) */
    char modes[24][16];
    int n_modes;

    /* rodando dentro do labwc (Debian): sem DRM proprio, o usuario ja
     * entrou pelo sistema e "Encerrar sessao" fecha o labwc */
    bool wayland;
} ui_t;

extern ui_t U;
extern uint32_t UI_EVENT_CONTEXT;   /* clique direito: param = lv_point_t* */

/* ------------------------------------------------------------ helpers */

const theme_t * T(void);
extern const int ui_n_themes;
const theme_t * ui_theme_at(int i);
extern const uint32_t ui_accents[];
extern const char * const ui_accent_names[];
extern const int ui_n_accents;
void ui_styles_apply(void);              /* (re)aplica tema/destaque/modo nos estilos */
void ui_root_style(lv_obj_t * scr);
lv_style_t * ui_st_dim(void);
lv_style_t * ui_st_accent(void);
lv_style_t * ui_st_sel(void);
lv_style_t * ui_st_field(void);
lv_style_t * ui_st_panel(void);
lv_style_t * ui_st_glass(void);
lv_style_t * ui_st_scroll(void);
const lv_font_t * ui_font_reg(int32_t px);
const lv_font_t * ui_font_icon(int32_t px);
uint32_t ui_accent(void);
uint32_t ui_on_accent(void);
int32_t S(int32_t v);                     /* escala de tamanhos */
uint32_t ui_anim_ms(uint32_t base);       /* 0 se animacao desligada */
bool ui_glass_on(void);                   /* transparencia (modo != ultra) */
bool ui_shadow_on(void);
/* vidro liquido (liquid.c): papel de parede desfocado e pre-calculado uma vez,
 * desenhado atras de barra, dock, menus e janelas. So a imagem do fundo e
 * desfocada (nao as janelas de tras): custa uma copia de pixels por quadro. */
bool ui_liquid_on(void);
void ui_liquid_update(const lv_image_dsc_t * wall); /* chamado ao trocar o fundo */
void ui_liquid_attach(lv_obj_t * o, bool panel);

#define C(hex) lv_color_hex(hex)
#define NO_HOVER LV_OBJ_FLAG_USER_1        /* clicavel sem mao no cursor */
#define TEXT_CURSOR LV_OBJ_FLAG_USER_2     /* (reservado) */

lv_obj_t * ui_box(lv_obj_t * parent);
/* icone de app: quadrado arredondado com degrade e o simbolo em branco */
lv_obj_t * ui_app_tile(lv_obj_t * parent, int app, int32_t size);
lv_obj_t * ui_icon_tile(lv_obj_t * parent, const char * icon, uint32_t c1, uint32_t c2, int32_t size);
void ui_glass(lv_obj_t * o, int32_t radius);
void ui_panel(lv_obj_t * o, int32_t radius);       /* fundo de janela */
enum { TX_NORMAL, TX_DIM, TX_ACCENT, TX_DANGER };
lv_obj_t * ui_label(lv_obj_t * parent, const char * txt, const lv_font_t * f, int role);
lv_obj_t * ui_text(lv_obj_t * parent, const char * txt, bool dim);   /* paragrafo */
lv_obj_t * ui_button(lv_obj_t * parent, int32_t radius, lv_event_cb_t cb, void * user);
lv_obj_t * ui_btn_text(lv_obj_t * parent, const char * icon, const char * txt, bool primary,
                       lv_event_cb_t cb, void * user);
lv_obj_t * ui_icon_btn(lv_obj_t * parent, const char * icon, lv_event_cb_t cb, void * user);
lv_obj_t * ui_pill(lv_obj_t * parent, const char * txt, bool active, lv_event_cb_t cb, void * user);
void ui_pill_set(lv_obj_t * pill, bool active);
lv_obj_t * ui_sep(lv_obj_t * parent);
lv_obj_t * ui_col(lv_obj_t * parent, int32_t gap);
lv_obj_t * ui_row(lv_obj_t * parent, int32_t gap);
lv_obj_t * ui_spacer(lv_obj_t * parent);           /* flex_grow 1 */
lv_obj_t * ui_textarea(lv_obj_t * parent, bool one_line);
lv_obj_t * ui_switch(lv_obj_t * parent, bool on, lv_event_cb_t cb, void * user);
void ui_focus_style(lv_obj_t * o);
void ui_scroll_style(lv_obj_t * o);
void ui_add_to_group(lv_obj_t * o);    /* grupo de teclado da janela atual */
void ui_set_group(lv_group_t * g);     /* para onde vao os novos objetos */
lv_group_t * ui_get_group(void);

/* --------------------------------------------------------- preferencias */

const char * ui_conf_dir(void);
void prefs_load(void);
void prefs_save(void);
void hw_detect(void);
void ui_fonts_pick(void);
bool ui_is_pinned(const char * id);
void ui_toggle_pin(const char * id);

/* ------------------------------------------------------------ utilidades */

void read_line(const char * path, char * out, size_t n, const char * fallback);
long read_long(const char * path, long fallback);
int run_argv(char * const argv[], bool wait);   /* fork+exec, sem shell */
void human_size(unsigned long long b, char * out, size_t n);
const char * path_base(const char * p);
bool is_image_name(const char * name);
bool is_text_name(const char * name);
void open_path(const char * path);   /* abre com o app certo */

/* ------------------------------------------------------------ dialogos */

typedef void (*ui_text_cb_t)(const char * text, void * user);
typedef void (*ui_void_cb_t)(void * user);

typedef struct { const char * icon; const char * text; ui_void_cb_t cb; void * user; bool danger; } menu_item_t;
void ui_context_menu(int32_t x, int32_t y, const menu_item_t * items, int n);
void ui_popover_close(void);
lv_obj_t * ui_popover(int32_t x, int32_t y, int32_t w);   /* caixa de vidro no overlay */
bool ui_popover_open(void);
void ui_prompt(const char * title, const char * initial, const char * ok, ui_text_cb_t cb, void * user);
void ui_prompt_password(const char * title, const char * ok, ui_text_cb_t cb, void * user);
void ui_confirm(const char * title, const char * text, const char * ok, ui_void_cb_t cb, void * user);
void ui_notify(const char * icon, const char * title, const char * text);
void ui_popover_fit(void);                 /* mantem o popover dentro da tela */
void ui_popover_on_close(ui_void_cb_t cb);
lv_obj_t * ui_menu_row(lv_obj_t * parent, const char * icon, const char * text, lv_event_cb_t cb, void * user);
bool ui_dialog_open(void);
void ui_dialog_cancel(void);
int ui_notif_count(void);
void ui_notif_get(int i, const char ** icon, const char ** title, const char ** text, const char ** when);
void ui_notif_clear(void);
void ui_toasts_reset(void);
bool ui_double_click(lv_obj_t * obj);

/* -------------------------------------------------------------- janelas */

struct ui_win {
    lv_obj_t * obj;
    lv_obj_t * title_lbl;
    lv_obj_t * body;          /* area do app */
    lv_obj_t * btn_max;
    lv_group_t * group;       /* navegacao por teclado da janela */
    int app;
    bool minimized, maximized;
    lv_area_t saved;          /* geometria antes de maximizar */
    void * data;              /* estado do app */
    void (*on_close)(ui_win_t * w);
    bool (*can_close)(ui_win_t * w);   /* botao X: false = o app pergunta antes */
    bool (*on_key)(ui_win_t * w, uint32_t key, const char * utf8, int mods); /* teclado cru */
    void (*on_resize)(ui_win_t * w);
    lv_obj_t * key_target;    /* recebe o foco do teclado */
};

ui_win_t * wm_open(int app, const char * title);
void wm_close(ui_win_t * w);
bool wm_request_close(ui_win_t * w);   /* respeita can_close */
void wm_focus(ui_win_t * w);
void wm_minimize(ui_win_t * w);
void wm_toggle_max(ui_win_t * w);
void wm_set_title(ui_win_t * w, const char * title);
ui_win_t * wm_active(void);
ui_win_t * wm_find_app(int app);     /* janela mais recente do app */
int wm_count_app(int app);
void wm_cycle(void);                 /* Alt+Tab */
void wm_close_all(void);
void wm_relayout(void);              /* apos mudar o tamanho da dock */
int wm_list(ui_win_t ** out, int max);
void wm_pointer_down(lv_obj_t * target);   /* clique em qualquer lugar foca a janela */
void wm_keyboard_restore(void);            /* devolve o teclado a janela ativa */

/* ---------------------------------------------------------------- shell */

void shell_build(void);              /* (re)constroi a tela com o tema atual */
void shell_rebuild(void);            /* reaplica tema mantendo apps abertos */
void shell_dock_refresh(void);
void shell_desktop_refresh(void);
void shell_toggle_menu(void);
void shell_pointer_moved(int32_t x, int32_t y);   /* auto-ocultar a dock */
int32_t shell_top_h(void);
void control_center_open(void);      /* control.c */
void spotlight_toggle(void);         /* spotlight.c: busca (Ctrl+Espaco) */
bool spotlight_open(void);
void shell_launchpad_toggle(void);   /* grade de apps em tela cheia */
void shell_shortcuts_help(void);     /* janela "Atalhos de teclado" */
void shell_clock_changed(void);      /* formato do relogio mudou */
int32_t shell_bottom_reserved(void);
void labwc_sync_margins(void);       /* Wayland: <margin> do labwc = barra + dock */
void shell_exit_session(void);       /* volta para a tela de entrada */
void shell_wall_changed(void);
void shell_set_keyboard_desktop(void);
void shell_notif_changed(void);
bool shell_desk_key(uint32_t key, int linux_code);

/* ---------------------------------------------------------------- login */

void login_show(void);
void session_start(const char * user);

/* -------------------------------------------------------------- teclado */

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_SUPER = 8 };
/* chamado por input.c antes de mandar a tecla ao LVGL; true = consumida */
bool ui_key_hook(uint32_t lv_key, const char * utf8, int mods, int linux_code);

/* entrada (input.c) */
void input_init(void);
int input_fds(int * fds, int max);
void input_process(void);
/* Wayland (wl.c): teclado/mouse chegam do compositor em vez do /dev/input */
void input_use_wayland(void);                 /* antes de input_init */
void input_feed_key(int code, int value);     /* codigo evdev; 1 aperta, 2 repete, 0 solta */
void input_feed_motion(int32_t x, int32_t y);
void input_feed_button(int code, bool down);  /* BTN_LEFT / BTN_RIGHT */
void input_feed_wheel(int steps);             /* + = rolar para cima */
void input_feed_leave(bool keyboard);         /* perdeu o foco: solta o que estava apertado */
void input_set_keymap(int km);
int input_mods(void);                      /* MOD_* pressionados agora */
int input_last_code(void);                 /* codigo linux da ultima tecla (F1, PgUp...) */

/* aplicativos */
void app_files(ui_win_t * w, const char * arg);
void app_settings(ui_win_t * w, const char * arg);
void app_terminal(ui_win_t * w, const char * arg);
void app_monitor(ui_win_t * w, const char * arg);
void app_tasks(ui_win_t * w, const char * arg);
void app_calc(ui_win_t * w, const char * arg);
void app_notes(ui_win_t * w, const char * arg);
void app_viewer(ui_win_t * w, const char * arg);
void app_about(ui_win_t * w, const char * arg);
void app_store(ui_win_t * w, const char * arg);
void app_install(ui_win_t * w, const char * arg);

/* terminal: descritores para o loop principal */
int term_fds(int * fds, int max);
void term_poll(void);

void beleleu_request_exit(void);
void beleleu_request_restart(void);  /* reinicia a GUI (mudanca de resolucao) */

#endif
