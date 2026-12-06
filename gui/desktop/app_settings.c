/*
 * app_settings.c - Ajustes
 *
 * Secoes: Aparencia, Area de trabalho e dock, Desempenho, Tela, Teclado,
 * Sessao. Toda mudanca vale na hora e e gravada em /etc/beleleu/ui.conf
 * (persistencia em /data quando houver disco). Trocar a resolucao reinicia so
 * a interface grafica.
 */
#include "ui.h"
#include "fileops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SEC_LOOK, SEC_DESK, SEC_WIN, SEC_CLOCK, SEC_NOTIF, SEC_SEARCH, SEC_SCREEN, SEC_PERF, SEC_KEYS,
       SEC_SESSION, SEC_N };
static const char * const SEC_NAME[SEC_N] = { "Aparência", "Mesa e Dock", "Janelas", "Data e hora",
                                              "Notificações", "Busca", "Telas", "Desempenho", "Teclado",
                                              "Usuário e sessão" };
static const char * const SEC_ARG[SEC_N] = { "aparencia", "dock", "janelas", "relogio", "notificacoes",
                                             "busca", "tela", "desempenho", "teclado", "sessao" };
static const char * const SEC_ICON[SEC_N] = { IC_PALETTE, IC_DESKTOP, IC_WIN_RESTORE, IC_CLOCK, IC_BELL,
                                              IC_SEARCH, IC_SUN, IC_GAUGE, IC_KEYBOARD, IC_USER };
/* cores dos icones da barra lateral (degrade de cima para baixo) */
static const uint32_t SEC_C1[SEC_N] = { 0xA78BFA, 0x60708A, 0x38BDF8, 0x9CA3AF, 0xFB7185,
                                        0x818CF8, 0x60A5FA, 0x4ADE80, 0xA1A1AA, 0x93C5FD };
static const uint32_t SEC_C2[SEC_N] = { 0x7C3AED, 0x334155, 0x0284C7, 0x4B5563, 0xE11D48,
                                        0x4F46E5, 0x2563EB, 0x16A34A, 0x52525B, 0x3B82F6 };

typedef struct {
    ui_win_t * w;
    int sec;
    lv_obj_t * nav[SEC_N];
    lv_obj_t * nav_lbl[SEC_N];
    lv_obj_t * content;
    lv_obj_t * wall_ta;
    char pending_mode[32];
} set_t;

static void show_section(set_t * s, int sec);

/* reconstrucao adiada: o botao clicado nao pode sumir dentro do proprio evento */
static void later_cb(void * u) { set_t * s = u; show_section(s, s->sec); }
static void refresh(set_t * s, int sec) { s->sec = sec; lv_async_call_cancel(later_cb, s); lv_async_call(later_cb, s); }

/* ------------------------------------------------------------- helpers */

static set_t * S_of(lv_event_t * e) { return lv_event_get_user_data(e); }

static lv_obj_t * heading(lv_obj_t * p, const char * t)
{
    lv_obj_t * l = ui_label(p, t, U.f_title, TX_NORMAL);
    lv_obj_set_style_pad_top(l, S(4), 0);
    return l;
}

/* grupo no estilo "Ajustes do Sistema": titulo pequeno e um cartao arredondado */
static lv_obj_t * group_box(lv_obj_t * p, const char * title, const char * hint)
{
    lv_obj_t * t = ui_label(p, title, U.f_semi, TX_NORMAL);
    lv_obj_set_style_pad_top(t, S(8), 0);
    lv_obj_set_style_pad_left(t, S(4), 0);
    lv_obj_t * c = ui_col(p, S(10));
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, C(T()->window_alt), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, C(T()->edge), 0);
    lv_obj_set_style_radius(c, S(10), 0);
    lv_obj_set_style_pad_all(c, S(12), 0);
    if(hint) ui_text(c, hint, true);
    return c;
}

/* linha fina entre itens de um mesmo cartao */
static void card_sep(lv_obj_t * g)
{
    lv_obj_t * l = ui_box(g);
    lv_obj_set_size(l, lv_pct(100), 1);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(l, C(T()->sep), 0);
}

/* fileira de pilulas: cada uma guarda seu valor em user_data */
typedef void (*pick_fn)(set_t * s, int v);
typedef struct { set_t * s; pick_fn fn; int v; lv_obj_t * row; } pick_t;

static void pick_cb(lv_event_t * e)
{
    pick_t * p = lv_event_get_user_data(e);
    uint32_t n = lv_obj_get_child_count(p->row);
    for(uint32_t i = 0; i < n; i++) ui_pill_set(lv_obj_get_child(p->row, (int32_t)i), false);
    ui_pill_set(lv_event_get_current_target(e), true);
    p->fn(p->s, p->v);
}

static void pick_free_cb(lv_event_t * e) { free(lv_event_get_user_data(e)); }

static lv_obj_t * pills(lv_obj_t * parent, set_t * s, const char * const * names, const int * values, int n,
                        int current, pick_fn fn)
{
    /* ate 4 opcoes: controle segmentado (trilho cinza com a opcao escolhida
     * em relevo, como no Mac); mais que isso: pilulas que quebram linha */
    bool seg = n <= 4;
    bool light = U.p.theme == 1;
    lv_obj_t * row = ui_row(parent, seg ? 0 : S(6));
    if(seg) {
        lv_obj_set_width(row, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(row, C(light ? 0xE3E3E8 : U.p.theme == 2 ? T()->hover : 0x38383D), 0);
        lv_obj_set_style_radius(row, S(8), 0);
        lv_obj_set_style_pad_all(row, S(2), 0);
        lv_obj_set_style_pad_column(row, S(2), 0);
    }
    else {
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_row(row, S(6), 0);
    }
    for(int i = 0; i < n; i++) {
        pick_t * p = malloc(sizeof *p);
        p->s = s;
        p->fn = fn;
        p->v = values ? values[i] : i;
        p->row = row;
        lv_obj_t * b = ui_pill(row, names[i], p->v == current, pick_cb, p);
        lv_obj_add_event_cb(b, pick_free_cb, LV_EVENT_DELETE, p);
        if(seg) {
            uint32_t on = light ? 0xFFFFFF : U.p.theme == 2 ? T()->edge : 0x68686F;
            lv_obj_set_style_radius(b, S(6), 0);
            lv_obj_set_height(b, S(26));
            lv_obj_set_style_pad_hor(b, S(16), 0);
            lv_obj_set_style_border_width(b, 0, 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
            lv_obj_set_style_bg_color(b, C(on), LV_STATE_HOVERED);
            lv_obj_set_style_bg_opa(b, LV_OPA_40, LV_STATE_HOVERED);
            lv_obj_set_style_bg_color(b, C(on), LV_STATE_USER_1);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_USER_1);
            lv_obj_set_style_text_color(b, C(T()->text), LV_STATE_USER_1);
            lv_obj_set_style_bg_color(b, C(on), LV_STATE_USER_1 | LV_STATE_HOVERED);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_USER_1 | LV_STATE_HOVERED);
            lv_obj_set_style_text_color(b, C(T()->text), LV_STATE_USER_1 | LV_STATE_HOVERED);
            lv_obj_set_style_shadow_width(b, S(4), LV_STATE_USER_1);
            lv_obj_set_style_shadow_offset_y(b, 1, LV_STATE_USER_1);
            lv_obj_set_style_shadow_opa(b, light ? LV_OPA_20 : LV_OPA_40, LV_STATE_USER_1);
            lv_obj_set_style_shadow_color(b, lv_color_black(), LV_STATE_USER_1);
        }
    }
    return row;
}

static void saved(void) { prefs_save(); }

static lv_obj_t * switch_row(lv_obj_t * p, const char * text, bool on, lv_event_cb_t cb, void * u)
{
    lv_obj_t * r = ui_row(p, S(10));
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t * l = ui_label(r, text, NULL, TX_NORMAL);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return ui_switch(r, on, cb, u);
}

static bool sw_on(lv_event_t * e) { return lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED); }

/* ----------------------------------------------------------- aparencia */

static void set_theme(set_t * s, int v)
{
    U.p.theme = v;
    saved();
    shell_rebuild();
    refresh(s, SEC_LOOK);
}

static void accent_cb(lv_event_t * e)
{
    set_t * s = S_of(e);
    lv_obj_t * b = lv_event_get_current_target(e);
    U.p.accent = (int)(intptr_t)lv_obj_get_user_data(b);
    saved();
    ui_styles_apply();
    shell_dock_refresh();
    refresh(s, SEC_LOOK);
}

static void set_wall(set_t * s, int v)
{
    U.p.wallpaper = v;
    if(v == WALL_IMAGE && !U.p.wall_path[0]) {
        ui_notify(IC_IMAGE, "Escolha uma imagem", "Digite o caminho ou clique numa imagem abaixo.");
    }
    saved();
    shell_wall_changed();
    refresh(s, SEC_LOOK);
}

static void wall_apply(set_t * s, const char * path)
{
    if(!fs_exists(path) || !is_image_name(path)) {
        ui_notify(IC_WARN, "Imagem não encontrada", "Use um arquivo PNG, JPG ou BMP.");
        return;
    }
    snprintf(U.p.wall_path, sizeof U.p.wall_path, "%s", path);
    U.p.wallpaper = WALL_IMAGE;
    saved();
    shell_wall_changed();
    refresh(s, SEC_LOOK);
}

static void wall_ta_cb(lv_event_t * e)
{
    set_t * s = S_of(e);
    wall_apply(s, lv_textarea_get_text(s->wall_ta));
}

static void wall_pick_cb(lv_event_t * e)
{
    wall_apply(S_of(e), lv_obj_get_user_data(lv_event_get_current_target(e)));
}

static void free_ud_cb(lv_event_t * e) { free(lv_obj_get_user_data(lv_event_get_current_target(e))); }

/* imagens encontradas nas pastas comuns (no maximo 12) */
static void wall_suggestions(set_t * s, lv_obj_t * parent)
{
    const char * dirs[3];
    char d1[FS_PATH], d2[FS_PATH];
    fs_join(d1, sizeof d1, U.home, "Imagens");
    fs_join(d2, sizeof d2, U.home, "Desktop");
    dirs[0] = "/usr/share/beleleu/wallpapers";
    dirs[1] = d1;
    dirs[2] = d2;
    lv_obj_t * row = NULL;
    int shown = 0;
    for(int d = 0; d < 3 && shown < 12; d++) {
        fs_ent_t * ents;
        int n = fs_list(dirs[d], &ents, false);
        if(n <= 0) continue;
        for(int i = 0; i < n && shown < 12; i++) {
            if(ents[i].is_dir || !is_image_name(ents[i].name)) continue;
            if(!row) {
                row = ui_col(parent, S(2));
            }
            char * full = malloc(FS_PATH);
            fs_join(full, FS_PATH, dirs[d], ents[i].name);
            lv_obj_t * b = ui_menu_row(row, IC_IMAGE, ents[i].name, wall_pick_cb, s);
            lv_obj_set_user_data(b, full);
            lv_obj_add_event_cb(b, free_ud_cb, LV_EVENT_DELETE, NULL);
            if(!strcmp(full, U.p.wall_path)) lv_obj_add_state(b, LV_STATE_CHECKED);
            shown++;
        }
        free(ents);
    }
    if(!shown) ui_text(parent, "Nenhuma imagem em ~/Imagens ou ~/Desktop. Copie uma para lá ou digite o caminho.", true);
}

static void set_liquid(set_t * s, int v)
{
    U.p.liquid = v;
    saved();
    shell_rebuild();
    refresh(s, SEC_LOOK);
}

static void set_glass_opa(set_t * s, int v)
{
    U.p.glass_opa = v;
    saved();
    shell_rebuild();
    refresh(s, SEC_LOOK);
}

static void build_look(set_t * s, lv_obj_t * c)
{
    heading(c, "Aparência");

    lv_obj_t * g = group_box(c, "Tema", NULL);
    const char * names[8];
    for(int i = 0; i < ui_n_themes && i < 8; i++) names[i] = ui_theme_at(i)->name;
    pills(g, s, names, NULL, ui_n_themes, U.p.theme, set_theme);

    g = group_box(c, "Cor de destaque", NULL);
    lv_obj_t * row = ui_row(g, S(8));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(row, S(8), 0);
    for(int i = -1; i < ui_n_accents; i++) {
        lv_obj_t * b = ui_button(row, LV_RADIUS_CIRCLE, accent_cb, s);
        lv_obj_set_size(b, S(26), S(26));
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        uint32_t col = i < 0 ? T()->accent : ui_accents[i];
        lv_obj_set_style_bg_color(b, C(col), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, C(col), LV_STATE_HOVERED);
        lv_obj_set_style_border_color(b, C(T()->text), 0);
        lv_obj_set_style_border_width(b, U.p.accent == i ? 2 : 0, 0);
        if(i < 0) {
            lv_obj_t * l = ui_label(b, "T", U.f_small, TX_NORMAL);
            lv_obj_set_style_text_color(l, C(T()->on_accent), 0);
            lv_obj_center(l);
        }
    }
    ui_label(g, U.p.accent < 0 ? "Cor do tema" : ui_accent_names[U.p.accent], U.f_small, TX_DIM);

    g = group_box(c, "Papel de parede", NULL);
    static const char * const wn[] = { "Degradê", "Cor sólida", "Imagem" };
    static const int wv[] = { WALL_GRADIENT, WALL_SOLID, WALL_IMAGE };
    pills(g, s, wn, wv, 3, U.p.wallpaper, set_wall);
    lv_obj_t * r = ui_row(g, S(6));
    s->wall_ta = ui_textarea(r, true);
    lv_obj_set_flex_grow(s->wall_ta, 1);
    lv_textarea_set_placeholder_text(s->wall_ta, "/home/beleleu/Imagens/fundo.png");
    lv_textarea_set_text(s->wall_ta, U.p.wall_path);
    lv_obj_add_event_cb(s->wall_ta, wall_ta_cb, LV_EVENT_READY, s);
    ui_btn_text(r, NULL, "Usar", true, wall_ta_cb, s);
    wall_suggestions(s, g);

    const char * why = U.p.perf == PERF_ULTRA ? "Não funciona no modo Ultra leve (Ajustes > Desempenho)."
                       : U.p.wallpaper == WALL_SOLID ? "Com fundo de cor sólida não há o que desfocar: use degradê ou imagem."
                       : U.p.liquid == LIQUID_BLUR ? "Só desfoque: o papel de parede aparece desfocado atrás de barra, dock, "
                                                     "menus e janelas, com tinta lisa (mais legível). Usa 4 a 8 MB de memória."
                       : U.p.liquid == LIQUID_FULL ? "Completo: desfoque com cores mais vivas, brilho no alto, reflexo e "
                                                     "borda clara. Usa 4 a 8 MB de memória."
                       : "Barra, dock, menus e janelas com fundo liso, sem desfoque.";
    g = group_box(c, "Vidro", why);
    static const char * const lq[] = { "Desligado", "Só desfoque", "Completo" };
    static const int lqv[] = { LIQUID_OFF, LIQUID_BLUR, LIQUID_FULL };
    pills(g, s, lq, lqv, 3, U.p.liquid, set_liquid);
    g = group_box(c, "Transparência da barra, dock e menus", "Mais opaco deixa o texto mais legível sobre fundos com muitas cores.");
    static const char * const op[] = { "Mais transparente", "Padrão", "Mais opaco" };
    static const int opv[] = { 55, 80, 100 };
    pills(g, s, op, opv, 3, U.p.glass_opa, set_glass_opa);
}

/* --------------------------------------------------------- area/dock */

static void set_icons(set_t * s, int v) { U.p.icon_size = v; saved(); shell_rebuild(); LV_UNUSED(s); }
static void set_dock(set_t * s, int v) { U.p.dock_size = v; saved(); shell_rebuild(); LV_UNUSED(s); }
static void set_anim(set_t * s, int v) { U.p.anim_speed = v; saved(); LV_UNUSED(s); }
static void set_mag(set_t * s, int v) { U.p.dock_mag = v; saved(); LV_UNUSED(s); }

static void autohide_cb(lv_event_t * e)
{
    U.p.dock_autohide = lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED);
    saved();
    shell_rebuild();
}

static void build_desk(set_t * s, lv_obj_t * c)
{
    heading(c, "Mesa e Dock");
    static const char * const sz[] = { "Pequeno", "Médio", "Grande" };
    lv_obj_t * g = group_box(c, "Tamanho dos ícones da área de trabalho", NULL);
    pills(g, s, sz, NULL, 3, U.p.icon_size, set_icons);
    g = group_box(c, "Tamanho da dock", NULL);
    pills(g, s, sz, NULL, 3, U.p.dock_size, set_dock);
    switch_row(g, "Esconder a dock automaticamente (aparece ao levar o mouse até a borda de baixo)",
               U.p.dock_autohide, autohide_cb, s);
    g = group_box(c, "Ampliar ícones ao passar o mouse",
                  U.p.perf == PERF_ULTRA ? "O modo Ultra leve desliga a ampliação." : NULL);
    static const char * const mg[] = { "Desligado", "Suave", "Forte" };
    pills(g, s, mg, NULL, 3, U.p.dock_mag, set_mag);
    g = group_box(c, "Aplicativos na dock", "Use o botão direito num ícone da dock ou do menu para fixar ou tirar.");
    LV_UNUSED(g);
}


/* ------------------------------------------------------------- janelas */

static void set_dbl(set_t * s, int v) { U.p.title_dbl = v; saved(); LV_UNUSED(s); }

static void build_win(set_t * s, lv_obj_t * c)
{
    heading(c, "Janelas");
    lv_obj_t * g = group_box(c, "Clique duplo na barra de título", NULL);
    static const char * const dn[] = { "Zoom (maximizar)", "Minimizar", "Não fazer nada" };
    pills(g, s, dn, NULL, 3, U.p.title_dbl, set_dbl);
    g = group_box(c, "Velocidade das animações",
                  U.p.perf == PERF_ULTRA ? "O modo Ultra leve desliga todas as animações." : NULL);
    static const char * const an[] = { "Desligadas", "Rápidas", "Normais", "Lentas" };
    pills(g, s, an, NULL, 4, U.p.anim_speed, set_anim);
    g = group_box(c, "Botões da janela", NULL);
    ui_text(g, "Vermelho fecha, amarelo minimiza e verde faz zoom. Arraste pela barra de título para mover; "
               "arraste as bordas para redimensionar. O menu Janela, na barra do topo, lista todas as "
               "janelas abertas.", true);
}

/* ----------------------------------------------------------- relogio */

static void clock_preview(char * out, size_t n)
{
    static const char * const DS[] = { "Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb" };
    static const char * const MS[] = { "jan", "fev", "mar", "abr", "mai", "jun",
                                       "jul", "ago", "set", "out", "nov", "dez" };
    time_t now = time(NULL);
    struct tm tm = *localtime(&now);
    char hm[32], pre[48] = "";
    int h = tm.tm_hour;
    if(U.p.clock_24h) {
        if(U.p.clock_seconds) snprintf(hm, sizeof hm, "%02d:%02d:%02d", h, tm.tm_min, tm.tm_sec);
        else snprintf(hm, sizeof hm, "%02d:%02d", h, tm.tm_min);
    } else {
        int h12 = h % 12 ? h % 12 : 12;
        if(U.p.clock_seconds) snprintf(hm, sizeof hm, "%d:%02d:%02d %s", h12, tm.tm_min, tm.tm_sec, h < 12 ? "AM" : "PM");
        else snprintf(hm, sizeof hm, "%d:%02d %s", h12, tm.tm_min, h < 12 ? "AM" : "PM");
    }
    if(U.p.clock_weekday && U.p.clock_date) snprintf(pre, sizeof pre, "%s %d %s  ", DS[tm.tm_wday], tm.tm_mday, MS[tm.tm_mon]);
    else if(U.p.clock_weekday) snprintf(pre, sizeof pre, "%s  ", DS[tm.tm_wday]);
    else if(U.p.clock_date) snprintf(pre, sizeof pre, "%d %s  ", tm.tm_mday, MS[tm.tm_mon]);
    snprintf(out, n, "%s%s", pre, hm);
}

static void clock_set(lv_event_t * e, bool * field)
{
    *field = sw_on(e);
    saved();
    shell_clock_changed();
    refresh(S_of(e), SEC_CLOCK);
}
static void c24_cb(lv_event_t * e) { clock_set(e, &U.p.clock_24h); }
static void cday_cb(lv_event_t * e) { clock_set(e, &U.p.clock_weekday); }
static void cdate_cb(lv_event_t * e) { clock_set(e, &U.p.clock_date); }
static void csec_cb(lv_event_t * e) { clock_set(e, &U.p.clock_seconds); }

static void build_clock(set_t * s, lv_obj_t * c)
{
    heading(c, "Data e hora");
    char t[64];
    clock_preview(t, sizeof t);
    lv_obj_t * g = group_box(c, "Relógio na barra de menus", NULL);
    lv_obj_t * pv = ui_box(g);
    lv_obj_set_size(pv, lv_pct(100), S(44));
    lv_obj_set_style_radius(pv, S(8), 0);
    lv_obj_set_style_bg_opa(pv, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pv, C(T()->window), 0);
    lv_obj_t * l = ui_label(pv, t, U.f_big, TX_NORMAL);
    lv_obj_center(l);
    switch_row(g, "Usar o formato de 24 horas", U.p.clock_24h, c24_cb, s);
    card_sep(g);
    switch_row(g, "Mostrar o dia da semana", U.p.clock_weekday, cday_cb, s);
    card_sep(g);
    switch_row(g, "Mostrar a data", U.p.clock_date, cdate_cb, s);
    card_sep(g);
    switch_row(g, "Mostrar os segundos", U.p.clock_seconds, csec_cb, s);
    ui_text(c, "Com os segundos ligados o relógio redesenha uma vez por segundo; desligado, a cada 2 s "
               "(mais leve). O fuso horário é o do sistema (Terminal: timedatectl set-timezone).", true);
}

/* -------------------------------------------------------- notificacoes */

void shell_notif_changed(void);
static void dnd_cb(lv_event_t * e) { U.p.dnd = sw_on(e); saved(); shell_notif_changed(); }
static void notif_test_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    bool was = U.p.dnd;
    ui_notify(IC_BELL, "Notificação de teste", was ? "Não perturbe está ligado: ela foi só para a central (sino)."
                                                   : "É assim que os avisos aparecem.");
}
static void notif_clear_cb(lv_event_t * e)
{
    ui_notif_clear();
    refresh(S_of(e), SEC_NOTIF);
}

static void build_notif(set_t * s, lv_obj_t * c)
{
    heading(c, "Notificações");
    lv_obj_t * g = group_box(c, "Foco", NULL);
    switch_row(g, "Não perturbe: não mostrar avisos na tela (eles continuam guardados na central, no sino)",
               U.p.dnd, dnd_cb, s);
    char t[96];
    int n = ui_notif_count();
    if(n) snprintf(t, sizeof t, "%d %s na central de notificações.", n, n == 1 ? "aviso" : "avisos");
    else snprintf(t, sizeof t, "Nenhum aviso na central de notificações.");
    g = group_box(c, "Central de notificações", t);
    lv_obj_t * r = ui_row(g, S(8));
    ui_btn_text(r, IC_BELL, "Enviar um teste", false, notif_test_cb, s);
    if(n) ui_btn_text(r, IC_TRASH, "Limpar tudo", false, notif_clear_cb, s);
}

/* --------------------------------------------------------------- busca */

static void spot_files_cb(lv_event_t * e) { U.p.spot_files = sw_on(e); saved(); }
static void spot_open_cb(lv_event_t * e) { LV_UNUSED(e); if(!spotlight_open()) spotlight_toggle(); }

static void build_search(set_t * s, lv_obj_t * c)
{
    heading(c, "Busca");
    lv_obj_t * g = group_box(c, "Busca rápida", "Abra com Ctrl+Espaço ou com a lupa na barra de menus. "
                                                "Encontra apps, ajustes, faz contas (ex.: 12*3+4) e pesquisa na web.");
    switch_row(g, "Procurar também arquivos da pasta pessoal (Desktop, Documentos, Downloads, Imagens)",
               U.p.spot_files, spot_files_cb, s);
    ui_btn_text(g, IC_SEARCH, "Abrir a busca", false, spot_open_cb, s);
    ui_text(c, "Os arquivos são listados só enquanto a busca está aberta (até 600 itens, um nível de "
               "pastas) e a lista é apagada ao fechar: nada roda em segundo plano.", true);
}

/* --------------------------------------------------------- desempenho */

static const char * const PERF_NAME[PERF_N] = { "Ultra leve", "Equilibrado", "Bonito" };
static const char * const PERF_DESC[PERF_N] = {
    "Sem transparência, sombras e animações. Para 512 MB de RAM, 1 processador ou máquinas virtuais lentas.",
    "Transparência leve e animações curtas, sem sombras. Bom para a maioria dos computadores.",
    "Sombras nas janelas e todas as animações. Use em máquinas com 2 núcleos ou mais e 2 GB de RAM.",
};

static void set_perf(set_t * s, int v)
{
    U.p.perf = v;
    U.p.perf_chosen = true;
    saved();
    shell_rebuild();
    refresh(s, SEC_PERF);
}

static void perf_auto_cb(lv_event_t * e)
{
    set_t * s = S_of(e);
    U.p.perf_chosen = false;
    U.p.perf = U.hw.suggested;
    saved();
    shell_rebuild();
    refresh(s, SEC_PERF);
}

static void build_perf(set_t * s, lv_obj_t * c)
{
    heading(c, "Desempenho");
    lv_obj_t * g = group_box(c, "Modo", PERF_DESC[U.p.perf]);
    pills(g, s, PERF_NAME, NULL, PERF_N, U.p.perf, set_perf);

    char t[256];
    snprintf(t, sizeof t, "Este computador: %d %s, %ld MB de RAM, vídeo \"%s\", tela %dx%d.\nSugestão: %s%s.",
             U.hw.cpus, U.hw.cpus == 1 ? "processador" : "processadores", U.hw.ram_mb, U.hw.gpu,
             (int)U.w, (int)U.h, PERF_NAME[U.hw.suggested], U.p.perf_chosen ? "" : " (em uso)");
    g = group_box(c, "Detecção automática", NULL);
    ui_text(g, t, true);
    if(U.p.perf_chosen) ui_btn_text(g, IC_SYNC, "Seguir a sugestão automática", false, perf_auto_cb, s);
    ui_text(c, "Não há aceleração 3D: tudo é desenhado pelo processador. A interface só redesenha o que "
               "muda e fica parada (sem gastar CPU) quando nada acontece na tela.", true);
}

/* --------------------------------------------------------------- tela */

static void restart_now(void * u) { LV_UNUSED(u); beleleu_request_restart(); }

static void mode_cb(lv_event_t * e)
{
    set_t * s = S_of(e);
    const char * m = lv_obj_get_user_data(lv_event_get_current_target(e));
    snprintf(s->pending_mode, sizeof s->pending_mode, "%s", m ? m : "");
    if(!strcmp(s->pending_mode, U.p.mode)) return;
    snprintf(U.p.mode, sizeof U.p.mode, "%s", s->pending_mode);
    saved();
    ui_confirm("Mudar a resolução?",
               "A interface vai reiniciar agora com a nova resolução. Seus arquivos salvos não são afetados; "
               "textos não salvos nos apps abertos serão perdidos. Se a tela ficar preta, aguarde: ela volta "
               "sozinha para a resolução automática.",
               "Reiniciar interface", restart_now, s);
}

static void set_scale(set_t * s, int v)
{
    U.p.scale = v;
    saved();
    shell_rebuild();
    ui_notify(IC_EXPAND, "Escala alterada", "Janelas já abertas usam a escala nova ao serem reabertas.");
    refresh(s, SEC_SCREEN);
}

static void build_screen(set_t * s, lv_obj_t * c)
{
    heading(c, "Telas");
    char t[96];
    snprintf(t, sizeof t, "Em uso: %dx%d", (int)U.w, (int)U.h);
    lv_obj_t * g = group_box(c, "Resolução", t);
    lv_obj_t * col = ui_col(g, S(2));
    lv_obj_t * b = ui_menu_row(col, IC_SYNC, "Automática (a preferida do monitor)", mode_cb, s);
    lv_obj_set_user_data(b, (void *)"");
    if(!U.p.mode[0]) lv_obj_add_state(b, LV_STATE_CHECKED);
    for(int i = 0; i < U.n_modes; i++) {
        b = ui_menu_row(col, IC_DESKTOP, U.modes[i], mode_cb, s);
        lv_obj_set_user_data(b, U.modes[i]);
        if(!strcmp(U.modes[i], U.p.mode)) lv_obj_add_state(b, LV_STATE_CHECKED);
    }
    if(!U.n_modes)
        ui_text(g, U.wayland ? "A resolução é a do monitor, escolhida pelo labwc."
                             : "A placa de vídeo não informou outros modos.", true);

    g = group_box(c, "Escala da interface", "Aumenta textos, botões e janelas.");
    static const char * const sn[] = { "100%", "125%", "150%", "175%" };
    static const int sv[] = { 100, 125, 150, 175 };
    pills(g, s, sn, sv, 4, U.p.scale, set_scale);
}

/* ------------------------------------------------------------- teclado */

static void set_keys(set_t * s, int v)
{
    U.p.keymap = v;
    input_set_keymap(v);
    saved();
    LV_UNUSED(s);
}

static void keys_help_cb(lv_event_t * e) { LV_UNUSED(e); shell_shortcuts_help(); }

static void build_keys(set_t * s, lv_obj_t * c)
{
    heading(c, "Teclado");
    lv_obj_t * g = group_box(c, "Layout", "Vale na hora para todos os apps.");
    static const char * const kn[] = { "Inglês (EUA)", "Português (ABNT2)" };
    pills(g, s, kn, NULL, 2, U.p.keymap, set_keys);
    lv_obj_t * ta = ui_textarea(g, true);
    lv_obj_set_width(ta, lv_pct(100));
    lv_textarea_set_placeholder_text(ta, "Teste aqui: ç á ã ê ü ? / ;");

    g = group_box(c, "Atalhos", "Ctrl+Espaço: busca · Super: Launchpad · Alt+Tab: alternar janelas · "
                                "Alt+F4: fechar janela · Ctrl+Alt+T: terminal");
    ui_btn_text(g, IC_KEYBOARD, "Ver todos os atalhos", false, keys_help_cb, s);
}

/* -------------------------------------------------------------- sessao */

static void autologin_cb(lv_event_t * e)
{
    U.p.autologin = lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED);
    snprintf(U.p.autologin_user, sizeof U.p.autologin_user, "%s", U.user);
    saved();
}

static void logout_now(void * u) { LV_UNUSED(u); shell_exit_session(); }
static void logout_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    ui_confirm("Encerrar sessão?", "Os apps abertos serão fechados.", "Encerrar", logout_now, NULL);
}

static void build_session(set_t * s, lv_obj_t * c)
{
    heading(c, "Usuário e sessão");
    lv_obj_t * card = group_box(c, "Conta", NULL);
    lv_obj_t * r = ui_row(card, S(12));
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t * av = ui_box(r);
    lv_obj_set_size(av, S(52), S(52));
    lv_obj_set_style_radius(av, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(av, C(0x9CA3AF), 0);
    lv_obj_set_style_bg_grad_color(av, C(0x4B5563), 0);
    lv_obj_set_style_bg_grad_dir(av, LV_GRAD_DIR_VER, 0);
    char ini[8] = { 0 };
    snprintf(ini, sizeof ini, "%c", U.user[0] >= 'a' && U.user[0] <= 'z' ? U.user[0] - 32 : U.user[0]);
    lv_obj_t * il = ui_label(av, ini, U.f_title, TX_NORMAL);
    lv_obj_set_style_text_color(il, lv_color_white(), 0);
    lv_obj_center(il);
    lv_obj_t * col = ui_col(r, S(2));
    ui_label(col, U.user, U.f_semi, TX_NORMAL);
    char t[160];
    snprintf(t, sizeof t, "Conta local · pasta pessoal %s", U.home);
    ui_label(col, t, U.f_small, TX_DIM);
    lv_obj_t * g = group_box(c, "Entrada", NULL);
    char lbl[96];
    snprintf(lbl, sizeof lbl, "Entrar automaticamente como \"%s\" ao ligar", U.user);
    switch_row(g, lbl, U.p.autologin && !strcmp(U.p.autologin_user, U.user), autologin_cb, s);
    ui_text(g, "Para trocar a senha use o Terminal: passwd. Senha padrão de fábrica (beleleu e root): 123 - troque-a.", true);
    ui_btn_text(g, IC_SIGNOUT, "Encerrar sessão", false, logout_cb, s);
}

/* ----------------------------------------------------------- navegacao */

static void show_section(set_t * s, int sec)
{
    s->sec = sec;
    for(int i = 0; i < SEC_N; i++) {
        if(i == sec) lv_obj_add_state(s->nav[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s->nav[i], LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s->nav_lbl[i], C(i == sec ? ui_on_accent() : T()->text), 0);
    }
    int32_t sy = lv_obj_get_scroll_y(s->content);
    static int last_sec = -1;
    lv_obj_clean(s->content);
    s->wall_ta = NULL;
    lv_group_t * old = ui_get_group();
    ui_set_group(s->w->group);
    switch(sec) {
        case SEC_LOOK: build_look(s, s->content); break;
        case SEC_DESK: build_desk(s, s->content); break;
        case SEC_WIN: build_win(s, s->content); break;
        case SEC_CLOCK: build_clock(s, s->content); break;
        case SEC_NOTIF: build_notif(s, s->content); break;
        case SEC_SEARCH: build_search(s, s->content); break;
        case SEC_PERF: build_perf(s, s->content); break;
        case SEC_SCREEN: build_screen(s, s->content); break;
        case SEC_KEYS: build_keys(s, s->content); break;
        default: build_session(s, s->content); break;
    }
    ui_set_group(old);
    lv_obj_update_layout(s->content);
    if(last_sec == sec && sy) lv_obj_scroll_to_y(s->content, sy, LV_ANIM_OFF);
    last_sec = sec;
}

static void nav_cb(lv_event_t * e)
{
    set_t * s = S_of(e);
    int sec = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    lv_obj_scroll_to_y(s->content, 0, LV_ANIM_OFF);
    refresh(s, sec);
}

static void on_close(ui_win_t * w) { lv_async_call_cancel(later_cb, w->data); free(w->data); }

void app_settings(ui_win_t * w, const char * arg)
{
    set_t * s = calloc(1, sizeof *s);
    s->w = w;
    w->data = s;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);

    lv_obj_t * nav = ui_box(body);
    lv_obj_set_size(nav, S(212), lv_pct(100));
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(nav, S(10), 0);
    lv_obj_set_style_pad_row(nav, S(2), 0);
    lv_obj_add_style(nav, ui_st_field(), 0);
    lv_obj_set_style_radius(nav, 0, 0);
    lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_add_flag(nav, LV_OBJ_FLAG_SCROLLABLE);
    ui_scroll_style(nav);

    /* cartao do usuario no topo, como no Mac */
    lv_obj_t * me = ui_button(nav, S(8), nav_cb, s);
    lv_obj_set_size(me, lv_pct(100), S(52));
    lv_obj_set_user_data(me, (void *)(intptr_t)SEC_SESSION);
    lv_obj_set_flex_flow(me, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(me, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(me, S(6), 0);
    lv_obj_set_style_pad_column(me, S(10), 0);
    lv_obj_t * av = ui_box(me);
    lv_obj_set_size(av, S(36), S(36));
    lv_obj_set_style_radius(av, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(av, C(0x9CA3AF), 0);
    lv_obj_set_style_bg_grad_color(av, C(0x4B5563), 0);
    lv_obj_set_style_bg_grad_dir(av, LV_GRAD_DIR_VER, 0);
    lv_obj_add_flag(av, LV_OBJ_FLAG_EVENT_BUBBLE);
    char ini[4];
    snprintf(ini, sizeof ini, "%c", U.user[0] >= 'a' && U.user[0] <= 'z' ? U.user[0] - 32 : U.user[0]);
    lv_obj_t * il = ui_label(av, ini, U.f_semi, TX_NORMAL);
    lv_obj_set_style_text_color(il, lv_color_white(), 0);
    lv_obj_center(il);
    lv_obj_t * mc = ui_col(me, 0);
    lv_obj_add_flag(mc, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_label(mc, U.user, U.f_semi, TX_NORMAL);
    ui_label(mc, "Conta local", U.f_small, TX_DIM);
    lv_obj_t * gap = ui_box(nav);
    lv_obj_set_size(gap, 1, S(6));

    for(int i = 0; i < SEC_N; i++) {
        lv_obj_t * b = ui_button(nav, S(6), nav_cb, s);
        lv_obj_set_size(b, lv_pct(100), S(30));
        lv_obj_set_style_pad_hor(b, S(6), 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, S(9), 0);
        lv_obj_set_style_bg_color(b, C(ui_accent()), LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(b, C(ui_accent()), LV_STATE_CHECKED | LV_STATE_HOVERED);
        lv_obj_set_style_bg_color(b, C(ui_accent()), LV_STATE_CHECKED | LV_STATE_PRESSED);
        ui_icon_tile(b, SEC_ICON[i], SEC_C1[i], SEC_C2[i], S(22));
        lv_obj_t * l = ui_label(b, SEC_NAME[i], NULL, TX_NORMAL);
        lv_obj_set_flex_grow(l, 1);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        s->nav[i] = b;
        s->nav_lbl[i] = l;
        /* separadores em grupos, como na barra lateral do Mac */
        if(i == SEC_SEARCH || i == SEC_PERF) {
            lv_obj_t * sp = ui_box(nav);
            lv_obj_set_size(sp, 1, S(8));
        }
    }

    s->content = ui_box(body);
    lv_obj_set_height(s->content, lv_pct(100));
    lv_obj_set_flex_grow(s->content, 1);
    lv_obj_add_flag(s->content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s->content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s->content, S(16), 0);
    lv_obj_set_style_pad_row(s->content, S(10), 0);
    ui_scroll_style(s->content);

    int sec = SEC_LOOK;
    for(int i = 0; arg && i < SEC_N; i++)
        if(!strcmp(arg, SEC_ARG[i])) sec = i;
    show_section(s, sec);
}
