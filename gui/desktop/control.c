/*
 * control.c - Central de Controle (botao da barra de cima)
 *
 * So mostra o que o sistema tem de verdade:
 *   Som      wpctl (PipeWire) ou amixer (ALSA)
 *   Brilho   /sys/class/backlight (escrita direta ou brightnessctl)
 *   Wi-Fi    nmcli, se existir uma placa sem fio
 *   Bluetooth bluetoothctl, se houver adaptador em /sys/class/bluetooth
 * e sempre: modo escuro, economia (Ultra leve), vidro e Ajustes.
 * Os comandos rodam com fork+exec (sem shell) e um limite de 1,5 s.
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static struct {
    /* som */
    int snd;            /* 0 nenhum, 1 wpctl, 2 amixer */
    int vol;            /* 0..100 */
    bool muted;
    lv_obj_t * vol_ic;
    /* brilho */
    char bl_dir[160];
    int bl_max, bl_pct;
    /* wifi / bluetooth */
    bool wifi_hw, wifi_on;
    char ssid[64];
    bool bt_hw, bt_on;
    uint32_t last_set;
} CC;

/* ------------------------------------------------------------ comandos */

static bool have(const char * name)
{
#ifdef __linux__
    static const char * const dirs[] = { "/usr/bin", "/bin", "/usr/sbin", "/sbin", "/opt/bin" };
    char p[96];
    for(size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        snprintf(p, sizeof p, "%s/%s", dirs[i], name);
        if(access(p, X_OK) == 0) return true;
    }
    return false;
#else
    LV_UNUSED(name);
    return true;   /* previa: mostra tudo */
#endif
}

/* roda argv e guarda a saida (ate n-1 bytes); devolve o codigo de saida */
static int capture(char * const argv[], char * out, size_t n)
{
    out[0] = 0;
#ifdef __linux__
    int fd[2];
    if(pipe(fd) < 0) return -1;
    pid_t pid = fork();
    if(pid < 0) {
        close(fd[0]);
        close(fd[1]);
        return -1;
    }
    if(pid == 0) {
        dup2(fd[1], 1);
        dup2(fd[1], 2);
        close(fd[0]);
        close(fd[1]);
        setenv("LC_ALL", "C", 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fd[1]);
    size_t len = 0;
    uint32_t t0 = lv_tick_get();
    for(;;) {
        uint32_t el = lv_tick_elaps(t0);
        if(el >= 1500) {
            kill(pid, SIGKILL);
            break;
        }
        struct pollfd p = { fd[0], POLLIN, 0 };
        int r = poll(&p, 1, (int)(1500 - el));
        if(r < 0 && errno == EINTR) continue;
        if(r <= 0) continue;
        char buf[256];
        ssize_t k = read(fd[0], buf, sizeof buf);
        if(k < 0 && errno == EINTR) continue;
        if(k <= 0) break;
        for(ssize_t i = 0; i < k && len + 1 < n; i++) out[len++] = buf[i];
    }
    out[len] = 0;
    close(fd[0]);
    int st = 0;
    while(waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#else
    LV_UNUSED(argv);
    return 0;
#endif
}

#define RUN(...) do { char * const _a[] = { __VA_ARGS__, NULL }; run_argv(_a, true); } while(0)

/* ----------------------------------------------------------------- som */

static void sound_read(void)
{
    CC.snd = 0;
#ifdef __linux__
    char out[512];
    if(have("wpctl")) {
        char * const a[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
        if(capture(a, out, sizeof out) == 0) {
            char * v = strstr(out, "Volume:");
            if(v) {
                CC.snd = 1;
                CC.vol = (int)(atof(v + 7) * 100.0 + 0.5);
                CC.muted = strstr(out, "MUTED") != NULL;
            }
        }
    }
    if(!CC.snd && have("amixer")) {
        char * const a[] = { "amixer", "get", "Master", NULL };
        if(capture(a, out, sizeof out) == 0) {
            /* "Mono: Playback 52 [60%] [-10.50dB] [on]" */
            char * pc = strstr(out, "%]");
            char * v = pc;
            while(v && v > out && *v != '[') v--;
            if(v && *v == '[') {
                CC.snd = 2;
                CC.vol = atoi(v + 1);
                CC.muted = strstr(out, "[off]") != NULL;
            }
        }
    }
#else
    CC.snd = 1;
    CC.vol = 60;
    CC.muted = false;
#endif
    if(CC.vol < 0) CC.vol = 0;
    if(CC.vol > 100) CC.vol = 100;
}

static void sound_set(int v)
{
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", v);
    if(CC.snd == 1) RUN("wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", pct);
    else if(CC.snd == 2) RUN("amixer", "-q", "set", "Master", pct);
    CC.vol = v;
}

static void sound_mute_toggle(void)
{
    if(CC.snd == 1) RUN("wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle");
    else if(CC.snd == 2) RUN("amixer", "-q", "set", "Master", "toggle");
    CC.muted = !CC.muted;
}

/* --------------------------------------------------------------- brilho */

static int read_int(const char * path)
{
    char b[32];
    read_line(path, b, sizeof b, "-1");
    return atoi(b);
}

static void bright_read(void)
{
    CC.bl_dir[0] = 0;
#ifdef __linux__
    DIR * d = opendir("/sys/class/backlight");
    struct dirent * e;
    while(d && (e = readdir(d))) {
        if(e->d_name[0] == '.') continue;
        char p[200];
        snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", e->d_name);
        int mx = read_int(p);
        if(mx <= 0) continue;
        snprintf(CC.bl_dir, sizeof CC.bl_dir, "/sys/class/backlight/%s", e->d_name);
        CC.bl_max = mx;
        snprintf(p, sizeof p, "%s/brightness", CC.bl_dir);
        CC.bl_pct = read_int(p) * 100 / mx;
        break;
    }
    if(d) closedir(d);
#endif
}

static void bright_set(int pct)
{
    if(!CC.bl_dir[0]) return;
    if(pct < 5) pct = 5;
    char p[200];
    snprintf(p, sizeof p, "%s/brightness", CC.bl_dir);
    FILE * f = fopen(p, "w");
    bool ok = false;
    if(f) {
        ok = fprintf(f, "%d\n", pct * CC.bl_max / 100) > 0;
        ok = (fclose(f) == 0) && ok;
    }
    if(!ok && have("brightnessctl")) {
        char v[16];
        snprintf(v, sizeof v, "%d%%", pct);
        RUN("brightnessctl", "-q", "set", v);
    }
    CC.bl_pct = pct;
}

/* ------------------------------------------------------ wifi / bluetooth */

static void radios_read(void)
{
    CC.wifi_hw = CC.bt_hw = false;
#ifdef __linux__
    char out[1024];
    if(have("nmcli")) {
        DIR * d = opendir("/sys/class/net");
        struct dirent * e;
        while(d && (e = readdir(d))) {
            char p[200];
            snprintf(p, sizeof p, "/sys/class/net/%s/wireless", e->d_name);
            if(e->d_name[0] != '.' && access(p, F_OK) == 0) CC.wifi_hw = true;
        }
        if(d) closedir(d);
    }
    if(CC.wifi_hw) {
        char * const a[] = { "nmcli", "radio", "wifi", NULL };
        capture(a, out, sizeof out);
        CC.wifi_on = strncmp(out, "enabled", 7) == 0;
        CC.ssid[0] = 0;
        if(CC.wifi_on) {
            char * const b[] = { "nmcli", "-t", "-f", "ACTIVE,SSID", "dev", "wifi", "list", "--rescan", "no", NULL };
            capture(b, out, sizeof out);
            char * l = strstr(out, "yes:");
            if(l) {
                l += 4;
                size_t k = strcspn(l, "\r\n");
                if(k >= sizeof CC.ssid) k = sizeof CC.ssid - 1;
                memcpy(CC.ssid, l, k);
                CC.ssid[k] = 0;
            }
        }
    }
    if(have("bluetoothctl")) {
        DIR * d = opendir("/sys/class/bluetooth");
        struct dirent * e;
        while(d && (e = readdir(d))) if(e->d_name[0] != '.') CC.bt_hw = true;
        if(d) closedir(d);
    }
    if(CC.bt_hw) {
        char * const a[] = { "bluetoothctl", "show", NULL };
        capture(a, out, sizeof out);
        CC.bt_on = strstr(out, "Powered: yes") != NULL;
    }
#else
    CC.wifi_hw = true;
    CC.wifi_on = true;
    snprintf(CC.ssid, sizeof CC.ssid, "Casa");
    CC.bt_hw = true;
    CC.bt_on = false;
#endif
}

/* ------------------------------------------------------------- interface */

static void reopen_async(void * u) { LV_UNUSED(u); control_center_open(); }

enum { T_WIFI, T_BT, T_DARK, T_SAVE, T_GLASS, T_DND, T_SETTINGS };

static void apply_async(void * u)
{
    int what = (int)(intptr_t)u;
    switch(what) {
        case T_WIFI:
            if(CC.wifi_on) RUN("nmcli", "radio", "wifi", "off");
            else RUN("nmcli", "radio", "wifi", "on");
            break;
        case T_BT:
            RUN("bluetoothctl", "power", CC.bt_on ? "off" : "on");
            break;
        case T_DARK:
            U.p.theme = U.p.theme == 1 ? 0 : 1;
            break;
        case T_SAVE:
            if(U.p.perf == PERF_ULTRA) U.p.perf = U.hw.suggested == PERF_ULTRA ? PERF_BALANCED : U.hw.suggested;
            else U.p.perf = PERF_ULTRA;
            U.p.perf_chosen = true;
            break;
        case T_GLASS:
            U.p.liquid = U.p.liquid == LIQUID_OFF ? LIQUID_FULL : LIQUID_OFF;
            break;
        case T_DND:
            U.p.dnd = !U.p.dnd;
            break;
    }
    if(what >= T_DARK) {
        prefs_save();
        shell_rebuild();
    }
    lv_async_call(reopen_async, NULL);
}

static void tile_cb(lv_event_t * e)
{
    int what = (int)(intptr_t)lv_event_get_user_data(e);
    ui_popover_close();
    if(what == T_SETTINGS) {
        ui_open_app("ajustes", NULL);
        return;
    }
    lv_async_call(apply_async, (void *)(intptr_t)what);
}

/* cartao de alternar: circulo com icone (cor de destaque se ligado) + texto */
static void tile(lv_obj_t * grid, int what, const char * icon, const char * title, const char * sub, bool on)
{
    const theme_t * t = T();
    lv_obj_t * b = ui_button(grid, S(14), tile_cb, (void *)(intptr_t)what);
    lv_obj_set_size(b, lv_pct(49), S(58));
    lv_obj_set_style_bg_color(b, C(t->window_alt), 0);
    lv_obj_set_style_bg_opa(b, ui_glass_on() ? 150 : LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(b, S(10), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, S(10), 0);

    lv_obj_t * c = ui_box(b);
    lv_obj_set_size(c, S(32), S(32));
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(c, on ? LV_OPA_COVER : (U.p.theme == 1 ? 30 : 40), 0);
    lv_obj_set_style_bg_color(c, on ? C(ui_accent()) : C(t->text), 0);
    lv_obj_t * ic = lv_label_create(c);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_font(ic, ui_font_icon(S(16)), 0);
    lv_obj_set_style_text_color(ic, on ? C(ui_on_accent()) : C(t->text), 0);
    lv_obj_center(ic);

    lv_obj_t * col = ui_col(b, 0);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_t * l = ui_label(col, title, U.f_semi, TX_NORMAL);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(100));
    if(sub) {
        l = ui_label(col, sub, U.f_small, TX_DIM);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, lv_pct(100));
    }
}

static void slider_style(lv_obj_t * sl)
{
    const theme_t * t = T();
    lv_obj_remove_style_all(sl);
    lv_obj_set_height(sl, S(24));
    lv_obj_set_flex_grow(sl, 1);
    lv_obj_add_flag(sl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(sl, S(12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, U.p.theme == 1 ? 30 : 40, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C(t->text), LV_PART_MAIN);
    lv_obj_set_style_radius(sl, S(12), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, U.p.theme == 1 ? C(0xFFFFFF) : C(t->text), LV_PART_INDICATOR);
    lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_bg_color(sl, C(0xFFFFFF), LV_PART_KNOB);
    lv_obj_set_style_border_width(sl, 1, LV_PART_KNOB);
    lv_obj_set_style_border_color(sl, C(t->edge), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 0, LV_PART_KNOB);
    if(ui_shadow_on()) {
        lv_obj_set_style_shadow_width(sl, S(6), LV_PART_KNOB);
        lv_obj_set_style_shadow_opa(sl, LV_OPA_30, LV_PART_KNOB);
    }
    ui_focus_style(sl);
}

static void vol_icon_update(void)
{
    if(CC.vol_ic) lv_label_set_text(CC.vol_ic, CC.muted || CC.vol == 0 ? IC_VOL_MUTE : IC_VOLUME);
}

static void vol_cb(lv_event_t * e)
{
    lv_obj_t * sl = lv_event_get_target(e);
    bool final = lv_event_get_code(e) == LV_EVENT_RELEASED;
    /* durante o arraste aplica no maximo a cada 80 ms */
    if(!final && lv_tick_elaps(CC.last_set) < 80) return;
    CC.last_set = lv_tick_get();
    sound_set(lv_slider_get_value(sl));
    vol_icon_update();
}

static void bright_cb(lv_event_t * e)
{
    lv_obj_t * sl = lv_event_get_target(e);
    bool final = lv_event_get_code(e) == LV_EVENT_RELEASED;
    if(!final && lv_tick_elaps(CC.last_set) < 80) return;
    CC.last_set = lv_tick_get();
    bright_set(lv_slider_get_value(sl));
}

static void mute_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    sound_mute_toggle();
    vol_icon_update();
}

static lv_obj_t * card(lv_obj_t * p, const char * title)
{
    lv_obj_t * c = ui_col(p, S(8));
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_style_radius(c, S(14), 0);
    lv_obj_set_style_bg_color(c, C(T()->window_alt), 0);
    lv_obj_set_style_bg_opa(c, ui_glass_on() ? 150 : LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(c, S(10), 0);
    /* o botao do slider passa um pouco da borda: nada de barra de rolagem */
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    ui_label(c, title, U.f_semi, TX_NORMAL);
    return c;
}

static lv_obj_t * slider_row(lv_obj_t * c, const char * icon, int value, int min, lv_event_cb_t cb, lv_obj_t ** ic_out)
{
    lv_obj_t * r = ui_row(c, S(10));
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_t * ic;
    if(ic_out) {
        /* icone do som: clicar alterna mudo */
        lv_obj_t * b = ui_button(r, S(8), mute_cb, NULL);
        lv_obj_set_size(b, S(28), S(28));
        ic = lv_label_create(b);
        lv_obj_center(ic);
        *ic_out = ic;
    }
    else {
        ic = lv_label_create(r);
        lv_obj_set_width(ic, S(28));
        lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_font(ic, ui_font_icon(S(16)), 0);
    lv_obj_set_style_text_color(ic, C(T()->text), 0);
    lv_obj_t * sl = lv_slider_create(r);
    slider_style(sl);
    lv_slider_set_range(sl, min, 100);
    lv_slider_set_value(sl, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, cb, LV_EVENT_RELEASED, NULL);
    return sl;
}

static void cc_closed(void * u)
{
    LV_UNUSED(u);
    CC.vol_ic = NULL;
}

void control_center_open(void)
{
    sound_read();
    bright_read();
    radios_read();

    int32_t w = S(340);
    lv_obj_t * p = ui_popover(U.w - w - S(6), shell_top_h() + S(4), w);
    ui_popover_on_close(cc_closed);
    lv_obj_set_style_pad_all(p, S(10), 0);
    lv_obj_set_style_pad_row(p, S(8), 0);
    lv_obj_set_style_radius(p, S(18), 0);

    lv_obj_t * grid = ui_box(p);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, S(8), 0);

    if(CC.wifi_hw)
        tile(grid, T_WIFI, IC_WIFI, "Wi-Fi", CC.wifi_on ? (CC.ssid[0] ? CC.ssid : "Ligado") : "Desligado", CC.wifi_on);
    if(CC.bt_hw)
        tile(grid, T_BT, IC_BLUETOOTH, "Bluetooth", CC.bt_on ? "Ligado" : "Desligado", CC.bt_on);
    bool dark = U.p.theme != 1;
    tile(grid, T_DARK, dark ? IC_MOON : IC_SUN, "Modo escuro", dark ? "Ligado" : "Desligado", dark);
    bool eco = U.p.perf == PERF_ULTRA;
    tile(grid, T_SAVE, IC_LEAF, "Economia", eco ? "Sem efeitos" : "Desligada", eco);
    bool glass = U.p.liquid != LIQUID_OFF && !eco;
    tile(grid, T_GLASS, IC_DROP, "Vidro", eco ? "Pausado na economia" : glass ? "Ligado" : "Desligado", glass);
    tile(grid, T_DND, IC_BELL, "Não perturbe", U.p.dnd ? "Avisos silenciados" : "Desligado", U.p.dnd);
    tile(grid, T_SETTINGS, IC_COG, "Ajustes", "Tudo do sistema", false);
    /* numero impar de cartoes: o ultimo ocupa a linha inteira (sem buraco) */
    uint32_t nt = lv_obj_get_child_count(grid);
    if(nt % 2) lv_obj_set_width(lv_obj_get_child(grid, nt - 1), lv_pct(100));

    if(CC.bl_dir[0]) {
        lv_obj_t * c = card(p, "Tela");
        slider_row(c, IC_SUN, CC.bl_pct, 5, bright_cb, NULL);
    }
    if(CC.snd) {
        lv_obj_t * c = card(p, "Som");
        slider_row(c, IC_VOLUME, CC.vol, 0, vol_cb, &CC.vol_ic);
        vol_icon_update();
    }
    ui_popover_fit();
}
