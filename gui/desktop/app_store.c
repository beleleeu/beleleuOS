/*
 * app_store.c - Loja (instalar e remover programas com o bpkg)
 *
 * A Loja e so uma cara para o comando /usr/bin/bpkg: le a lista que ele
 * baixou (/opt/bpkg/index) e o que esta instalado (/opt/apps/NOME/.version),
 * e roda "bpkg update|install|remove" num processo filho, como o usuario da
 * sessao, lendo a saida por um pipe sem travar a interface (timer de 150 ms).
 * "Abrir" leva o programa para uma janela do Terminal; no Debian os apps
 * graficos (comando "app:ID", ex. app:firefox) abrem como janela propria.
 */
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define BPKG       "/usr/bin/bpkg"
#define INDEX_PATH "/opt/bpkg/index"
#define APPS_DIR   "/opt/apps"
#define MAXPKG     256

typedef struct {
    char name[40], ver[24], cat[24], run[96], title[48], desc[160];
    long size;
    char inst[24];           /* versao instalada ("" = nao) */
} pkg_t;

enum { CAT_ALL, CAT_NET, CAT_MEDIA, CAT_GAMES, CAT_DEV, CAT_SYS, CAT_INSTALLED, N_CAT };
static const char * const cat_label[N_CAT] = { "Tudo", "Internet", "Mídia", "Jogos", "Programação", "Sistema", "Instalados" };
static const char * const cat_key[N_CAT] = { NULL, "Internet", "Midia", "Jogos", "Programacao", "Sistema", NULL };

typedef struct {
    ui_win_t * w;
    pkg_t * p;
    int n;
    int cat;
    lv_obj_t * search, * list, * status, * btn_update, * btn_sys, * pills[N_CAT];
    lv_timer_t * timer;
    /* operacao em andamento */
    int busy;                /* 0 = livre */
    char op[12], op_pkg[40], last[160];
#ifdef __linux__
    pid_t pid;
    int fd;
    char buf[512];
    int blen;
    int code;                /* de "@@fim N"; -1 = ainda nao veio */
#endif
} store_t;

static void rebuild(store_t * s);
static void rebuild_later(store_t * s);

/* ------------------------------------------------------------- dados */

static bool split_line(char * line, pkg_t * p)
{
    char * f[8];
    int n = 0;
    char * c = line;
    f[n++] = c;
    while(*c && n < 8) {
        if(*c == '\t') { *c = 0; f[n++] = c + 1; }
        c++;
    }
    if(n != 8) return false;
    char * nl = strpbrk(f[7], "\r\n");
    if(nl) *nl = 0;
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", f[0]);
    snprintf(p->ver, sizeof p->ver, "%s", f[1]);
    p->size = atol(f[2]);
    snprintf(p->cat, sizeof p->cat, "%s", f[4]);
    snprintf(p->run, sizeof p->run, "%s", f[5]);
    snprintf(p->title, sizeof p->title, "%s", f[6]);
    snprintf(p->desc, sizeof p->desc, "%s", f[7]);
    return p->name[0] != 0;
}

#ifndef __linux__
/* previa no Windows: um indice de exemplo para ver o layout */
static const char * demo_index =
    /* como no Debian (debian/overlay/usr/share/beleleu/loja.tsv) */
    "firefox\tDebian\t0\t-\tInternet\tapp:firefox\tFirefox\tNavegador da Mozilla (Firefox ESR do Debian), em portugu\xc3\xaas\n"
    "discord\toficial\t0\t-\tInternet\tapp:discord\tDiscord\tChat de voz, v\xc3\xad" "deo e texto. Baixado do site oficial (discord.com)\n"
    "spotify\toficial\t0\t-\tMidia\tapp:spotify\tSpotify\tM\xc3\xbasicas e podcasts, do reposit\xc3\xb3rio oficial do Spotify\n"
    "2048\t1.0\t30418\tx\tJogos\t2048\t2048\tJunte numeros iguais ate chegar a 2048 (com desfazer)\n"
    "beleleufetch\t1.0\t1049\tx\tSistema\tbeleleufetch\tbeleleufetch\tMostra o sistema, memoria, IP e pacotes ao lado do logo\n"
    "campo-minado\t1.0\t18969\tx\tJogos\tcampo-minado medio\tCampo minado\tAche as bombas: facil, medio ou dificil\n"
    "clima\t1.0\t491\tx\tInternet\tclima\tClima\tPrevisao do tempo no terminal (wttr.in): clima Sao Paulo\n"
    "cobrinha\t1.0\t30036\tx\tJogos\tcobrinha\tCobrinha\tJogo da cobrinha: coma as frutas sem bater na parede\n"
    "lua\t5.4.7\t293957\tx\tProgramacao\tlua\tLua\tLinguagem Lua 5.4.7 (lua e luac): leve, rapida, otima para aprender\n"
    "sqlite\t3.54.1\t817092\tx\tProgramacao\tsqlite3\tSQLite\tBanco de dados SQL num arquivo so (sqlite3 3.54.1)\n";
static char demo_inst[MAXPKG][24] = { "Debian" };   /* Firefox ja vem instalado */
#endif

static void load(store_t * s)
{
    s->n = 0;
    char line[512];
#ifdef __linux__
    FILE * f = fopen(INDEX_PATH, "r");
    if(!f) return;
    while(s->n < MAXPKG && fgets(line, sizeof line, f)) {
        if(line[0] == '#' || line[0] == '\n') continue;
        if(!split_line(line, &s->p[s->n])) continue;
        pkg_t * p = &s->p[s->n];
        char path[160];
        snprintf(path, sizeof path, APPS_DIR "/%s/.version", p->name);
        read_line(path, p->inst, sizeof p->inst, "");
        s->n++;
    }
    fclose(f);
#else
    const char * c = demo_index;
    while(*c && s->n < MAXPKG) {
        const char * e = strchr(c, '\n');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if(len >= sizeof line) len = sizeof line - 1;
        memcpy(line, c, len);
        line[len] = 0;
        if(split_line(line, &s->p[s->n])) {
            snprintf(s->p[s->n].inst, sizeof s->p[0].inst, "%s", demo_inst[s->n]);
            s->n++;
        }
        c = e ? e + 1 : c + len;
    }
#endif
}

static long index_age_s(void)
{
    struct stat st;
    if(stat(INDEX_PATH, &st) != 0) return -1;
    return (long)(time(NULL) - st.st_mtime);
}

/* o comando vem do repositorio: so letras, numeros, espaco, ponto, - e _ */
static bool safe_cmd(const char * c)
{
    if(!c[0]) return false;
    for(; *c; c++)
        if(!isalnum((unsigned char)*c) && !strchr(" ._-", *c)) return false;
    return true;
}

/* ------------------------------------------------------------- bpkg */

static void set_status(store_t * s, const char * txt, int role)
{
    lv_label_set_text(s->status, txt);
    lv_obj_set_style_text_color(s->status,
        C(role == TX_DANGER ? T()->danger : role == TX_ACCENT ? ui_accent() : T()->dim), 0);
}

static void idle_status(store_t * s)
{
    char b[160];
    int inst = 0;
    for(int i = 0; i < s->n; i++) if(s->p[i].inst[0]) inst++;
    long age = index_age_s();
    if(!s->n) {
        set_status(s, "Lista vazia. Com internet, toque em Atualizar.", TX_DIM);
        return;
    }
    if(age < 0) snprintf(b, sizeof b, "%d programas, %d instalados", s->n, inst);
    else if(age < 120) snprintf(b, sizeof b, "%d programas, %d instalados · lista atualizada agora", s->n, inst);
    else if(age < 7200) snprintf(b, sizeof b, "%d programas, %d instalados · lista de %ld min atrás", s->n, inst, age / 60);
    else if(age < 172800) snprintf(b, sizeof b, "%d programas, %d instalados · lista de %ld h atrás", s->n, inst, age / 3600);
    else snprintf(b, sizeof b, "%d programas, %d instalados · lista de %ld dias atrás", s->n, inst, age / 86400);
    set_status(s, b, TX_DIM);
}

static const char * pkg_title(store_t * s, const char * name)
{
    for(int i = 0; i < s->n; i++) if(!strcmp(s->p[i].name, name)) return s->p[i].title;
    return name;
}

static void op_done(store_t * s, int code)
{
    char t[96], m[200];
    bool ok = code == 0;
    const char * nm = s->op_pkg[0] ? pkg_title(s, s->op_pkg) : "";
    s->busy = 0;
    load(s);
    if(!strcmp(s->op, "update")) {
        snprintf(t, sizeof t, ok ? "Lista atualizada" : "Não deu para atualizar");
        snprintf(m, sizeof m, "%s", ok ? "" : s->last);
    }
    else if(!strcmp(s->op, "upgrade")) {
        snprintf(t, sizeof t, ok ? "Sistema atualizado" : "Não deu para atualizar o sistema");
        snprintf(m, sizeof m, "%s", s->last);
    }
    else if(!strcmp(s->op, "install")) {
        snprintf(t, sizeof t, ok ? "%s instalado" : "%s não foi instalado", nm);
        bool gui_app = false;
        for(int i = 0; i < s->n; i++)
            if(!strcmp(s->p[i].name, s->op_pkg)) gui_app = !strncmp(s->p[i].run, "app:", 4);
        if(ok && ui_apps_rescan()) shell_dock_refresh();   /* entra no menu de apps na hora */
        snprintf(m, sizeof m, "%s", !ok ? s->last : gui_app ? "Já está no menu de apps."
                                                         : "Abra pela Loja ou digite o comando no Terminal.");
    }
    else {
        snprintf(t, sizeof t, ok ? "%s removido" : "%s não foi removido", nm);
        snprintf(m, sizeof m, "%s", ok ? "" : s->last);
    }
    ui_notify(ok ? IC_CHECK : IC_WARN, t, m);
    rebuild_later(s);
    if(ok) idle_status(s);
    else set_status(s, s->last[0] ? s->last : t, TX_DANGER);
}

#ifdef __linux__
static void take_lines(store_t * s)
{
    for(;;) {
        char * nl = memchr(s->buf, '\n', (size_t)s->blen);
        if(!nl) {
            if(s->blen >= (int)sizeof s->buf - 1) s->blen = 0;   /* linha enorme: descarta */
            return;
        }
        *nl = 0;
        const char * l = s->buf;
        if(!strncmp(l, "bpkg: ", 6)) l += 6;
        if(!strncmp(l, "@@fim ", 6)) s->code = atoi(l + 6);   /* codigo de saida do bpkg */
        else if(l[0]) {
            snprintf(s->last, sizeof s->last, "%s", l);
            set_status(s, s->last, TX_ACCENT);
        }
        int rest = s->blen - (int)(nl + 1 - s->buf);
        memmove(s->buf, nl + 1, (size_t)rest);
        s->blen = rest;
    }
}

/* O laco principal (main.c) recolhe todos os filhos com waitpid(-1), entao
 * nao da para esperar o pid aqui: o sh imprime "@@fim <codigo>" no fim e a
 * operacao termina quando o pipe fecha (EOF). */
static void poll_cb(lv_timer_t * tm)
{
    store_t * s = lv_timer_get_user_data(tm);
    if(!s->busy || s->fd < 0) return;
    for(;;) {
        ssize_t r = read(s->fd, s->buf + s->blen, sizeof s->buf - 1 - (size_t)s->blen);
        if(r > 0) { s->blen += (int)r; take_lines(s); continue; }
        if(r < 0 && (errno == EAGAIN || errno == EINTR)) return;   /* ainda rodando */
        break;   /* 0 = fim da saida (ou erro) */
    }
    if(s->blen > 0) { s->buf[s->blen] = '\n'; s->blen++; take_lines(s); }
    close(s->fd);
    s->fd = -1;
    if(s->code < 0 && !s->last[0]) snprintf(s->last, sizeof s->last, "o bpkg parou sem dizer por quê");
    op_done(s, s->code < 0 ? 1 : s->code);
}

static bool run_bpkg(store_t * s, const char * op, const char * pkg)
{
    int pfd[2];
    if(pipe(pfd) != 0) return false;
    pid_t pid = fork();
    if(pid < 0) { close(pfd[0]); close(pfd[1]); return false; }
    if(pid == 0) {
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        int nul = open("/dev/null", O_RDONLY);
        if(nul >= 0) dup2(nul, 0);
        for(int k = 3; k < 256; k++) close(k);
        setsid();
        /* instala como o usuario da sessao: /opt/apps e dele (rcS) */
        if(getuid() == 0 && U.uid > 0) {
            if(setgid((gid_t)U.gid) != 0 || setuid((uid_t)U.uid) != 0) _exit(126);
        }
        setenv("HOME", U.home, 1);
        setenv("USER", U.user, 1);
        setenv("PATH", "/opt/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_IGN);   /* fechar a Loja nao mata a instalacao */
        /* o sh avisa o codigo de saida numa linha propria (ver poll_cb) */
        static const char wrap[] = "\"$0\" \"$@\"; echo \"@@fim $?\"";
        if(pkg) execl("/bin/sh", "sh", "-c", wrap, BPKG, op, pkg, (char *)NULL);
        else execl("/bin/sh", "sh", "-c", wrap, BPKG, op, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL) | O_NONBLOCK);
    fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
    s->pid = pid;
    s->fd = pfd[0];
    s->blen = 0;
    s->code = -1;
    return true;
}
#endif

static void start_op(store_t * s, const char * op, const char * pkg)
{
    if(s->busy) return;
    snprintf(s->op, sizeof s->op, "%s", op);
    snprintf(s->op_pkg, sizeof s->op_pkg, "%s", pkg ? pkg : "");
    s->last[0] = 0;
    char b[120];
    if(!strcmp(op, "update")) snprintf(b, sizeof b, "Baixando a lista de programas...");
    else if(!strcmp(op, "upgrade")) snprintf(b, sizeof b, "Procurando atualizações do sistema...");
    else if(!strcmp(op, "install")) snprintf(b, sizeof b, "Baixando %s...", pkg_title(s, pkg));
    else snprintf(b, sizeof b, "Removendo %s...", pkg_title(s, pkg));
    s->busy = 1;
    set_status(s, b, TX_ACCENT);
    rebuild_later(s);
#ifdef __linux__
    if(access(BPKG, X_OK) != 0 || !run_bpkg(s, op, pkg)) {
        snprintf(s->last, sizeof s->last, "Não foi possível rodar %s.", BPKG);
        op_done(s, 1);
    }
#else
    /* previa: finge que deu certo */
    for(int i = 0; i < s->n; i++)
        if(pkg && !strcmp(s->p[i].name, pkg))
            snprintf(demo_inst[i], sizeof demo_inst[0], "%s", !strcmp(op, "install") ? s->p[i].ver : "");
    op_done(s, 0);
#endif
}

/* ------------------------------------------------------------- acoes */

static store_t * g_store;   /* uma Loja por vez (multi = false) */

static void update_cb(lv_event_t * e)
{
    start_op(lv_event_get_user_data(e), "update", NULL);
}

static void sys_go(void * u) { start_op(u, "upgrade", NULL); }

static void upgrade_cb(lv_event_t * e)
{
    ui_confirm("Atualizar o sistema",
               "Baixa e instala as atualizações do Debian e do beleleuOS (correções de segurança "
               "e de programas). Pode demorar alguns minutos; dá para continuar usando o computador.",
               "Atualizar", sys_go, lv_event_get_user_data(e));
}

static void install_cb(lv_event_t * e)
{
    store_t * s = g_store;
    if(!s) return;
    const char * name = lv_event_get_user_data(e);
    start_op(s, "install", name);
}

static char pending_remove[40];

static void do_remove(void * user)
{
    LV_UNUSED(user);
    if(g_store && pending_remove[0]) start_op(g_store, "remove", pending_remove);
}

static void remove_cb(lv_event_t * e)
{
    store_t * s = g_store;
    if(!s || s->busy) return;
    const char * name = lv_event_get_user_data(e);
    char t[120];
    snprintf(t, sizeof t, "Remover %s?", pkg_title(s, name));
    snprintf(pending_remove, sizeof pending_remove, "%s", name);
    ui_confirm(t, "O programa sai do computador. Recordes e arquivos que ele salvou na sua pasta continuam lá.",
               "Remover", do_remove, NULL);
}

static void open_cb(lv_event_t * e)
{
    store_t * s = g_store;
    if(!s) return;
    const pkg_t * p = lv_event_get_user_data(e);
    if(!strncmp(p->run, "app:", 4)) {
        if(ui_app_index(p->run + 4) < 0) ui_apps_rescan();
        if(ui_app_index(p->run + 4) >= 0) ui_open_app(p->run + 4, NULL);
        else ui_notify(IC_WARN, "Não encontrei o programa", "Ele parece instalado, mas o executável não está no sistema.");
        return;
    }
    if(!safe_cmd(p->run)) {
        ui_notify(IC_WARN, "Comando inválido", "O repositório mandou um comando que a Loja não executa.");
        return;
    }
    char arg[128];
    snprintf(arg, sizeof arg, "run:%s", p->run);
    ui_open_app("terminal", arg);
}

static void cat_cb(lv_event_t * e)
{
    store_t * s = lv_event_get_user_data(e);
    int c = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    s->cat = c;
    for(int i = 0; i < N_CAT; i++) ui_pill_set(s->pills[i], i == c);
    rebuild_later(s);
}

static void search_cb(lv_event_t * e)
{
    rebuild(lv_event_get_user_data(e));
}

/* ------------------------------------------------------------- lista */

static bool contains_ci(const char * hay, const char * needle)
{
    if(!needle[0]) return true;
    size_t n = strlen(needle);
    for(; *hay; hay++) {
        size_t i = 0;
        while(i < n && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if(i == n) return true;
    }
    return false;
}

static const char * cat_icon(const char * cat)
{
    if(!strcmp(cat, "Jogos")) return IC_GAMEPAD;
    if(!strcmp(cat, "Programacao")) return IC_TERMINAL;
    if(!strcmp(cat, "Sistema")) return IC_CPU;
    if(!strcmp(cat, "Internet")) return IC_WIFI;
    if(!strcmp(cat, "Midia")) return IC_PLAY;
    return IC_BOX;
}

static const char * cat_name(const char * cat)
{
    for(int i = 1; i < N_CAT; i++) if(cat_key[i] && !strcmp(cat, cat_key[i])) return cat_label[i];
    return cat;
}

static void card(store_t * s, pkg_t * p)
{
    lv_obj_t * c = ui_row(s->list, S(12));
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_add_style(c, ui_st_field(), 0);
    lv_obj_set_style_pad_all(c, S(10), 0);
    lv_obj_set_style_radius(c, S(10), 0);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t * ic = ui_box(c);
    lv_obj_set_size(ic, S(44), S(44));
    lv_obj_set_style_radius(ic, S(12), 0);
    lv_obj_set_style_bg_color(ic, C(ui_accent()), 0);
    lv_obj_set_style_bg_opa(ic, p->inst[0] ? LV_OPA_COVER : LV_OPA_30, 0);
    lv_obj_t * il = lv_label_create(ic);
    lv_label_set_text(il, cat_icon(p->cat));
    lv_obj_set_style_text_font(il, ui_font_icon(S(20)), 0);
    lv_obj_set_style_text_color(il, p->inst[0] ? C(ui_on_accent()) : C(ui_accent()), 0);
    lv_obj_center(il);
    /* apps conhecidos (Firefox, Discord...): o icone e as cores deles */
    const char * aic;
    uint32_t c1, c2;
    if(!strncmp(p->run, "app:", 4) && ui_ext_catalog(p->run + 4, NULL, &aic, &c1, &c2)) {
        lv_obj_set_style_bg_color(ic, C(c1), 0);
        lv_obj_set_style_bg_grad_color(ic, C(c2), 0);
        lv_obj_set_style_bg_grad_dir(ic, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_opa(ic, LV_OPA_COVER, 0);
        lv_label_set_text(il, aic);
        lv_obj_set_style_text_color(il, lv_color_white(), 0);
    }

    lv_obj_t * mid = ui_col(c, S(2));
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_t * tl = ui_label(mid, p->title, U.f_semi, TX_NORMAL);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    char meta[120], sz[32] = "";
    if(p->size > 0) {
        snprintf(sz, sizeof sz, " · ");
        size_t l = strlen(sz);
        human_size((unsigned long long)p->size, sz + l, sizeof sz - l);
    }
    if(p->inst[0] && strcmp(p->inst, p->ver))
        snprintf(meta, sizeof meta, "%s · versão %s (instalada %s)%s", cat_name(p->cat), p->ver, p->inst, sz);
    else
        snprintf(meta, sizeof meta, "%s · versão %s%s%s", cat_name(p->cat), p->ver, sz, p->inst[0] ? " · instalado" : "");
    lv_obj_t * ml = ui_label(mid, meta, U.f_small, TX_DIM);
    lv_label_set_long_mode(ml, LV_LABEL_LONG_DOT);
    lv_obj_set_width(ml, lv_pct(100));
    lv_obj_t * dl = ui_label(mid, p->desc, U.f_small, TX_NORMAL);
    lv_label_set_long_mode(dl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(dl, lv_pct(100));

    bool mine = s->busy && !strcmp(s->op_pkg, p->name);
    if(mine) {
        ui_label(c, !strcmp(s->op, "remove") ? "Removendo..." : "Instalando...", U.f_small, TX_ACCENT);
        return;
    }
    lv_obj_t * b;
    if(p->inst[0]) {
        if(strcmp(p->inst, p->ver)) b = ui_btn_text(c, IC_DOWNLOAD, "Atualizar", true, install_cb, p->name);
        else b = ui_btn_text(c, NULL, "Abrir", true, open_cb, p);
        if(s->busy && strcmp(p->inst, p->ver)) { lv_obj_add_state(b, LV_STATE_DISABLED); lv_obj_set_style_opa(b, LV_OPA_50, 0); }
        lv_obj_t * r = ui_icon_btn(c, IC_TRASH, remove_cb, p->name);
        if(s->busy) { lv_obj_add_state(r, LV_STATE_DISABLED); lv_obj_set_style_opa(r, LV_OPA_50, 0); }
    }
    else {
        b = ui_btn_text(c, IC_DOWNLOAD, "Instalar", true, install_cb, p->name);
        if(s->busy) { lv_obj_add_state(b, LV_STATE_DISABLED); lv_obj_set_style_opa(b, LV_OPA_50, 0); }
    }
}

static void rebuild(store_t * s)
{
    lv_obj_clean(s->list);
    const char * q = lv_textarea_get_text(s->search);
    int shown = 0;
    for(int i = 0; i < s->n; i++) {
        pkg_t * p = &s->p[i];
        if(s->cat == CAT_INSTALLED && !p->inst[0]) continue;
        if(cat_key[s->cat] && strcmp(p->cat, cat_key[s->cat])) continue;
        if(!contains_ci(p->name, q) && !contains_ci(p->title, q) && !contains_ci(p->desc, q)) continue;
        card(s, p);
        shown++;
    }
    if(!shown) {
        lv_obj_t * e = ui_col(s->list, S(8));
        lv_obj_set_width(e, lv_pct(100));
        lv_obj_set_style_pad_ver(e, S(30), 0);
        lv_obj_set_flex_align(e, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t * il = ui_label(e, IC_STORE, ui_font_icon(S(40)), TX_DIM);
        LV_UNUSED(il);
        const char * m;
        if(!s->n && s->busy) m = "Baixando a lista de programas...";
        else if(!s->n) m = "Nenhum programa na lista ainda.\nConecte à internet e toque em Atualizar.";
        else if(s->cat == CAT_INSTALLED && !q[0]) m = "Você ainda não instalou nada.";
        else m = "Nada encontrado.";
        lv_obj_t * t = ui_label(e, m, U.f_base, TX_DIM);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        if(!s->n && !s->busy) ui_btn_text(e, IC_SYNC, "Atualizar", true, update_cb, s);
    }
    lv_obj_t * bs[2] = { s->btn_update, s->btn_sys };
    for(int k = 0; k < 2; k++) {
        if(!bs[k]) continue;
        if(s->busy) { lv_obj_add_state(bs[k], LV_STATE_DISABLED); lv_obj_set_style_opa(bs[k], LV_OPA_50, 0); }
        else { lv_obj_remove_state(bs[k], LV_STATE_DISABLED); lv_obj_set_style_opa(bs[k], LV_OPA_COVER, 0); }
    }
}

/* ------------------------------------------------------------- janela */

/* refaz a lista fora do evento: o botao clicado esta dentro dela */
static void rebuild_async(void * p)
{
    if(g_store && g_store == p) rebuild(g_store);
}

static void rebuild_later(store_t * s)
{
    lv_async_call(rebuild_async, s);
}

static void on_close(ui_win_t * w)
{
    store_t * s = w->data;
    if(s->timer) lv_timer_delete(s->timer);
#ifdef __linux__
    /* uma instalacao pela metade continua sozinha (o filho ignora SIGPIPE);
     * o laco principal recolhe o processo quando ele terminar */
    if(s->fd >= 0) close(s->fd);
#endif
    if(g_store == s) g_store = NULL;
    free(s->p);
    free(s);
}

void app_store(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    store_t * s = calloc(1, sizeof *s);
    s->p = calloc(MAXPKG, sizeof(pkg_t));
    s->w = w;
#ifdef __linux__
    s->fd = -1;
#endif
    w->data = s;
    w->on_close = on_close;
    g_store = s;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, S(12), 0);
    lv_obj_set_style_pad_row(body, S(8), 0);

    lv_obj_t * top = ui_row(body, S(8));
    lv_obj_set_width(top, lv_pct(100));
    lv_obj_t * hl = ui_label(top, IC_STORE, ui_font_icon(S(20)), TX_ACCENT);
    LV_UNUSED(hl);
    ui_label(top, "Loja", U.f_title, TX_NORMAL);
    ui_spacer(top);
    s->search = ui_textarea(top, true);
    lv_obj_set_width(s->search, S(200));
    lv_textarea_set_placeholder_text(s->search, "Buscar programa");
    lv_obj_add_event_cb(s->search, search_cb, LV_EVENT_VALUE_CHANGED, s);
    s->btn_update = ui_btn_text(top, IC_SYNC, "Atualizar", false, update_cb, s);
    s->btn_sys = ui_btn_text(top, IC_DOWNLOAD, "Atualizar sistema", false, upgrade_cb, s);

    lv_obj_t * cats = ui_row(body, S(6));
    lv_obj_set_width(cats, lv_pct(100));
    lv_obj_set_flex_flow(cats, LV_FLEX_FLOW_ROW_WRAP);
    for(int i = 0; i < N_CAT; i++) {
        s->pills[i] = ui_pill(cats, cat_label[i], i == 0, cat_cb, s);
        lv_obj_set_user_data(s->pills[i], (void *)(intptr_t)i);
    }

    s->list = ui_col(body, S(8));
    lv_obj_set_width(s->list, lv_pct(100));
    lv_obj_set_flex_grow(s->list, 1);
    lv_obj_add_flag(s->list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s->list, LV_DIR_VER);
    ui_scroll_style(s->list);

    s->status = ui_label(body, "", U.f_small, TX_DIM);
    lv_label_set_long_mode(s->status, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s->status, lv_pct(100));

    load(s);
    rebuild(s);
    idle_status(s);
#ifdef __linux__
    s->timer = lv_timer_create(poll_cb, 150, s);
    /* primeira vez, ou lista com mais de um dia: atualiza sozinha */
    long age = index_age_s();
    if(!s->n || age < 0 || age > 86400) start_op(s, "update", NULL);
#endif
}
