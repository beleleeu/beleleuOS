/*
 * shell.c - area de trabalho do beleleuOS
 *
 *  barra superior: botao beleleuOS (menu), app ativo, rede, bateria (se houver),
 *                  notificacoes, data/hora (calendario), energia
 *  menu:           busca, aplicativos, fixar na dock, ajustes, energia
 *  dock:           apps fixados + abertos, indicador de janela, dica com o nome,
 *                  clique direito, tamanho configuravel, ocultar automaticamente
 *  area de trabalho: icones de ~/Desktop, selecao (clique, Ctrl, retangulo),
 *                  arrastar, abrir com clique duplo, menu de contexto
 */
#include "ui.h"
#include "src/misc/lv_area_private.h"
#include "fileops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <dirent.h>
#include <unistd.h>
#endif

lv_obj_t * ui_menu_row(lv_obj_t * parent, const char * icon, const char * text, lv_event_cb_t cb, void * user);
void ui_popover_fit(void);
void ui_toasts_reset(void);
int ui_notif_count(void);
void ui_notif_get(int i, const char ** icon, const char ** title, const char ** text, const char ** when);
void ui_notif_clear(void);
bool ui_dialog_open(void);
void ui_dialog_cancel(void);
bool ui_double_click(lv_obj_t * obj);
int input_mods(void);
void wm_pointer_down(lv_obj_t * target);
bool spotlight_key(uint32_t key);

/* ---------------------------------------------------------------- estado */

static void anim_dock_ty(void * o, int32_t v) { lv_obj_set_style_translate_y(o, v, 0); }

static struct {
    lv_obj_t * bar, * start, * app_lbl, * clock, * net_btn, * net_ic, * bat_btn, * bat_lbl, * bell_btn, * bell_lbl;
    lv_obj_t * dock, * dock_tip;
    lv_obj_t * dock_items[MAX_APPS * 2];
    lv_obj_t * dock_tiles[MAX_APPS * 2];
    int32_t dock_scale[MAX_APPS * 2];   /* ampliacao atual (256 = 1x) */
    int dock_app[MAX_APPS * 2];
    int n_dock;
    bool dock_hidden;
    lv_obj_t * menu_list, * menu_search, * app_btn, * menu_btns[4];
    lv_obj_t * bar_open_btn;            /* titulo da barra cujo menu esta aberto */
    lv_group_t * desk_group;
    lv_timer_t * t_clock, * t_status, * t_desk;
    char clock_txt[48];
    char net_state[16];
    /* area de trabalho */
    char desk_dir[FS_PATH];
    time_t desk_mtime;
    lv_obj_t * rubber;
    lv_point_t rub_start;
    bool rubbering;
    lv_image_dsc_t * wall_dsc;
    lv_obj_t * logo_ring, * logo_dot;   /* cores refeitas ao trocar o tema */
} SH;

typedef struct {
    char name[256];
    lv_obj_t * obj;
    bool selected;
    bool moved;
} dicon_t;

static dicon_t * g_icons;
static int g_n_icons;

static void build_dock(void);
static void desk_refresh(bool force);
static void update_status(lv_timer_t * t);

int32_t shell_top_h(void) { return S(30); }

static int32_t dock_item_size(void)
{
    static const int sz[] = { 40, 48, 58 };
    return S(sz[U.p.dock_size]);
}

static int32_t dock_h(void) { return dock_item_size() + S(18); }   /* folga para o ponto de app aberto */

int32_t shell_bottom_reserved(void)
{
    return U.p.dock_autohide ? 0 : dock_h() + S(14);
}

/* ------------------------------------------------------------ teclado */

void shell_set_keyboard_desktop(void)
{
    if(!U.keypad) return;
    lv_indev_set_group(U.keypad, SH.desk_group);
}

void wm_keyboard_restore(void)
{
    ui_win_t * w = wm_active();
    if(!U.keypad) return;
    if(w && !w->minimized) {
        lv_indev_set_group(U.keypad, w->group);
        if(w->key_target) lv_group_focus_obj(w->key_target);
    }
    else shell_set_keyboard_desktop();
    ui_set_group(w ? w->group : NULL);
}

/* ------------------------------------------------------ papel de parede */

static int ch(uint32_t c, int sh) { return (int)((c >> sh) & 255); }

/* Papel de parede padrao: camadas de ondas suaves (como os fundos abstratos do
 * Mac), cada uma com degrade escurecendo para baixo, um filete de luz na crista
 * e sombra macia sobre a camada de tras. Calculado uma unica vez ao trocar o
 * tema ou a resolucao (sem custo por quadro); a memoria e a mesma do degrade
 * antigo: uma imagem do tamanho da tela. */
typedef struct {
    uint32_t top, bot, glow;
    uint32_t layer[5];
    float shade;        /* forca da sombra de cada onda sobre a de tras */
    float rim;          /* brilho da crista */
    float fade;         /* quanto cada onda escurece descendo */
} wave_pal_t;

static const wave_pal_t WAVES[] = {
    /* escuro: noite azul -> violeta -> magenta -> coral */
    { 0x080B24, 0x15123A, 0x3A5BFF,
      { 0x23308C, 0x4A33B8, 0x8A36B4, 0xD0437E, 0xF2814B }, 0.55f, 0.30f, 0.42f },
    /* claro: os mesmos tons em pastel */
    { 0xF4F7FD, 0xE2E9F7, 0xA9C6FF,
      { 0xBCD2FA, 0xA6B8F5, 0xC6A9F0, 0xF4A9C8, 0xF9C29A }, 0.10f, 0.55f, 0.10f },
    /* hacker: verdes no escuro */
    { 0x000000, 0x010A04, 0x0B5A26,
      { 0x02160A, 0x042410, 0x073618, 0x0B4A22, 0x14692F }, 0.60f, 0.25f, 0.45f },
};

static lv_image_dsc_t * wall_gradient(int32_t w, int32_t h, const theme_t * t)
{
    LV_UNUSED(t);
    int ti = U.p.theme >= 0 && U.p.theme < (int)(sizeof WAVES / sizeof WAVES[0]) ? U.p.theme : 0;
    const wave_pal_t * P = &WAVES[ti];
    enum { NL = 5 };
    uint32_t * px = malloc((size_t)w * h * 4);
    float * edge = malloc(sizeof(float) * (size_t)w * NL);
    if(!px || !edge) { free(px); free(edge); return NULL; }

    /* cristas: soma de duas senoides por camada */
    static const float BASE[NL] = { 0.36f, 0.50f, 0.62f, 0.735f, 0.85f };
    static const float A1[NL] = { 0.070f, 0.065f, 0.060f, 0.050f, 0.040f };
    static const float F1[NL] = { 0.85f, 1.05f, 0.75f, 1.20f, 0.95f };
    static const float P1[NL] = { 0.3f, 2.1f, 4.0f, 1.2f, 5.1f };
    static const float A2[NL] = { 0.020f, 0.018f, 0.022f, 0.016f, 0.014f };
    static const float F2[NL] = { 2.3f, 2.9f, 2.1f, 3.4f, 2.6f };
    static const float P2[NL] = { 1.0f, 0.4f, 3.3f, 2.4f, 0.8f };
    const float TAU = 6.2831853f;
    for(int k = 0; k < NL; k++)
        for(int32_t x = 0; x < w; x++) {
            float u = (float)x / (float)w;
            edge[k * w + x] = h * (BASE[k] + A1[k] * sinf(TAU * F1[k] * u + P1[k]) + A2[k] * sinf(TAU * F2[k] * u + P2[k]));
        }

    static const uint8_t BAYER[4][4] = { {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5} };
    const float shd = h * 0.055f;          /* altura da sombra acima de cada crista */
    const float dark_len = h * 0.30f;      /* quanto desce ate escurecer de todo */
    const float rim_len = h * 0.010f;
    /* brilho no alto a direita */
    const float gx = w * 0.82f, gy = -h * 0.15f, gr = w * 0.62f;

    for(int32_t y = 0; y < h; y++) {
        float fy = (float)y / (float)(h > 1 ? h - 1 : 1);
        float br = ch(P->top, 16) + (ch(P->bot, 16) - ch(P->top, 16)) * fy;
        float bg = ch(P->top, 8) + (ch(P->bot, 8) - ch(P->top, 8)) * fy;
        float bb = ch(P->top, 0) + (ch(P->bot, 0) - ch(P->top, 0)) * fy;
        float dyg = (y - gy) / gr;
        dyg *= dyg;
        uint32_t * line = px + (size_t)y * w;
        for(int32_t x = 0; x < w; x++) {
            float dxg = (x - gx) / gr;
            float kg = 1.0f - (dxg * dxg + dyg);
            kg = kg > 0 ? kg * kg * 0.55f : 0;
            float r = br + (ch(P->glow, 16) - br) * kg;
            float g = bg + (ch(P->glow, 8) - bg) * kg;
            float b = bb + (ch(P->glow, 0) - bb) * kg;
            for(int k = 0; k < NL; k++) {
                float d = y - edge[k * w + x];
                if(d < -shd) continue;
                if(d < 0) {   /* sombra macia sobre o que ja esta pintado */
                    float f = 1.0f + d / shd;
                    float m = 1.0f - P->shade * f * f;
                    r *= m;
                    g *= m;
                    b *= m;
                    if(d < -0.5f) continue;
                }
                uint32_t c = P->layer[k];
                float dk = d / dark_len;
                if(dk > 1) dk = 1;
                float m = 1.0f - P->fade * dk;
                float lr = ch(c, 16) * m, lg = ch(c, 8) * m, lb = ch(c, 0) * m;
                /* da esquerda para a direita a cor esquenta um pouco */
                float hx = (float)x / (float)w - 0.5f;
                lr *= 1.0f + 0.10f * hx;
                lb *= 1.0f - 0.10f * hx;
                if(d >= 0 && d < rim_len * 4) {   /* filete de luz na crista */
                    float e = d / rim_len;
                    float s = P->rim / (1.0f + e * e);
                    lr += (255 - lr) * s;
                    lg += (255 - lg) * s;
                    lb += (255 - lb) * s;
                }
                float cov = d + 0.5f;   /* borda suavizada (1 px) */
                if(cov > 1) cov = 1;
                if(cov < 0) cov = 0;
                r += (lr - r) * cov;
                g += (lg - g) * cov;
                b += (lb - b) * cov;
            }
            float dz = (BAYER[y & 3][x & 3] - 7.5f) / 16.0f;
            int ri = (int)(r + dz + 0.5f), gi = (int)(g + dz + 0.5f), bi = (int)(b + dz + 0.5f);
            ri = LV_CLAMP(0, ri, 255);
            gi = LV_CLAMP(0, gi, 255);
            bi = LV_CLAMP(0, bi, 255);
            line[x] = 0xFF000000u | (uint32_t)ri << 16 | (uint32_t)gi << 8 | (uint32_t)bi;
        }
    }
    free(edge);
    return img_dsc_wrap(px, w, h, false);
}

static lv_image_dsc_t * wall_image(const char * path)
{
    char err[160];
    int32_t iw, ih;
    uint32_t * src = img_decode(path, &iw, &ih, err, sizeof err);
    if(!src) {
        ui_notify(IC_WARN, "Papel de parede", err);
        return NULL;
    }
    /* cobrir a tela: escala pelo maior fator e corta o centro */
    int64_t sw = U.w, sh = U.h;
    int32_t cw, chh;
    if((int64_t)iw * sh > (int64_t)ih * sw) { chh = ih; cw = (int32_t)((int64_t)ih * sw / sh); }
    else { cw = iw; chh = (int32_t)((int64_t)iw * sh / sw); }
    int32_t ox = (iw - cw) / 2, oy = (ih - chh) / 2;
    uint32_t * crop = malloc((size_t)cw * chh * 4);
    if(!crop) { free(src); return NULL; }
    for(int32_t y = 0; y < chh; y++) memcpy(crop + (size_t)y * cw, src + (size_t)(y + oy) * iw + ox, (size_t)cw * 4);
    free(src);
    uint32_t * out = img_scale(crop, cw, chh, U.w, U.h);
    free(crop);
    if(!out) return NULL;
    for(size_t i = 0; i < (size_t)U.w * U.h; i++) out[i] |= 0xFF000000u;
    return img_dsc_wrap(out, U.w, U.h, false);
}

void shell_wall_changed(void)
{
    if(!SH.wall_dsc && !U.wall) return;
    lv_image_dsc_t * old = SH.wall_dsc;
    SH.wall_dsc = NULL;
    if(U.p.wallpaper == WALL_IMAGE && U.p.wall_path[0]) SH.wall_dsc = wall_image(U.p.wall_path);
    else if(U.p.wallpaper == WALL_GRADIENT) SH.wall_dsc = wall_gradient(U.w, U.h, T());
    /* solido (ou falha): so a cor de fundo da tela, sem imagem na memoria */
    if(SH.wall_dsc) {
        lv_image_set_src(U.wall, SH.wall_dsc);
        lv_obj_remove_flag(U.wall, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(U.wall, LV_OBJ_FLAG_HIDDEN);
        lv_image_set_src(U.wall, NULL);
    }
    ui_liquid_update(SH.wall_dsc);   /* refaz o desfoque do vidro liquido (ou o libera) */
    img_dsc_free(old);
    lv_obj_invalidate(U.scr);
}

/* --------------------------------------------------------------- relogio */

static const char * DAYS[] = { "Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb" };
static const char * MONTHS[] = { "jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez" };
static const char * MONTHS_FULL[] = { "Janeiro", "Fevereiro", "Março", "Abril", "Maio", "Junho", "Julho", "Agosto",
                                      "Setembro", "Outubro", "Novembro", "Dezembro" };

static void clock_tick(lv_timer_t * t)
{
    LV_UNUSED(t);
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    if(!tm || !SH.clock) return;
    /* formato da barra de menus: Ajustes > Relogio */
    char hm[24], txt[48];
    int hh = tm->tm_hour;
    if(U.p.clock_24h) {
        if(U.p.clock_seconds) snprintf(hm, sizeof hm, "%02d:%02d:%02d", hh, tm->tm_min, tm->tm_sec);
        else snprintf(hm, sizeof hm, "%02d:%02d", hh, tm->tm_min);
    }
    else {
        int h12 = hh % 12 ? hh % 12 : 12;
        if(U.p.clock_seconds) snprintf(hm, sizeof hm, "%d:%02d:%02d %s", h12, tm->tm_min, tm->tm_sec, hh < 12 ? "AM" : "PM");
        else snprintf(hm, sizeof hm, "%d:%02d %s", h12, tm->tm_min, hh < 12 ? "AM" : "PM");
    }
    char day[12] = "", date[16] = "";
    if(U.p.clock_weekday) snprintf(day, sizeof day, "%s ", DAYS[tm->tm_wday]);
    if(U.p.clock_date) snprintf(date, sizeof date, "%d %s ", tm->tm_mday, MONTHS[tm->tm_mon]);
    snprintf(txt, sizeof txt, "%s%s%s%s", day, date, day[0] || date[0] ? " " : "", hm);
    if(strcmp(txt, SH.clock_txt) != 0) {   /* so redesenha quando muda */
        snprintf(SH.clock_txt, sizeof SH.clock_txt, "%s", txt);
        lv_label_set_text(SH.clock, txt);
    }
}

/* chamado pelos Ajustes depois de mudar o formato */
void shell_clock_changed(void)
{
    if(!SH.t_clock) return;
    lv_timer_set_period(SH.t_clock, U.p.clock_seconds ? 1000 : 2000);
    SH.clock_txt[0] = 0;
    clock_tick(NULL);
}

/* calendario simples do mes */
static int g_cal_y, g_cal_m;
static lv_obj_t * g_cal_box;

static void cal_fill(void)
{
    lv_obj_clean(g_cal_box);
    lv_obj_t * head = ui_row(g_cal_box, S(4));
    void cal_nav_cb(lv_event_t * e);
    ui_icon_btn(head, IC_CHEV_LEFT, cal_nav_cb, (void *)(intptr_t)-1);
    char t[40];
    snprintf(t, sizeof t, "%s de %d", MONTHS_FULL[g_cal_m], g_cal_y);
    lv_obj_t * tl = ui_label(head, t, U.f_semi, TX_NORMAL);
    lv_obj_set_flex_grow(tl, 1);
    lv_obj_set_style_text_align(tl, LV_TEXT_ALIGN_CENTER, 0);
    ui_icon_btn(head, IC_CHEV_RIGHT, cal_nav_cb, (void *)(intptr_t)1);

    lv_obj_t * grid = ui_box(g_cal_box);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    int32_t cw = S(36);
    static const char * WD[] = { "D", "S", "T", "Q", "Q", "S", "S" };
    for(int i = 0; i < 7; i++) {
        lv_obj_t * l = ui_label(grid, WD[i], U.f_small, TX_DIM);
        lv_obj_set_size(l, cw, S(22));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    struct tm first = { 0 };
    first.tm_year = g_cal_y - 1900;
    first.tm_mon = g_cal_m;
    first.tm_mday = 1;
    first.tm_hour = 12;
    mktime(&first);
    static const int DIM[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int days = DIM[g_cal_m];
    if(g_cal_m == 1 && ((g_cal_y % 4 == 0 && g_cal_y % 100 != 0) || g_cal_y % 400 == 0)) days = 29;
    time_t now = time(NULL);
    struct tm * tn = localtime(&now);
    for(int i = 0; i < first.tm_wday; i++) {
        lv_obj_t * sp = ui_box(grid);
        lv_obj_set_size(sp, cw, S(28));
    }
    for(int d = 1; d <= days; d++) {
        lv_obj_t * c = ui_box(grid);
        lv_obj_set_size(c, cw, S(28));
        char b[4];
        snprintf(b, sizeof b, "%d", d);
        lv_obj_t * l = ui_label(c, b, U.f_small, TX_NORMAL);
        lv_obj_center(l);
        if(tn && tn->tm_year + 1900 == g_cal_y && tn->tm_mon == g_cal_m && tn->tm_mday == d) {
            lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(c, C(ui_accent()), 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(l, C(ui_on_accent()), 0);
        }
    }
    ui_popover_fit();
}

void cal_nav_cb(lv_event_t * e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    g_cal_m += d;
    if(g_cal_m < 0) { g_cal_m = 11; g_cal_y--; }
    if(g_cal_m > 11) { g_cal_m = 0; g_cal_y++; }
    cal_fill();
}

static void clock_click_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    lv_obj_t * p = ui_popover(U.w - S(280) - S(8), shell_top_h() + S(4), S(280));
    char t[80];
    if(tm) {
        static const char * DF[] = { "Domingo", "Segunda-feira", "Terça-feira", "Quarta-feira", "Quinta-feira",
                                     "Sexta-feira", "Sábado" };
        snprintf(t, sizeof t, "%s, %d de %s de %d", DF[tm->tm_wday], tm->tm_mday, MONTHS_FULL[tm->tm_mon],
                 tm->tm_year + 1900);
        lv_obj_t * l = ui_label(p, t, U.f_semi, TX_NORMAL);
        lv_obj_set_style_pad_all(l, S(6), 0);
        g_cal_y = tm->tm_year + 1900;
        g_cal_m = tm->tm_mon;
    }
    else {
        g_cal_y = 2026;
        g_cal_m = 0;
    }
    g_cal_box = ui_col(p, S(4));
    lv_obj_set_style_pad_all(g_cal_box, S(4), 0);
    cal_fill();
}

/* ------------------------------------------------------- rede e bateria */

typedef struct { char name[32]; char state[16]; char ip[48]; char mac[24]; bool wireless; } net_if_t;

static int net_list(net_if_t * out, int max)
{
    int n = 0;
#ifndef _WIN32
    DIR * d = opendir("/sys/class/net");
    if(!d) return 0;
    struct dirent * e;
    while((e = readdir(d)) && n < max) {
        if(e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue;
        net_if_t * it = &out[n++];
        memset(it, 0, sizeof *it);
        snprintf(it->name, sizeof it->name, "%s", e->d_name);
        char p[300];
        snprintf(p, sizeof p, "/sys/class/net/%s/operstate", e->d_name);
        read_line(p, it->state, sizeof it->state, "?");
        snprintf(p, sizeof p, "/sys/class/net/%s/address", e->d_name);
        read_line(p, it->mac, sizeof it->mac, "");
        snprintf(p, sizeof p, "/sys/class/net/%s/wireless", e->d_name);
        it->wireless = fs_is_dir(p);
    }
    closedir(d);
    struct ifaddrs * ifa = NULL;
    if(getifaddrs(&ifa) == 0) {
        for(struct ifaddrs * a = ifa; a; a = a->ifa_next) {
            if(!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
            for(int i = 0; i < n; i++)
                if(!strcmp(out[i].name, a->ifa_name) && !out[i].ip[0])
                    inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, out[i].ip, sizeof out[i].ip);
        }
        freeifaddrs(ifa);
    }
#else
    LV_UNUSED(out);
    LV_UNUSED(max);
#endif
    return n;
}

static void dhcp_cb(lv_event_t * e)
{
    const char * ifn = lv_event_get_user_data(e);
    /* Debian: quem cuida da rede e o NetworkManager */
    char * nm[] = { "nmcli", "device", "connect", (char *)ifn, NULL };
    char * bb[] = { "udhcpc", "-i", (char *)ifn, "-n", "-q", "-t", "4", NULL };
    ui_popover_close();
    ui_notify(IC_WIRED, "Rede", U.wayland ? "Reconectando pelo NetworkManager..." : "Pedindo endereço ao roteador (DHCP)...");
    if(run_argv(U.wayland ? nm : bb, false) != 0) ui_notify(IC_WARN, "Rede", "Não foi possível pedir o endereço.");
}

static void net_click_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    static net_if_t ifs[8];
    int n = net_list(ifs, 8);
    lv_obj_t * p = ui_popover(U.w - S(300) - S(8), shell_top_h() + S(4), S(300));
    lv_obj_t * h = ui_label(p, "Rede", U.f_semi, TX_NORMAL);
    lv_obj_set_style_pad_all(h, S(6), 0);
    if(n == 0) ui_text(p, "Nenhuma placa de rede encontrada.", true);
    for(int i = 0; i < n; i++) {
        lv_obj_t * box = ui_col(p, S(2));
        lv_obj_set_style_pad_all(box, S(6), 0);
        bool up = !strcmp(ifs[i].state, "up");
        lv_obj_t * r = ui_row(box, S(8));
        ui_label(r, ifs[i].wireless ? IC_WIFI : IC_WIRED, NULL, up ? TX_ACCENT : TX_DIM);
        ui_label(r, ifs[i].name, U.f_semi, TX_NORMAL);
        ui_label(r, up ? (ifs[i].ip[0] ? "conectada" : "sem endereço") : "desconectada", U.f_small, TX_DIM);
        char t[96];
        snprintf(t, sizeof t, "IP: %s", ifs[i].ip[0] ? ifs[i].ip : "-");
        ui_label(box, t, U.f_small, TX_DIM);
        snprintf(t, sizeof t, "MAC: %s", ifs[i].mac);
        ui_label(box, t, U.f_small, TX_DIM);
        if(ifs[i].wireless)
            ui_label(box, U.wayland ? "Wi-Fi: no Terminal, rode nmtui para escolher a rede."
                                    : "Wi-Fi ainda não tem configuração pela interface.", U.f_small, TX_DIM);
        ui_menu_row(p, IC_SYNC, U.wayland ? "Reconectar" : "Renovar endereço (DHCP)", dhcp_cb, ifs[i].name);
    }
    ui_popover_fit();
}

static bool battery_read(int * pct, char * status, size_t n)
{
#ifndef _WIN32
    DIR * d = opendir("/sys/class/power_supply");
    if(!d) return false;
    struct dirent * e;
    bool found = false;
    while((e = readdir(d))) {
        char p[300], type[32];
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
        read_line(p, type, sizeof type, "");
        if(strcmp(type, "Battery")) continue;
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
        *pct = (int)read_long(p, -1);
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
        read_line(p, status, n, "");
        found = *pct >= 0;
        break;
    }
    closedir(d);
    return found;
#else
    LV_UNUSED(pct);
    LV_UNUSED(status);
    LV_UNUSED(n);
    return false;
#endif
}

static void bat_click_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    int pct = 0;
    char st[32];
    if(!battery_read(&pct, st, sizeof st)) return;
    lv_obj_t * p = ui_popover(U.w - S(240) - S(8), shell_top_h() + S(4), S(240));
    char t[80];
    snprintf(t, sizeof t, "Bateria: %d%%", pct);
    lv_obj_t * l = ui_label(p, t, U.f_semi, TX_NORMAL);
    lv_obj_set_style_pad_all(l, S(6), 0);
    const char * s = !strcmp(st, "Charging") ? "Carregando" : !strcmp(st, "Full") ? "Carregada" :
                     !strcmp(st, "Discharging") ? "Usando a bateria" : st;
    lv_obj_t * l2 = ui_label(p, s, U.f_small, TX_DIM);
    lv_obj_set_style_pad_hor(l2, S(6), 0);
    ui_popover_fit();
}

static void update_status(lv_timer_t * t)
{
    LV_UNUSED(t);
    /* rede: icone acende se alguma placa estiver "up" com IP */
    static net_if_t ifs[8];
    int n = net_list(ifs, 8);
    const char * st = "off";
    bool wifi = false;
    for(int i = 0; i < n; i++) {
        if(!strcmp(ifs[i].state, "up")) {
            st = ifs[i].ip[0] ? "on" : "noip";
            wifi = ifs[i].wireless;
            if(ifs[i].ip[0]) break;
        }
    }
    if(SH.net_ic && strcmp(st, SH.net_state)) {
        bool was_off = SH.net_state[0] && strcmp(SH.net_state, "on");
        snprintf(SH.net_state, sizeof SH.net_state, "%s", st);
        lv_label_set_text(SH.net_ic, wifi ? IC_WIFI : IC_WIRED);
        if(!strcmp(st, "on")) lv_obj_remove_style(SH.net_ic, ui_st_dim(), 0);
        else lv_obj_add_style(SH.net_ic, ui_st_dim(), 0);
        if(was_off && !strcmp(st, "on")) ui_notify(IC_WIRED, "Rede conectada", NULL);
    }
    /* bateria: so aparece se existir */
    int pct = 0;
    char bs[32];
    if(SH.bat_btn) {
        if(battery_read(&pct, bs, sizeof bs)) {
            char txt[48];
            const char * ic = !strcmp(bs, "Charging") ? IC_BOLT : pct > 70 ? IC_BAT_FULL : pct > 35 ? IC_BAT_HALF :
                              pct > 10 ? IC_BAT_LOW : IC_BAT_EMPTY;
            snprintf(txt, sizeof txt, "%s %d%%", ic, pct);
            if(strcmp(lv_label_get_text(SH.bat_lbl), txt)) lv_label_set_text(SH.bat_lbl, txt);
            lv_obj_remove_flag(SH.bat_btn, LV_OBJ_FLAG_HIDDEN);
        }
        else lv_obj_add_flag(SH.bat_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

/* -------------------------------------------------------- notificacoes */

void shell_notif_changed(void)
{
    if(!SH.bell_lbl) return;
    int n = ui_notif_count();
    char t[24];
    const char * ic = U.p.dnd ? IC_MOON : IC_BELL;   /* lua = nao perturbe ligado */
    if(n) snprintf(t, sizeof t, "%s %d", ic, n);
    else snprintf(t, sizeof t, "%s", ic);
    lv_label_set_text(SH.bell_lbl, t);
    if(n) lv_obj_remove_style(SH.bell_lbl, ui_st_dim(), 0);
    else lv_obj_add_style(SH.bell_lbl, ui_st_dim(), 0);
}

static void notif_clear_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    ui_notif_clear();
    ui_popover_close();
}

static void bell_click_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    lv_obj_t * p = ui_popover(U.w - S(320) - S(8), shell_top_h() + S(4), S(320));
    lv_obj_t * h = ui_row(p, S(6));
    lv_obj_set_style_pad_all(h, S(6), 0);
    lv_obj_t * tl = ui_label(h, "Notificações", U.f_semi, TX_NORMAL);
    lv_obj_set_flex_grow(tl, 1);
    int n = ui_notif_count();
    if(n) ui_btn_text(h, NULL, "Limpar", false, notif_clear_cb, NULL);
    lv_obj_t * list = ui_col(p, S(2));
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, S(360), 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    ui_scroll_style(list);
    if(!n) {
        lv_obj_t * l = ui_label(list, "Nenhuma notificação.", U.f_small, TX_DIM);
        lv_obj_set_style_pad_all(l, S(6), 0);
    }
    for(int i = 0; i < n; i++) {
        const char * ic, * ti, * tx, * wh;
        ui_notif_get(i, &ic, &ti, &tx, &wh);
        lv_obj_t * r = ui_row(list, S(10));
        lv_obj_set_style_pad_all(r, S(6), 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        ui_label(r, ic, NULL, TX_ACCENT);
        lv_obj_t * c = ui_col(r, S(1));
        lv_obj_set_flex_grow(c, 1);
        lv_obj_set_width(c, 1);
        lv_obj_t * a = ui_row(c, S(6));
        lv_obj_t * tt = ui_label(a, ti, U.f_semi, TX_NORMAL);
        lv_obj_set_flex_grow(tt, 1);
        ui_label(a, wh, U.f_small, TX_DIM);
        if(tx[0]) {
            lv_obj_t * x = ui_label(c, tx, U.f_small, TX_DIM);
            lv_obj_set_width(x, lv_pct(100));
            lv_label_set_long_mode(x, LV_LABEL_LONG_WRAP);
        }
    }
    ui_popover_fit();
}

/* -------------------------------------------------------------- energia */

static void act_exit_text(void * u) { LV_UNUSED(u); beleleu_request_exit(); }
static void act_reboot(void * u) { LV_UNUSED(u); char * a[] = { "reboot", NULL }; sync(); run_argv(a, false); }
static void act_poweroff(void * u) { LV_UNUSED(u); char * a[] = { "poweroff", NULL }; sync(); run_argv(a, false); }
static void act_logout(void * u) { LV_UNUSED(u); shell_exit_session(); }
static void ask_reboot(void * u) { LV_UNUSED(u); ui_confirm("Reiniciar o computador?", "Arquivos não salvos nos apps abertos serão perdidos.", "Reiniciar", act_reboot, NULL); }
static void ask_poweroff(void * u) { LV_UNUSED(u); ui_confirm("Desligar o computador?", "Arquivos não salvos nos apps abertos serão perdidos.", "Desligar", act_poweroff, NULL); }
static void ask_logout(void * u) { LV_UNUSED(u); ui_confirm("Encerrar a sessão?", "Os apps abertos serão fechados.", "Encerrar sessão", act_logout, NULL); }

/* ------------------------------------------------------ menus da barra
 * Como no Mac: logo, app em foco (negrito), Janela, Ir, Ajuda. Com um menu
 * aberto, passar o ponteiro sobre outro titulo troca de menu. */

#define SEP_ITEM ((menu_item_t){ NULL, NULL, NULL, NULL, false })

static void act_open_id(void * u) { ui_open_app((const char *)u, NULL); }

static void bar_menu_closed(void * u)
{
    LV_UNUSED(u);
    if(SH.bar_open_btn) lv_obj_remove_state(SH.bar_open_btn, LV_STATE_CHECKED);
    SH.bar_open_btn = NULL;
}

static void bar_menu_show(lv_obj_t * btn, const menu_item_t * items, int n)
{
    lv_area_t a;
    lv_obj_get_coords(btn, &a);
    ui_context_menu(a.x1, shell_top_h() + S(2), items, n);
    /* menus da barra mais compactos que os de contexto, como no Mac */
    lv_obj_t * pop = lv_obj_get_child(U.overlay, -1);
    if(pop) {
        lv_obj_set_width(pop, S(250));
        lv_obj_set_style_pad_all(pop, S(5), 0);
        lv_obj_set_style_pad_row(pop, 0, 0);
        uint32_t nc = lv_obj_get_child_count(pop);
        for(uint32_t i = 0; i < nc; i++) {
            lv_obj_t * c = lv_obj_get_child(pop, (int32_t)i);
            if(!lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE)) continue;   /* separador */
            lv_obj_set_height(c, S(27));
            lv_obj_set_style_radius(c, S(5), 0);
        }
        ui_popover_fit();
    }
    SH.bar_open_btn = btn;
    lv_obj_add_state(btn, LV_STATE_CHECKED);
    ui_popover_on_close(bar_menu_closed);
}

static void logo_menu_cb(lv_event_t * e)
{
    char lo[64];
    snprintf(lo, sizeof lo, "Encerrar sessão de %s…", U.user[0] ? U.user : "usuário");
    menu_item_t it[14];
    int n = 0;
    it[n++] = (menu_item_t){ IC_INFO, "Sobre o beleleuOS", act_open_id, (void *)"sobre", false };
    it[n++] = SEP_ITEM;
    it[n++] = (menu_item_t){ IC_SLIDERS, "Ajustes do Sistema…", act_open_id, (void *)"ajustes", false };
    it[n++] = (menu_item_t){ IC_STORE, "Loja…", act_open_id, (void *)"loja", false };
    it[n++] = SEP_ITEM;
    it[n++] = (menu_item_t){ IC_TASKS, "Forçar encerramento…", act_open_id, (void *)"tarefas", false };
    it[n++] = SEP_ITEM;
    it[n++] = (menu_item_t){ IC_REDO, "Reiniciar…", ask_reboot, NULL, false };
    it[n++] = (menu_item_t){ IC_POWER, "Desligar…", ask_poweroff, NULL, false };
    it[n++] = SEP_ITEM;
    if(!U.wayland) it[n++] = (menu_item_t){ IC_TERMINAL, "Sair para o modo texto", act_exit_text, NULL, false };
    it[n++] = (menu_item_t){ IC_SIGNOUT, lo, ask_logout, NULL, false };
    bar_menu_show(lv_event_get_current_target(e), it, n);
}

/* app em foco: externo (o compositor diz qual) ou janela interna; -1 = mesa */
static int bar_focus_app(void)
{
    for(int a = 0; a < ui_n_apps; a++) if(ui_app_external(a) && ui_ext_active(a)) return a;
    ui_win_t * w = wm_active();
    return w && !w->minimized ? w->app : -1;
}

static void act_hide_app(void * u)
{
    int app = (int)(intptr_t)u;
    if(ui_app_external(app)) { ui_ext_click(app, true); return; }
    ui_win_t * list[32];
    int n = wm_list(list, 32);
    for(int i = 0; i < n; i++) if(list[i]->app == app && !list[i]->minimized) wm_minimize(list[i]);
}

static void act_hide_others(void * u)
{
    int app = (int)(intptr_t)u;
    ui_win_t * list[32];
    int n = wm_list(list, 32);
    for(int i = 0; i < n; i++) if(list[i]->app != app && !list[i]->minimized) wm_minimize(list[i]);
    ui_ext_minimize_others(app);
}

static void act_show_all(void * u)
{
    LV_UNUSED(u);
    ui_win_t * act = wm_active();
    ui_win_t * list[32];
    int n = wm_list(list, 32);
    for(int i = 0; i < n; i++) if(list[i]->minimized) wm_focus(list[i]);
    if(act && !act->minimized) wm_focus(act);   /* a que estava na frente continua na frente */
    ui_ext_show_all();
}

static void act_quit_app(void * u)
{
    int app = (int)(intptr_t)u;
    if(ui_app_external(app)) { ui_ext_close(app); return; }
    ui_win_t * list[32];
    int n = wm_list(list, 32);
    for(int i = n - 1; i >= 0; i--) if(list[i]->app == app) wm_request_close(list[i]);
}

static void act_new_win(void * u) { ui_open_app(ui_apps[(int)(intptr_t)u].id, "nova"); }

static void app_menu_cb(lv_event_t * e)
{
    int app = bar_focus_app();
    char hide[64], quit[64];
    menu_item_t it[10];
    int n = 0;
    if(app >= 0) {
        const char * nm = ui_apps[app].name;
        if(ui_apps[app].multi && (!ui_app_external(app) || ui_apps[app].exec))
            it[n++] = (menu_item_t){ IC_PLUS, "Nova janela", act_new_win, (void *)(intptr_t)app, false };
        snprintf(hide, sizeof hide, "Ocultar %s", nm);
        it[n++] = (menu_item_t){ IC_MINUS, hide, act_hide_app, (void *)(intptr_t)app, false };
    }
    it[n++] = (menu_item_t){ IC_DOTS, "Ocultar os outros", act_hide_others, (void *)(intptr_t)app, false };
    it[n++] = (menu_item_t){ IC_WIN_RESTORE, "Mostrar todos", act_show_all, NULL, false };
    if(app >= 0) {
        snprintf(quit, sizeof quit, "Encerrar %s", ui_apps[app].name);
        it[n++] = SEP_ITEM;
        it[n++] = (menu_item_t){ IC_CLOSE, quit, act_quit_app, (void *)(intptr_t)app, true };
    }
    bar_menu_show(lv_event_get_current_target(e), it, n);
}

static void act_min(void * u) { LV_UNUSED(u); if(wm_active()) wm_minimize(wm_active()); }
static void act_zoom(void * u) { LV_UNUSED(u); if(wm_active()) wm_toggle_max(wm_active()); }
static void act_close(void * u) { LV_UNUSED(u); if(wm_active()) wm_request_close(wm_active()); }
static void act_center(void * u)
{
    LV_UNUSED(u);
    ui_win_t * w = wm_active();
    if(!w || w->maximized) return;
    int32_t top = shell_top_h(), bottom = U.h - shell_bottom_reserved();
    int32_t ww = lv_obj_get_width(w->obj), wh = lv_obj_get_height(w->obj);
    int32_t y = top + (bottom - top - wh) / 2;
    lv_obj_set_pos(w->obj, (U.w - ww) / 2, y < top ? top : y);
}
static void act_focus_win(void * u) { wm_focus((ui_win_t *)u); }

static void win_menu_cb(lv_event_t * e)
{
    ui_win_t * act = wm_active();
    bool has = act && !act->minimized;
    menu_item_t it[24];
    int n = 0;
    if(has) {
        it[n++] = (menu_item_t){ IC_MINUS, "Minimizar", act_min, NULL, false };
        it[n++] = (menu_item_t){ act->maximized ? IC_WIN_RESTORE : IC_WIN_MAX, act->maximized ? "Restaurar" : "Zoom",
                                 act_zoom, NULL, false };
        if(!act->maximized) it[n++] = (menu_item_t){ IC_DESKTOP, "Centralizar", act_center, NULL, false };
        it[n++] = (menu_item_t){ IC_CLOSE, "Fechar janela", act_close, NULL, false };
    }
    ui_win_t * list[16];
    int nw = wm_list(list, 16);
    static char titles[16][64];
    if(nw) {
        if(n) it[n++] = SEP_ITEM;
        for(int i = 0; i < nw && n < 22; i++) {
            const char * t = list[i]->title_lbl ? lv_label_get_text(list[i]->title_lbl) : ui_apps[list[i]->app].name;
            snprintf(titles[i], sizeof titles[i], "%s", t && t[0] ? t : ui_apps[list[i]->app].name);
            it[n++] = (menu_item_t){ list[i] == act && !act->minimized ? IC_CHECK : NULL, titles[i], act_focus_win, list[i], false };
        }
        it[n++] = SEP_ITEM;
        it[n++] = (menu_item_t){ IC_WIN_RESTORE, "Tudo para a frente", act_show_all, NULL, false };
    }
    if(!n) it[n++] = (menu_item_t){ IC_INFO, "Nenhuma janela aberta", NULL, NULL, false };
    bar_menu_show(lv_event_get_current_target(e), it, n);
}

static void act_go(void * u)
{
    static char path[FS_PATH];
    const char * sub = u;
    if(!strcmp(sub, "/")) snprintf(path, sizeof path, "/");
    else if(!sub[0]) snprintf(path, sizeof path, "%s", U.home);
    else {
        snprintf(path, sizeof path, "%s/%s", U.home, sub);
        if(!fs_is_dir(path)) snprintf(path, sizeof path, "%s", U.home);   /* pasta ainda nao existe */
    }
    ui_open_app("arquivos", path);
}

static void go_menu_cb(lv_event_t * e)
{
    static const menu_item_t it[] = {
        { IC_HOME, "Pasta pessoal", act_go, (void *)"", false },
        { IC_DESKTOP, "Área de trabalho", act_go, (void *)"Desktop", false },
        { IC_FILE_TEXT, "Documentos", act_go, (void *)"Documentos", false },
        { IC_DOWNLOAD, "Downloads", act_go, (void *)"Downloads", false },
        { IC_IMAGE, "Imagens", act_go, (void *)"Imagens", false },
        { NULL, NULL, NULL, NULL, false },
        { IC_DISK, "Computador", act_go, (void *)"/", false },
    };
    bar_menu_show(lv_event_get_current_target(e), it, (int)(sizeof it / sizeof it[0]));
}

static void act_shortcuts(void * u) { LV_UNUSED(u); shell_shortcuts_help(); }
static void act_spot(void * u) { LV_UNUSED(u); spotlight_toggle(); }

static void help_menu_cb(lv_event_t * e)
{
    static const menu_item_t it[] = {
        { IC_SEARCH, "Buscar…", act_spot, NULL, false },
        { IC_KEYBOARD, "Atalhos de teclado", act_shortcuts, NULL, false },
        { NULL, NULL, NULL, NULL, false },
        { IC_INFO, "Sobre o beleleuOS", act_open_id, (void *)"sobre", false },
    };
    bar_menu_show(lv_event_get_current_target(e), it, (int)(sizeof it / sizeof it[0]));
}

/* com um menu da barra aberto, o ponteiro sobre outro titulo troca de menu */
static void bar_menu_hover(int32_t x, int32_t y)
{
    if(!SH.bar_open_btn || !ui_popover_open() || y >= shell_top_h()) return;
    lv_obj_t * all[] = { SH.start, SH.app_btn, SH.menu_btns[0], SH.menu_btns[1], SH.menu_btns[2] };
    for(size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        lv_obj_t * b = all[i];
        if(!b || b == SH.bar_open_btn) continue;
        lv_area_t a;
        lv_obj_get_coords(b, &a);
        if(x >= a.x1 && x <= a.x2) {
            lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
            return;
        }
    }
}

/* --------------------------------------------------------- atalhos */

static void shortcuts_build(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    static const char * K[][2] = {
        { "Ctrl + Espaço", "Buscar (apps, ajustes, arquivos, contas)" },
        { "Super", "Launchpad (todos os aplicativos)" },
        { "Alt + Tab", "Alternar entre janelas" },
        { "Alt + F4", "Fechar a janela" },
        { "Super + D", "Mostrar a área de trabalho" },
        { "Super + E", "Abrir Arquivos" },
        { "Ctrl + Alt + T", "Abrir o Terminal" },
        { "Esc", "Fechar menu ou busca" },
        { "Delete / F2", "Apagar / renomear itens da mesa" },
        { "Clique duplo no título", "Zoom (configurável em Ajustes)" },
        { "Super + B", "Abrir o navegador (sessão Wayland)" },
    };
    lv_obj_t * c = ui_col(w->body, S(2));
    lv_obj_set_size(c, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(c, S(16), 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    ui_scroll_style(c);
    ui_label(c, "Atalhos de teclado", U.f_title, TX_NORMAL);
    lv_obj_t * sp = ui_box(c);
    lv_obj_set_size(sp, 1, S(8));
    size_t nk = sizeof K / sizeof K[0];
    if(!U.wayland) nk--;                 /* Super+B e do labwc: so existe no Debian */
    for(size_t i = 0; i < nk; i++) {
        lv_obj_t * r = ui_row(c, S(12));
        lv_obj_set_style_pad_ver(r, S(7), 0);
        lv_obj_t * k = ui_label(r, K[i][0], U.f_small, TX_NORMAL);
        lv_obj_set_style_bg_color(k, C(T()->window_alt), 0);
        lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(k, C(T()->edge), 0);
        lv_obj_set_style_border_width(k, 1, 0);
        lv_obj_set_style_radius(k, S(6), 0);
        lv_obj_set_style_pad_hor(k, S(8), 0);
        lv_obj_set_style_pad_ver(k, S(3), 0);
        lv_obj_set_width(k, S(170));
        lv_obj_t * d = ui_label(r, K[i][1], U.f_base, TX_DIM);
        lv_obj_set_flex_grow(d, 1);
        if(i + 1 < nk) ui_sep(c);
    }
}

void shell_shortcuts_help(void)
{
    int app = ui_app_index("sobre");
    if(app < 0) return;
    ui_win_t * w = wm_open(app, "Atalhos de teclado");
    if(!w) return;
    shortcuts_build(w, NULL);
}

/* ----------------------------------------------------------------- menu */

static void menu_open_cb(lv_event_t * e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    ui_popover_close();
    ui_open_app(ui_apps[i].id, NULL);
}

static int g_menu_ctx;
static void menu_ctx_open(void * u) { LV_UNUSED(u); ui_open_app(ui_apps[g_menu_ctx].id, NULL); }
static void menu_ctx_pin(void * u) { LV_UNUSED(u); ui_toggle_pin(ui_apps[g_menu_ctx].id); build_dock(); }

static void menu_ctx_cb(lv_event_t * e)
{
    g_menu_ctx = (int)(intptr_t)lv_event_get_user_data(e);
    lv_point_t * pt = lv_event_get_param(e);
    int32_t x = pt ? pt->x : S(40), y = pt ? pt->y : S(80);
    menu_item_t items[2] = {
        { IC_PLUS, "Abrir", menu_ctx_open, NULL, false },
        { IC_DOTS, ui_is_pinned(ui_apps[g_menu_ctx].id) ? "Remover da dock" : "Manter na dock", menu_ctx_pin, NULL, false },
    };
    ui_popover_close();
    ui_context_menu(x, y, items, 2);
}

/* grade do Launchpad: 7 colunas como no Mac (menos em telas estreitas) */
#define LP_ICON S(76)
#define LP_CELL_W S(128)
#define LP_CELL_H S(126)
#define LP_GAP S(20)

static void menu_fill(const char * filter)
{
    lv_obj_clean(SH.menu_list);
    ui_set_group(lv_indev_get_group(U.keypad));
    int shown = 0;
    for(int i = 0; i < ui_n_apps; i++) {
        if(!ui_apps[i].in_menu) continue;
        if(filter && *filter) {
            /* busca sem diferenciar maiusculas (ASCII) */
            const char * n = ui_apps[i].name;
            bool hit = false;
            size_t fl = strlen(filter);
            for(const char * s = n; *s && !hit; s++) {
                size_t k = 0;
                while(k < fl && s[k] && ((s[k] | 32) == (filter[k] | 32))) k++;
                hit = k == fl;
            }
            if(!hit) continue;
        }
        /* grade estilo Launchpad: icone colorido com o nome embaixo;
         * botao direito abre "Manter na dock / Remover da dock" */
        lv_obj_t * r = ui_button(SH.menu_list, S(18), menu_open_cb, (void *)(intptr_t)i);
        lv_obj_set_size(r, LP_CELL_W, LP_CELL_H);   /* nome em ate 2 linhas */
        lv_obj_set_style_pad_all(r, S(4), 0);
        lv_obj_set_style_pad_top(r, S(8), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);   /* Launchpad: so o icone, sem cartao */
        lv_obj_set_style_border_width(r, 0, 0);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(r, S(6), 0);
        lv_obj_add_event_cb(r, menu_ctx_cb, UI_EVENT_CONTEXT, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(r, lv_color_white(), LV_STATE_HOVERED);
        lv_obj_set_style_bg_opa(r, LV_OPA_10, LV_STATE_HOVERED);
        lv_obj_set_style_bg_opa(r, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(r, lv_color_white(), LV_STATE_PRESSED);
        ui_app_tile(r, i, LP_ICON);
        lv_obj_t * nm = ui_label(r, ui_apps[i].name, U.f_base, TX_NORMAL);
        lv_obj_set_width(nm, lv_pct(100));
        lv_obj_set_style_text_align(nm, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(nm, lv_color_white(), 0);   /* sobre o fundo escurecido */
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        shown++;
    }
    if(!shown) {
        lv_obj_t * l = ui_label(SH.menu_list, "Nenhum aplicativo encontrado.", U.f_base, TX_NORMAL);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_set_style_text_opa(l, LV_OPA_70, 0);
    }
}

static void menu_search_cb(lv_event_t * e)
{
    lv_obj_t * ta = lv_event_get_target(e);
    menu_fill(lv_textarea_get_text(ta));
    lv_group_focus_obj(ta);
}

static void menu_search_ready_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    /* Enter abre o primeiro resultado */
    lv_obj_t * first = lv_obj_get_child(SH.menu_list, 0);
    if(first && lv_obj_has_flag(first, LV_OBJ_FLAG_CLICKABLE)) lv_obj_send_event(first, LV_EVENT_CLICKED, NULL);
}

static void menu_closed(void * u)
{
    LV_UNUSED(u);
    SH.menu_list = SH.menu_search = NULL;
}

void ui_popover_on_close(ui_void_cb_t cb);

/* clique no fundo vazio fecha o Launchpad (como no Mac) */
static void lp_bg_cb(lv_event_t * e)
{
    if(lv_event_get_target(e) == lv_event_get_current_target(e)) ui_popover_close();
}

static void anim_lp_in(void * o, int32_t v)
{
    lv_obj_set_style_opa(o, (lv_opa_t)v, 0);
    lv_obj_set_style_transform_scale(o, 256 + (255 - v) / 8, 0);   /* chega de leve "de longe" */
}

/* Launchpad: todos os apps em tela cheia sobre o vidro desfocado */
static void open_menu(void)
{
    lv_obj_t * p = ui_popover(0, 0, U.w);
    ui_popover_on_close(menu_closed);
    lv_anim_delete(p, NULL);
    lv_obj_set_style_translate_y(p, 0, 0);
    /* 2 px alem da tela: a borda e o brilho do vidro ficam fora da vista */
    lv_obj_set_pos(p, -2, -2);
    lv_obj_set_width(p, U.w + 4);
    lv_obj_set_height(p, U.h + 4);
    lv_obj_set_style_max_height(p, U.h + 4, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_shadow_width(p, 0, 0);
    lv_obj_set_style_bg_color(p, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(p, ui_glass_on() ? LV_OPA_50 : LV_OPA_80, 0);
    lv_obj_set_style_pad_top(p, shell_top_h() + S(22), 0);
    lv_obj_set_style_pad_bottom(p, shell_bottom_reserved() + S(10), 0);
    {
        /* margem lateral que deixa no maximo 7 colunas, centralizadas */
        int32_t grid = 7 * LP_CELL_W + 6 * LP_GAP;
        int32_t side = (U.w + 4 - grid) / 2;
        lv_obj_set_style_pad_hor(p, side > S(40) ? side : S(40), 0);
    }
    lv_obj_set_style_pad_row(p, S(34), 0);
    lv_obj_set_flex_align(p, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(p, lp_bg_cb, LV_EVENT_CLICKED, NULL);

    SH.menu_search = ui_textarea(p, true);
    lv_obj_set_width(SH.menu_search, S(230));
    lv_obj_set_style_radius(SH.menu_search, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_text_align(SH.menu_search, LV_TEXT_ALIGN_CENTER, 0);
    /* pilula de vidro clara, como a busca do Launchpad do Mac */
    lv_obj_set_style_bg_color(SH.menu_search, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(SH.menu_search, LV_OPA_20, 0);
    lv_obj_set_style_border_color(SH.menu_search, lv_color_white(), 0);
    lv_obj_set_style_border_opa(SH.menu_search, LV_OPA_20, 0);
    lv_obj_set_style_border_color(SH.menu_search, lv_color_white(), LV_STATE_FOCUSED);
    lv_obj_set_style_border_opa(SH.menu_search, LV_OPA_40, LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(SH.menu_search, lv_color_white(), 0);
    lv_obj_set_style_text_color(SH.menu_search, lv_color_white(), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_opa(SH.menu_search, LV_OPA_70, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_pad_ver(SH.menu_search, S(6), 0);
    lv_textarea_set_placeholder_text(SH.menu_search, IC_SEARCH "  Buscar");
    lv_obj_add_event_cb(SH.menu_search, menu_search_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(SH.menu_search, menu_search_ready_cb, LV_EVENT_READY, NULL);

    SH.menu_list = ui_box(p);
    lv_obj_set_width(SH.menu_list, lv_pct(100));
    lv_obj_set_flex_grow(SH.menu_list, 1);
    lv_obj_set_flex_flow(SH.menu_list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(SH.menu_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(SH.menu_list, LP_GAP, 0);
    lv_obj_set_style_pad_row(SH.menu_list, S(26), 0);
    lv_obj_add_flag(SH.menu_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(SH.menu_list, LV_DIR_VER);
    ui_scroll_style(SH.menu_list);
    lv_obj_add_event_cb(SH.menu_list, lp_bg_cb, LV_EVENT_CLICKED, NULL);
    menu_fill(NULL);

    lv_group_focus_obj(SH.menu_search);
    uint32_t ms = ui_anim_ms(170);
    if(ms) {
        lv_obj_set_style_transform_pivot_x(SH.menu_list, U.w / 2, 0);
        lv_obj_set_style_transform_pivot_y(SH.menu_list, U.h / 3, 0);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, SH.menu_list);
        lv_anim_set_values(&a, 0, 255);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_exec_cb(&a, anim_lp_in);
        lv_anim_start(&a);
    }
}

void shell_launchpad_toggle(void)
{
    if(SH.menu_list) ui_popover_close();
    else open_menu();
}

void shell_toggle_menu(void) { shell_launchpad_toggle(); }

/* ----------------------------------------------------------------- dock */

static void dock_click_cb(lv_event_t * e)
{
    int app = (int)(intptr_t)lv_event_get_user_data(e);
    if(ui_app_external(app)) {
        ui_ext_click(app, true);
        return;
    }
    ui_win_t * w = wm_find_app(app);
    if(!w) {
        ui_open_app(ui_apps[app].id, NULL);
        return;
    }
    /* clicar no app que ja esta na frente minimiza; senao traz/restaura */
    if(w == wm_active() && !w->minimized) wm_minimize(w);
    else wm_focus(w);
}

static int g_ctx_app;
static void ctx_new_win(void * u) { LV_UNUSED(u); ui_open_app(ui_apps[g_ctx_app].id, "nova"); }
static void ctx_close_all(void * u)
{
    LV_UNUSED(u);
    if(ui_app_external(g_ctx_app)) {
        ui_ext_close(g_ctx_app);
        return;
    }
    ui_win_t * list[32];
    int n = wm_list(list, 32);
    for(int i = n - 1; i >= 0; i--)
        if(list[i]->app == g_ctx_app) wm_request_close(list[i]);
}
static void ctx_pin(void * u) { LV_UNUSED(u); ui_toggle_pin(ui_apps[g_ctx_app].id); build_dock(); }

static void dock_ctx_cb(lv_event_t * e)
{
    g_ctx_app = (int)(intptr_t)lv_event_get_user_data(e);
    lv_point_t * pt = lv_event_get_param(e);
    menu_item_t items[4];
    int n = 0;
    bool open = wm_count_app(g_ctx_app) > 0;
    /* app externo sem comando conhecido (so a janela): nao da para abrir nem fixar */
    bool can_open = !ui_app_external(g_ctx_app) || ui_apps[g_ctx_app].exec;
    if(can_open && (!open || ui_apps[g_ctx_app].multi))
        items[n++] = (menu_item_t){ IC_PLUS, open ? "Nova janela" : "Abrir", ctx_new_win, NULL, false };
    if(can_open)
        items[n++] = (menu_item_t){ IC_DOTS, ui_is_pinned(ui_apps[g_ctx_app].id) ? "Remover da dock" : "Manter na dock", ctx_pin, NULL, false };
    if(open) items[n++] = (menu_item_t){ IC_CLOSE, "Fechar", ctx_close_all, NULL, true };
    ui_context_menu(pt->x, pt->y - S(40) * n - S(20), items, n);
}

/* margem de desenho para o icone ampliado: sem ela o LVGL recorta os filhos
 * na area do pai mesmo com OVERFLOW_VISIBLE */
static void dock_ext_cb(lv_event_t * e)
{
    lv_event_set_ext_draw_size(e, dock_item_size() * 6 / 10);
}

static void dock_add(int app)
{
    if(SH.n_dock >= MAX_APPS * 2) return;
    int32_t sz = dock_item_size();
    lv_obj_t * b = ui_box(SH.dock);
    lv_obj_set_size(b, sz, sz);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_add_event_cb(b, dock_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app);
    lv_obj_add_event_cb(b, dock_ctx_cb, UI_EVENT_CONTEXT, (void *)(intptr_t)app);
    lv_obj_add_event_cb(b, dock_ext_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(b);
    lv_obj_set_style_opa(b, LV_OPA_70, LV_STATE_PRESSED);   /* aperto: escurece um pouco */
    lv_obj_t * tile = ui_app_tile(b, app, sz);
    lv_obj_set_style_transform_pivot_x(tile, sz / 2, 0);
    lv_obj_set_style_transform_pivot_y(tile, sz, 0);        /* cresce para cima */

    /* ponto embaixo como no Mac: aberto (ponto), em foco (ponto mais forte),
     * so minimizado (vazado) */
    int nwin = wm_count_app(app);
    if(nwin) {
        bool active, all_min = true;
        if(ui_app_external(app)) {
            active = ui_ext_active(app);
            all_min = ui_ext_all_minimized(app);
        }
        else {
            ui_win_t * w = wm_find_app(app);
            active = w && w == wm_active() && !w->minimized;
            ui_win_t * list[32];
            int n = wm_list(list, 32);
            for(int i = 0; i < n; i++) if(list[i]->app == app && !list[i]->minimized) all_min = false;
        }
        lv_obj_t * ind = ui_box(b);
        lv_obj_set_size(ind, S(5), S(5));
        lv_obj_set_style_radius(ind, LV_RADIUS_CIRCLE, 0);
        if(all_min) {
            lv_obj_set_style_border_width(ind, 1, 0);
            lv_obj_set_style_border_color(ind, C(T()->text), 0);
            lv_obj_set_style_border_opa(ind, LV_OPA_70, 0);
        }
        else {
            lv_obj_set_style_bg_color(ind, C(T()->text), 0);
            lv_obj_set_style_bg_opa(ind, active ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        lv_obj_align(ind, LV_ALIGN_BOTTOM_MID, 0, S(9));
    }
    SH.dock_items[SH.n_dock] = b;
    SH.dock_tiles[SH.n_dock] = tile;
    SH.dock_scale[SH.n_dock] = 256;
    SH.dock_app[SH.n_dock++] = app;
}

/* Ampliacao ao passar o mouse: cada icone cresce conforme a distancia do
 * ponteiro ao seu centro (curva suave, alcance de ~2,5 icones). So os icones
 * cujo fator muda sao redesenhados. Desligada no modo Ultra leve. */
static int32_t dock_mag_max(void)
{
    if(U.p.perf == PERF_ULTRA || U.p.dock_mag <= 0) return 0;
    return U.p.dock_mag == 1 ? 77 : 141;   /* +30% ou +55% */
}

static void dock_magnify(int32_t x, bool inside)
{
    int32_t extra = dock_mag_max();
    int32_t sz = dock_item_size();
    int32_t range = sz * 5 / 2;
    int32_t grow[MAX_APPS * 2], total = 0;
    bool changed = false;
    for(int i = 0; i < SH.n_dock; i++) {
        int32_t s = 256;
        if(inside && extra) {
            lv_area_t a;
            lv_obj_get_coords(SH.dock_items[i], &a);
            int32_t d = LV_ABS(x - (a.x1 + a.x2) / 2);
            if(d < range) {
                int32_t f = 256 - d * 256 / range;            /* 0..256 */
                f = f * f / 256;                              /* suave nas pontas */
                s = 256 + extra * f / 256;
            }
        }
        grow[i] = sz * (s - 256) / 256;
        total += grow[i];
        if(s == SH.dock_scale[i]) continue;
        SH.dock_scale[i] = s;
        changed = true;
        lv_obj_set_style_transform_scale(SH.dock_tiles[i], s, 0);
    }
    if(!changed && lv_obj_get_style_transform_width(SH.dock, LV_PART_MAIN) == total / 2) return;
    /* afasta os vizinhos para nao se sobreporem e alarga o fundo da dock
     * (transform_width: so desenho, sem refazer o layout) */
    int32_t acc = 0;
    for(int i = 0; i < SH.n_dock; i++) {
        /* icone e o pontinho de "aberto" andam juntos (o item em si fica
         * parado, senao a distancia ao ponteiro mudaria a cada quadro) */
        int32_t dx = acc + grow[i] / 2 - total / 2;
        uint32_t nch = lv_obj_get_child_count(SH.dock_items[i]);
        for(uint32_t k = 0; k < nch; k++) lv_obj_set_style_translate_x(lv_obj_get_child(SH.dock_items[i], k), dx, 0);
        acc += grow[i];
    }
    lv_obj_set_style_transform_width(SH.dock, total / 2, 0);
}

static void anim_dock_w(void * o, int32_t v) { lv_obj_set_width(o, v); }

/* A dock tem a largura dos seus icones (cresce ao fixar/abrir apps e encolhe ao
 * tirar), centralizada, no maximo a largura da tela. Muda com animacao curta. */
static void dock_fit(void)
{
    int32_t pad = S(10), gap = lv_obj_get_style_pad_column(SH.dock, 0), w = 0;
    uint32_t n = lv_obj_get_child_count(SH.dock);
    for(uint32_t i = 0; i < n; i++) {
        lv_obj_t * c = lv_obj_get_child(SH.dock, (int32_t)i);
        if(lv_obj_check_type(c, &lv_label_class)) {
            w += lv_text_get_width(lv_label_get_text(c), strlen(lv_label_get_text(c)), U.f_small, 0);
        }
        else w += lv_obj_get_style_width(c, 0);
        if(i) w += gap;
    }
    w += 2 * pad;
    int32_t maxw = U.w - 2 * S(12);
    if(w > maxw) w = maxw;
    if(w < dock_h()) w = dock_h();
    lv_obj_set_style_pad_hor(SH.dock, pad, 0);
    lv_anim_delete(SH.dock, anim_dock_w);
    int32_t cur = lv_obj_get_width(SH.dock);
    uint32_t ms = ui_anim_ms(160);
    if(ms && cur > 0 && cur != w) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, SH.dock);
        lv_anim_set_values(&a, cur, w);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_exec_cb(&a, anim_dock_w);
        lv_anim_start(&a);
    }
    else lv_obj_set_width(SH.dock, w);
}

static void build_dock(void)
{
    if(!SH.dock) return;
    lv_obj_clean(SH.dock);
    SH.n_dock = 0;
    lv_obj_set_height(SH.dock, dock_h());
    int pinned = 0;
    for(int i = 0; i < U.p.n_pins; i++) {
        int a = ui_app_index(U.p.pins[i]);
        if(a >= 0) { dock_add(a); pinned++; }
    }
    bool sep = false;
    for(int a = 0; a < ui_n_apps; a++) {
        if(ui_is_pinned(ui_apps[a].id) || !wm_count_app(a)) continue;
        if(!sep && pinned) {
            lv_obj_t * s = ui_box(SH.dock);
            lv_obj_set_size(s, 1, dock_item_size() - S(16));
            lv_obj_set_style_bg_color(s, C(T()->edge), 0);
            lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
            sep = true;
        }
        dock_add(a);
    }
    if(!SH.n_dock) ui_label(SH.dock, "Fixe aplicativos pelo menu beleleuOS", U.f_small, TX_DIM);
    dock_fit();
}

void shell_dock_refresh(void)
{
    build_dock();
    if(SH.app_lbl) {
        /* app em foco: um externo (Firefox...) se o compositor diz que esta na
         * frente, senao a janela interna ativa */
        ui_win_t * w = wm_active();
        const char * ext = ui_ext_active_name();
        const char * nm = ext ? ext : w && !w->minimized ? ui_apps[w->app].name : "Área de trabalho";
        if(strcmp(lv_label_get_text(SH.app_lbl), nm)) lv_label_set_text(SH.app_lbl, nm);
    }
}

static void dock_set_hidden(bool hide)
{
    if(!SH.dock || hide == SH.dock_hidden) return;
    SH.dock_hidden = hide;
    int32_t off = hide ? dock_h() + S(16) : 0;
    uint32_t ms = ui_anim_ms(140);
    lv_anim_delete(SH.dock, anim_dock_ty);   /* so a de esconder; a de largura continua */
    if(ms) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, SH.dock);
        lv_anim_set_values(&a, lv_obj_get_style_translate_y(SH.dock, 0), off);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_exec_cb(&a, anim_dock_ty);
        lv_anim_start(&a);
    }
    else lv_obj_set_style_translate_y(SH.dock, off, 0);
    if(SH.dock_tip) lv_obj_add_flag(SH.dock_tip, LV_OBJ_FLAG_HIDDEN);
}

void shell_pointer_moved(int32_t x, int32_t y)
{
    if(!SH.dock) return;
    bar_menu_hover(x, y);
    /* ocultar automaticamente: aparece com o ponteiro na borda de baixo */
    if(U.p.dock_autohide) {
        int32_t zone = SH.dock_hidden ? S(3) : dock_h() + S(24);
        bool want_hide = y < U.h - zone && !ui_popover_open();
        dock_set_hidden(want_hide);
    }
    else if(SH.dock_hidden) dock_set_hidden(false);

    /* ampliacao: dentro da faixa da dock (um pouco acima dela tambem) */
    bool in_band = false;
    if(!SH.dock_hidden && SH.n_dock && !ui_popover_open()) {
        lv_area_t da;
        lv_obj_get_coords(SH.dock, &da);
        in_band = x >= da.x1 - S(20) && x <= da.x2 + S(20) && y >= da.y1 - S(14) && y <= da.y2;
    }
    dock_magnify(x, in_band);

    /* dica com o nome do app sobre o icone */
    int hit = -1;
    if(!SH.dock_hidden) {
        for(int i = 0; i < SH.n_dock; i++) {
            lv_area_t a;
            lv_obj_get_coords(SH.dock_items[i], &a);
            if(x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2) { hit = i; break; }
        }
    }
    static int last = -2;
    if(hit == last) return;
    last = hit;
    if(hit < 0 || ui_popover_open()) {
        if(SH.dock_tip) lv_obj_add_flag(SH.dock_tip, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(!SH.dock_tip) {
        SH.dock_tip = ui_box(U.overlay);
        ui_glass(SH.dock_tip, S(6));
        if(ui_glass_on()) lv_obj_set_style_bg_opa(SH.dock_tip, LV_OPA_90, 0);
        lv_obj_set_style_pad_hor(SH.dock_tip, S(10), 0);
        lv_obj_set_style_pad_ver(SH.dock_tip, S(5), 0);
        lv_obj_set_size(SH.dock_tip, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        ui_label(SH.dock_tip, "", U.f_small, TX_NORMAL);
    }
    lv_label_set_text(lv_obj_get_child(SH.dock_tip, 0), ui_apps[SH.dock_app[hit]].name);
    lv_obj_remove_flag(SH.dock_tip, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(SH.dock_tip);
    lv_area_t a;
    lv_obj_get_coords(SH.dock_items[hit], &a);
    int32_t tw = lv_obj_get_width(SH.dock_tip);
    int32_t grow = (a.y2 - a.y1) * (SH.dock_scale[hit] - 256) / 256;   /* icone ampliado */
    lv_obj_set_pos(SH.dock_tip, (a.x1 + a.x2) / 2 - tw / 2, a.y1 - grow - lv_obj_get_height(SH.dock_tip) - S(10));
}

/* ------------------------------------------------- area de trabalho */

static void desk_conf_path(char * out, size_t n)
{
    snprintf(out, n, "%s/.config/beleleu-desktop", U.home);
}

typedef struct { char name[256]; int32_t x, y; } dpos_t;

static int pos_load(dpos_t ** out)
{
    char p[FS_PATH];
    desk_conf_path(p, sizeof p);
    *out = NULL;
    FILE * f = fopen(p, "r");
    if(!f) return 0;
    int n = 0, cap = 0;
    char line[400];
    while(fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char * tab1 = strchr(line, '\t');
        if(!tab1) continue;
        char * tab2 = strchr(tab1 + 1, '\t');
        if(!tab2) continue;
        if(n == cap) {
            cap = cap ? cap * 2 : 32;
            dpos_t * nv = realloc(*out, sizeof(dpos_t) * cap);
            if(!nv) break;
            *out = nv;
        }
        *tab2 = 0;
        snprintf((*out)[n].name, sizeof(*out)[n].name, "%s", tab2 + 1);
        (*out)[n].x = atoi(line);
        (*out)[n].y = atoi(tab1 + 1);
        n++;
    }
    fclose(f);
    return n;
}

static void pos_save(void)
{
    char p[FS_PATH], dir[FS_PATH];
    snprintf(dir, sizeof dir, "%s/.config", U.home);
#ifdef _WIN32
    mkdir(dir);
#else
    mkdir(dir, 0755);
#endif
    desk_conf_path(p, sizeof p);
    FILE * f = fopen(p, "w");
    if(!f) return;
    for(int i = 0; i < g_n_icons; i++)
        fprintf(f, "%d\t%d\t%s\n", (int)lv_obj_get_x(g_icons[i].obj), (int)lv_obj_get_y(g_icons[i].obj),
                g_icons[i].name);
    fclose(f);
#ifndef _WIN32
    if(U.uid > 0 && chown(p, (uid_t)U.uid, (gid_t)U.gid) != 0) LV_LOG_WARN("chown");
#endif
}

static int32_t cell_w(void) { return S(U.p.icon_size == 0 ? 84 : U.p.icon_size == 1 ? 96 : 112); }
static int32_t cell_h(void) { return S(U.p.icon_size == 0 ? 82 : U.p.icon_size == 1 ? 94 : 112); }

static void grid_pos(int idx, int32_t * x, int32_t * y)
{
    int32_t top = shell_top_h() + S(10);
    int32_t rows = (U.h - top - S(20) - (U.p.dock_autohide ? 0 : dock_h() + S(14))) / cell_h();
    if(rows < 1) rows = 1;
    *x = S(10) + (idx / rows) * cell_w();
    *y = top + (idx % rows) * cell_h();
}

static void icon_select(dicon_t * d, bool sel)
{
    d->selected = sel;
    lv_obj_t * lbl = lv_obj_get_child(d->obj, 1);
    if(sel) {
        lv_obj_add_style(d->obj, ui_st_sel(), 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    }
    else {
        lv_obj_remove_style(d->obj, ui_st_sel(), 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    }
}

static void select_none(void)
{
    for(int i = 0; i < g_n_icons; i++) if(g_icons[i].selected) icon_select(&g_icons[i], false);
}

static dicon_t * icon_of(lv_obj_t * o)
{
    for(int i = 0; i < g_n_icons; i++) if(g_icons[i].obj == o) return &g_icons[i];
    return NULL;
}

static void icon_path(const dicon_t * d, char * out, size_t n) { fs_join(out, n, SH.desk_dir, d->name); }

static void icon_press_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    if(!d) return;
    d->moved = false;
    if(input_mods() & MOD_CTRL) icon_select(d, !d->selected);
    else if(!d->selected) {
        select_none();
        icon_select(d, true);
    }
    lv_group_focus_obj(d->obj);
}

static void icon_drag_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    lv_indev_t * in = lv_indev_active();
    if(!d || !in) return;
    lv_point_t v;
    lv_indev_get_vect(in, &v);
    if(!v.x && !v.y) return;
    d->moved = true;
    for(int i = 0; i < g_n_icons; i++)
        if(g_icons[i].selected) {
            lv_obj_t * o = g_icons[i].obj;
            int32_t x = LV_CLAMP(0, lv_obj_get_x(o) + v.x, U.w - cell_w());
            int32_t y = LV_CLAMP(shell_top_h(), lv_obj_get_y(o) + v.y, U.h - cell_h());
            lv_obj_set_pos(o, x, y);
        }
}

static void icon_release_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    if(d && d->moved) {
        /* encaixa na grade */
        for(int i = 0; i < g_n_icons; i++)
            if(g_icons[i].selected) {
                lv_obj_t * o = g_icons[i].obj;
                int32_t gx = ((lv_obj_get_x(o) - S(10) + cell_w() / 2) / cell_w()) * cell_w() + S(10);
                int32_t top = shell_top_h() + S(10);
                int32_t gy = ((lv_obj_get_y(o) - top + cell_h() / 2) / cell_h()) * cell_h() + top;
                lv_obj_set_pos(o, LV_MAX(S(10), gx), LV_MAX(top, gy));
            }
        pos_save();
    }
}

static void icon_click_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    if(!d || d->moved) return;
    if(ui_double_click(d->obj)) {
        char p[FS_PATH];
        icon_path(d, p, sizeof p);
        open_path(p);
    }
}

/* acoes */
static void desk_open_sel(void * u)
{
    LV_UNUSED(u);
    for(int i = 0; i < g_n_icons; i++)
        if(g_icons[i].selected) {
            char p[FS_PATH];
            icon_path(&g_icons[i], p, sizeof p);
            open_path(p);
        }
}

static char g_rename_path[FS_PATH];
static void rename_done(const char * txt, void * u)
{
    LV_UNUSED(u);
    if(fs_rename(g_rename_path, txt)) desk_refresh(true);
}

static void desk_rename(void * u)
{
    LV_UNUSED(u);
    for(int i = 0; i < g_n_icons; i++)
        if(g_icons[i].selected) {
            icon_path(&g_icons[i], g_rename_path, sizeof g_rename_path);
            ui_prompt("Renomear", g_icons[i].name, "Renomear", rename_done, NULL);
            return;
        }
}

static void desk_delete_now(void * u)
{
    LV_UNUSED(u);
    for(int i = 0; i < g_n_icons; i++)
        if(g_icons[i].selected) {
            char p[FS_PATH];
            icon_path(&g_icons[i], p, sizeof p);
            fs_delete(p);
        }
    desk_refresh(true);
}

static void desk_delete(void * u)
{
    LV_UNUSED(u);
    int n = 0;
    const char * one = NULL;
    for(int i = 0; i < g_n_icons; i++) if(g_icons[i].selected) { n++; one = g_icons[i].name; }
    if(!n) return;
    char t[320];
    if(n == 1) snprintf(t, sizeof t, "\"%s\" será apagado definitivamente.", one);
    else snprintf(t, sizeof t, "%d itens serão apagados definitivamente.", n);
    ui_confirm("Excluir?", t, "Excluir", desk_delete_now, NULL);
}

static void desk_copy(void * cut)
{
    const char * paths[256];
    static char buf[256][FS_PATH];
    int n = 0;
    for(int i = 0; i < g_n_icons && n < 256; i++)
        if(g_icons[i].selected) {
            icon_path(&g_icons[i], buf[n], FS_PATH);
            paths[n] = buf[n];
            n++;
        }
    fs_clip_set(paths, n, cut != NULL);
}

static void desk_paste(void * u)
{
    LV_UNUSED(u);
    fs_clip_paste(SH.desk_dir);
    desk_refresh(true);
}

static void desk_new_folder(void * u)
{
    LV_UNUSED(u);
    char p[FS_PATH];
    if(fs_new_folder(SH.desk_dir, p, sizeof p)) {
        desk_refresh(true);
        snprintf(g_rename_path, sizeof g_rename_path, "%s", p);
        ui_prompt("Nome da nova pasta", path_base(p), "Criar", rename_done, NULL);
    }
}

static void desk_new_file(void * u)
{
    LV_UNUSED(u);
    char p[FS_PATH];
    if(fs_new_file(SH.desk_dir, p, sizeof p)) {
        desk_refresh(true);
        snprintf(g_rename_path, sizeof g_rename_path, "%s", p);
        ui_prompt("Nome do novo documento", path_base(p), "Criar", rename_done, NULL);
    }
}

static void desk_arrange(void * u)
{
    LV_UNUSED(u);
    for(int i = 0; i < g_n_icons; i++) {
        int32_t x, y;
        grid_pos(i, &x, &y);
        lv_obj_set_pos(g_icons[i].obj, x, y);
    }
    pos_save();
}

static void desk_terminal(void * u) { LV_UNUSED(u); ui_open_app("terminal", SH.desk_dir); }
static void desk_files(void * u) { LV_UNUSED(u); ui_open_app("arquivos", SH.desk_dir); }
static void desk_wall(void * u) { LV_UNUSED(u); ui_open_app("ajustes", "aparencia"); }
static void desk_reload(void * u) { LV_UNUSED(u); desk_refresh(true); }

static void icon_ctx_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    if(!d) return;
    if(!d->selected) {
        select_none();
        icon_select(d, true);
    }
    lv_point_t * pt = lv_event_get_param(e);
    static const menu_item_t items[] = {
        { IC_FOLDER_OPEN, "Abrir", desk_open_sel, NULL, false },
        { NULL, NULL, NULL, NULL, false },
        { IC_CUT, "Recortar", desk_copy, (void *)1, false },
        { IC_COPY, "Copiar", desk_copy, NULL, false },
        { IC_PEN, "Renomear", desk_rename, NULL, false },
        { NULL, NULL, NULL, NULL, false },
        { IC_TRASH, "Excluir", desk_delete, NULL, true },
    };
    ui_context_menu(pt->x, pt->y, items, 7);
}

static void desk_ctx_cb(lv_event_t * e)
{
    lv_point_t * pt = lv_event_get_param(e);
    select_none();
    menu_item_t items[12];
    int n = 0;
    items[n++] = (menu_item_t){ IC_FILE_TEXT, "Novo documento", desk_new_file, NULL, false };
    items[n++] = (menu_item_t){ IC_FOLDER_PLUS, "Nova pasta", desk_new_folder, NULL, false };
    if(fs_clip_has()) items[n++] = (menu_item_t){ IC_PASTE, "Colar", desk_paste, NULL, false };
    items[n++] = (menu_item_t){ NULL, NULL, NULL, NULL, false };
    items[n++] = (menu_item_t){ IC_BARS, "Organizar ícones", desk_arrange, NULL, false };
    items[n++] = (menu_item_t){ IC_SYNC, "Atualizar", desk_reload, NULL, false };
    items[n++] = (menu_item_t){ NULL, NULL, NULL, NULL, false };
    items[n++] = (menu_item_t){ IC_TERMINAL, "Abrir terminal aqui", desk_terminal, NULL, false };
    items[n++] = (menu_item_t){ IC_FOLDER_OPEN, "Abrir no Arquivos", desk_files, NULL, false };
    items[n++] = (menu_item_t){ IC_PALETTE, "Mudar papel de parede", desk_wall, NULL, false };
    ui_context_menu(pt->x, pt->y, items, n);
}

static void icon_key_cb(lv_event_t * e)
{
    uint32_t k = lv_event_get_key(e);
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    if(!d) return;
    if(k == LV_KEY_ENTER) {
        if(!d->selected) { select_none(); icon_select(d, true); }
        desk_open_sel(NULL);
    }
}

static void icon_focus_cb(lv_event_t * e)
{
    dicon_t * d = icon_of(lv_event_get_current_target(e));
    lv_indev_t * in = lv_indev_active();
    if(d && in && lv_indev_get_type(in) == LV_INDEV_TYPE_KEYPAD) {
        select_none();
        icon_select(d, true);
    }
}

/* selecao por retangulo no fundo */
static void desk_press_cb(lv_event_t * e)
{
    lv_indev_t * in = lv_indev_active();
    if(!in) return;
    if(!(input_mods() & MOD_CTRL)) select_none();
    lv_indev_get_point(in, &SH.rub_start);
    SH.rubbering = true;
    LV_UNUSED(e);
}

static void desk_pressing_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    lv_indev_t * in = lv_indev_active();
    if(!in || !SH.rubbering) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_area_t r = { LV_MIN(p.x, SH.rub_start.x), LV_MIN(p.y, SH.rub_start.y),
                    LV_MAX(p.x, SH.rub_start.x), LV_MAX(p.y, SH.rub_start.y) };
    if(lv_area_get_width(&r) < 4 && lv_area_get_height(&r) < 4) return;
    if(!SH.rubber) {
        SH.rubber = ui_box(U.desk);
        lv_obj_set_style_bg_color(SH.rubber, C(ui_accent()), 0);
        lv_obj_set_style_bg_opa(SH.rubber, LV_OPA_20, 0);
        lv_obj_set_style_border_color(SH.rubber, C(ui_accent()), 0);
        lv_obj_set_style_border_width(SH.rubber, 1, 0);
    }
    lv_obj_set_pos(SH.rubber, r.x1, r.y1);
    lv_obj_set_size(SH.rubber, lv_area_get_width(&r), lv_area_get_height(&r));
    for(int i = 0; i < g_n_icons; i++) {
        lv_area_t a, out;
        lv_obj_get_coords(g_icons[i].obj, &a);
        bool hit = lv_area_intersect(&out, &a, &r);
        if(hit != g_icons[i].selected) icon_select(&g_icons[i], hit);
    }
}

static void desk_release_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    SH.rubbering = false;
    if(SH.rubber) {
        lv_obj_delete(SH.rubber);
        SH.rubber = NULL;
    }
    shell_set_keyboard_desktop();
}

static void desk_refresh(bool force)
{
    struct stat st;
    if(stat(SH.desk_dir, &st) != 0) return;
    if(!force && st.st_mtime == SH.desk_mtime) return;
    SH.desk_mtime = st.st_mtime;

    /* guarda selecao */
    char ** sel = NULL;
    int nsel = 0;
    for(int i = 0; i < g_n_icons; i++)
        if(g_icons[i].selected) {
            char ** ns = realloc(sel, sizeof(char *) * (nsel + 1));
            if(!ns) break;
            sel = ns;
            sel[nsel++] = strdup(g_icons[i].name);
        }
    for(int i = 0; i < g_n_icons; i++) lv_obj_delete(g_icons[i].obj);
    free(g_icons);
    g_icons = NULL;
    g_n_icons = 0;

    fs_ent_t * ents;
    int n = fs_list(SH.desk_dir, &ents, false);
    if(n > 0) {
        g_icons = calloc((size_t)n, sizeof(dicon_t));
        dpos_t * pos;
        int np = pos_load(&pos);
        lv_group_t * prev = ui_get_group();
        ui_set_group(SH.desk_group);
        int auto_idx = 0;
        for(int i = 0; i < n && g_icons; i++) {
            dicon_t * d = &g_icons[g_n_icons++];
            snprintf(d->name, sizeof d->name, "%s", ents[i].name);
            lv_obj_t * o = ui_button(U.desk, S(8), icon_click_cb, NULL);
            d->obj = o;
            lv_obj_set_size(o, cell_w() - S(6), LV_SIZE_CONTENT);
            lv_obj_set_style_pad_ver(o, S(6), 0);
            lv_obj_set_style_pad_hor(o, S(4), 0);
            lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(o, S(4), 0);
            const char * ic = ents[i].is_dir ? IC_FOLDER : is_image_name(d->name) ? IC_IMAGE :
                              is_text_name(d->name) ? IC_FILE_TEXT : IC_FILE;
            lv_obj_t * il = ui_label(o, ic, U.f_icon_big, ents[i].is_dir ? TX_ACCENT : TX_NORMAL);
            LV_UNUSED(il);
            lv_obj_t * nl = ui_label(o, d->name, U.f_small, TX_NORMAL);
            lv_obj_set_width(nl, lv_pct(100));
            lv_obj_set_style_text_align(nl, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
            lv_obj_set_style_max_height(nl, S(34), 0);
            /* sombra no texto nao existe no LVGL: contorno sutil para ler sobre o fundo */
            lv_obj_add_event_cb(o, icon_press_cb, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(o, icon_drag_cb, LV_EVENT_PRESSING, NULL);
            lv_obj_add_event_cb(o, icon_release_cb, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(o, icon_ctx_cb, UI_EVENT_CONTEXT, NULL);
            lv_obj_add_event_cb(o, icon_key_cb, LV_EVENT_KEY, NULL);
            lv_obj_add_event_cb(o, icon_focus_cb, LV_EVENT_FOCUSED, NULL);
            int32_t x = -1, y = -1;
            for(int k = 0; k < np; k++)
                if(!strcmp(pos[k].name, d->name)) { x = pos[k].x; y = pos[k].y; break; }
            if(x < 0 || x > U.w - S(40) || y < shell_top_h() || y > U.h - S(40)) {
                /* proxima celula livre da grade */
                for(;;) {
                    grid_pos(auto_idx++, &x, &y);
                    bool busy = false;
                    for(int k = 0; k < g_n_icons - 1 && !busy; k++)
                        busy = lv_obj_get_x(g_icons[k].obj) == x && lv_obj_get_y(g_icons[k].obj) == y;
                    if(!busy || auto_idx > 500) break;
                }
            }
            lv_obj_set_pos(o, x, y);
            for(int k = 0; k < nsel; k++) if(!strcmp(sel[k], d->name)) icon_select(d, true);
        }
        free(pos);
        ui_set_group(prev);
    }
    free(ents);
    for(int k = 0; k < nsel; k++) free(sel[k]);
    free(sel);
}

void shell_desktop_refresh(void) { desk_refresh(true); }

static void desk_timer(lv_timer_t * t)
{
    LV_UNUSED(t);
    desk_refresh(false);
}

/* tecla Delete/F2 com icones selecionados (vem do ui_key_hook) */
bool shell_desk_key(uint32_t key, int linux_code)
{
    if(wm_active() && !wm_active()->minimized) return false;
    bool any = false;
    for(int i = 0; i < g_n_icons; i++) any |= g_icons[i].selected;
    if(!any) return false;
    if(key == LV_KEY_DEL) { desk_delete(NULL); return true; }
    if(linux_code == 60 /* KEY_F2 */) { desk_rename(NULL); return true; }
    return false;
}

/* --------------------------------------------------------------- tela */

static void bar_ctx_cb(lv_event_t * e) { LV_UNUSED(e); }
static void spot_click_cb(lv_event_t * e) { LV_UNUSED(e); spotlight_toggle(); }
static void cc_click_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    if(ui_popover_open()) ui_popover_close();
    else control_center_open();
}

static lv_obj_t * bar_btn(lv_obj_t * parent, lv_event_cb_t cb)
{
    lv_obj_t * b = ui_button(parent, S(6), cb, NULL);
    lv_group_remove_obj(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, S(24));
    lv_obj_set_style_pad_hor(b, S(9), 0);
    lv_obj_set_style_radius(b, S(5), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(6), 0);
    return b;
}

void shell_build(void)
{
    /* timers da tela anterior */
    if(SH.t_clock) lv_timer_delete(SH.t_clock);
    if(SH.t_status) lv_timer_delete(SH.t_status);
    if(SH.t_desk) lv_timer_delete(SH.t_desk);
    lv_obj_t * old = U.scr;
    lv_image_dsc_t * old_wall = SH.wall_dsc;
    if(SH.desk_group) {
        if(U.keypad && lv_indev_get_group(U.keypad) == SH.desk_group) lv_indev_set_group(U.keypad, NULL);
        lv_group_delete(SH.desk_group);
    }
    memset(&SH, 0, sizeof SH);
    free(g_icons);
    g_icons = NULL;
    g_n_icons = 0;
    ui_toasts_reset();

    ui_styles_apply();
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui_root_style(scr);
    U.scr = scr;

    U.wall = lv_image_create(scr);
    lv_obj_remove_flag(U.wall, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(U.wall, LV_OBJ_FLAG_HIDDEN);

    U.desk = ui_box(scr);
    lv_obj_set_size(U.desk, U.w, U.h);
    lv_obj_add_flag(U.desk, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(U.desk, desk_press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(U.desk, desk_pressing_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(U.desk, desk_release_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(U.desk, desk_ctx_cb, UI_EVENT_CONTEXT, NULL);

    U.wins = ui_box(scr);
    lv_obj_set_size(U.wins, U.w, U.h);

    /* barra superior */
    SH.bar = ui_box(scr);
    lv_obj_set_size(SH.bar, U.w, shell_top_h());
    ui_glass(SH.bar, 0);
    lv_obj_set_style_border_side(SH.bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_add_flag(SH.bar, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(SH.bar, bar_ctx_cb, UI_EVENT_CONTEXT, NULL);
    lv_obj_set_flex_flow(SH.bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(SH.bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(SH.bar, S(4), 0);
    lv_obj_set_style_pad_column(SH.bar, S(2), 0);

    ui_set_group(NULL);
    /* logo do beleleuOS: anel com um ponto (desenhado, sem fonte) */
    SH.start = bar_btn(SH.bar, logo_menu_cb);
    lv_obj_set_style_pad_hor(SH.start, S(10), 0);
    lv_obj_t * ring = ui_box(SH.start);
    lv_obj_set_size(ring, S(15), S(15));
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, S(2) > 2 ? S(2) : 2, 0);
    lv_obj_set_style_border_color(ring, C(T()->text), 0);
    SH.logo_ring = ring;
    lv_obj_t * dot = ui_box(ring);
    SH.logo_dot = dot;
    lv_obj_set_size(dot, S(5), S(5));
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, C(ui_accent()), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_center(dot);

    SH.app_btn = bar_btn(SH.bar, app_menu_cb);
    SH.app_lbl = ui_label(SH.app_btn, "Área de trabalho", U.f_semi, TX_NORMAL);
    static const char * MT[] = { "Janela", "Ir", "Ajuda" };
    static const lv_event_cb_t MC[] = { win_menu_cb, go_menu_cb, help_menu_cb };
    for(int i = 0; i < 3; i++) {
        SH.menu_btns[i] = bar_btn(SH.bar, MC[i]);
        ui_label(SH.menu_btns[i], MT[i], U.f_base, TX_NORMAL);
    }
    ui_spacer(SH.bar);

    lv_obj_t * spb = bar_btn(SH.bar, spot_click_cb);
    ui_label(spb, IC_SEARCH, NULL, TX_NORMAL);
    SH.net_btn = bar_btn(SH.bar, net_click_cb);
    SH.net_ic = ui_label(SH.net_btn, IC_WIRED, NULL, TX_DIM);
    SH.bat_btn = bar_btn(SH.bar, bat_click_cb);
    SH.bat_lbl = ui_label(SH.bat_btn, "", U.f_small, TX_NORMAL);
    lv_obj_add_flag(SH.bat_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t * ccb = bar_btn(SH.bar, cc_click_cb);
    ui_label(ccb, IC_SLIDERS, NULL, TX_NORMAL);
    SH.bell_btn = bar_btn(SH.bar, bell_click_cb);
    SH.bell_lbl = ui_label(SH.bell_btn, IC_BELL, NULL, TX_DIM);
    lv_obj_t * cb = bar_btn(SH.bar, clock_click_cb);
    SH.clock = ui_label(cb, "", U.f_semi, TX_NORMAL);

    /* dock */
    SH.dock = ui_box(scr);
    lv_obj_set_size(SH.dock, 0, dock_h());      /* largura: dock_fit() em build_dock */
    lv_obj_align(SH.dock, LV_ALIGN_BOTTOM_MID, 0, -S(10));
    ui_glass(SH.dock, S(20));
    lv_obj_add_flag(SH.dock, LV_OBJ_FLAG_CLICKABLE | NO_HOVER | LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_add_event_cb(SH.dock, dock_ext_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(SH.dock);
    lv_obj_set_flex_flow(SH.dock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(SH.dock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(SH.dock, S(8), 0);

    U.overlay = ui_box(scr);
    lv_obj_set_size(U.overlay, U.w, U.h);

    SH.desk_group = lv_group_create();
    lv_group_set_wrap(SH.desk_group, true);
    snprintf(SH.desk_dir, sizeof SH.desk_dir, "%s/Desktop", U.home);
    if(!fs_is_dir(SH.desk_dir)) {
#ifdef _WIN32
        mkdir(SH.desk_dir);
#else
        mkdir(SH.desk_dir, 0755);
        if(U.uid > 0 && chown(SH.desk_dir, (uid_t)U.uid, (gid_t)U.gid) != 0) LV_LOG_WARN("chown Desktop");
#endif
    }

    lv_screen_load(scr);
    if(old) lv_obj_delete(old);
    img_dsc_free(old_wall);
    SH.wall_dsc = NULL;
    shell_wall_changed();
    if(!SH.wall_dsc && U.p.wallpaper != WALL_SOLID) {
        /* imagem falhou: cai no degrade */
        int keep = U.p.wallpaper;
        U.p.wallpaper = WALL_GRADIENT;
        shell_wall_changed();
        U.p.wallpaper = keep;
    }

    clock_tick(NULL);
    SH.t_clock = lv_timer_create(clock_tick, U.p.clock_seconds ? 1000 : 2000, NULL);
    update_status(NULL);
    SH.t_status = lv_timer_create(update_status, 5000, NULL);
    desk_refresh(true);
    SH.t_desk = lv_timer_create(desk_timer, 3000, NULL);
    build_dock();
    shell_notif_changed();
    shell_set_keyboard_desktop();
    if(U.p.dock_autohide) dock_set_hidden(true);
    labwc_sync_margins();
}

/* reaplica preferencias visuais sem fechar nada */
void shell_rebuild(void)
{
    ui_fonts_pick();
    ui_styles_apply();
    shell_wall_changed();
    if(SH.logo_ring) lv_obj_set_style_border_color(SH.logo_ring, C(T()->text), 0);
    if(SH.logo_dot) lv_obj_set_style_bg_color(SH.logo_dot, C(ui_accent()), 0);
    lv_obj_set_height(SH.dock, dock_h());
    if(!U.p.dock_autohide) dock_set_hidden(false);
    else dock_set_hidden(true);
    build_dock();
    desk_refresh(true);
    wm_relayout();
    labwc_sync_margins();
}

void shell_exit_session(void)
{
    ui_popover_close();
    if(ui_dialog_open()) ui_dialog_cancel();
    wm_close_all();
    if(SH.t_clock) lv_timer_delete(SH.t_clock);
    if(SH.t_status) lv_timer_delete(SH.t_status);
    if(SH.t_desk) lv_timer_delete(SH.t_desk);
    if(U.keypad && lv_indev_get_group(U.keypad) == SH.desk_group) lv_indev_set_group(U.keypad, NULL);
    if(SH.desk_group) lv_group_delete(SH.desk_group);
    lv_image_dsc_t * wall = SH.wall_dsc;
    memset(&SH, 0, sizeof SH);
    free(g_icons);          /* os objetos somem junto com a tela */
    g_icons = NULL;
    g_n_icons = 0;
    fs_clip_set(NULL, 0, false);
    login_show();           /* apaga a tela antiga */
    img_dsc_free(wall);
}

/* ------------------------------------------------------------- teclado */

bool ui_key_hook(uint32_t key, const char * utf8, int mods, int code)
{
    LV_UNUSED(utf8);
    /* atalhos globais */
    if((mods & MOD_ALT) && code == 15 /* KEY_TAB */) { ui_popover_close(); wm_cycle(); return true; }
    if((mods & MOD_ALT) && code == 62 /* KEY_F4 */) { if(wm_active()) wm_request_close(wm_active()); return true; }
    if((mods & MOD_CTRL) && (mods & MOD_ALT) && code == 20 /* KEY_T */) { ui_open_app("terminal", NULL); return true; }
    if((mods & MOD_SUPER) && code == 18 /* KEY_E */) { ui_open_app("arquivos", NULL); return true; }
    if((mods & MOD_SUPER) && code == 32 /* KEY_D */) {
        ui_win_t * list[32];
        int n = wm_list(list, 32);
        for(int i = 0; i < n; i++) wm_minimize(list[i]);
        return true;
    }
    /* Ctrl+Espaco ou Super+Espaco: busca */
    if(code == 57 /* KEY_SPACE */ && (mods & (MOD_CTRL | MOD_SUPER)) && !(mods & MOD_ALT)) { spotlight_toggle(); return true; }
    if(code == 125 || code == 126) { shell_launchpad_toggle(); return true; }   /* tecla Super sozinha: Launchpad */
    if(spotlight_open() && spotlight_key(key)) return true;
    if(key == LV_KEY_ESC && spotlight_open()) { spotlight_toggle(); return true; }
    if(key == LV_KEY_ESC && ui_popover_open()) { ui_popover_close(); return true; }
    if(spotlight_open()) return false;
    if(ui_dialog_open() || ui_popover_open()) return false;

    ui_win_t * w = wm_active();
    if(w && !w->minimized && w->on_key && w->on_key(w, key, utf8, mods)) return true;
    if(!w || w->minimized) return shell_desk_key(key, code);
    return false;
}
