/*
 * app_monitor.c - Monitor do sistema
 *
 * CPU, memoria, swap, disco, rede e tempo ligado, lidos de /proc e statvfs.
 * Grafico dos ultimos 60 s de CPU e memoria. Atualiza 1x por segundo e so
 * enquanto a janela esta visivel (minimizada nao gasta nada).
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <sys/statvfs.h>
#endif

#define POINTS 60

typedef struct {
    unsigned long long idle, total;
} cpu_t;

typedef struct {
    ui_win_t * w;
    lv_timer_t * timer;
    lv_obj_t * chart;
    lv_chart_series_t * s_cpu, * s_mem;
    lv_obj_t * v_cpu, * v_mem, * v_swap, * v_disk, * v_net, * v_up, * v_load;
    lv_obj_t * b_cpu, * b_mem, * b_swap, * b_disk;
    cpu_t last;
    unsigned long long rx, tx;
    bool have_last;
} mon_t;

static bool read_cpu(cpu_t * c)
{
    FILE * f = fopen("/proc/stat", "r");
    if(!f) return false;
    unsigned long long v[10] = { 0 };
    int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
    fclose(f);
    if(n < 4) return false;
    c->idle = v[3] + v[4];
    c->total = 0;
    for(int i = 0; i < 8; i++) c->total += v[i];
    return true;
}

static void read_mem(long * total, long * avail, long * stotal, long * sfree)
{
    *total = *avail = *stotal = *sfree = 0;
    FILE * f = fopen("/proc/meminfo", "r");
    if(!f) return;
    char line[128];
    long v;
    while(fgets(line, sizeof line, f)) {
        if(sscanf(line, "MemTotal: %ld", &v) == 1) *total = v;
        else if(sscanf(line, "MemAvailable: %ld", &v) == 1) *avail = v;
        else if(sscanf(line, "SwapTotal: %ld", &v) == 1) *stotal = v;
        else if(sscanf(line, "SwapFree: %ld", &v) == 1) *sfree = v;
    }
    fclose(f);
}

static void read_net(unsigned long long * rx, unsigned long long * tx)
{
    *rx = *tx = 0;
    FILE * f = fopen("/proc/net/dev", "r");
    if(!f) return;
    char line[256];
    while(fgets(line, sizeof line, f)) {
        char * c = strchr(line, ':');
        if(!c) continue;
        *c = 0;
        char * name = line;
        while(*name == ' ') name++;
        if(!strcmp(name, "lo")) continue;
        unsigned long long r, d;
        unsigned long long t;
        if(sscanf(c + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &r, &d, &d, &d, &d, &d, &d, &d, &t) == 9) {
            *rx += r;
            *tx += t;
        }
    }
    fclose(f);
}

static lv_obj_t * card(lv_obj_t * parent, const char * icon, const char * title, lv_obj_t ** value, lv_obj_t ** bar)
{
    lv_obj_t * c = ui_box(parent);
    lv_obj_add_style(c, ui_st_field(), 0);
    lv_obj_set_style_radius(c, S(8), 0);
    lv_obj_set_style_pad_all(c, S(10), 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, S(4), 0);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_t * r = ui_row(c, S(6));
    ui_label(r, icon, U.f_small, TX_ACCENT);
    ui_label(r, title, U.f_small, TX_DIM);
    *value = ui_label(c, "—", U.f_semi, TX_NORMAL);
    lv_label_set_long_mode(*value, LV_LABEL_LONG_DOT);
    lv_obj_set_width(*value, lv_pct(100));
    if(bar) {
        lv_obj_t * b = lv_bar_create(c);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, lv_pct(100), S(6));
        lv_obj_set_style_bg_color(b, C(T()->edge), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, S(3), 0);
        lv_obj_set_style_bg_color(b, C(ui_accent()), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_radius(b, S(3), LV_PART_INDICATOR);
        lv_bar_set_range(b, 0, 100);
        *bar = b;
    }
    return c;
}

static void tick(lv_timer_t * tm)
{
    mon_t * m = lv_timer_get_user_data(tm);
    if(m->w->minimized) return;
    char t[96];

    cpu_t c;
    int cpu_pct = 0;
    if(read_cpu(&c)) {
        if(m->have_last && c.total > m->last.total) {
            unsigned long long dt = c.total - m->last.total, di = c.idle - m->last.idle;
            cpu_pct = (int)(100 - (di * 100) / dt);
        }
        m->last = c;
    }

    long tot, av, st, sf;
    read_mem(&tot, &av, &st, &sf);
    int mem_pct = tot ? (int)((tot - av) * 100 / tot) : 0;

    unsigned long long rx, tx;
    read_net(&rx, &tx);

    if(m->have_last) {
        snprintf(t, sizeof t, "%d%%  ·  %d %s", cpu_pct, U.hw.cpus, U.hw.cpus == 1 ? "núcleo" : "núcleos");
        lv_label_set_text(m->v_cpu, t);
        lv_bar_set_value(m->b_cpu, cpu_pct, LV_ANIM_OFF);
        lv_chart_set_next_value(m->chart, m->s_cpu, cpu_pct);
        lv_chart_set_next_value(m->chart, m->s_mem, mem_pct);
        char a[24], b[24];
        human_size((rx - m->rx), a, sizeof a);
        human_size((tx - m->tx), b, sizeof b);
        snprintf(t, sizeof t, "recebe %s/s  •  envia %s/s", a, b);
        lv_label_set_text(m->v_net, t);
    }
    m->rx = rx;
    m->tx = tx;
    m->have_last = true;

    char a[24], b[24];
    human_size((unsigned long long)(tot - av) * 1024, a, sizeof a);
    human_size((unsigned long long)tot * 1024, b, sizeof b);
    snprintf(t, sizeof t, "%s de %s (%d%%)", a, b, mem_pct);
    lv_label_set_text(m->v_mem, t);
    lv_bar_set_value(m->b_mem, mem_pct, LV_ANIM_OFF);

    if(st > 0) {
        human_size((unsigned long long)(st - sf) * 1024, a, sizeof a);
        human_size((unsigned long long)st * 1024, b, sizeof b);
        snprintf(t, sizeof t, "%s de %s", a, b);
        lv_bar_set_value(m->b_swap, (int)((st - sf) * 100 / st), LV_ANIM_OFF);
    }
    else {
        snprintf(t, sizeof t, "sem swap");
        lv_bar_set_value(m->b_swap, 0, LV_ANIM_OFF);
    }
    lv_label_set_text(m->v_swap, t);

#ifdef __linux__
    struct statvfs vfs;
    const char * mp = "/data";
    if(statvfs(mp, &vfs) != 0 || vfs.f_blocks == 0) mp = "/";
    if(statvfs(mp, &vfs) == 0 && vfs.f_blocks) {
        unsigned long long tb = (unsigned long long)vfs.f_blocks * vfs.f_frsize;
        unsigned long long fb = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
        human_size(tb - fb, a, sizeof a);
        human_size(tb, b, sizeof b);
        snprintf(t, sizeof t, "%s: %s de %s", mp, a, b);
        lv_bar_set_value(m->b_disk, (int)((tb - fb) * 100 / tb), LV_ANIM_OFF);
        lv_label_set_text(m->v_disk, t);
    }
#endif

    double up = 0, l1 = 0, l5 = 0, l15 = 0;
    FILE * f = fopen("/proc/uptime", "r");
    if(f) { if(fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    long s = (long)up;
    if(s >= 86400) snprintf(t, sizeof t, "%ldd %ldh %02ldmin", s / 86400, s / 3600 % 24, s / 60 % 60);
    else snprintf(t, sizeof t, "%ldh %02ldmin %02lds", s / 3600, s / 60 % 60, s % 60);
    lv_label_set_text(m->v_up, t);
    f = fopen("/proc/loadavg", "r");
    if(f) {
        if(fscanf(f, "%lf %lf %lf", &l1, &l5, &l15) == 3) {
            snprintf(t, sizeof t, "%.2f  %.2f  %.2f", l1, l5, l15);
            lv_label_set_text(m->v_load, t);
        }
        fclose(f);
    }
}

static void on_close(ui_win_t * w)
{
    mon_t * m = w->data;
    lv_timer_delete(m->timer);
    free(m);
}

static void tasks_cb(lv_event_t * e) { LV_UNUSED(e); ui_open_app("tarefas", NULL); }

void app_monitor(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    mon_t * m = calloc(1, sizeof *m);
    m->w = w;
    w->data = m;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    ui_scroll_style(body);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, S(12), 0);
    lv_obj_set_style_pad_row(body, S(10), 0);

    lv_obj_t * r1 = ui_row(body, S(10));
    lv_obj_set_flex_align(r1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    card(r1, IC_CPU, "Processador", &m->v_cpu, &m->b_cpu);
    card(r1, IC_MEMORY, "Memória", &m->v_mem, &m->b_mem);

    /* grafico: CPU (destaque) e memoria (tom apagado) */
    lv_obj_t * box = ui_box(body);
    lv_obj_add_style(box, ui_st_field(), 0);
    lv_obj_set_style_radius(box, S(8), 0);
    lv_obj_set_style_pad_all(box, S(10), 0);
    lv_obj_set_size(box, lv_pct(100), S(150));
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_t * lg = ui_row(box, S(12));
    lv_obj_t * l = ui_label(lg, "• CPU", U.f_small, TX_ACCENT);
    l = ui_label(lg, "• Memória", U.f_small, TX_DIM);
    LV_UNUSED(l);
    ui_spacer(lg);
    ui_label(lg, "últimos 60 s", U.f_small, TX_DIM);
    m->chart = lv_chart_create(box);
    lv_obj_remove_style_all(m->chart);
    lv_obj_set_width(m->chart, lv_pct(100));
    lv_obj_set_flex_grow(m->chart, 1);
    lv_chart_set_type(m->chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(m->chart, POINTS);
    lv_chart_set_range(m->chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(m->chart, 3, 0);
    lv_chart_set_update_mode(m->chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_line_color(m->chart, C(T()->sep), LV_PART_MAIN);
    lv_obj_set_style_line_width(m->chart, 1, LV_PART_MAIN);
    lv_obj_set_style_line_width(m->chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_width(m->chart, 0, LV_PART_INDICATOR);
    lv_obj_set_style_height(m->chart, 0, LV_PART_INDICATOR);
    m->s_cpu = lv_chart_add_series(m->chart, C(ui_accent()), LV_CHART_AXIS_PRIMARY_Y);
    m->s_mem = lv_chart_add_series(m->chart, C(T()->dim), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_value(m->chart, m->s_cpu, LV_CHART_POINT_NONE);
    lv_chart_set_all_value(m->chart, m->s_mem, LV_CHART_POINT_NONE);

    lv_obj_t * r2 = ui_row(body, S(10));
    lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    card(r2, IC_REDO, "Swap", &m->v_swap, &m->b_swap);
    card(r2, IC_DISK, "Disco", &m->v_disk, &m->b_disk);

    lv_obj_t * r3 = ui_row(body, S(10));
    lv_obj_set_flex_align(r3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    card(r3, IC_WIRED, "Rede", &m->v_net, NULL);
    card(r3, IC_CLOCK, "Ligado há", &m->v_up, NULL);
    card(r3, IC_GAUGE, "Carga (1/5/15 min)", &m->v_load, NULL);

    lv_obj_t * r4 = ui_row(body, S(8));
    ui_btn_text(r4, IC_TASKS, "Abrir Tarefas", false, tasks_cb, NULL);
    lv_label_set_text(m->v_disk, "—");
    lv_label_set_text(m->v_net, "medindo...");

    m->timer = lv_timer_create(tick, 1000, m);
    tick(m->timer);
}
