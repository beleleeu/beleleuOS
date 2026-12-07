/*
 * beleleuOS_GUI - sessao grafica do beleleuOS (LVGL 9.2 + DRM + evdev)
 *
 * Uso:
 *   beleleuOS_GUI            interface completa (login/area de trabalho)
 *   beleleuOS_GUI --info     lista placas/conectores/modos DRM e entradas e sai
 *
 * Variaveis de ambiente:
 *   BELELEU_DRM=/dev/dri/cardN       forca a placa DRM
 *   BELELEU_INPUT=/dev/input/eventN  forca o apontador
 *   BELELEU_MODE=1280x720            forca a resolucao (senao a de Ajustes > Tela)
 *   BELELEU_CONF_DIR=/caminho        onde fica ui.conf (padrao /etc/beleleu)
 *   WAYLAND_DISPLAY                  com ele (e compilado com Wayland) a GUI vira
 *                                    a area de trabalho dentro do labwc (Debian)
 *   BELELEU_FORCE_DRM=1              ignora o Wayland e usa o DRM direto
 *
 * Sair para o terminal: Ctrl+Alt+Backspace ou menu > Sair para o terminal.
 *
 * Codigos de saida (lidos por /usr/bin/beleleu-session):
 *   0  saida pedida pelo usuario
 *   2  nenhuma placa DRM utilizavel
 *   3  o DRM nao apresentou nenhum quadro em 5 s
 *   4  a conexao com o compositor Wayland caiu
 *   10 reiniciar a interface (mudanca de resolucao)
 */
#include "lvgl.h"

#if LV_COLOR_DEPTH != 32
#error "beleleuOS: LV_COLOR_DEPTH precisa ser 32 (XRGB8888)"
#endif
#if !LV_USE_LINUX_DRM
#error "beleleuOS: habilite LV_USE_LINUX_DRM em lv_conf.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <linux/kd.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include "cursor.h"
#include "desktop/ui.h"
#ifdef BELELEU_WAYLAND
#include "wl.h"
#endif

/* ------------------------------------------------------------------ log */

static FILE * g_serial;

static void glog(const char * fmt, ...)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[gui %5ld.%03ld] %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000, msg);
    fflush(stderr);
    if(g_serial) {
        fprintf(g_serial, "[gui] %s\r\n", msg);
        fflush(g_serial);
    }
}

static void lvgl_log_cb(lv_log_level_t level, const char * buf)
{
    LV_UNUSED(level);
    size_t n = strlen(buf);
    while(n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    glog("LVGL: %.*s", (int)n, buf);
}

/* ------------------------------------------------- escolha da resolucao */

static char g_want_mode[32];   /* "1280x720" ou "" */

/* Chamada pelo driver DRM do LVGL (patch em build.sh) para escolher o modo.
 * Sem pedido ou com pedido inexistente: modes[0] (o preferido da placa). */
int beleleu_pick_mode(const drmModeModeInfo * modes, int n)
{
    int w = 0, h = 0;
    if(!g_want_mode[0] || sscanf(g_want_mode, "%dx%d", &w, &h) != 2) return 0;
    int best = -1;
    for(int i = 0; i < n; i++) {
        if(modes[i].hdisplay != w || modes[i].vdisplay != h) continue;
        /* entre modos iguais, prefere o de 60 Hz (ou o mais proximo) */
        if(best < 0 || abs((int)modes[i].vrefresh - 60) < abs((int)modes[best].vrefresh - 60)) best = i;
    }
    if(best < 0) {
        glog("modo pedido %s nao existe nesta placa: usando %dx%d", g_want_mode, modes[0].hdisplay, modes[0].vdisplay);
        return 0;
    }
    glog("modo escolhido: %s (%d Hz)", g_want_mode, modes[best].vrefresh);
    return best;
}

/* ----------------------------------------------------------- DRM probe */

static const char * conn_status(drmModeConnection c)
{
    return c == DRM_MODE_CONNECTED ? "conectado" : c == DRM_MODE_DISCONNECTED ? "desconectado" : "desconhecido";
}

/* Diz se a placa serve ao driver do LVGL (conector conectado com modo, plano
 * XRGB8888, atomic, dumb buffers) e guarda a lista de resolucoes em U.modes. */
static int drm_probe(const char * path, int verbose)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if(fd < 0) {
        if(verbose) glog("DRM %s: open falhou: %s", path, strerror(errno));
        return 0;
    }
    int ok_conn = 0, ok_plane = 0, ok_atomic;

    drmVersionPtr ver = drmGetVersion(fd);
    if(ver) {
        glog("DRM %s: driver %s (%s)", path, ver->name, ver->desc);
        drmFreeVersion(ver);
    }
    uint64_t dumb = 0;
    drmGetCap(fd, DRM_CAP_DUMB_BUFFER, &dumb);
    ok_atomic = drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0;
    drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);

    drmModeRes * res = drmModeGetResources(fd);
    if(!res) {
        glog("DRM %s: nao e placa KMS", path);
        close(fd);
        return 0;
    }
    for(int i = 0; i < res->count_connectors; i++) {
        drmModeConnector * c = drmModeGetConnector(fd, res->connectors[i]);
        if(!c) continue;
        glog("DRM   conector %u: %s, %d modos", c->connector_id, conn_status(c->connection), c->count_modes);
        if(c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 && !ok_conn) {
            ok_conn = 1;
            U.n_modes = 0;
            for(int m = 0; m < c->count_modes; m++) {
                const drmModeModeInfo * mi = &c->modes[m];
                if(verbose)
                    glog("DRM     modo %d: %dx%d@%d%s", m, mi->hdisplay, mi->vdisplay, mi->vrefresh,
                         (mi->type & DRM_MODE_TYPE_PREFERRED) ? " (preferido)" : "");
                if(mi->hdisplay < 640 || mi->vdisplay < 480) continue;   /* a interface nao cabe */
                char s[16];
                snprintf(s, sizeof s, "%dx%d", mi->hdisplay, mi->vdisplay);
                bool dup = false;
                for(int k = 0; k < U.n_modes; k++) if(!strcmp(U.modes[k], s)) dup = true;
                if(!dup && U.n_modes < (int)(sizeof U.modes / sizeof U.modes[0]))
                    snprintf(U.modes[U.n_modes++], sizeof U.modes[0], "%s", s);
            }
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);

    drmModePlaneRes * pres = drmModeGetPlaneResources(fd);
    if(pres) {
        for(uint32_t i = 0; i < pres->count_planes && !ok_plane; i++) {
            drmModePlane * p = drmModeGetPlane(fd, pres->planes[i]);
            if(!p) continue;
            for(uint32_t f = 0; f < p->count_formats; f++)
                if(p->formats[f] == DRM_FORMAT_XRGB8888) ok_plane = 1;
            drmModeFreePlane(p);
        }
        drmModeFreePlaneResources(pres);
    }
    close(fd);

    int usable = ok_conn && ok_plane && ok_atomic && dumb;
    glog("DRM %s: dumb=%s atomic=%s plano XRGB8888=%s -> %s", path, dumb ? "sim" : "NAO", ok_atomic ? "sim" : "NAO",
         ok_plane ? "sim" : "NAO", usable ? "UTILIZAVEL" : "nao utilizavel");
    return usable;
}

static const char * drm_pick(int verbose)
{
    static char path[64];
    const char * env = getenv("BELELEU_DRM");
    if(env && *env) {
        snprintf(path, sizeof path, "%s", env);
        return drm_probe(path, verbose) ? path : NULL;
    }
    for(int i = 0; i < 8; i++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", i);
        if(access(path, F_OK) != 0) continue;
        if(drm_probe(path, verbose)) return path;
    }
    return NULL;
}

/* ---------------------------------------------------------------- saida */

static volatile sig_atomic_t g_quit;
static int g_exit_code = -1;

void beleleu_request_exit(void) { g_exit_code = 0; }
void beleleu_request_restart(void) { g_exit_code = 10; }

static void on_signal(int s)
{
    LV_UNUSED(s);
    g_quit = 1;
}

static uint32_t g_flushes, g_frames;

static void disp_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_FLUSH_START) {
        if(g_flushes++ == 0) glog("primeiro quadro enviado ao DRM");
    }
    else if(code == LV_EVENT_REFR_READY) g_frames++;
}

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* relogio do LVGL: sem ele o tick fica parado em 0 e os timers (redesenho da
 * tela, animacoes, cursor) nao andam */
static uint32_t lvgl_tick(void)
{
    return (uint32_t)now_ms();
}

/* ------------------------------------------------------- teclado do tty */
/* A GUI le o teclado pelo evdev, mas o kernel continua entregando as mesmas
 * teclas ao console do tty1. Sem isto, o que se digita na GUI (inclusive a
 * senha do login) fica no buffer do tty e aparece para o getty quando a GUI
 * fecha. K_OFF desliga so a traducao para o tty; o evdev nao e afetado.
 * Se a GUI morrer sem restaurar, o beleleu-session roda "kbd_mode -u". */
static int g_kbmode = -1;

static void tty_kbd_off(void)
{
    int m;
    if(!isatty(STDIN_FILENO) || ioctl(STDIN_FILENO, KDGKBMODE, &m) != 0) return;   /* nao e console virtual */
    if(ioctl(STDIN_FILENO, KDSKBMODE, K_OFF) == 0) g_kbmode = m;
}

static void tty_kbd_restore(void)
{
    if(g_kbmode < 0) return;
    tcflush(STDIN_FILENO, TCIFLUSH);
    ioctl(STDIN_FILENO, KDSKBMODE, g_kbmode);
    g_kbmode = -1;
}

/* ---------------------------------------------------------------- main */

int main(int argc, char ** argv)
{
    int info_only = 0;
    for(int i = 1; i < argc; i++)
        if(!strcmp(argv[i], "--info")) info_only = 1;
    if(access("/dev/ttyS0", W_OK) == 0 && !getenv("BELELEU_NO_SERIAL")) g_serial = fopen("/dev/ttyS0", "w");

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);          /* escrever no terminal de um shell que morreu */
    signal(SIGHUP, SIG_IGN);

    glog("beleleuOS_GUI iniciando (LVGL %d.%d.%d)", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);

    /* preferencias antes do DRM: a resolucao escolhida vem de ui.conf */
    prefs_load();
    const char * env_mode = getenv("BELELEU_MODE");
    snprintf(g_want_mode, sizeof g_want_mode, "%s", env_mode && *env_mode ? env_mode : U.p.mode);

    bool use_wl = false;
#ifdef BELELEU_WAYLAND
    const char * wd = getenv("WAYLAND_DISPLAY");
    const char * fd_ = getenv("BELELEU_FORCE_DRM");
    use_wl = !info_only && wd && *wd && !(fd_ && *fd_ && strcmp(fd_, "0"));
#endif

    const char * card = NULL;
    if(!use_wl) {
        card = drm_pick(info_only);
        if(info_only) {
            input_init();   /* lista as entradas no stderr */
            return card ? 0 : 2;
        }
        if(!card) {
            glog("ERRO: nenhuma placa DRM utilizavel (conector conectado + plano XRGB8888 + atomic)");
            return 2;
        }
    }

    lv_init();
    lv_tick_set_cb(lvgl_tick);
    lv_log_register_print_cb(lvgl_log_cb);
    UI_EVENT_CONTEXT = lv_event_register_id();

    lv_display_t * disp = NULL;
    if(use_wl) {
#ifdef BELELEU_WAYLAND
        int32_t ww, wh;
        if(!wlb_connect(&ww, &wh) || !(disp = wlb_display_create())) {
            glog("ERRO: nao foi possivel usar o compositor Wayland (%s)", wd);
            return 2;
        }
        U.wayland = true;
        U.n_modes = 0;
        input_use_wayland();
        glog("tela %dx%d no compositor Wayland %s", (int)ww, (int)wh, wd);
#endif
    }
    else {
        disp = lv_linux_drm_create();
        if(!disp) {
            glog("ERRO: lv_linux_drm_create falhou");
            return 2;
        }
        lv_linux_drm_set_file(disp, card, -1);
        if(lv_display_get_buf_active(disp) == NULL) {
            if(g_want_mode[0]) {
                /* o modo escolhido nao funcionou: esquece e reinicia no automatico */
                glog("ERRO: modo %s falhou; voltando para a resolucao automatica", g_want_mode);
                U.p.mode[0] = 0;
                prefs_save();
                return 10;
            }
            glog("ERRO: lv_linux_drm_set_file falhou (sem buffers DRM)");
            return 2;
        }
        glog("tela %dx%d em %s", (int)lv_display_get_horizontal_resolution(disp),
             (int)lv_display_get_vertical_resolution(disp), card);
    }
    U.w = lv_display_get_horizontal_resolution(disp);
    U.h = lv_display_get_vertical_resolution(disp);
    lv_display_add_event_cb(disp, disp_event_cb, LV_EVENT_ALL, NULL);

    hw_detect();
    glog("hardware: %d CPU, %ld MB, video %s -> modo sugerido %d, em uso %d", U.hw.cpus, U.hw.ram_mb, U.hw.gpu,
         U.hw.suggested, U.p.perf);
    ui_fonts_pick();
    ui_styles_apply();
    input_init();
    if(!U.wayland) tty_kbd_off();     /* no labwc o tty ja e dele */
    login_show();
    glog("interface carregada");   /* marcador usado por test-iso.sh */

    long t0 = now_ms(), last_report = t0;
    uint32_t last_frames = 0;
    int code = 0;

    while(!g_quit) {
        uint32_t idle = lv_timer_handler();

        /* espera por entrada, saida de terminais ou o proximo timer do LVGL */
        struct pollfd pf[32];
        int fds[32];
        int n = input_fds(fds, 16);
        n += term_fds(fds + n, 31 - n);   /* deixa uma vaga para o Wayland */
        for(int i = 0; i < n; i++) pf[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
        int timeout = idle == LV_NO_TIMER_READY ? 100 : (int)LV_MIN(idle, 100u);
#ifdef BELELEU_WAYLAND
        int wl_i = -1;
        if(U.wayland) {
            wlb_before_poll();
            wl_i = n++;
            pf[wl_i] = (struct pollfd){ .fd = wlb_fd(), .events = POLLIN };
            timeout = wlb_timeout(timeout);
        }
#endif
        if(timeout < 1) timeout = 1;
        poll(pf, (nfds_t)n, timeout);
#ifdef BELELEU_WAYLAND
        if(wl_i >= 0) {
            wlb_after_poll(pf[wl_i].revents != 0);
            if(wlb_lost()) {
                glog("ERRO: a conexao com o compositor Wayland caiu");
                code = 4;
                break;
            }
        }
#endif

        input_process();
        term_poll();
        beleleu_cursor_update(U.pointer);
        while(waitpid(-1, NULL, WNOHANG) > 0) {}   /* filhos sem dono (apps abertos e fechados) */

        long t = now_ms();
        if(g_flushes == 0 && t - t0 > 5000) {
            glog("ERRO: 5 s sem nenhum quadro - o LVGL nao esta enviando pixels ao DRM");
            code = 3;
            break;
        }
        if(t - last_report >= 60000) {
            glog("[status] %u quadros no ultimo minuto", g_frames - last_frames);
            last_frames = g_frames;
            last_report = t;
        }
        if(g_exit_code >= 0) {
            code = g_exit_code;
            glog(code == 10 ? "reiniciando a interface" : "saida pedida pelo usuario");
            break;
        }
    }
    tty_kbd_restore();
    prefs_save();
    glog("encerrando (codigo %d)", code);
    return code;
}
