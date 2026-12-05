/*
 * app_tasks.c - Tarefas (gerenciador de processos)
 *
 * Lista os processos de /proc com PID, nome, usuario, CPU% e memoria (RSS).
 * Ordena por CPU, memoria ou nome; encerra (SIGTERM) ou forca (SIGKILL) o
 * selecionado, com confirmacao. Usuario comum so encerra os proprios
 * processos; o init (PID 1) e a propria interface nunca.
 * Uma lv_table (um unico objeto) mantem o custo baixo mesmo com 300 processos.
 */
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#endif

#define MAXP 1024

typedef struct {
    int pid, uid;
    char name[48];
    char state;
    unsigned long long ticks;
    long rss_kb;
    int cpu10;           /* CPU em decimos de % */
} proc_t;

enum { SORT_CPU, SORT_MEM, SORT_NAME };

typedef struct {
    ui_win_t * w;
    lv_timer_t * timer;
    lv_obj_t * table, * summary, * btn_term, * btn_kill;
    proc_t * p;
    int n;
    struct { int pid; unsigned long long ticks; } * prev;
    int n_prev;
    unsigned long long prev_total;
    int sort;
    int sel_pid;
    bool show_kernel;
} tasks_t;

/* ------------------------------------------------------------- leitura */

static const char * user_name(int uid)
{
    static int c_uid[32];
    static char c_name[32][24];
    static int c_n;
    for(int i = 0; i < c_n; i++) if(c_uid[i] == uid) return c_name[i];
    int slot = c_n < 32 ? c_n++ : 31;
    c_uid[slot] = uid;
    snprintf(c_name[slot], sizeof c_name[0], "%d", uid);
    FILE * f = fopen("/etc/passwd", "r");
    if(f) {
        char line[256];
        while(fgets(line, sizeof line, f)) {
            char * a = strtok(line, ":");
            strtok(NULL, ":");
            char * u = strtok(NULL, ":");
            if(a && u && atoi(u) == uid) { snprintf(c_name[slot], sizeof c_name[0], "%s", a); break; }
        }
        fclose(f);
    }
    return c_name[slot];
}

static unsigned long long total_ticks(void)
{
    FILE * f = fopen("/proc/stat", "r");
    if(!f) return 0;
    unsigned long long v[8] = { 0 }, t = 0;
    if(fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4)
        for(int i = 0; i < 8; i++) t += v[i];
    fclose(f);
    return t;
}

static int scan(tasks_t * t)
{
#ifdef __linux__
    DIR * d = opendir("/proc");
    if(!d) return 0;
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    int n = 0;
    struct dirent * de;
    while((de = readdir(d)) && n < MAXP) {
        if(!isdigit((unsigned char)de->d_name[0])) continue;
        proc_t * p = &t->p[n];
        memset(p, 0, sizeof *p);
        p->pid = atoi(de->d_name);
        char path[64], buf[512];
        snprintf(path, sizeof path, "/proc/%d/stat", p->pid);
        FILE * f = fopen(path, "r");
        if(!f) continue;
        size_t r = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[r] = 0;
        char * lp = strchr(buf, '('), * rp = strrchr(buf, ')');
        if(!lp || !rp) continue;
        size_t ln = (size_t)(rp - lp - 1);
        if(ln >= sizeof p->name) ln = sizeof p->name - 1;
        memcpy(p->name, lp + 1, ln);
        p->name[ln] = 0;
        unsigned long long ut = 0, stt = 0;
        long rss = 0;
        unsigned long ppid_flags;
        /* campos depois de ')': estado ppid pgrp sess tty tpgid flags minflt cminflt majflt cmajflt utime stime ... rss(24) */
        if(sscanf(rp + 2, "%c %*d %*d %*d %*d %*d %lu %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %*u %*u %ld",
                  &p->state, &ppid_flags, &ut, &stt, &rss) < 5) continue;
        p->ticks = ut + stt;
        p->rss_kb = rss * page_kb;
        snprintf(path, sizeof path, "/proc/%d/status", p->pid);
        f = fopen(path, "r");
        if(f) {
            while(fgets(buf, sizeof buf, f))
                if(sscanf(buf, "Uid: %d", &p->uid) == 1) break;
            fclose(f);
        }
        bool kernel = rss == 0 && (ppid_flags & 0x00200000);   /* PF_KTHREAD */
        if(kernel && !t->show_kernel) continue;
        n++;
    }
    closedir(d);
    return n;
#else
    /* preview no Windows: dados de exemplo para ver o layout */
    static const char * nm[] = { "init", "beleleuOS_GUI", "sh", "udhcpc", "syslogd" };
    for(int i = 0; i < 5; i++) {
        t->p[i] = (proc_t){ i == 0 ? 1 : 100 + i, 0, "", 'S', 0, 800 + i * 900, 0 };
        snprintf(t->p[i].name, sizeof t->p[i].name, "%s", nm[i]);
    }
    return 5;
#endif
}

static int cmp_cpu(const void * a, const void * b)
{
    const proc_t * x = a, * y = b;
    if(x->cpu10 != y->cpu10) return y->cpu10 - x->cpu10;
    return (y->rss_kb > x->rss_kb) - (y->rss_kb < x->rss_kb);
}
static int cmp_mem(const void * a, const void * b)
{
    const proc_t * x = a, * y = b;
    return (y->rss_kb > x->rss_kb) - (y->rss_kb < x->rss_kb);
}
static int cmp_name(const void * a, const void * b)
{
    const char * x = ((const proc_t *)a)->name, * y = ((const proc_t *)b)->name;
    while(*x && tolower((unsigned char)*x) == tolower((unsigned char)*y)) { x++; y++; }
    return tolower((unsigned char)*x) - tolower((unsigned char)*y);
}

/* ------------------------------------------------------------- tabela */

static bool can_kill(tasks_t * t, const proc_t * p)
{
    LV_UNUSED(t);
#ifdef __linux__
    if(p->pid <= 1 || p->pid == getpid()) return false;
#endif
    return U.uid == 0 || p->uid == U.uid;
}

static proc_t * selected(tasks_t * t)
{
    for(int i = 0; i < t->n; i++) if(t->p[i].pid == t->sel_pid) return &t->p[i];
    return NULL;
}

static void update_buttons(tasks_t * t)
{
    proc_t * p = selected(t);
    bool ok = p && can_kill(t, p);
    if(ok) { lv_obj_remove_state(t->btn_term, LV_STATE_DISABLED); lv_obj_remove_state(t->btn_kill, LV_STATE_DISABLED); }
    else { lv_obj_add_state(t->btn_term, LV_STATE_DISABLED); lv_obj_add_state(t->btn_kill, LV_STATE_DISABLED); }
    lv_obj_set_style_opa(t->btn_term, ok ? LV_OPA_COVER : LV_OPA_50, 0);
    lv_obj_set_style_opa(t->btn_kill, ok ? LV_OPA_COVER : LV_OPA_50, 0);
}

static void fill(tasks_t * t)
{
    lv_obj_t * tb = t->table;
    lv_table_set_row_count(tb, (uint32_t)t->n + 1);
    char b[32];
    long rss_total = 0;
    for(int i = 0; i < t->n; i++) {
        proc_t * p = &t->p[i];
        uint32_t r = (uint32_t)i + 1;
        snprintf(b, sizeof b, "%d", p->pid);
        lv_table_set_cell_value(tb, r, 0, b);
        lv_table_set_cell_value(tb, r, 1, p->name);
        lv_table_set_cell_value(tb, r, 2, user_name(p->uid));
        snprintf(b, sizeof b, "%d,%d%%", p->cpu10 / 10, p->cpu10 % 10);
        lv_table_set_cell_value(tb, r, 3, b);
        human_size((unsigned long long)p->rss_kb * 1024, b, sizeof b);
        lv_table_set_cell_value(tb, r, 4, b);
        for(uint32_t c = 0; c < 5; c++) {
            if(p->pid == t->sel_pid) lv_table_add_cell_ctrl(tb, r, c, LV_TABLE_CELL_CTRL_CUSTOM_1);
            else lv_table_clear_cell_ctrl(tb, r, c, LV_TABLE_CELL_CTRL_CUSTOM_1);
        }
        rss_total += p->rss_kb;
    }
    char s[128];
    human_size((unsigned long long)rss_total * 1024, b, sizeof b);
    snprintf(s, sizeof s, "%d processos  ·  %s em uso por eles", t->n, b);
    lv_label_set_text(t->summary, s);
    update_buttons(t);
}

static void refresh(tasks_t * t)
{
    unsigned long long tot = total_ticks();
    t->n = scan(t);
    unsigned long long dt = tot > t->prev_total ? tot - t->prev_total : 0;
    /* CPU% de cada processo = ticks dele / ticks totais (somados os nucleos) * nucleos */
    for(int i = 0; i < t->n; i++) {
        proc_t * p = &t->p[i];
        p->cpu10 = 0;
        if(!dt) continue;
        for(int k = 0; k < t->n_prev; k++)
            if(t->prev[k].pid == p->pid) {
                unsigned long long d = p->ticks >= t->prev[k].ticks ? p->ticks - t->prev[k].ticks : 0;
                p->cpu10 = (int)(d * 1000ULL * (unsigned)U.hw.cpus / dt);
                if(p->cpu10 > 1000 * U.hw.cpus) p->cpu10 = 1000 * U.hw.cpus;
                break;
            }
    }
    for(int i = 0; i < t->n; i++) { t->prev[i].pid = t->p[i].pid; t->prev[i].ticks = t->p[i].ticks; }
    t->n_prev = t->n;
    t->prev_total = tot;
    qsort(t->p, (size_t)t->n, sizeof(proc_t), t->sort == SORT_CPU ? cmp_cpu : t->sort == SORT_MEM ? cmp_mem : cmp_name);
    fill(t);
}

static void timer_cb(lv_timer_t * tm)
{
    tasks_t * t = lv_timer_get_user_data(tm);
    if(t->w->minimized || ui_dialog_open()) return;
    refresh(t);
}

/* ------------------------------------------------------------- eventos */

static void table_cb(lv_event_t * e)
{
    tasks_t * t = lv_event_get_user_data(e);
    uint32_t row, col;
    lv_table_get_selected_cell(t->table, &row, &col);
    if(row == LV_TABLE_CELL_NONE || row == 0 || row > (uint32_t)t->n) return;
    t->sel_pid = t->p[row - 1].pid;
    fill(t);
}

static void draw_cb(lv_event_t * e)
{
    lv_draw_task_t * task = lv_event_get_draw_task(e);
    lv_draw_dsc_base_t * base = lv_draw_task_get_draw_dsc(task);
    if(base->part != LV_PART_ITEMS) return;
    uint32_t row = base->id1;
    lv_obj_t * tb = lv_event_get_target(e);
    lv_draw_fill_dsc_t * fd = lv_draw_task_get_fill_dsc(task);
    if(row == 0) {
        lv_draw_label_dsc_t * ld = lv_draw_task_get_label_dsc(task);
        if(ld) ld->color = C(T()->dim);
        return;
    }
    if(fd && lv_table_has_cell_ctrl(tb, row, base->id2, LV_TABLE_CELL_CTRL_CUSTOM_1)) {
        fd->color = C(ui_accent());
        fd->opa = LV_OPA_40;
    }
}

static void sort_cb(lv_event_t * e)
{
    tasks_t * t = lv_event_get_user_data(e);
    lv_obj_t * b = lv_event_get_current_target(e);
    t->sort = (int)(intptr_t)lv_obj_get_user_data(b);
    lv_obj_t * row = lv_obj_get_parent(b);
    for(int i = 0; i < 3; i++) ui_pill_set(lv_obj_get_child(row, i + 1), i == t->sort);
    refresh(t);
}

static void kernel_cb(lv_event_t * e)
{
    tasks_t * t = lv_event_get_user_data(e);
    t->show_kernel = lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED);
    refresh(t);
}

static void do_signal(tasks_t * t, int sig)
{
#ifdef __linux__
    proc_t * p = selected(t);
    if(!p || !can_kill(t, p)) return;
    if(kill(p->pid, sig) != 0) ui_notify(IC_WARN, "Não foi possível encerrar", p->name);
#else
    LV_UNUSED(sig);
#endif
    refresh(t);
}

static void term_now(void * u) { do_signal(u, 15); }
static void kill_now(void * u) { do_signal(u, 9); }

static void ask(tasks_t * t, bool force)
{
    proc_t * p = selected(t);
    if(!p || !can_kill(t, p)) return;
    char msg[200];
    snprintf(msg, sizeof msg, force ? "\"%s\" (PID %d) será fechado imediatamente; dados não salvos serão perdidos."
                                    : "Pedir para \"%s\" (PID %d) encerrar?", p->name, p->pid);
    ui_confirm(force ? "Forçar encerramento?" : "Encerrar processo?", msg, force ? "Forçar" : "Encerrar",
               force ? kill_now : term_now, t);
}

static void term_cb(lv_event_t * e) { ask(lv_event_get_user_data(e), false); }
static void kill_cb(lv_event_t * e) { ask(lv_event_get_user_data(e), true); }

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    tasks_t * t = w->data;
    LV_UNUSED(utf8);
    if(mods & (MOD_CTRL | MOD_ALT | MOD_SUPER)) return false;
    int cur = -1;
    for(int i = 0; i < t->n; i++) if(t->p[i].pid == t->sel_pid) cur = i;
    if(key == LV_KEY_DOWN || key == LV_KEY_UP) {
        int nx = cur < 0 ? 0 : LV_CLAMP(0, cur + (key == LV_KEY_DOWN ? 1 : -1), t->n - 1);
        if(t->n) {
            t->sel_pid = t->p[nx].pid;
            fill(t);
            /* mantem a linha visivel */
            int32_t rh = lv_font_get_line_height(U.f_small) + 2 * S(5);
            int32_t y = (nx + 1) * rh, sy = lv_obj_get_scroll_y(t->table), h = lv_obj_get_content_height(t->table);
            if(y < sy + rh) lv_obj_scroll_to_y(t->table, LV_MAX(0, y - rh), LV_ANIM_OFF);
            else if(y + rh > sy + h) lv_obj_scroll_to_y(t->table, y + rh - h, LV_ANIM_OFF);
        }
        return true;
    }
    if(key == LV_KEY_DEL) { ask(t, (mods & MOD_SHIFT) != 0); return true; }
    return false;
}

static void on_resize(ui_win_t * w)
{
    tasks_t * t = w->data;
    int32_t tw = lv_obj_get_content_width(t->table);
    int32_t fixed = S(60) + S(90) + S(70) + S(90);
    lv_table_set_column_width(t->table, 0, S(60));
    lv_table_set_column_width(t->table, 1, LV_MAX(S(120), tw - fixed - S(8)));
    lv_table_set_column_width(t->table, 2, S(90));
    lv_table_set_column_width(t->table, 3, S(70));
    lv_table_set_column_width(t->table, 4, S(90));
}

static void on_close(ui_win_t * w)
{
    tasks_t * t = w->data;
    lv_timer_delete(t->timer);
    free(t->p);
    free(t->prev);
    free(t);
}

void app_tasks(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    tasks_t * t = calloc(1, sizeof *t);
    t->w = w;
    t->p = calloc(MAXP, sizeof(proc_t));
    t->prev = calloc(MAXP, sizeof(*t->prev));
    w->data = t;
    w->on_close = on_close;
    w->on_key = on_key;
    w->on_resize = on_resize;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, S(10), 0);
    lv_obj_set_style_pad_row(body, S(8), 0);

    lv_obj_t * top = ui_row(body, S(6));
    ui_label(top, "Ordenar:", U.f_small, TX_DIM);
    static const char * const sn[] = { "CPU", "Memória", "Nome" };
    for(int i = 0; i < 3; i++) {
        lv_obj_t * b = ui_pill(top, sn[i], i == 0, sort_cb, t);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
    }
    ui_spacer(top);
    ui_label(top, "Threads do kernel", U.f_small, TX_DIM);
    ui_switch(top, false, kernel_cb, t);

    t->table = lv_table_create(body);
    lv_obj_remove_style_all(t->table);
    lv_obj_set_width(t->table, lv_pct(100));
    lv_obj_set_flex_grow(t->table, 1);
    lv_obj_add_style(t->table, ui_st_field(), 0);
    lv_obj_set_style_pad_all(t->table, S(2), 0);
    lv_obj_set_style_text_font(t->table, U.f_small, LV_PART_ITEMS);
    lv_obj_set_style_pad_hor(t->table, S(8), LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(t->table, S(5), LV_PART_ITEMS);
    lv_obj_set_style_border_width(t->table, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(t->table, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_add_flag(t->table, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS | NO_HOVER);
    lv_obj_add_event_cb(t->table, draw_cb, LV_EVENT_DRAW_TASK_ADDED, NULL);
    lv_obj_add_event_cb(t->table, table_cb, LV_EVENT_VALUE_CHANGED, t);
    lv_group_remove_obj(t->table);
    ui_scroll_style(t->table);
    lv_table_set_column_count(t->table, 5);
    static const char * const hd[] = { "PID", "Nome", "Usuário", "CPU", "Memória" };
    for(uint32_t c = 0; c < 5; c++) lv_table_set_cell_value(t->table, 0, c, hd[c]);

    lv_obj_t * bot = ui_row(body, S(8));
    t->summary = ui_label(bot, "", U.f_small, TX_DIM);
    lv_obj_set_flex_grow(t->summary, 1);
    lv_label_set_long_mode(t->summary, LV_LABEL_LONG_DOT);
    t->btn_term = ui_btn_text(bot, IC_CLOSE, "Encerrar", false, term_cb, t);
    t->btn_kill = ui_btn_text(bot, IC_WARN, "Forçar", false, kill_cb, t);

    lv_obj_update_layout(body);
    on_resize(w);
    refresh(t);
    t->timer = lv_timer_create(timer_cb, U.p.perf == PERF_ULTRA ? 3000 : 2000, t);
}
