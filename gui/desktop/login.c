/*
 * login.c - tela de entrada
 *
 * Usuarios vem de /etc/passwd (uid 0 e >= 1000 com shell valido); a senha e
 * conferida com crypt() contra /etc/shadow. Com "login automatico" ligado
 * (padrao, usuario beleleu) a tela so aparece depois de "Encerrar sessao".
 */
#include "ui.h"
#include "fileops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __linux__
#include <crypt.h>
#include <errno.h>
#include <pwd.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

typedef struct { char name[32]; int uid, gid; char home[128]; } user_t;

static void anim_tx(void * o, int32_t v) { lv_obj_set_style_translate_x(o, v, 0); }

static user_t g_users[16];
static int g_nusers;
static int g_sel;
static lv_obj_t * g_pass, * g_err, * g_list;
static lv_group_t * g_group;
static lv_timer_t * g_clock_t;
static lv_obj_t * g_clock, * g_date;
static bool g_first = true;

static void load_users(void)
{
    g_nusers = 0;
    FILE * f = fopen("/etc/passwd", "r");
    if(!f) return;
    char line[512];
    while(fgets(line, sizeof line, f) && g_nusers < 16) {
        char * fld[7] = { 0 };
        char * s = line;
        for(int i = 0; i < 7; i++) {
            fld[i] = s;
            s = strchr(s, ':');
            if(!s) { if(i < 6) fld[0] = NULL; break; }
            *s++ = 0;
        }
        if(!fld[0] || !fld[6]) continue;
        fld[6][strcspn(fld[6], "\r\n")] = 0;
        int uid = atoi(fld[2]);
        if(uid != 0 && (uid < 1000 || uid >= 60000)) continue;
        if(strstr(fld[6], "nologin") || strstr(fld[6], "false")) continue;
        user_t * u = &g_users[g_nusers++];
        snprintf(u->name, sizeof u->name, "%s", fld[0]);
        u->uid = uid;
        u->gid = atoi(fld[3]);
        snprintf(u->home, sizeof u->home, "%s", fld[5]);
    }
    fclose(f);
    /* root por ultimo */
    for(int i = 0; i + 1 < g_nusers; i++)
        if(g_users[i].uid == 0) {
            user_t t = g_users[i];
            memmove(&g_users[i], &g_users[i + 1], sizeof(user_t) * (size_t)(g_nusers - i - 1));
            g_users[g_nusers - 1] = t;
            break;
        }
}

static int find_user(const char * name)
{
    for(int i = 0; i < g_nusers; i++) if(!strcmp(g_users[i].name, name)) return i;
    return -1;
}

#ifdef __linux__
/* Sem root (Debian: a interface roda como o usuario) o /etc/shadow nao abre;
 * quem confere e o unix_chkpwd do PAM (setgid shadow), que so aceita
 * conferir a senha do proprio usuario. Senha pela entrada padrao. */
static int chkpwd(const char * user, const char * pass)
{
    const char * bin = access("/usr/sbin/unix_chkpwd", X_OK) == 0 ? "/usr/sbin/unix_chkpwd" : "/sbin/unix_chkpwd";
    int p[2];
    if(pipe(p) != 0) return 0;
    pid_t pid = fork();
    if(pid < 0) { close(p[0]); close(p[1]); return 0; }
    if(pid == 0) {
        dup2(p[0], 0);
        for(int k = 3; k < 256; k++) close(k);
        signal(SIGCHLD, SIG_DFL);
        execl(bin, "unix_chkpwd", user, "nonull", (char *)NULL);
        _exit(127);
    }
    close(p[0]);
    signal(SIGPIPE, SIG_IGN);
    size_t n = strlen(pass) + 1;        /* o helper le a senha terminada em NUL */
    if(write(p[1], pass, n) != (ssize_t)n) {}
    close(p[1]);
    int st = 0;
    while(waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
#endif

/* 1 = senha certa, 0 = errada, -1 = conta sem senha ("") */
static int check_password(const char * user, const char * pass)
{
#ifdef __linux__
    FILE * f = fopen("/etc/shadow", "r");
    if(!f) return pass[0] ? chkpwd(user, pass) : 0;
    char line[512];
    int r = 0;
    size_t ul = strlen(user);
    while(fgets(line, sizeof line, f)) {
        if(strncmp(line, user, ul) || line[ul] != ':') continue;
        char * h = line + ul + 1;
        char * e = strchr(h, ':');
        if(e) *e = 0;
        if(!h[0]) { r = -1; break; }
        if(h[0] == '!' || h[0] == '*') { r = 0; break; }
        const char * c = crypt(pass, h);
        r = c && !strcmp(c, h);
        break;
    }
    memset(line, 0, sizeof line);
    fclose(f);
    return r;
#else
    LV_UNUSED(user);
    return !strcmp(pass, "beleleu");
#endif
}

void session_start(const char * name)
{
    int i = find_user(name);
    if(i < 0) {
        load_users();
        i = find_user(name);
    }
    if(i >= 0) {
        snprintf(U.user, sizeof U.user, "%s", g_users[i].name);
        U.uid = g_users[i].uid;
        U.gid = g_users[i].gid;
        snprintf(U.home, sizeof U.home, "%s", g_users[i].home);
    }
    else {
        snprintf(U.user, sizeof U.user, "%s", name);
        U.uid = 0;
        U.gid = 0;
        snprintf(U.home, sizeof U.home, "/root");
    }
    if(!fs_is_dir(U.home)) snprintf(U.home, sizeof U.home, "/tmp");
#ifdef __linux__
    setenv("HOME", U.home, 1);
    setenv("USER", U.user, 1);
    setenv("LOGNAME", U.user, 1);
    if(chdir(U.home) != 0) LV_LOG_WARN("chdir %s", U.home);
#endif
    if(g_clock_t) { lv_timer_delete(g_clock_t); g_clock_t = NULL; }
    if(g_group) {
        if(U.keypad) lv_indev_set_group(U.keypad, NULL);
        lv_group_delete(g_group);
        g_group = NULL;
    }
    g_pass = g_err = g_list = g_clock = g_date = NULL;
    shell_build();
    ui_notify(IC_USER, "Bem-vindo", U.user);
    int ki = ui_app_index("instalar");
    if(ki >= 0 && ui_apps[ki].in_menu)
        ui_notify(IC_DISK, "Modo live", "Para guardar tudo no disco, abra o menu e escolha Instalar beleleuOS.");
}

/* ------------------------------------------------------------- tela */

static void try_login(void)
{
    if(!g_pass) return;
    const char * pw = lv_textarea_get_text(g_pass);
    const char * name = g_users[g_sel].name;
    int r = check_password(name, pw);
    if(r != 0) {
        lv_textarea_set_text(g_pass, "");
        session_start(name);
        return;
    }
    lv_textarea_set_text(g_pass, "");
    lv_label_set_text(g_err, "Senha incorreta. Tente de novo.");
    lv_obj_remove_flag(g_err, LV_OBJ_FLAG_HIDDEN);
    /* sacode o campo */
    uint32_t ms = ui_anim_ms(260);
    if(ms) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, g_pass);
        lv_anim_set_values(&a, -S(10), 0);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_path_cb(&a, lv_anim_path_bounce);
        lv_anim_set_exec_cb(&a, anim_tx);
        lv_anim_start(&a);
    }
}

static void enter_cb(lv_event_t * e) { LV_UNUSED(e); try_login(); }

static void login_clock(lv_timer_t * t)
{
    LV_UNUSED(t);
    if(!g_clock) return;
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    if(!tm) return;
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d", tm->tm_hour, tm->tm_min);
    if(strcmp(lv_label_get_text(g_clock), b)) lv_label_set_text(g_clock, b);
    static const char * DF[] = { "domingo", "segunda-feira", "terça-feira", "quarta-feira", "quinta-feira",
                                 "sexta-feira", "sábado" };
    static const char * MF[] = { "janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho", "agosto",
                                 "setembro", "outubro", "novembro", "dezembro" };
    char d[64];
    snprintf(d, sizeof d, "%s, %d de %s", DF[tm->tm_wday], tm->tm_mday, MF[tm->tm_mon]);
    if(strcmp(lv_label_get_text(g_date), d)) lv_label_set_text(g_date, d);
}

static void build_user_list(void);
void login_power_menu(int32_t x, int32_t y);

static void user_cb(lv_event_t * e)
{
    g_sel = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_add_flag(g_err, LV_OBJ_FLAG_HIDDEN);
    build_user_list();
    lv_group_focus_obj(g_pass);
}

static void build_user_list(void)
{
    lv_obj_clean(g_list);
    lv_group_t * prev = ui_get_group();
    ui_set_group(NULL);
    for(int i = 0; i < g_nusers; i++) {
        lv_obj_t * b = ui_button(g_list, S(10), user_cb, (void *)(intptr_t)i);
        lv_obj_set_size(b, S(110), S(110));
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(b, S(8), 0);
        lv_obj_t * av = ui_box(b);
        lv_obj_set_size(av, S(52), S(52));
        lv_obj_set_style_radius(av, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(av, C(i == g_sel ? ui_accent() : T()->window_alt), 0);
        lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
        char ini[4] = { (char)(g_users[i].name[0] & ~32), 0 };
        lv_obj_t * il = ui_label(av, ini, U.f_title, TX_NORMAL);
        if(i == g_sel) lv_obj_set_style_text_color(il, C(ui_on_accent()), 0);
        lv_obj_center(il);
        ui_label(b, g_users[i].name, U.f_base, i == g_sel ? TX_NORMAL : TX_DIM);
        if(i == g_sel) lv_obj_add_style(b, ui_st_sel(), 0);
    }
    ui_set_group(prev);
}

static void power_cb(lv_event_t * e)
{
    lv_obj_t * b = lv_event_get_current_target(e);
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    login_power_menu(a.x1, a.y1);
}

static void act_off(void * u) { LV_UNUSED(u); char * a[] = { "poweroff", NULL }; sync(); run_argv(a, false); }
static void act_reboot(void * u) { LV_UNUSED(u); char * a[] = { "reboot", NULL }; sync(); run_argv(a, false); }
static void act_text(void * u) { LV_UNUSED(u); beleleu_request_exit(); }

void login_power_menu(int32_t x, int32_t y)
{
    static const menu_item_t items[] = {
        { IC_TERMINAL, "Modo texto", act_text, NULL, false },
        { IC_REDO, "Reiniciar", act_reboot, NULL, false },
        { IC_POWER, "Desligar", act_off, NULL, true },
    };
    /* com a tela pedindo senha (Wayland) o "modo texto" seria um atalho
     * para um terminal sem senha: fica so desligar/reiniciar */
    if(U.wayland) ui_context_menu(x - S(200), y - S(110), items + 1, 2);
    else ui_context_menu(x - S(200), y - S(150), items, 3);
}

void login_show(void)
{
#ifdef __linux__
    if(U.wayland) {
        /* o sistema ja autenticou (e a GUI nem e root para ler /etc/shadow):
         * entra direto como o dono do processo; sair da sessao fecha o labwc */
        if(!g_first) {
            beleleu_request_exit();
            return;
        }
        g_first = false;
        struct passwd * pw = getpwuid(getuid());
        const char * me = pw ? pw->pw_name : "beleleu";
        /* instalado com "pedir a senha ao ligar": a tela de entrada aparece
         * so com o dono da sessao, e a senha e conferida pelo PAM */
        if(access("/etc/beleleu/pedir-senha", F_OK) != 0) {
            session_start(me);
            return;
        }
        load_users();
        int k = find_user(me);
        if(k < 0) {
            session_start(me);
            return;
        }
        g_users[0] = g_users[k];
        g_nusers = 1;
        g_sel = 0;
        U.user[0] = 0;
        goto show;
    }
#endif
    load_users();
    if(g_first) {
        g_first = false;
        if(U.p.autologin && find_user(U.p.autologin_user) >= 0) {
            session_start(U.p.autologin_user);
            return;
        }
    }
    if(g_nusers == 0) {          /* passwd ilegivel: entra como root para nao travar */
        session_start("root");
        return;
    }
    g_sel = 0;
    if(U.user[0] && find_user(U.user) >= 0) g_sel = find_user(U.user);
    U.user[0] = 0;
#ifdef __linux__
show:
#endif
    ui_styles_apply();
    lv_obj_t * old = U.scr;
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui_root_style(scr);
    U.scr = scr;
    U.wall = U.desk = U.wins = NULL;
    U.overlay = ui_box(scr);
    lv_obj_set_size(U.overlay, U.w, U.h);
    ui_toasts_reset();

    g_group = lv_group_create();
    ui_set_group(g_group);

    lv_obj_t * col = ui_col(scr, S(14));
    lv_obj_set_width(col, S(460));
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_center(col);
    lv_obj_move_to_index(col, 0);

    g_clock = ui_label(col, "", U.f_huge, TX_NORMAL);
    g_date = ui_label(col, "", U.f_base, TX_DIM);
    lv_obj_t * sp = ui_box(col);
    lv_obj_set_size(sp, 1, S(20));

    g_list = ui_row(col, S(10));
    lv_obj_set_width(g_list, lv_pct(100));
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_list, S(10), 0);
    build_user_list();

    lv_obj_t * row = ui_row(col, S(8));
    lv_obj_set_width(row, S(320));
    g_pass = ui_textarea(row, true);
    lv_obj_set_flex_grow(g_pass, 1);
    lv_textarea_set_password_mode(g_pass, true);
    lv_textarea_set_placeholder_text(g_pass, "Senha");
    lv_obj_add_event_cb(g_pass, enter_cb, LV_EVENT_READY, NULL);
    lv_obj_t * go = ui_btn_text(row, IC_ARROW_RIGHT, NULL, true, enter_cb, NULL);
    LV_UNUSED(go);

    g_err = ui_label(col, "", U.f_small, TX_DANGER);
    lv_obj_add_flag(g_err, LV_OBJ_FLAG_HIDDEN);

    ui_set_group(NULL);
    lv_obj_t * pw = ui_icon_btn(scr, IC_POWER, power_cb, NULL);
    lv_obj_align(pw, LV_ALIGN_BOTTOM_RIGHT, -S(20), -S(20));
    lv_obj_t * host = ui_label(scr, "beleleuOS", U.f_semi, TX_DIM);
    lv_obj_align(host, LV_ALIGN_BOTTOM_LEFT, S(22), -S(26));

    lv_obj_move_foreground(U.overlay);
    lv_screen_load(scr);
    if(old) lv_obj_delete(old);
    if(U.keypad) lv_indev_set_group(U.keypad, g_group);
    lv_group_focus_obj(g_pass);
    login_clock(NULL);
    g_clock_t = lv_timer_create(login_clock, 2000, NULL);
}
