/*
 * wl.c - a interface do beleleuOS como cliente Wayland (dentro do labwc)
 *
 * No Debian quem cuida da tela, do teclado e do mouse e o labwc; a interface
 * vira a "area de trabalho": uma janela do tamanho da tela, sempre no fundo
 * (regra em /etc/xdg/labwc/rc.xml), com barra, dock e os apps internos.
 * Firefox, Discord, Spotify etc. abrem como janelas normais por cima.
 *
 *  - desenho: dois buffers wl_shm XRGB8888 que sao os proprios buffers do
 *    LVGL (modo DIRECT); so as areas que mudaram sao enviadas (damage)
 *  - entrada: wl_pointer / wl_keyboard trazem os mesmos codigos do evdev;
 *    eles vao para input.c (input_feed_*), entao atalhos, ABNT2 e teclas
 *    mortas funcionam igual ao modo DRM
 *  - dock: o protocolo wlr-foreign-toplevel (labwc tem) informa as janelas
 *    abertas de outros apps e deixa focar, minimizar e fechar
 *
 * Regra importante: os callbacks do Wayland podem rodar no meio do desenho
 * (esperando um buffer livre), entao eles so ENFILEIRAM; quem mexe na
 * interface e wlb_after_poll(), chamado pelo laco principal.
 */
#include "wl.h"

#ifdef BELELEU_WAYLAND

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include "cursor.h"
#include "desktop/ui.h"

void beleleu_request_exit(void);
void beleleu_request_restart(void);

#define NBUF 3
#define NDMG 24

static struct {
    struct wl_display * dpy;
    struct wl_registry * reg;
    struct wl_compositor * comp;
    struct wl_shm * shm;
    struct xdg_wm_base * wm;
    struct wl_seat * seat;
    struct wl_output * out;
    struct wl_pointer * ptr;
    struct wl_keyboard * kbd;
    struct zwlr_foreign_toplevel_manager_v1 * ftm;

    struct wl_surface * surf;
    struct xdg_surface * xsurf;
    struct xdg_toplevel * top;
    bool configured;
    int32_t cfg_w, cfg_h;        /* do configure (0 = a janela decide) */
    int32_t out_w, out_h;        /* modo atual da tela */
    bool out_done;

    int32_t w, h, stride;
    /* 3 buffers na memoria compartilhada; o LVGL desenha num buffer proprio e
     * cada quadro copia so o que mudou para um buffer livre (nunca espera) */
    struct {
        struct wl_buffer * wb;
        uint8_t * data;
        bool busy;
        int n;                   /* areas que este buffer ainda nao tem */
        bool full;               /* areas demais: copia a tela toda */
        lv_area_t a[NDMG];
    } buf[NBUF];
    uint8_t * fb;                /* onde o LVGL desenha */
    lv_area_t cd[NDMG];          /* dano a informar no proximo commit */
    int cd_n;
    bool cd_full;
    bool present_pending;        /* quadro pronto esperando um buffer livre */
    struct wl_callback * frame_cb;  /* o compositor avisa quando quer o proximo quadro */
    long frame_t;
    bool kick;
    bool gate;                   /* quadro liberado pela tela, esperando a vez */
    /* medicao (vai para o log a cada segundo com animacao) */
    int64_t st_rel, st_prev, st_t0;
    int st_n, st_render_max, st_copy_max, st_gap_max, st_wait_max;
    int64_t st_render_sum;
    int64_t next_us;             /* inicio do proximo quadro (60 por segundo fixos) */

    /* cursor desenhado pelo compositor (no VirtualBox vira o do host) */
    struct wl_surface * cur_surf;
    uint32_t enter_serial;
    bool ptr_in;
    bool cur_set;
    int cur_hx, cur_hy;
    struct { const uint32_t * src; struct wl_buffer * wb; } cur_cache[4];
    lv_display_t * disp;

    bool lost;
    bool size_changed;
    int cursor_vis;              /* -1 nada pendente, 0 esconder, 1 mostrar */

    /* repeticao de tecla (o Wayland so manda apertar/soltar) */
    int32_t rep_rate, rep_delay;
    uint32_t rep_key;
    long rep_next;

    /* roda: com axis_discrete vem em "cliques"; sem, acumula o valor */
    bool axis_discrete_seen;
    double axis_acc;
} W = { .rep_rate = 25, .rep_delay = 400, .cursor_vis = -1 };

static int64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* ------------------------------------------------ fila de entrada */

enum { EV_KEY_, EV_MOTION, EV_BUTTON, EV_WHEEL, EV_LEAVE_PTR, EV_LEAVE_KBD };
typedef struct { uint8_t type; int32_t a, b; } qev_t;
#define QN 256
static qev_t g_q[QN];
static int g_qh, g_qt;

static void q_push(uint8_t type, int32_t a, int32_t b)
{
    /* movimentos seguidos viram um so (o ultimo vale) */
    if(type == EV_MOTION && g_qh != g_qt) {
        int last = (g_qt + QN - 1) % QN;
        if(g_q[last].type == EV_MOTION) {
            g_q[last].a = a;
            g_q[last].b = b;
            return;
        }
    }
    int nt = (g_qt + 1) % QN;
    if(nt == g_qh) return;               /* cheia: descarta */
    g_q[g_qt] = (qev_t){ type, a, b };
    g_qt = nt;
}

/* -------------------------------------------- janelas de outros apps */

typedef struct tl {
    struct zwlr_foreign_toplevel_handle_v1 * h;
    char app_id[64], title[96];
    bool active, minimized;
    bool dirty, closed;
    struct tl * next;
} tl_t;
static tl_t * g_tl;

static void tl_title(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, const char * s)
{
    LV_UNUSED(h);
    tl_t * t = d;
    snprintf(t->title, sizeof t->title, "%s", s ? s : "");
}
static void tl_app_id(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, const char * s)
{
    LV_UNUSED(h);
    tl_t * t = d;
    snprintf(t->app_id, sizeof t->app_id, "%s", s ? s : "");
}
static void tl_out_enter(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, struct wl_output * o)
{ LV_UNUSED(d); LV_UNUSED(h); LV_UNUSED(o); }
static void tl_out_leave(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, struct wl_output * o)
{ LV_UNUSED(d); LV_UNUSED(h); LV_UNUSED(o); }
static void tl_state(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, struct wl_array * st)
{
    LV_UNUSED(h);
    tl_t * t = d;
    t->active = t->minimized = false;
    uint32_t * s;
    wl_array_for_each(s, st) {
        if(*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) t->active = true;
        if(*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) t->minimized = true;
    }
}
static void tl_done(void * d, struct zwlr_foreign_toplevel_handle_v1 * h)
{
    LV_UNUSED(h);
    ((tl_t *)d)->dirty = true;
}
static void tl_closed(void * d, struct zwlr_foreign_toplevel_handle_v1 * h)
{
    LV_UNUSED(h);
    ((tl_t *)d)->closed = true;
}
static void tl_parent(void * d, struct zwlr_foreign_toplevel_handle_v1 * h, struct zwlr_foreign_toplevel_handle_v1 * p)
{ LV_UNUSED(d); LV_UNUSED(h); LV_UNUSED(p); }

static const struct zwlr_foreign_toplevel_handle_v1_listener TL_LISTENER = {
    .title = tl_title, .app_id = tl_app_id, .output_enter = tl_out_enter, .output_leave = tl_out_leave,
    .state = tl_state, .done = tl_done, .closed = tl_closed, .parent = tl_parent,
};

static void ftm_toplevel(void * d, struct zwlr_foreign_toplevel_manager_v1 * m, struct zwlr_foreign_toplevel_handle_v1 * h)
{
    LV_UNUSED(d);
    LV_UNUSED(m);
    tl_t * t = calloc(1, sizeof *t);
    if(!t) {
        zwlr_foreign_toplevel_handle_v1_destroy(h);
        return;
    }
    t->h = h;
    t->next = g_tl;
    g_tl = t;
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &TL_LISTENER, t);
}
static void ftm_finished(void * d, struct zwlr_foreign_toplevel_manager_v1 * m)
{
    LV_UNUSED(d);
    zwlr_foreign_toplevel_manager_v1_destroy(m);
    W.ftm = NULL;
}
static const struct zwlr_foreign_toplevel_manager_v1_listener FTM_LISTENER = {
    .toplevel = ftm_toplevel, .finished = ftm_finished,
};

/* acoes pedidas pela dock (h = tl_t*) */
static void op_activate(void * p)
{
    tl_t * t = p;
    if(t->closed || !W.seat) return;
    if(t->minimized) zwlr_foreign_toplevel_handle_v1_unset_minimized(t->h);
    zwlr_foreign_toplevel_handle_v1_activate(t->h, W.seat);
}
static void op_minimize(void * p) { tl_t * t = p; if(!t->closed) zwlr_foreign_toplevel_handle_v1_set_minimized(t->h); }
static void op_close(void * p) { tl_t * t = p; if(!t->closed) zwlr_foreign_toplevel_handle_v1_close(t->h); }
static const ui_xw_ops_t XW_OPS = { op_activate, op_minimize, op_close };

/* aplica as mudancas na dock (fora do desenho) */
static void tl_apply(void)
{
    tl_t ** pp = &g_tl;
    while(*pp) {
        tl_t * t = *pp;
        if(t->closed) {
            ui_xw_closed(t);
            zwlr_foreign_toplevel_handle_v1_destroy(t->h);
            *pp = t->next;
            free(t);
            continue;
        }
        if(t->dirty) {
            t->dirty = false;
            ui_xw_update(t, t->app_id, t->title, t->active, t->minimized);
        }
        pp = &t->next;
    }
}

/* ------------------------------------------------------- ponteiro */

static void p_enter(void * d, struct wl_pointer * p, uint32_t serial, struct wl_surface * s, wl_fixed_t x, wl_fixed_t y)
{
    LV_UNUSED(d);
    LV_UNUSED(s);
    W.enter_serial = serial;
    W.ptr_in = true;
    if(W.cur_set) wl_pointer_set_cursor(p, serial, W.cur_surf, W.cur_hx, W.cur_hy);
    else wl_pointer_set_cursor(p, serial, NULL, 0, 0);
    W.cursor_vis = 1;
    q_push(EV_MOTION, wl_fixed_to_int(x), wl_fixed_to_int(y));
}
static void p_leave(void * d, struct wl_pointer * p, uint32_t serial, struct wl_surface * s)
{
    LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(serial); LV_UNUSED(s);
    W.ptr_in = false;
    W.cursor_vis = 0;                                /* o cursor do labwc assume */
    q_push(EV_LEAVE_PTR, 0, 0);
}
static void p_motion(void * d, struct wl_pointer * p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
    LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(t);
    q_push(EV_MOTION, wl_fixed_to_int(x), wl_fixed_to_int(y));
}
static void p_button(void * d, struct wl_pointer * p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state)
{
    LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(serial); LV_UNUSED(t);
    q_push(EV_BUTTON, (int32_t)button, state == WL_POINTER_BUTTON_STATE_PRESSED);
}
static void p_axis(void * d, struct wl_pointer * p, uint32_t t, uint32_t axis, wl_fixed_t v)
{
    LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(t);
    if(axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
    if(W.axis_discrete_seen) return;             /* ja contado em p_discrete */
    /* touchpad: ~10 unidades por "clique" de roda; positivo = para baixo */
    W.axis_acc += wl_fixed_to_double(v);
    int steps = (int)(W.axis_acc / 10.0);
    if(steps) {
        W.axis_acc -= steps * 10.0;
        q_push(EV_WHEEL, -steps, 0);
    }
}
static void p_frame(void * d, struct wl_pointer * p) { LV_UNUSED(d); LV_UNUSED(p); W.axis_discrete_seen = false; }
static void p_source(void * d, struct wl_pointer * p, uint32_t s) { LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(s); }
static void p_stop(void * d, struct wl_pointer * p, uint32_t t, uint32_t a)
{
    LV_UNUSED(d); LV_UNUSED(p); LV_UNUSED(t);
    if(a == WL_POINTER_AXIS_VERTICAL_SCROLL) W.axis_acc = 0;
}
static void p_discrete(void * d, struct wl_pointer * p, uint32_t axis, int32_t n)
{
    LV_UNUSED(d); LV_UNUSED(p);
    if(axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
    W.axis_discrete_seen = true;
    if(n) q_push(EV_WHEEL, -n, 0);
}

static const struct wl_pointer_listener PTR_LISTENER = {
    .enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis,
    .frame = p_frame, .axis_source = p_source, .axis_stop = p_stop, .axis_discrete = p_discrete,
};

/* -------------------------------------------------------- teclado */

static bool is_modifier(uint32_t k)
{
    switch(k) {
        case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
        case KEY_LEFTALT: case KEY_RIGHTALT: case KEY_LEFTMETA: case KEY_RIGHTMETA:
        case KEY_CAPSLOCK: case KEY_NUMLOCK: case KEY_SCROLLLOCK:
            return true;
        default:
            return false;
    }
}

static void k_keymap(void * d, struct wl_keyboard * k, uint32_t fmt, int32_t fd, uint32_t size)
{
    /* o layout e o da interface (ABNT2/US em Ajustes), nao o do xkb */
    LV_UNUSED(d); LV_UNUSED(k); LV_UNUSED(fmt); LV_UNUSED(size);
    close(fd);
}
static void k_enter(void * d, struct wl_keyboard * k, uint32_t serial, struct wl_surface * s, struct wl_array * keys)
{
    LV_UNUSED(d); LV_UNUSED(k); LV_UNUSED(serial); LV_UNUSED(s); LV_UNUSED(keys);
}
static void k_leave(void * d, struct wl_keyboard * k, uint32_t serial, struct wl_surface * s)
{
    LV_UNUSED(d); LV_UNUSED(k); LV_UNUSED(serial); LV_UNUSED(s);
    W.rep_key = 0;
    q_push(EV_LEAVE_KBD, 0, 0);
}
static void k_key(void * d, struct wl_keyboard * k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state)
{
    LV_UNUSED(d); LV_UNUSED(k); LV_UNUSED(serial); LV_UNUSED(t);
    bool down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    q_push(EV_KEY_, (int32_t)key, down ? 1 : 0);
    if(down && !is_modifier(key) && W.rep_rate > 0) {
        W.rep_key = key;
        W.rep_next = now_ms() + W.rep_delay;
    }
    else if(!down && key == W.rep_key) W.rep_key = 0;
}
static void k_mods(void * d, struct wl_keyboard * k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{
    /* os modificadores sao acompanhados pelas proprias teclas em input.c */
    LV_UNUSED(d); LV_UNUSED(k); LV_UNUSED(serial); LV_UNUSED(dep); LV_UNUSED(lat); LV_UNUSED(lock); LV_UNUSED(grp);
}
static void k_repeat(void * d, struct wl_keyboard * k, int32_t rate, int32_t delay)
{
    LV_UNUSED(d); LV_UNUSED(k);
    W.rep_rate = rate;
    W.rep_delay = delay;
}
static const struct wl_keyboard_listener KBD_LISTENER = {
    .keymap = k_keymap, .enter = k_enter, .leave = k_leave, .key = k_key,
    .modifiers = k_mods, .repeat_info = k_repeat,
};

/* ------------------------------------------------- seat / output */

static void seat_caps(void * d, struct wl_seat * s, uint32_t caps)
{
    LV_UNUSED(d);
    if((caps & WL_SEAT_CAPABILITY_POINTER) && !W.ptr) {
        W.ptr = wl_seat_get_pointer(s);
        wl_pointer_add_listener(W.ptr, &PTR_LISTENER, NULL);
    }
    else if(!(caps & WL_SEAT_CAPABILITY_POINTER) && W.ptr) {
        wl_pointer_release(W.ptr);
        W.ptr = NULL;
    }
    if((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !W.kbd) {
        W.kbd = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(W.kbd, &KBD_LISTENER, NULL);
    }
    else if(!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && W.kbd) {
        wl_keyboard_release(W.kbd);
        W.kbd = NULL;
    }
}
static void seat_name(void * d, struct wl_seat * s, const char * n) { LV_UNUSED(d); LV_UNUSED(s); LV_UNUSED(n); }
static const struct wl_seat_listener SEAT_LISTENER = { .capabilities = seat_caps, .name = seat_name };

static void o_geometry(void * d, struct wl_output * o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub,
                       const char * make, const char * model, int32_t tr)
{
    LV_UNUSED(d); LV_UNUSED(o); LV_UNUSED(x); LV_UNUSED(y); LV_UNUSED(pw); LV_UNUSED(ph);
    LV_UNUSED(sub); LV_UNUSED(make); LV_UNUSED(model); LV_UNUSED(tr);
}
static void o_mode(void * d, struct wl_output * o, uint32_t flags, int32_t w, int32_t h, int32_t r)
{
    LV_UNUSED(d); LV_UNUSED(o); LV_UNUSED(r);
    if(!(flags & WL_OUTPUT_MODE_CURRENT)) return;
    if(W.disp && (w != W.out_w || h != W.out_h)) W.size_changed = true;   /* trocaram a resolucao */
    W.out_w = w;
    W.out_h = h;
}
static void o_done(void * d, struct wl_output * o) { LV_UNUSED(d); LV_UNUSED(o); W.out_done = true; }
static void o_scale(void * d, struct wl_output * o, int32_t f) { LV_UNUSED(d); LV_UNUSED(o); LV_UNUSED(f); }
static const struct wl_output_listener OUT_LISTENER = {
    .geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale,
};

/* ------------------------------------------------------- xdg-shell */

static void wm_ping(void * d, struct xdg_wm_base * wm, uint32_t serial) { LV_UNUSED(d); xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener WM_LISTENER = { .ping = wm_ping };

static void xs_configure(void * d, struct xdg_surface * s, uint32_t serial)
{
    LV_UNUSED(d);
    xdg_surface_ack_configure(s, serial);
    W.configured = true;
}
static const struct xdg_surface_listener XS_LISTENER = { .configure = xs_configure };

static void top_configure(void * d, struct xdg_toplevel * t, int32_t w, int32_t h, struct wl_array * st)
{
    LV_UNUSED(d); LV_UNUSED(t); LV_UNUSED(st);
    W.cfg_w = w;
    W.cfg_h = h;
}
/* fechar a area de trabalho (Alt+F4 com ela em foco) nao faz sentido: ignora */
static void top_close(void * d, struct xdg_toplevel * t) { LV_UNUSED(d); LV_UNUSED(t); }
static const struct xdg_toplevel_listener TOP_LISTENER = { .configure = top_configure, .close = top_close };

/* -------------------------------------------------------- registro */

static void reg_global(void * d, struct wl_registry * r, uint32_t name, const char * iface, uint32_t ver)
{
    LV_UNUSED(d);
#define BIND(itf, v) wl_registry_bind(r, name, &itf, ver < (v) ? ver : (v))
    if(!strcmp(iface, wl_compositor_interface.name) && ver >= 4) W.comp = BIND(wl_compositor_interface, 4);
    else if(!strcmp(iface, wl_shm_interface.name)) W.shm = BIND(wl_shm_interface, 1);
    else if(!strcmp(iface, xdg_wm_base_interface.name)) {
        W.wm = BIND(xdg_wm_base_interface, 2);
        xdg_wm_base_add_listener(W.wm, &WM_LISTENER, NULL);
    }
    else if(!strcmp(iface, wl_seat_interface.name) && !W.seat) {
        W.seat = BIND(wl_seat_interface, 5);
        wl_seat_add_listener(W.seat, &SEAT_LISTENER, NULL);
    }
    else if(!strcmp(iface, wl_output_interface.name) && !W.out) {   /* so a primeira tela */
        W.out = BIND(wl_output_interface, 2);
        wl_output_add_listener(W.out, &OUT_LISTENER, NULL);
    }
    else if(!strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
        W.ftm = BIND(zwlr_foreign_toplevel_manager_v1_interface, 3);
        zwlr_foreign_toplevel_manager_v1_add_listener(W.ftm, &FTM_LISTENER, NULL);
    }
#undef BIND
}
static void reg_remove(void * d, struct wl_registry * r, uint32_t name) { LV_UNUSED(d); LV_UNUSED(r); LV_UNUSED(name); }
static const struct wl_registry_listener REG_LISTENER = { .global = reg_global, .global_remove = reg_remove };

/* ---------------------------------------------------------- buffers */

static void buf_release(void * d, struct wl_buffer * b)
{
    LV_UNUSED(b);
    W.buf[(intptr_t)d].busy = false;
}
static const struct wl_buffer_listener BUF_LISTENER = { .release = buf_release };

static int shm_file(size_t size)
{
    int fd = memfd_create("beleleu-tela", MFD_CLOEXEC);
    if(fd < 0) return -1;
    while(ftruncate(fd, (off_t)size) < 0) {
        if(errno != EINTR) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static bool buffers_create(void)
{
    size_t one = (size_t)W.stride * (size_t)W.h;
    int fd = shm_file(one * NBUF);
    if(fd < 0) {
        LV_LOG_ERROR("memfd para a tela falhou: %s", strerror(errno));
        return false;
    }
    uint8_t * mem = mmap(NULL, one * NBUF, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if(mem == MAP_FAILED) {
        close(fd);
        return false;
    }
    struct wl_shm_pool * pool = wl_shm_create_pool(W.shm, fd, (int32_t)(one * NBUF));
    for(int i = 0; i < NBUF; i++) {
        W.buf[i].data = mem + one * (size_t)i;
        W.buf[i].wb = wl_shm_pool_create_buffer(pool, (int32_t)(one * (size_t)i), W.w, W.h, W.stride, WL_SHM_FORMAT_XRGB8888);
        wl_buffer_add_listener(W.buf[i].wb, &BUF_LISTENER, (void *)(intptr_t)i);
        W.buf[i].full = true;    /* conteudo inicial indefinido */
    }
    wl_shm_pool_destroy(pool);   /* os buffers continuam validos */
    close(fd);
    W.fb = aligned_alloc(64, (one + 63) & ~(size_t)63);
    if(!W.fb) return false;
    memset(W.fb, 0, one);
    return true;
}

static bool area_in(const lv_area_t * a, const lv_area_t * h)
{
    return a->x1 >= h->x1 && a->y1 >= h->y1 && a->x2 <= h->x2 && a->y2 <= h->y2;
}

static void dmg_add(lv_area_t * list, int * n, bool * full, const lv_area_t * a)
{
    if(*full) return;
    for(int i = 0; i < *n; i++) {
        if(area_in(a, &list[i])) return;          /* ja coberta */
        if(area_in(&list[i], a)) { list[i] = *a; return; }
    }
    if(*n >= NDMG) { *full = true; return; }
    list[(*n)++] = *a;
}

static void copy_area(uint8_t * dst, const lv_area_t * a)
{
    int32_t x1 = LV_MAX(a->x1, 0), y1 = LV_MAX(a->y1, 0);
    int32_t x2 = LV_MIN(a->x2, W.w - 1), y2 = LV_MIN(a->y2, W.h - 1);
    if(x2 < x1 || y2 < y1) return;
    size_t off = (size_t)y1 * (size_t)W.stride + (size_t)x1 * 4, len = (size_t)(x2 - x1 + 1) * 4;
    for(int32_t y = y1; y <= y2; y++, off += (size_t)W.stride) memcpy(dst + off, W.fb + off, len);
}

static void frame_done(void * d, struct wl_callback * cb, uint32_t t);
static const struct wl_callback_listener FRAME_LISTENER = { .done = frame_done };

static void refr_hold(bool hold)
{
    lv_timer_t * t = W.disp ? lv_display_get_refr_timer(W.disp) : NULL;
    if(!t) return;
    if(hold) lv_timer_pause(t);
    else {
        lv_timer_resume(t);
        lv_timer_ready(t);       /* desenha ja o que acumulou */
        W.kick = true;           /* e o poll nao pode dormir antes disso */
    }
}

#define FRAME_US 16667          /* 60 quadros por segundo, em passo fixo */

/* libera o proximo quadro quando a tela ja pediu e chegou a vez dele:
 * passo constante = movimento uniforme (desenhar a 120 com o mouse a 100
 * deixava cada quadro andar um tanto diferente) */
static void pace_check(void)
{
    if(W.frame_cb || !W.gate) return;
    if(now_us() + 1000 < W.next_us) return;
    W.gate = false;
    refr_hold(false);
}

static void stats_frame(int64_t t_start, int64_t t_copied, int64_t t_end)
{
    if(W.st_rel) {
        int rd = (int)(t_start - W.st_rel);
        W.st_render_sum += rd;
        if(rd > W.st_render_max) W.st_render_max = rd;
    }
    int cp = (int)(t_copied - t_start);
    if(cp > W.st_copy_max) W.st_copy_max = cp;
    if(W.st_prev) {
        int gap = (int)(t_end - W.st_prev);
        if(gap > W.st_gap_max) W.st_gap_max = gap;
    }
    W.st_prev = t_end;
    W.st_rel = 0;
    if(!W.st_t0) W.st_t0 = t_end;
    W.st_n++;
    if(t_end - W.st_t0 >= 1000000) {
        if(W.st_n >= 10)
            fprintf(stderr, "[wl] %d quadros/s | desenho med %.1f max %.1f ms | copia max %.1f ms | "
                    "espera tela max %.1f ms | maior intervalo %.1f ms\n", W.st_n,
                    W.st_render_sum / 1000.0 / W.st_n, W.st_render_max / 1000.0, W.st_copy_max / 1000.0,
                    W.st_wait_max / 1000.0, W.st_gap_max / 1000.0);
        W.st_t0 = t_end;
        W.st_n = 0;
        W.st_render_sum = 0;
        W.st_render_max = W.st_copy_max = W.st_gap_max = W.st_wait_max = 0;
    }
}

static void frame_done(void * d, struct wl_callback * cb, uint32_t t)
{
    LV_UNUSED(d); LV_UNUSED(t);
    wl_callback_destroy(cb);
    if(cb == W.frame_cb) {
        W.frame_cb = NULL;
        int wt = (int)((now_ms() - W.frame_t) * 1000);
        if(wt > W.st_wait_max) W.st_wait_max = wt;
        W.gate = true;
        pace_check();
    }
}

/* manda o quadro desenhado ao compositor num buffer livre */
static void present(void)
{
    int b = -1;
    for(int i = 0; i < NBUF; i++)
        if(!W.buf[i].busy) { b = i; break; }
    if(b < 0) {                  /* todos com o compositor: tenta quando um voltar */
        W.present_pending = true;
        return;
    }
    W.present_pending = false;
    int64_t t_start = now_us();
    lv_area_t all = { 0, 0, W.w - 1, W.h - 1 };
    if(W.buf[b].full) copy_area(W.buf[b].data, &all);
    else for(int i = 0; i < W.buf[b].n; i++) copy_area(W.buf[b].data, &W.buf[b].a[i]);
    W.buf[b].n = 0;
    W.buf[b].full = false;
    int64_t t_copied = now_us();

    wl_surface_attach(W.surf, W.buf[b].wb, 0, 0);
    if(W.cd_full) wl_surface_damage_buffer(W.surf, 0, 0, W.w, W.h);
    else for(int i = 0; i < W.cd_n; i++)
            wl_surface_damage_buffer(W.surf, W.cd[i].x1, W.cd[i].y1,
                                     lv_area_get_width(&W.cd[i]), lv_area_get_height(&W.cd[i]));
    W.cd_n = 0;
    W.cd_full = false;
    if(W.frame_cb) wl_callback_destroy(W.frame_cb);
    W.frame_cb = wl_surface_frame(W.surf);
    wl_callback_add_listener(W.frame_cb, &FRAME_LISTENER, NULL);
    W.frame_t = now_ms();
    int64_t tu = now_us();
    if(W.next_us == 0 || tu - W.next_us > FRAME_US) W.next_us = tu;   /* atrasou: recomeca o passo */
    W.next_us += FRAME_US;
    wl_surface_commit(W.surf);
    W.buf[b].busy = true;
    wl_display_flush(W.dpy);
    stats_frame(t_start, t_copied, now_us());
    refr_hold(true);             /* o proximo quadro so quando a tela pedir */
}

static void flush_cb(lv_display_t * disp, const lv_area_t * a, uint8_t * px)
{
    LV_UNUSED(px);
    if(!W.lost) {
        for(int i = 0; i < NBUF; i++) dmg_add(W.buf[i].a, &W.buf[i].n, &W.buf[i].full, a);
        dmg_add(W.cd, &W.cd_n, &W.cd_full, a);
        if(lv_display_flush_is_last(disp)) present();
    }
    lv_display_flush_ready(disp);
}

/* ----------------------------------------------------------- cursor */

static struct wl_buffer * cursor_buffer(const uint32_t * px, int w, int h)
{
    for(int i = 0; i < 4; i++)
        if(W.cur_cache[i].src == px) return W.cur_cache[i].wb;
    size_t size = (size_t)w * (size_t)h * 4;
    int fd = shm_file(size);
    if(fd < 0) return NULL;
    uint8_t * mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if(mem == MAP_FAILED) {
        close(fd);
        return NULL;
    }
    memcpy(mem, px, size);       /* 0xAARRGGBB, alfa 0 ou 255: ja e pre-multiplicado */
    munmap(mem, size);
    struct wl_shm_pool * pool = wl_shm_create_pool(W.shm, fd, (int32_t)size);
    struct wl_buffer * wb = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    for(int i = 0; i < 4; i++)
        if(!W.cur_cache[i].src) {
            W.cur_cache[i].src = px;
            W.cur_cache[i].wb = wb;
            break;
        }
    return wb;
}

/* troca a forma do cursor do compositor (chamado pelo cursor.c) */
static void cursor_shape(const uint32_t * px, int w, int h, int hx, int hy)
{
    if(W.lost || !W.cur_surf) return;
    if(!px) {                    /* esconder: a interface desenha o cursor por um tempo */
        W.cur_set = false;
        if(W.ptr && W.ptr_in) wl_pointer_set_cursor(W.ptr, W.enter_serial, NULL, 0, 0);
        wl_display_flush(W.dpy);
        return;
    }
    struct wl_buffer * wb = cursor_buffer(px, w, h);
    if(!wb) return;
    wl_surface_attach(W.cur_surf, wb, 0, 0);
    wl_surface_damage_buffer(W.cur_surf, 0, 0, w, h);
    wl_surface_commit(W.cur_surf);
    W.cur_hx = hx;
    W.cur_hy = hy;
    W.cur_set = true;
    if(W.ptr && W.ptr_in) wl_pointer_set_cursor(W.ptr, W.enter_serial, W.cur_surf, hx, hy);
    wl_display_flush(W.dpy);
}

/* --------------------------------------------------------- publico */

bool wlb_connect(int32_t * w, int32_t * h)
{
    W.dpy = wl_display_connect(NULL);
    if(!W.dpy) return false;
    W.reg = wl_display_get_registry(W.dpy);
    wl_registry_add_listener(W.reg, &REG_LISTENER, NULL);
    wl_display_roundtrip(W.dpy);     /* globais */
    wl_display_roundtrip(W.dpy);     /* modo da tela, capacidades do seat */
    if(!W.comp || !W.shm || !W.wm) {
        LV_LOG_ERROR("compositor sem wl_compositor v4 / wl_shm / xdg_wm_base");
        return false;
    }
    if(!W.ftm) LV_LOG_WARN("compositor sem wlr-foreign-toplevel: a dock nao vera janelas de outros apps");

    W.surf = wl_compositor_create_surface(W.comp);
    W.cur_surf = wl_compositor_create_surface(W.comp);
    W.xsurf = xdg_wm_base_get_xdg_surface(W.wm, W.surf);
    xdg_surface_add_listener(W.xsurf, &XS_LISTENER, NULL);
    W.top = xdg_surface_get_toplevel(W.xsurf);
    xdg_toplevel_add_listener(W.top, &TOP_LISTENER, NULL);
    /* o labwc reconhece este app_id (rc.xml): sem borda, fora do Alt+Tab,
     * no canto 0,0 e sempre no fundo */
    xdg_toplevel_set_app_id(W.top, "beleleu-desktop");
    xdg_toplevel_set_title(W.top, "beleleuOS");
    wl_surface_commit(W.surf);
    for(int i = 0; i < 50 && !W.configured; i++)
        if(wl_display_roundtrip(W.dpy) < 0) return false;
    if(!W.configured) {
        LV_LOG_ERROR("o compositor nao configurou a janela");
        return false;
    }

    W.w = W.out_w > 0 ? W.out_w : W.cfg_w;
    W.h = W.out_h > 0 ? W.out_h : W.cfg_h;
    if(W.w < 640 || W.h < 480) {        /* sem informacao util: tamanho seguro */
        W.w = 1280;
        W.h = 720;
    }
    /* trava o tamanho: o labwc nao oferece redimensionar a area de trabalho */
    xdg_toplevel_set_min_size(W.top, W.w, W.h);
    xdg_toplevel_set_max_size(W.top, W.w, W.h);
    W.stride = (int32_t)lv_draw_buf_width_to_stride((uint32_t)W.w, LV_COLOR_FORMAT_XRGB8888);
    if(!buffers_create()) return false;
    *w = W.w;
    *h = W.h;
    return true;
}

/* "desenho" nas estatisticas = so o tempo de renderizar de verdade. Antes
 * contava a partir de liberar o quadro, entao tempo parado sem nada para
 * redesenhar (janela cobrindo a area de trabalho) aparecia como 16 s */
static void render_start_cb(lv_event_t * e)
{
    (void)e;
    if(!W.st_rel) W.st_rel = now_us();
}

lv_display_t * wlb_display_create(void)
{
    lv_display_t * d = lv_display_create(W.w, W.h);
    if(!d) return NULL;
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d, W.fb, NULL, (uint32_t)(W.stride * W.h), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_add_event_cb(d, render_start_cb, LV_EVENT_RENDER_START, NULL);
    W.disp = d;
    ui_xw_set_ops(&XW_OPS);
    beleleu_cursor_use_hw(cursor_shape);
    return d;
}

int wlb_fd(void) { return wl_display_get_fd(W.dpy); }
bool wlb_lost(void) { return W.lost; }

void wlb_before_poll(void)
{
    if(W.lost) return;
    while(wl_display_prepare_read(W.dpy) != 0)
        if(wl_display_dispatch_pending(W.dpy) < 0) { W.lost = true; return; }
    if(wl_display_flush(W.dpy) < 0 && errno != EAGAIN) W.lost = true;
}

/* tela escondida (o compositor nao pede quadros): desenha devagar mesmo assim */
#define FRAME_MAX_MS 100

int wlb_timeout(int ms)
{
    if(W.kick) {
        W.kick = false;
        return 0;
    }
    if(W.frame_cb) {             /* acorda a tempo de nao travar sem resposta */
        long left = W.frame_t + FRAME_MAX_MS - now_ms();
        if(left < 1) left = 1;
        if(left < ms) ms = (int)left;
    }
    if(W.present_pending && ms > 4) ms = 4;
    if(W.gate && !W.frame_cb) {
        int64_t left = (W.next_us - now_us() + 999) / 1000;
        if(left < 1) left = 1;
        if(left < ms) ms = (int)left;
    }
    if(!W.rep_key) return ms;
    long left = W.rep_next - now_ms();
    if(left < 1) left = 1;
    return left < ms ? (int)left : ms;
}

void wlb_after_poll(bool readable)
{
    if(W.lost) return;
    if(readable) {
        if(wl_display_read_events(W.dpy) < 0) W.lost = true;
    }
    else wl_display_cancel_read(W.dpy);
    if(!W.lost && wl_display_dispatch_pending(W.dpy) < 0) W.lost = true;
    if(W.lost) {
        LV_LOG_ERROR("conexao com o compositor perdida");
        return;
    }

    if(W.present_pending) present();
    if(W.frame_cb && now_ms() - W.frame_t > FRAME_MAX_MS) {
        wl_callback_destroy(W.frame_cb);
        W.frame_cb = NULL;
        W.gate = true;
    }
    pace_check();

    /* repeticao de tecla */
    if(W.rep_key && W.rep_rate > 0) {
        long t = now_ms();
        int guard = 0;
        while(t >= W.rep_next && guard++ < 8) {
            q_push(EV_KEY_, (int32_t)W.rep_key, 2);
            W.rep_next += 1000 / W.rep_rate;
        }
        if(t >= W.rep_next) W.rep_next = t + 1000 / W.rep_rate;   /* atrasou muito: nao acumula */
    }

    while(g_qh != g_qt) {
        qev_t e = g_q[g_qh];
        g_qh = (g_qh + 1) % QN;
        switch(e.type) {
            case EV_KEY_: input_feed_key(e.a, e.b); break;
            case EV_MOTION: input_feed_motion(e.a, e.b); break;
            case EV_BUTTON: input_feed_button(e.a, e.b != 0); break;
            case EV_WHEEL: input_feed_wheel(e.a); break;
            case EV_LEAVE_PTR: input_feed_leave(false); break;
            case EV_LEAVE_KBD: input_feed_leave(true); break;
        }
    }
    if(W.cursor_vis >= 0) {
        beleleu_cursor_show(W.cursor_vis == 1);
        W.cursor_vis = -1;
    }
    tl_apply();
    if(W.size_changed) {
        W.size_changed = false;
        LV_LOG_WARN("a resolucao da tela mudou: reiniciando a interface");
        beleleu_request_restart();
    }
}

#endif /* BELELEU_WAYLAND */
