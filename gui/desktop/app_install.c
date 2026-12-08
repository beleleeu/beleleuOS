/*
 * app_install.c - "Instalar beleleuOS": do live para o disco
 *
 * A interface so coleta as escolhas (disco, nome, usuario, senha, nome do
 * computador, pedir senha ao ligar) e mostra o progresso. Quem faz tudo e o
 * /usr/lib/beleleu/beleleu-instalar, chamado com sudo sem senha (regra que so
 * existe no live). A senha vai pela entrada padrao, nunca na linha de comando.
 *
 * O script fala por linhas: "@@passo N texto", "@@pct N", "@@erro texto" e,
 * no fim, "@@fim CODIGO" (posto pelo sh que o chama).
 */
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define HELPER "/usr/lib/beleleu/beleleu-instalar"
#define MAXD 8
#define STEPS 8

typedef struct {
    ui_win_t * w;
    char dev[MAXD][48], model[MAXD][64];
    unsigned long long size[MAXD];
    int nd, sel;
    lv_obj_t * disks, * t_name, * t_user, * t_pass, * t_pass2, * t_host, * sw_ask, * err;
    lv_obj_t * form, * foot, * prog_title, * prog, * bar, * step_lbl, * detail, * done_box;
    lv_timer_t * timer;
    bool busy, finished;
    int code, step, pct;
    char last_err[200];
#ifdef __linux__
    int fd;
    char buf[1024];
    int blen;
#endif
} inst_t;

/* ------------------------------------------------------------ utilidades */

static void size_text(unsigned long long b, char * out, size_t n)
{
    double gb = (double)b / 1e9;
    if(gb >= 1000.0) snprintf(out, n, "%.1f TB", gb / 1000.0);
    else snprintf(out, n, "%.0f GB", gb);
}

static bool valid_user(const char * u)
{
    if(!u[0] || strlen(u) > 31) return false;
    if(!(islower((unsigned char)u[0]) || u[0] == '_')) return false;
    for(const char * p = u; *p; p++)
        if(!(islower((unsigned char)*p) || isdigit((unsigned char)*p) || *p == '_' || *p == '-')) return false;
    static const char * const reserved[] = { "root", "daemon", "bin", "sys", "sync", "games", "man", "lp", "mail",
                                             "news", "uucp", "proxy", "backup", "list", "irc", "nobody",
                                             "messagebus", "polkitd", "sudo", "admin", NULL };
    for(int i = 0; reserved[i]; i++) if(!strcmp(u, reserved[i])) return false;
    return true;
}

static bool valid_host(const char * h)
{
    size_t n = strlen(h);
    if(n < 1 || n > 63 || h[0] == '-' || h[n - 1] == '-') return false;
    for(const char * p = h; *p; p++) if(!(isalnum((unsigned char)*p) || *p == '-')) return false;
    return true;
}

/* sugere o usuario a partir do nome: "Maria Souza" -> "maria" */
static void suggest_user(const char * name, char * out, size_t n)
{
    size_t k = 0;
    for(const unsigned char * p = (const unsigned char *)name; *p && k + 1 < n; p++) {
        if(*p == ' ') { if(k) break; continue; }
        if(isalnum(*p)) out[k++] = (char)tolower(*p);
        /* letras acentuadas (UTF-8 de 2 bytes do latim): a mais comum sem acento */
        else if(*p == 0xC3 && p[1]) {
            static const char map[] = "aaaaaaaceeeeiiiidnooooo/ouuuuyby";
            unsigned c = (unsigned)(p[1] & 0x3F) | 0x20;
            if(c < 0x40) { char m = map[c - 0x20]; if(m != '/') out[k++] = m; }
            p++;
        }
    }
    out[k] = 0;
    if(k && isdigit((unsigned char)out[0])) out[0] = 'u';
}

static void set_err(inst_t * s, const char * m)
{
    lv_label_set_text(s->err, m);
    if(m[0]) lv_obj_remove_flag(s->err, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s->err, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------ discos */

static void load_disks(inst_t * s)
{
    s->nd = 0;
#ifdef __linux__
    int p[2];
    if(pipe(p) != 0) return;
    pid_t pid = fork();
    if(pid < 0) { close(p[0]); close(p[1]); return; }
    if(pid == 0) {
        dup2(p[1], 1);
        int nul = open("/dev/null", O_RDWR);
        if(nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        for(int k = 3; k < 256; k++) close(k);
        signal(SIGCHLD, SIG_DFL);
        execlp("sudo", "sudo", "-n", HELPER, "discos", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    char out[2048];
    size_t len = 0;
    uint32_t t0 = lv_tick_get();
    for(;;) {
        uint32_t el = lv_tick_elaps(t0);
        if(el >= 4000) { kill(pid, SIGKILL); break; }
        struct pollfd pf = { p[0], POLLIN, 0 };
        int r = poll(&pf, 1, (int)(4000 - el));
        if(r < 0 && errno == EINTR) continue;
        if(r <= 0) continue;
        ssize_t k = read(p[0], out + len, sizeof out - 1 - len);
        if(k < 0 && errno == EINTR) continue;
        if(k <= 0) break;
        len += (size_t)k;
        if(len >= sizeof out - 1) break;
    }
    out[len] = 0;
    close(p[0]);
    while(waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    char * save = NULL;
    for(char * line = strtok_r(out, "\n", &save); line && s->nd < MAXD; line = strtok_r(NULL, "\n", &save)) {
        char * t1 = strchr(line, '\t');
        if(!t1) continue;
        *t1++ = 0;
        char * t2 = strchr(t1, '\t');
        if(!t2) continue;
        *t2++ = 0;
        if(strncmp(line, "/dev/", 5)) continue;
        snprintf(s->dev[s->nd], sizeof s->dev[0], "%s", line);
        s->size[s->nd] = strtoull(t1, NULL, 10);
        snprintf(s->model[s->nd], sizeof s->model[0], "%s", t2);
        s->nd++;
    }
#else
    snprintf(s->dev[0], sizeof s->dev[0], "/dev/sda");
    snprintf(s->model[0], sizeof s->model[0], "Disco de exemplo");
    s->size[0] = 64ULL * 1000 * 1000 * 1000;
    s->nd = 1;
#endif
    s->sel = s->nd == 1 ? 0 : -1;
}

static void build_disks(inst_t * s);

static void disk_cb(lv_event_t * e)
{
    lv_obj_t * b = lv_event_get_current_target(e);
    inst_t * s = lv_event_get_user_data(e);
    s->sel = (int)(intptr_t)lv_obj_get_user_data(b);
    build_disks(s);
}

static void build_disks(inst_t * s)
{
    lv_obj_clean(s->disks);
    if(!s->nd) {
        ui_label(s->disks, "Nenhum disco encontrado. Ligue um disco (ou crie um na VM) e reabra o instalador.",
                 U.f_small, TX_DANGER);
        return;
    }
    for(int i = 0; i < s->nd; i++) {
        lv_obj_t * b = ui_button(s->disks, S(10), disk_cb, s);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_set_width(b, lv_pct(100));
        lv_obj_set_height(b, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(b, S(10), 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, S(10), 0);
        ui_label(b, IC_DISK, ui_font_icon(S(20)), i == s->sel ? TX_ACCENT : TX_DIM);
        char sz[24], t[160];
        size_text(s->size[i], sz, sizeof sz);
        snprintf(t, sizeof t, "%s  -  %s  (%s)", s->model[i], sz, s->dev[i]);
        ui_label(b, t, U.f_base, i == s->sel ? TX_NORMAL : TX_DIM);
        if(i == s->sel) lv_obj_add_style(b, ui_st_sel(), 0);
    }
}

/* ------------------------------------------------------------ progresso */

static const char * const STEP_NAME[STEPS + 1] = {
    "", "Preparando o disco", "Formatando", "Copiando o sistema", "Configurando",
    "Criando o seu usuário", "Preparando a inicialização", "Terminando", "Pronto",
};

static void show_progress(inst_t * s)
{
    int base = s->step > 0 ? s->step - 1 : 0;
    /* a copia (passo 3) e a parte demorada: vale 60% da barra */
    int v;
    if(s->step < 3) v = base * 5;
    else if(s->step == 3) v = 10 + s->pct * 60 / 100;
    else v = 70 + (s->step - 3) * 6;
    if(s->finished && s->code == 0) v = 100;
    lv_bar_set_value(s->bar, LV_CLAMP(0, v, 100), LV_ANIM_ON);
    char t[120];
    if(s->step == 3) snprintf(t, sizeof t, "%s... %d%%", STEP_NAME[3], s->pct);
    else snprintf(t, sizeof t, "%s...", s->step >= 1 && s->step <= STEPS ? STEP_NAME[s->step] : "Começando");
    lv_label_set_text(s->step_lbl, t);
}

static void reboot_cb(lv_event_t * e)
{
    LV_UNUSED(e);
    char * a[] = { "systemctl", "reboot", NULL };
    run_argv(a, false);
}

static void finish(inst_t * s)
{
    s->busy = false;
    s->finished = true;
    lv_obj_clean(s->done_box);
    lv_obj_remove_flag(s->done_box, LV_OBJ_FLAG_HIDDEN);
    if(s->code == 0) {
        lv_bar_set_value(s->bar, 100, LV_ANIM_ON);
        lv_label_set_text(s->prog_title, "Instalação concluída");
        lv_label_set_text(s->step_lbl, "beleleuOS instalado!");
        ui_text(s->done_box, "Reinicie o computador e tire o pendrive (ou o DVD/ISO da VM) para ligar "
                             "pelo disco. O que você fez no modo live não vai junto.", true);
        ui_btn_text(s->done_box, IC_REDO, "Reiniciar agora", true, reboot_cb, s);
        ui_notify(IC_CHECK, "Instalação concluída", "Reinicie para usar o beleleuOS do disco.");
    }
    else {
        lv_label_set_text(s->prog_title, "Instalação interrompida");
        lv_label_set_text(s->step_lbl, "A instalação não terminou");
        lv_obj_set_style_text_color(s->step_lbl, C(T()->danger), 0);
        ui_text(s->done_box, s->last_err[0] ? s->last_err : "O instalador parou sem dizer o motivo.", false);
        ui_text(s->done_box, "O disco pode ter ficado incompleto; dá para tentar de novo.", true);
        ui_notify(IC_WARN, "A instalação falhou", s->last_err);
    }
}

#ifdef __linux__
static void take_lines(inst_t * s)
{
    for(;;) {
        char * nl = memchr(s->buf, '\n', (size_t)s->blen);
        if(!nl) {
            if(s->blen >= (int)sizeof s->buf - 1) s->blen = 0;
            return;
        }
        *nl = 0;
        const char * l = s->buf;
        if(!strncmp(l, "@@passo ", 8)) { s->step = atoi(l + 8); s->pct = 0; show_progress(s); }
        else if(!strncmp(l, "@@pct ", 6)) { s->pct = atoi(l + 6); show_progress(s); }
        else if(!strncmp(l, "@@erro ", 7)) snprintf(s->last_err, sizeof s->last_err, "%s", l + 7);
        else if(!strncmp(l, "@@fim ", 6)) s->code = atoi(l + 6);
        else if(l[0]) lv_label_set_text(s->detail, l);
        int rest = s->blen - (int)(nl + 1 - s->buf);
        memmove(s->buf, nl + 1, (size_t)rest);
        s->blen = rest;
    }
}

static void poll_cb(lv_timer_t * tm)
{
    inst_t * s = lv_timer_get_user_data(tm);
    if(!s->busy || s->fd < 0) return;
    for(;;) {
        ssize_t r = read(s->fd, s->buf + s->blen, sizeof s->buf - 1 - (size_t)s->blen);
        if(r > 0) { s->blen += (int)r; take_lines(s); continue; }
        if(r < 0 && (errno == EAGAIN || errno == EINTR)) return;
        break;
    }
    if(s->blen > 0) { s->buf[s->blen++] = '\n'; take_lines(s); }
    close(s->fd);
    s->fd = -1;
    if(s->code < 0) s->code = 1;
    finish(s);
}

static bool spawn(inst_t * s, const char * dev, const char * user, const char * name, const char * host,
                  bool ask, const char * pass)
{
    int out[2], in[2];
    if(pipe(out) != 0) return false;
    if(pipe(in) != 0) { close(out[0]); close(out[1]); return false; }
    pid_t pid = fork();
    if(pid < 0) { close(out[0]); close(out[1]); close(in[0]); close(in[1]); return false; }
    if(pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        for(int k = 3; k < 256; k++) close(k);
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_IGN);   /* fechar a janela nao mata a instalacao */
        static const char wrap[] = "\"$0\" \"$@\"; echo \"@@fim $?\"";
        execl("/bin/sh", "sh", "-c", wrap, "sudo", "-n", HELPER, "instalar", dev, user, name, host,
              ask ? "0" : "1", (char *)NULL);
        _exit(127);
    }
    close(out[1]);
    close(in[0]);
    signal(SIGPIPE, SIG_IGN);
    size_t n = strlen(pass);
    if(write(in[1], pass, n) != (ssize_t)n || write(in[1], "\n", 1) != 1) {}
    close(in[1]);
    fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
    fcntl(out[0], F_SETFD, FD_CLOEXEC);
    s->fd = out[0];
    s->blen = 0;
    s->code = -1;
    return true;
}
#endif

/* ------------------------------------------------------------ instalar */

static void go(void * u)
{
    inst_t * s = u;
    if(s->busy || s->sel < 0) return;
    char user[40], host[70], name[70], pass[200];
    snprintf(user, sizeof user, "%s", lv_textarea_get_text(s->t_user));
    snprintf(host, sizeof host, "%s", lv_textarea_get_text(s->t_host));
    snprintf(name, sizeof name, "%s", lv_textarea_get_text(s->t_name));
    snprintf(pass, sizeof pass, "%s", lv_textarea_get_text(s->t_pass));
    bool ask = lv_obj_has_state(s->sw_ask, LV_STATE_CHECKED);
    lv_textarea_set_text(s->t_pass, "");
    lv_textarea_set_text(s->t_pass2, "");

    lv_obj_add_flag(s->form, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s->foot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s->prog, LV_OBJ_FLAG_HIDDEN);
    s->busy = true;
    s->finished = false;
    s->step = 0;
    s->pct = 0;
    s->last_err[0] = 0;
    show_progress(s);
#ifdef __linux__
    bool ok = spawn(s, s->dev[s->sel], user, name, host, ask, pass);
    memset(pass, 0, sizeof pass);
    if(!ok) {
        snprintf(s->last_err, sizeof s->last_err, "Não foi possível iniciar o instalador.");
        s->code = 1;
        finish(s);
    }
#else
    LV_UNUSED(ask);
    memset(pass, 0, sizeof pass);
    s->code = 0;
    s->step = STEPS;
    finish(s);
#endif
}

static void install_cb(lv_event_t * e)
{
    inst_t * s = lv_event_get_user_data(e);
    if(s->busy) return;
    const char * name = lv_textarea_get_text(s->t_name);
    const char * user = lv_textarea_get_text(s->t_user);
    const char * p1 = lv_textarea_get_text(s->t_pass);
    const char * p2 = lv_textarea_get_text(s->t_pass2);
    const char * host = lv_textarea_get_text(s->t_host);
    if(s->sel < 0) { set_err(s, "Escolha o disco onde instalar."); return; }
    if(s->size[s->sel] < 8000000000ULL) { set_err(s, "Esse disco é pequeno demais (precisa de 8 GB ou mais)."); return; }
    if(!name[0]) { set_err(s, "Digite o seu nome."); return; }
    if(strchr(name, ':') || strchr(name, ',')) { set_err(s, "O nome não pode ter : nem vírgula."); return; }
    if(!valid_user(user))
        { set_err(s, "Usuário: só letras minúsculas sem acento, números, - e _, começando com letra."); return; }
    if(!p1[0]) { set_err(s, "Escolha uma senha."); return; }
    if(strcmp(p1, p2)) { set_err(s, "As duas senhas não são iguais."); return; }
    if(!valid_host(host)) { set_err(s, "Nome do computador: só letras, números e - (sem espaços)."); return; }
    set_err(s, "");
    char sz[24], t[300];
    size_text(s->size[s->sel], sz, sizeof sz);
    snprintf(t, sizeof t, "TUDO o que existe em \"%s\" (%s, %s) será apagado para instalar o beleleuOS. "
             "Não dá para desfazer.", s->model[s->sel], sz, s->dev[s->sel]);
    ui_confirm("Apagar o disco e instalar?", t, "Apagar e instalar", go, s);
}

static void name_cb(lv_event_t * e)
{
    inst_t * s = lv_event_get_user_data(e);
    /* enquanto a pessoa nao mexeu no usuario, ele acompanha o nome */
    if(lv_obj_get_user_data(s->t_user)) return;
    char u[32];
    suggest_user(lv_textarea_get_text(s->t_name), u, sizeof u);
    lv_textarea_set_text(s->t_user, u);
}

static void user_typed_cb(lv_event_t * e)
{
    lv_obj_t * ta = lv_event_get_current_target(e);
    /* tecla de verdade (foco no campo): marca como editado a mao */
    if(lv_obj_has_state(ta, LV_STATE_FOCUSED)) lv_obj_set_user_data(ta, (void *)1);
}

static bool can_close(ui_win_t * w)
{
    inst_t * s = w->data;
    if(s && s->busy) {
        ui_notify(IC_WARN, "Instalando", "Espere a instalação terminar antes de fechar.");
        return false;
    }
    return true;
}

static void on_close(ui_win_t * w)
{
    inst_t * s = w->data;
    if(!s) return;
    if(s->timer) lv_timer_delete(s->timer);
#ifdef __linux__
    if(s->fd >= 0) close(s->fd);
#endif
    free(s);
    w->data = NULL;
}

static lv_obj_t * field(lv_obj_t * parent, const char * label, const char * ph, bool pass)
{
    lv_obj_t * c = ui_col(parent, S(4));
    lv_obj_set_width(c, lv_pct(100));
    ui_label(c, label, U.f_small, TX_DIM);
    lv_obj_t * ta = ui_textarea(c, true);
    lv_obj_set_width(ta, lv_pct(100));
    lv_textarea_set_placeholder_text(ta, ph);
    if(pass) lv_textarea_set_password_mode(ta, true);
    return ta;
}

void app_install(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    inst_t * s = calloc(1, sizeof *s);
    if(!s) return;
    s->w = w;
#ifdef __linux__
    s->fd = -1;
#endif
    w->data = s;
    w->on_close = on_close;
    w->can_close = can_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, S(16), 0);

    /* ---- formulario */
    s->form = ui_col(body, S(10));
    lv_obj_set_width(s->form, lv_pct(100));
    lv_obj_set_flex_grow(s->form, 1);
    lv_obj_add_flag(s->form, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s->form, LV_DIR_VER);
    ui_scroll_style(s->form);

    ui_label(s->form, "Instalar o beleleuOS no computador", U.f_title, TX_NORMAL);
    ui_text(s->form, "Instala no disco para guardar seus arquivos e programas. Ligue o computador na "
                     "tomada e, se puder, na internet.", true);

    ui_label(s->form, "Disco", U.f_semi, TX_NORMAL);
    s->disks = ui_col(s->form, S(6));
    lv_obj_set_width(s->disks, lv_pct(100));
    load_disks(s);
    build_disks(s);

    ui_label(s->form, "Você", U.f_semi, TX_NORMAL);
    s->t_name = field(s->form, "Seu nome", "Ex.: Maria Souza", false);
    s->t_user = field(s->form, "Nome de usuário (para entrar)", "ex.: maria", false);
    s->t_pass = field(s->form, "Senha", "Senha", true);
    s->t_pass2 = field(s->form, "Repita a senha", "Senha de novo", true);
    s->t_host = field(s->form, "Nome do computador", "beleleu-pc", false);
    lv_textarea_set_text(s->t_host, "beleleu-pc");
    lv_textarea_set_accepted_chars(s->t_user, "abcdefghijklmnopqrstuvwxyz0123456789_-");
    lv_textarea_set_max_length(s->t_user, 31);
    lv_textarea_set_accepted_chars(s->t_host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");
    lv_textarea_set_max_length(s->t_host, 63);
    lv_textarea_set_max_length(s->t_name, 60);
    lv_obj_add_event_cb(s->t_name, name_cb, LV_EVENT_VALUE_CHANGED, s);
    lv_obj_add_event_cb(s->t_user, user_typed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t * row = ui_row(s->form, S(10));
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_t * lc = ui_col(row, S(2));
    lv_obj_set_flex_grow(lc, 1);
    ui_label(lc, "Pedir a senha ao ligar", U.f_base, TX_NORMAL);
    ui_label(lc, "Desligado: entra direto, sem tela de senha.", U.f_small, TX_DIM);
    s->sw_ask = ui_switch(row, true, NULL, NULL);

    /* rodape fixo (fora da area que rola): o botao fica sempre visivel */
    s->foot = ui_col(body, S(6));
    lv_obj_set_width(s->foot, lv_pct(100));
    s->err = ui_label(s->foot, "", U.f_small, TX_DANGER);
    lv_label_set_long_mode(s->err, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s->err, lv_pct(100));
    lv_obj_add_flag(s->err, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t * br = ui_row(s->foot, S(8));
    lv_obj_set_width(br, lv_pct(100));
    ui_spacer(br);
    ui_btn_text(br, IC_DOWNLOAD, "Instalar", true, install_cb, s);

    /* ---- progresso */
    s->prog = ui_col(body, S(12));
    lv_obj_set_width(s->prog, lv_pct(100));
    lv_obj_set_flex_grow(s->prog, 1);
    lv_obj_add_flag(s->prog, LV_OBJ_FLAG_HIDDEN);
    s->prog_title = ui_label(s->prog, "Instalando o beleleuOS", U.f_title, TX_NORMAL);
    ui_text(s->prog, "Não desligue o computador. Leva de 5 a 20 minutos, conforme o disco.", true);
    s->bar = lv_bar_create(s->prog);
    lv_obj_set_size(s->bar, lv_pct(100), S(10));
    lv_bar_set_range(s->bar, 0, 100);
    lv_obj_set_style_bg_color(s->bar, C(T()->window_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s->bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s->bar, S(5), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s->bar, C(ui_accent()), LV_PART_INDICATOR);
    lv_obj_set_style_radius(s->bar, S(5), LV_PART_INDICATOR);
    s->step_lbl = ui_label(s->prog, "Começando...", U.f_semi, TX_NORMAL);
    s->detail = ui_label(s->prog, "", U.f_small, TX_DIM);
    lv_label_set_long_mode(s->detail, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s->detail, lv_pct(100));
    s->done_box = ui_col(s->prog, S(10));
    lv_obj_set_width(s->done_box, lv_pct(100));
    lv_obj_add_flag(s->done_box, LV_OBJ_FLAG_HIDDEN);

#ifdef __linux__
    s->timer = lv_timer_create(poll_cb, 200, s);
#endif
}
