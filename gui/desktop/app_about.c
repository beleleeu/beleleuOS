/*
 * app_about.c - Sobre o beleleuOS
 *
 * Tudo aqui e lido do sistema na hora (os-release, uname, /proc, statvfs,
 * /proc/mounts); nada e inventado. O que nao puder ser lido aparece como
 * "desconhecido".
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <sys/statvfs.h>
#include <sys/utsname.h>
#endif

typedef struct {
    lv_obj_t * uptime;
    lv_timer_t * timer;
} about_t;

static void os_field(const char * key, char * out, size_t n)
{
    snprintf(out, n, "desconhecido");
    FILE * f = fopen("/etc/os-release", "r");
    if(!f) return;
    char line[256];
    size_t kl = strlen(key);
    while(fgets(line, sizeof line, f)) {
        if(strncmp(line, key, kl) || line[kl] != '=') continue;
        char * v = line + kl + 1;
        v[strcspn(v, "\r\n")] = 0;
        size_t l = strlen(v);
        if(l >= 2 && v[0] == '"' && v[l - 1] == '"') { v[l - 1] = 0; v++; }
        snprintf(out, n, "%s", v);
        break;
    }
    fclose(f);
}

static void uptime_text(char * out, size_t n)
{
    double up = 0;
    FILE * f = fopen("/proc/uptime", "r");
    if(!f || fscanf(f, "%lf", &up) != 1) { if(f) fclose(f); snprintf(out, n, "desconhecido"); return; }
    fclose(f);
    long s = (long)up;
    long d = s / 86400, h = (s / 3600) % 24, m = (s / 60) % 60;
    if(d) snprintf(out, n, "%ld d %ld h %ld min", d, h, m);
    else if(h) snprintf(out, n, "%ld h %ld min", h, m);
    else snprintf(out, n, "%ld min", m);
}

/* /data montado? (particao de persistencia) */
static void persist_text(char * out, size_t n)
{
    snprintf(out, n, "desligada - nada é salvo ao desligar (modo live)");
    FILE * f = fopen("/proc/mounts", "r");
    if(!f) { snprintf(out, n, "desconhecido"); return; }
    char dev[128], mnt[128], type[32];
    char line[512];
    while(fgets(line, sizeof line, f)) {
        if(sscanf(line, "%127s %127s %31s", dev, mnt, type) != 3) continue;
        if(strcmp(mnt, "/data") == 0) {
            snprintf(out, n, "ligada - %s (%s) em /data", dev, type);
            break;
        }
    }
    fclose(f);
}

static void disk_text(const char * path, char * out, size_t n)
{
#ifdef __linux__
    struct statvfs s;
    if(statvfs(path, &s) == 0 && s.f_blocks) {
        char used[24], total[24];
        unsigned long long t = (unsigned long long)s.f_blocks * s.f_frsize;
        unsigned long long a = (unsigned long long)s.f_bavail * s.f_frsize;
        human_size(t - a, used, sizeof used);
        human_size(t, total, sizeof total);
        snprintf(out, n, "%s usados de %s (%s)", used, total, path);
        return;
    }
#endif
    LV_UNUSED(path);
    snprintf(out, n, "desconhecido");
}

static lv_obj_t * row(lv_obj_t * parent, const char * icon, const char * key, const char * val)
{
    lv_obj_t * r = ui_row(parent, S(10));
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_style_pad_ver(r, S(5), 0);
    lv_obj_t * i = ui_label(r, icon, U.f_base, TX_ACCENT);
    lv_obj_set_width(i, S(20));
    lv_obj_t * k = ui_label(r, key, U.f_base, TX_DIM);
    lv_obj_set_width(k, S(130));
    lv_obj_t * v = ui_label(r, val, U.f_base, TX_NORMAL);
    lv_obj_set_flex_grow(v, 1);
    lv_label_set_long_mode(v, LV_LABEL_LONG_WRAP);
    return v;
}

static void tick(lv_timer_t * t)
{
    about_t * a = lv_timer_get_user_data(t);
    char s[64];
    uptime_text(s, sizeof s);
    lv_label_set_text(a->uptime, s);
}

static void on_close(ui_win_t * w)
{
    about_t * a = w->data;
    if(a->timer) lv_timer_delete(a->timer);
    free(a);
    w->data = NULL;
}

static void copy_cb(lv_event_t * e) { LV_UNUSED(e); ui_open_app("ajustes", "desempenho"); }

void app_about(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    about_t * a = calloc(1, sizeof *a);
    w->data = a;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    ui_scroll_style(body);
    lv_obj_set_style_pad_all(body, S(20), 0);
    lv_obj_set_style_pad_row(body, S(4), 0);

    char name[96], ver[64], s[256];
    os_field("PRETTY_NAME", name, sizeof name);
    os_field("VERSION", ver, sizeof ver);

    /* cabecalho centrado: o anel do logotipo, grande, sobre um disco em degrade */
    lv_obj_t * head = ui_col(body, S(4));
    lv_obj_set_width(head, lv_pct(100));
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t * disc = ui_box(head);
    lv_obj_set_size(disc, S(84), S(84));
    lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(disc, C(0x60A5FA), 0);
    lv_obj_set_style_bg_grad_color(disc, C(0x7C3AED), 0);
    lv_obj_set_style_bg_grad_dir(disc, LV_GRAD_DIR_VER, 0);
    lv_obj_t * ring = ui_box(disc);
    lv_obj_set_size(ring, S(44), S(44));
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, S(6), 0);
    lv_obj_set_style_border_color(ring, lv_color_white(), 0);
    lv_obj_center(ring);
    lv_obj_t * dot = ui_box(disc);
    lv_obj_set_size(dot, S(13), S(13));
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, lv_color_white(), 0);
    lv_obj_center(dot);
    lv_obj_t * sp = ui_box(head);
    lv_obj_set_height(sp, S(6));
    ui_label(head, strcmp(name, "desconhecido") ? name : "beleleuOS", U.f_title, TX_NORMAL);
    snprintf(s, sizeof s, "Versão %s", ver);
    ui_label(head, s, U.f_base, TX_DIM);
    sp = ui_box(body);
    lv_obj_set_height(sp, S(10));

#ifdef __linux__
    struct utsname u;
    if(uname(&u) == 0) snprintf(s, sizeof s, "Linux %s (%s)", u.release, u.machine);
    else snprintf(s, sizeof s, "desconhecido");
#else
    snprintf(s, sizeof s, "desconhecido");
#endif
    row(body, IC_TERMINAL, "Kernel", s);

    snprintf(s, sizeof s, "%s  ·  %d %s", U.hw.cpu_model[0] ? U.hw.cpu_model : "desconhecido", U.hw.cpus,
             U.hw.cpus == 1 ? "núcleo" : "núcleos");
    row(body, IC_CPU, "Processador", s);

    if(U.hw.ram_mb > 0) snprintf(s, sizeof s, "%ld MB", U.hw.ram_mb);
    else snprintf(s, sizeof s, "desconhecido");
    row(body, IC_MEMORY, "Memória", s);

    snprintf(s, sizeof s, "%s  ·  %d × %d", U.hw.gpu[0] ? U.hw.gpu : "desconhecido", (int)U.w, (int)U.h);
    row(body, IC_DESKTOP, "Vídeo", s);

    char dsk[96];
    disk_text("/", dsk, sizeof dsk);
    row(body, IC_DISK, "Sistema", dsk);
    persist_text(s, sizeof s);
    row(body, IC_SAVE, "Persistência", s);
    if(strncmp(s, "ligada", 6) == 0) {
        disk_text("/data", dsk, sizeof dsk);
        row(body, IC_DISK, "Dados", dsk);
    }

    uptime_text(s, sizeof s);
    a->uptime = row(body, IC_CLOCK, "Ligado há", s);

    static const char * const perf_names[] = { "Ultra Leve", "Equilibrado", "Bonito" };
    snprintf(s, sizeof s, "%s%s", perf_names[LV_CLAMP(0, U.p.perf, 2)], U.p.perf_chosen ? "" : " (automático)");
    row(body, IC_GAUGE, "Desempenho", s);

    snprintf(s, sizeof s, "LVGL %d.%d.%d  ·  desenho por software %s", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
             LVGL_VERSION_PATCH, U.wayland ? "(janela Wayland no labwc)" : "via DRM");
    row(body, IC_PALETTE, "Interface", s);

    snprintf(s, sizeof s, "%s (uid %d)", U.user[0] ? U.user : "desconhecido", U.uid);
    row(body, IC_USER, "Usuário", s);

    sp = ui_box(body);
    lv_obj_set_height(sp, S(8));
    ui_sep(body);
    sp = ui_box(body);
    lv_obj_set_height(sp, S(6));
    ui_label(body, "Créditos e licenças", U.f_semi, TX_NORMAL);
    ui_text(body,
            "Biblioteca gráfica LVGL (licença MIT). Kernel Linux (GPL-2.0) e BusyBox (GPL-2.0). "
            "Fontes: Inter (SIL OFL 1.1), Cascadia Mono (SIL OFL 1.1) e ícones Font Awesome Free "
            "(SIL OFL 1.1). Os textos das licenças estão em /usr/share/beleleu/licencas.",
            true);

    sp = ui_box(body);
    lv_obj_set_height(sp, S(8));
    ui_btn_text(body, IC_GAUGE, "Ajustes de desempenho", false, copy_cb, NULL);

    a->timer = lv_timer_create(tick, 30000, a);
}
