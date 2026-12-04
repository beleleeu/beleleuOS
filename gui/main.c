/*
 * beleleuOS_GUI — sessao grafica do beleleuOS (LVGL 9.2.2 + DRM + evdev)
 *
 * Uso:
 *   beleleuOS_GUI            splash de teste e depois a interface SquareLine
 *   beleleuOS_GUI --test     so a tela de teste (diagnostico de renderizacao)
 *   beleleuOS_GUI --info     lista placas/conectores/modos/planos DRM e sai
 *
 * Variaveis de ambiente:
 *   BELELEU_DRM=/dev/dri/cardN     forca a placa DRM
 *   BELELEU_INPUT=/dev/input/eventN forca o dispositivo apontador
 *   BELELEU_SPLASH_MS=3000         duracao do splash antes do SquareLine
 *
 * Sair da interface: Ctrl+Alt+Backspace (volta ao login em texto).
 *
 * Codigos de saida: 0 = saida pedida pelo usuario, 2 = DRM indisponivel,
 *                   3 = DRM sem nenhum frame apresentado.
 */
#include "lvgl.h"

#if LV_COLOR_DEPTH != 32
#error "beleleuOS: LV_COLOR_DEPTH precisa ser 32 (virtio-gpu so aceita XRGB8888)"
#endif
#if !LV_USE_LINUX_DRM || !LV_USE_EVDEV
#error "beleleuOS: habilite LV_USE_LINUX_DRM e LV_USE_EVDEV em lv_conf.h"
#endif

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include "cursor.h"
#if defined(HAVE_SQUARELINE)
#include "ui.h"
#else
#include "desktop/desktop.h"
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

/* ----------------------------------------------------------- DRM probe */

static const char * conn_status(drmModeConnection c)
{
    return c == DRM_MODE_CONNECTED ? "connected" :
           c == DRM_MODE_DISCONNECTED ? "disconnected" : "unknown";
}

/* Lista o que a placa oferece e diz se ela serve ao driver do LVGL:
 * conector conectado com modo + plano que aceite XRGB8888 + atomic.
 * Retorna 1 se utilizavel. Preenche w/h com o modo preferido. */
static int drm_probe(const char * path, int verbose, int * w, int * h)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if(fd < 0) {
        if(verbose) glog("DRM %s: open falhou: %s", path, strerror(errno));
        return 0;
    }
    int ok_conn = 0, ok_plane = 0, ok_atomic = 0;

    drmVersionPtr ver = drmGetVersion(fd);
    if(ver) {
        glog("DRM %s: driver %s (%s)", path, ver->name, ver->desc);
        drmFreeVersion(ver);
    }
    uint64_t dumb = 0;
    drmGetCap(fd, DRM_CAP_DUMB_BUFFER, &dumb);
    ok_atomic = drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0;
    drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    glog("DRM %s: dumb buffers=%s atomic=%s", path, dumb ? "sim" : "NAO", ok_atomic ? "sim" : "NAO");

    drmModeRes * res = drmModeGetResources(fd);
    if(!res) {
        glog("DRM %s: drmModeGetResources falhou (nao e placa KMS?)", path);
        close(fd);
        return 0;
    }
    for(int i = 0; i < res->count_connectors; i++) {
        drmModeConnector * c = drmModeGetConnector(fd, res->connectors[i]);
        if(!c) continue;
        glog("DRM   conector %u: %s, %d modos", c->connector_id, conn_status(c->connection), c->count_modes);
        for(int m = 0; m < c->count_modes && m < (verbose ? 32 : 3); m++)
            glog("DRM     modo %d: %s %dx%d@%d%s", m, c->modes[m].name, c->modes[m].hdisplay,
                 c->modes[m].vdisplay, c->modes[m].vrefresh,
                 (c->modes[m].type & DRM_MODE_TYPE_PREFERRED) ? " (preferido)" : "");
        if(c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 && !ok_conn) {
            ok_conn = 1;
            /* o driver do LVGL usa modes[0] */
            if(w) *w = c->modes[0].hdisplay;
            if(h) *h = c->modes[0].vdisplay;
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);

    drmModePlaneRes * pres = drmModeGetPlaneResources(fd);
    if(pres) {
        for(uint32_t i = 0; i < pres->count_planes; i++) {
            drmModePlane * p = drmModeGetPlane(fd, pres->planes[i]);
            if(!p) continue;
            int xrgb = 0;
            for(uint32_t f = 0; f < p->count_formats; f++)
                if(p->formats[f] == DRM_FORMAT_XRGB8888) xrgb = 1;
            if(verbose || xrgb)
                glog("DRM   plano %u: %u formatos, XRGB8888=%s", p->plane_id, p->count_formats, xrgb ? "sim" : "nao");
            ok_plane |= xrgb;
            drmModeFreePlane(p);
        }
        drmModeFreePlaneResources(pres);
    }
    close(fd);

    int usable = ok_conn && ok_plane && ok_atomic && dumb;
    glog("DRM %s: %s", path, usable ? "UTILIZAVEL" : "nao utilizavel");
    return usable;
}

static const char * drm_pick(int verbose, int * w, int * h)
{
    static char path[64];
    const char * env = getenv("BELELEU_DRM");
    if(env && *env) {
        snprintf(path, sizeof path, "%s", env);
        return drm_probe(path, verbose, w, h) ? path : NULL;
    }
    for(int i = 0; i < 8; i++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", i);
        if(access(path, F_OK) != 0) continue;
        if(drm_probe(path, verbose, w, h)) return path;
    }
    return NULL;
}

/* ---------------------------------------------------------- input probe */

#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG - 1) / BITS_PER_LONG)
static int test_bit(int bit, const unsigned long * arr)
{
    return (arr[bit / BITS_PER_LONG] >> (bit % BITS_PER_LONG)) & 1;
}

enum { DEV_NONE = 0, DEV_REL_MOUSE = 1, DEV_ABS_POINTER = 2 };

/* Classifica um /dev/input/eventN pelas capacidades (nao pelo numero). */
static int input_classify(const char * path, char * name, size_t name_len, int * is_keyboard)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if(fd < 0) return DEV_NONE;
    unsigned long ev[NLONGS(EV_CNT)] = {0}, key[NLONGS(KEY_CNT)] = {0},
                  rel[NLONGS(REL_CNT)] = {0}, abs_[NLONGS(ABS_CNT)] = {0};
    name[0] = 0;
    ioctl(fd, EVIOCGNAME(name_len - 1), name);
    ioctl(fd, EVIOCGBIT(0, sizeof ev), ev);
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key);
    ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs_), abs_);
    close(fd);

    int btn = test_bit(EV_KEY, ev) && (test_bit(BTN_LEFT, key) || test_bit(BTN_TOUCH, key));
    if(is_keyboard)
        *is_keyboard = test_bit(EV_KEY, ev) && test_bit(KEY_A, key) && test_bit(KEY_BACKSPACE, key);
    if(btn && test_bit(EV_ABS, ev) && test_bit(ABS_X, abs_) && test_bit(ABS_Y, abs_)) return DEV_ABS_POINTER;
    if(btn && test_bit(EV_REL, ev) && test_bit(REL_X, rel) && test_bit(REL_Y, rel)) return DEV_REL_MOUSE;
    return DEV_NONE;
}

#define MAX_KBD 4
static int g_kbd_fd[MAX_KBD];
static int g_kbd_n;

/* Escolhe o apontador: tablet absoluto (usb-tablet/virtio-tablet do QEMU,
 * cursor sincronizado com o host) > mouse relativo. Tambem abre teclados
 * para o atalho de saida. */
static const char * input_pick(int * type_out)
{
    static char best[300];
    const char * env = getenv("BELELEU_INPUT");
    int best_type = DEV_NONE;
    char name[256];

    DIR * d = opendir("/dev/input");
    if(!d) {
        glog("INPUT: /dev/input nao existe");
    }
    struct dirent * e;
    while(d && (e = readdir(d))) {
        if(strncmp(e->d_name, "event", 5) != 0) continue;
        char path[300];
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        int kbd = 0;
        int t = input_classify(path, name, sizeof name, &kbd);
        glog("INPUT %s: \"%s\" %s%s", path, name,
             t == DEV_ABS_POINTER ? "[apontador absoluto]" : t == DEV_REL_MOUSE ? "[mouse relativo]" : "",
             kbd ? "[teclado]" : "");
        if(kbd && g_kbd_n < MAX_KBD) {
            int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if(fd >= 0) g_kbd_fd[g_kbd_n++] = fd;
        }
        if(!env && t > best_type) {
            best_type = t;
            snprintf(best, sizeof best, "%s", path);
        }
    }
    if(d) closedir(d);

    if(env && *env) {
        snprintf(best, sizeof best, "%s", env);
        best_type = input_classify(best, name, sizeof name, NULL);
        if(best_type == DEV_NONE) best_type = DEV_REL_MOUSE;
    }
    *type_out = best_type;
    return best_type ? best : NULL;
}

/* Ctrl+Alt+Backspace: sair da interface grafica */
static int kbd_exit_requested(void)
{
    static int ctrl, alt;
    struct input_event ev;
    for(int i = 0; i < g_kbd_n; i++) {
        while(read(g_kbd_fd[i], &ev, sizeof ev) == (ssize_t)sizeof ev) {
            if(ev.type != EV_KEY) continue;
            if(ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) ctrl = ev.value != 0;
            else if(ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) alt = ev.value != 0;
            else if(ev.code == KEY_BACKSPACE && ev.value == 1 && ctrl && alt) return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------ frame counters */

static volatile sig_atomic_t g_quit;
static int g_user_exit;

/* chamado pelo menu da area de trabalho ("Sair para o terminal") */
void beleleu_request_exit(void)
{
    g_user_exit = 1;
}
static void on_signal(int s)
{
    LV_UNUSED(s);
    g_quit = 1;
}

static uint32_t g_flush_start, g_flush_done, g_refr;

static void disp_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_FLUSH_START) {
        if(g_flush_start++ == 0) glog("[render] primeiro flush iniciado (pixels indo para o DRM)");
    }
    else if(code == LV_EVENT_FLUSH_FINISH) {
        if(g_flush_done++ == 0) glog("[render] primeiro flush concluido");
    }
    else if(code == LV_EVENT_REFR_READY) {
        if(g_refr++ == 0) glog("[render] primeira renderizacao concluida");
    }
}

/* ------------------------------------------------------- telas */

static lv_obj_t * build_test_screen(int32_t w, int32_t h, const char * status)
{
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x111318), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * box = lv_obj_create(scr);
    lv_obj_set_size(box, w / 3, h / 3);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(0xE0303A), 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, 24, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * title = lv_label_create(box);
    lv_label_set_text(title, "beleleuOS");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_48, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -20);

    lv_obj_t * sub = lv_label_create(box);
    lv_label_set_text(sub, status);
    lv_obj_set_style_text_color(sub, lv_color_white(), 0);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_20, 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 40);

    lv_obj_t * res = lv_label_create(scr);
    lv_label_set_text_fmt(res, "%" LV_PRId32 "x%" LV_PRId32 "  |  Ctrl+Alt+Backspace: terminal", w, h);
    lv_obj_set_style_text_color(res, lv_color_hex(0x8A8F98), 0);
    lv_obj_align(res, LV_ALIGN_BOTTOM_MID, 0, -16);
    return scr;
}

/* ---------------------------------------------------------------- main */

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

int main(int argc, char ** argv)
{
    int test_only = 0, info_only = 0;
    for(int i = 1; i < argc; i++) {
        if(!strcmp(argv[i], "--test")) test_only = 1;
        else if(!strcmp(argv[i], "--info")) info_only = 1;
    }
    if(access("/dev/ttyS0", W_OK) == 0 && getenv("BELELEU_NO_SERIAL") == NULL)
        g_serial = fopen("/dev/ttyS0", "w");

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    glog("[1/7] beleleuOS_GUI iniciando (LVGL %d.%d.%d, cor %d bits)", LVGL_VERSION_MAJOR,
         LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, LV_COLOR_DEPTH);

    /* ---- DRM: escolher placa antes de tocar no LVGL ---- */
    int mode_w = 0, mode_h = 0;
    const char * card = drm_pick(info_only, &mode_w, &mode_h);
    if(info_only) {
        int t;
        input_pick(&t);
        return card ? 0 : 2;
    }
    if(!card) {
        glog("ERRO: nenhuma placa DRM utilizavel (conector conectado + plano XRGB8888 + atomic)");
        return 2;
    }
    glog("[2/7] DRM: usando %s, modo preferido %dx%d", card, mode_w, mode_h);

    lv_init();
    lv_log_register_print_cb(lvgl_log_cb);
    glog("[3/7] lv_init ok");

    lv_display_t * disp = lv_linux_drm_create();
    if(!disp) {
        glog("ERRO: lv_linux_drm_create retornou NULL");
        return 2;
    }
    /* Sem esta chamada o driver NAO abre a placa: o display fica em 800x480
     * sem buffers DRM e nada chega a tela. (-1 = primeiro conector conectado) */
    lv_linux_drm_set_file(disp, card, -1);

    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    if(lv_display_get_buf_active(disp) == NULL) {
        glog("ERRO: lv_linux_drm_set_file falhou (sem buffers DRM). Veja as mensagens LVGL acima.");
        return 2;
    }
    glog("[4/7] DRM: buffers duplos mapeados, resolucao %" LV_PRId32 "x%" LV_PRId32, w, h);
    /* Nao chamar lv_display_set_resolution(): em RENDER_MODE_DIRECT a
     * resolucao tem que ser a do modo DRM, senao os buffers nao batem. */
    if(w != 1920 || h != 1080)
        glog("AVISO: modo DRM %" LV_PRId32 "x%" LV_PRId32 " != 1920x1080 do projeto SquareLine. "
             "No QEMU use -device virtio-vga,xres=1920,yres=1080", w, h);

    lv_display_add_event_cb(disp, disp_event_cb, LV_EVENT_ALL, NULL);

    /* ---- entrada ---- */
    int itype = DEV_NONE;
    lv_indev_t * mouse = NULL;
    const char * ipath = input_pick(&itype);
    if(ipath) {
        mouse = lv_evdev_create(LV_INDEV_TYPE_POINTER, ipath);
        if(mouse) {
            lv_indev_set_display(mouse, disp);
            lv_indev_set_cursor(mouse, beleleu_cursor_create());
            glog("[5/7] mouse: %s (%s)", ipath, itype == DEV_ABS_POINTER ? "absoluto" : "relativo");
        }
        else glog("AVISO: lv_evdev_create(%s) falhou", ipath);
    }
    else glog("AVISO: nenhum mouse/tablet encontrado em /dev/input");
    glog("teclados para atalho de saida: %d", g_kbd_n);

    /* ---- teste visual independente ---- */
    lv_obj_t * test_scr = build_test_screen(w, h, "Inicializando interface grafica...");
    lv_screen_load(test_scr);
    glog("[6/7] tela de teste carregada");

    long splash_ms = 3000;
    if(getenv("BELELEU_SPLASH_MS")) splash_ms = atol(getenv("BELELEU_SPLASH_MS"));
    int ui_loaded = 0;
#ifndef HAVE_SQUARELINE
    glog("sem export do SquareLine: usando a area de trabalho beleleuOS (gui/desktop)");
#endif

    long t0 = now_ms(), last_report = t0;
    uint32_t last_frames = 0;
    int exit_code = 0;

    while(!g_quit) {
        uint32_t idle = lv_timer_handler();
        long t = now_ms();

        if(!ui_loaded && !test_only && t - t0 >= splash_ms && g_flush_start > 0) {
            lv_obj_t * old = lv_screen_active();
#ifdef HAVE_SQUARELINE
            ui_init();
            glog("[7/7] Interface carregada: SquareLine");
#else
            beleleu_desktop_init();
            glog("[7/7] Interface carregada: area de trabalho beleleuOS");
#endif
            if(lv_screen_active() != old) lv_obj_delete(old);
            ui_loaded = 1;
        }

        /* nenhum frame apresentado = driver nao esta entregando pixels */
        if(g_flush_start == 0 && t - t0 > 5000) {
            glog("ERRO: 5 s sem nenhum flush - o LVGL nao esta enviando pixels ao DRM");
            exit_code = 3;
            break;
        }
        if(t - last_report >= 10000) {
            glog("[status] frames=%u (+%u em 10 s) flushes=%u/%u", g_refr, g_refr - last_frames,
                 g_flush_start, g_flush_done);
            last_frames = g_refr;
            last_report = t;
        }
        beleleu_cursor_update(mouse);
        if(g_user_exit) {
            glog("saida pedida pelo menu: voltando ao terminal");
            break;
        }
        if(kbd_exit_requested()) {
            glog("Ctrl+Alt+Backspace: saindo para o terminal");
            break;
        }
        if(idle > 10) idle = 10;
        usleep(idle * 1000);
    }
    glog("encerrando: %u frames apresentados", g_refr);
    return exit_code;
}
