/*
 * input.c - teclado e mouse lidos direto do evdev
 *
 *  - todos os mouses/tablets e teclados de /dev/input viram UM ponteiro e UM teclado
 *  - layout ABNT2 (com acentos por tecla morta: ´ ` ~ ^ ¨) ou US
 *  - roda do mouse rola a area sob o ponteiro
 *  - botao direito envia UI_EVENT_CONTEXT ao objeto sob o ponteiro
 *  - atalhos passam por ui_key_hook antes de chegar ao LVGL
 *  - os indevs ficam em modo EVENTO: so sao lidos quando chega algo do kernel,
 *    entao a interface parada nao gasta CPU
 *  - dentro do labwc (Wayland) o evdev fica com o compositor: wl.c entrega os
 *    mesmos codigos de tecla/botao por input_feed_*, e o resto e igual
 */
#include "ui.h"

#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAX_DEV 12
#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG - 1) / BITS_PER_LONG)

typedef struct {
    int fd;
    bool kbd, rel, abs;
    int ax_min, ax_max, ay_min, ay_max;
} dev_t_;

static dev_t_ g_dev[MAX_DEV];
static int g_ndev;

/* ponteiro */
static int32_t g_px, g_py;
static bool g_left, g_left_prev, g_right;
static bool g_moved;
static int g_wheel;
static bool g_wayland;              /* entradas vem de wl.c, nao do /dev/input */
static bool g_ptr_dirty, g_kbd_dirty, g_ctx;

/* teclado */
static bool g_shift_l, g_shift_r, g_ctrl_l, g_ctrl_r, g_alt, g_altgr, g_meta_l, g_meta_r, g_caps;
static int g_keymap = 1;
static uint32_t g_dead;            /* tecla morta pendente (codigo unicode) */
static bool g_meta_alone;          /* Super pressionada sem outra tecla: abre o menu */

#define KQ 64
static uint32_t g_kq[KQ];
static int g_kq_head, g_kq_tail;
static bool g_key_down;
static uint32_t g_key_last;

static int test_bit(int bit, const unsigned long * arr) { return (arr[bit / BITS_PER_LONG] >> (bit % BITS_PER_LONG)) & 1; }

int input_mods(void)
{
    int m = 0;
    if(g_shift_l || g_shift_r) m |= MOD_SHIFT;
    if(g_ctrl_l || g_ctrl_r) m |= MOD_CTRL;
    if(g_alt) m |= MOD_ALT;
    if(g_meta_l || g_meta_r) m |= MOD_SUPER;
    return m;
}

void input_set_keymap(int km) { g_keymap = km; g_dead = 0; }

/* ------------------------------------------------------------ layouts */

typedef struct { uint16_t code; uint32_t n, s, ag; } km_t;   /* normal, shift, altgr (unicode) */

/* teclas iguais nos dois layouts */
static const km_t KM_COMMON[] = {
    { KEY_Q, 'q', 'Q', 0 }, { KEY_W, 'w', 'W', 0 }, { KEY_E, 'e', 'E', 0 }, { KEY_R, 'r', 'R', 0 },
    { KEY_T, 't', 'T', 0 }, { KEY_Y, 'y', 'Y', 0 }, { KEY_U, 'u', 'U', 0 }, { KEY_I, 'i', 'I', 0 },
    { KEY_O, 'o', 'O', 0 }, { KEY_P, 'p', 'P', 0 }, { KEY_A, 'a', 'A', 0 }, { KEY_S, 's', 'S', 0 },
    { KEY_D, 'd', 'D', 0 }, { KEY_F, 'f', 'F', 0 }, { KEY_G, 'g', 'G', 0 }, { KEY_H, 'h', 'H', 0 },
    { KEY_J, 'j', 'J', 0 }, { KEY_K, 'k', 'K', 0 }, { KEY_L, 'l', 'L', 0 }, { KEY_Z, 'z', 'Z', 0 },
    { KEY_X, 'x', 'X', 0 }, { KEY_C, 'c', 'C', 0 }, { KEY_V, 'v', 'V', 0 }, { KEY_B, 'b', 'B', 0 },
    { KEY_N, 'n', 'N', 0 }, { KEY_M, 'm', 'M', 0 }, { KEY_SPACE, ' ', ' ', 0 },
    { KEY_KP0, '0', 0, 0 }, { KEY_KP1, '1', 0, 0 }, { KEY_KP2, '2', 0, 0 }, { KEY_KP3, '3', 0, 0 },
    { KEY_KP4, '4', 0, 0 }, { KEY_KP5, '5', 0, 0 }, { KEY_KP6, '6', 0, 0 }, { KEY_KP7, '7', 0, 0 },
    { KEY_KP8, '8', 0, 0 }, { KEY_KP9, '9', 0, 0 }, { KEY_KPSLASH, '/', 0, 0 }, { KEY_KPASTERISK, '*', 0, 0 },
    { KEY_KPMINUS, '-', 0, 0 }, { KEY_KPPLUS, '+', 0, 0 },
};

/* tecla morta: valores negativos nao cabem em uint32; usamos 0x80000000|base */
#define DEAD(c) (0x80000000u | (uint32_t)(c))

static const km_t KM_ABNT2[] = {
    { KEY_GRAVE, '\'', '"', 0 },
    { KEY_1, '1', '!', 0xB9 }, { KEY_2, '2', '@', 0xB2 }, { KEY_3, '3', '#', 0xB3 }, { KEY_4, '4', '$', 0xA3 },
    { KEY_5, '5', '%', 0xA2 }, { KEY_6, '6', DEAD(0xA8), 0xAC }, { KEY_7, '7', '&', 0 }, { KEY_8, '8', '*', 0 },
    { KEY_9, '9', '(', 0 }, { KEY_0, '0', ')', 0 }, { KEY_MINUS, '-', '_', 0 }, { KEY_EQUAL, '=', '+', 0xA7 },
    { KEY_LEFTBRACE, DEAD(0xB4), DEAD('`'), 0 }, { KEY_RIGHTBRACE, '[', '{', 0xAA },
    { KEY_SEMICOLON, 0xE7, 0xC7, 0 }, { KEY_APOSTROPHE, DEAD('~'), DEAD('^'), 0 },
    { KEY_BACKSLASH, ']', '}', 0xBA }, { KEY_102ND, '\\', '|', 0 },
    { KEY_COMMA, ',', '<', 0 }, { KEY_DOT, '.', '>', 0 }, { KEY_SLASH, ';', ':', 0 }, { KEY_RO, '/', '?', 0xB0 },
    { KEY_Q, 'q', 'Q', '/' }, { KEY_W, 'w', 'W', '?' }, { KEY_E, 'e', 'E', 0xB0 },
    { KEY_KPDOT, ',', 0, 0 }, { KEY_KPJPCOMMA, '.', 0, 0 }, { KEY_KPCOMMA, '.', 0, 0 },
};

static const km_t KM_US[] = {
    { KEY_GRAVE, '`', '~', 0 },
    { KEY_1, '1', '!', 0 }, { KEY_2, '2', '@', 0 }, { KEY_3, '3', '#', 0 }, { KEY_4, '4', '$', 0 },
    { KEY_5, '5', '%', 0 }, { KEY_6, '6', '^', 0 }, { KEY_7, '7', '&', 0 }, { KEY_8, '8', '*', 0 },
    { KEY_9, '9', '(', 0 }, { KEY_0, '0', ')', 0 }, { KEY_MINUS, '-', '_', 0 }, { KEY_EQUAL, '=', '+', 0 },
    { KEY_LEFTBRACE, '[', '{', 0 }, { KEY_RIGHTBRACE, ']', '}', 0 }, { KEY_SEMICOLON, ';', ':', 0 },
    { KEY_APOSTROPHE, '\'', '"', 0 }, { KEY_BACKSLASH, '\\', '|', 0 }, { KEY_102ND, '\\', '|', 0 },
    { KEY_COMMA, ',', '<', 0 }, { KEY_DOT, '.', '>', 0 }, { KEY_SLASH, '/', '?', 0 },
    { KEY_KPDOT, '.', 0, 0 },
};

static const km_t * km_find(const km_t * t, size_t n, uint16_t code)
{
    for(size_t i = 0; i < n; i++) if(t[i].code == code) return &t[i];
    return NULL;
}

/* combina tecla morta + letra */
static uint32_t compose(uint32_t dead, uint32_t c)
{
    static const char BASE[] = "aeiouAEIOUcCnN ";
    /*                         a     e     i     o     u     A     E     I     O     U */
    static const uint16_t ACUTE[] = { 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xC1, 0xC9, 0xCD, 0xD3, 0xDA, 0xE7, 0xC7, 0, 0, 0xB4 };
    static const uint16_t GRAVE[] = { 0xE0, 0xE8, 0xEC, 0xF2, 0xF9, 0xC0, 0xC8, 0xCC, 0xD2, 0xD9, 0, 0, 0, 0, '`' };
    static const uint16_t TILDE[] = { 0xE3, 0, 0, 0xF5, 0, 0xC3, 0, 0, 0xD5, 0, 0, 0, 0xF1, 0xD1, '~' };
    static const uint16_t CIRC[] = { 0xE2, 0xEA, 0xEE, 0xF4, 0xFB, 0xC2, 0xCA, 0xCE, 0xD4, 0xDB, 0, 0, 0, 0, '^' };
    static const uint16_t DIAER[] = { 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xC4, 0xCB, 0xCF, 0xD6, 0xDC, 0, 0, 0, 0, 0xA8 };
    const uint16_t * tab = dead == 0xB4 ? ACUTE : dead == '`' ? GRAVE : dead == '~' ? TILDE : dead == '^' ? CIRC :
                           dead == 0xA8 ? DIAER : NULL;
    if(!tab) return 0;
    for(int i = 0; BASE[i]; i++)
        if((uint32_t)(unsigned char)BASE[i] == c) return tab[i];
    return 0;
}

/* unicode -> UTF-8 empacotado do jeito que o LVGL espera nas teclas (little endian) */
static uint32_t pack_utf8(uint32_t cp, char * out)
{
    char b[5] = { 0 };
    if(cp < 0x80) b[0] = (char)cp;
    else if(cp < 0x800) { b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3F)); }
    else { b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[2] = (char)(0x80 | (cp & 0x3F)); }
    if(out) memcpy(out, b, 5);
    uint32_t v = 0;
    memcpy(&v, b, 4);
    return v;
}

static void kq_push(uint32_t k)
{
    int nt = (g_kq_tail + 1) % KQ;
    if(nt == g_kq_head) return;   /* cheia: descarta */
    g_kq[g_kq_tail] = k;
    g_kq_tail = nt;
}

/* tecla especial (nao imprimivel) -> LV_KEY_*, 0 se nao for */
static uint32_t special_key(uint16_t code, bool shift)
{
    switch(code) {
        case KEY_ENTER: case KEY_KPENTER: return LV_KEY_ENTER;
        case KEY_BACKSPACE: return LV_KEY_BACKSPACE;
        case KEY_ESC: return LV_KEY_ESC;
        case KEY_DELETE: return LV_KEY_DEL;
        case KEY_UP: return LV_KEY_UP;
        case KEY_DOWN: return LV_KEY_DOWN;
        case KEY_LEFT: return LV_KEY_LEFT;
        case KEY_RIGHT: return LV_KEY_RIGHT;
        case KEY_HOME: return LV_KEY_HOME;
        case KEY_END: return LV_KEY_END;
        case KEY_TAB: return shift ? LV_KEY_PREV : LV_KEY_NEXT;
        default: return 0;
    }
}

static int g_last_code;
int input_last_code(void) { return g_last_code; }

static void key_event(uint16_t code, int value)
{
    bool down = value != 0;
    if(value) g_last_code = code;
    switch(code) {
        case KEY_LEFTSHIFT: g_shift_l = down; return;
        case KEY_RIGHTSHIFT: g_shift_r = down; return;
        case KEY_LEFTCTRL: g_ctrl_l = down; return;
        case KEY_RIGHTCTRL: g_ctrl_r = down; return;
        case KEY_LEFTALT: g_alt = down; return;
        case KEY_RIGHTALT:
            if(g_keymap == 1) g_altgr = down;
            else g_alt = down;
            return;
        case KEY_LEFTMETA: case KEY_RIGHTMETA:
            if(code == KEY_LEFTMETA) g_meta_l = down;
            else g_meta_r = down;
            if(value == 1) g_meta_alone = true;
            else if(value == 0 && g_meta_alone) {
                g_meta_alone = false;
                ui_key_hook(0, "", 0, code);    /* Super sozinha: menu */
            }
            return;
        case KEY_CAPSLOCK: if(value == 1) g_caps = !g_caps; return;
        default: break;
    }
    if(value == 0) return;          /* so pressionar e repetir */
    g_meta_alone = false;

    int mods = input_mods();
    bool shift = (mods & MOD_SHIFT) != 0;

    /* Ctrl+Alt+Backspace sai para o modo texto (como antes) */
    if(code == KEY_BACKSPACE && (mods & MOD_CTRL) && (mods & MOD_ALT)) {
        beleleu_request_exit();
        return;
    }

    uint32_t sk = special_key(code, shift);
    char utf8[5] = { 0 };
    uint32_t key = 0;
    if(sk) {
        key = sk;
        g_dead = 0;
    }
    else {
        const km_t * m = km_find(g_keymap == 1 ? KM_ABNT2 : KM_US,
                                 g_keymap == 1 ? sizeof KM_ABNT2 / sizeof KM_ABNT2[0] : sizeof KM_US / sizeof KM_US[0], code);
        if(!m) m = km_find(KM_COMMON, sizeof KM_COMMON / sizeof KM_COMMON[0], code);
        if(!m) {
            /* F1..F12 etc.: so atalhos */
            ui_key_hook(0, "", mods, code);
            return;
        }
        uint32_t cp;
        bool letter = (m->n >= 'a' && m->n <= 'z') || m->n == 0xE7;
        bool up = shift ^ (g_caps && letter);
        if(g_altgr && m->ag) cp = m->ag;
        else cp = up && m->s ? m->s : m->n;

        if(cp & 0x80000000u) {      /* tecla morta */
            uint32_t d = cp & 0x7FFFFFFFu;
            if(g_dead) {            /* duas mortas seguidas: escreve a primeira */
                uint32_t prev = g_dead;
                g_dead = 0;
                key = pack_utf8(prev == 0xB4 ? 0xB4 : prev, utf8);
                if(!ui_key_hook(key, utf8, mods, code) && !(mods & (MOD_CTRL | MOD_ALT))) kq_push(key);
            }
            g_dead = d;
            return;
        }
        if(g_dead) {
            uint32_t c2 = compose(g_dead, cp);
            if(c2) cp = c2;
            else {   /* sem combinacao: escreve o acento e depois a letra */
                char u0[5];
                uint32_t k0 = pack_utf8(g_dead, u0);
                if(!(mods & (MOD_CTRL | MOD_ALT)) && !ui_key_hook(k0, u0, mods, code)) kq_push(k0);
            }
            g_dead = 0;
        }
        key = pack_utf8(cp, utf8);
    }

    if(ui_key_hook(key, utf8, mods, code)) return;
    /* com Ctrl/Alt so as teclas especiais vao ao LVGL (nada de "c" no texto com Ctrl+C) */
    if((mods & (MOD_CTRL | MOD_ALT)) && !sk) return;
    kq_push(key);
}

/* ------------------------------------------------------- dispositivos */

static void scan(void)
{
    DIR * d = opendir("/dev/input");
    if(!d) {
        LV_LOG_WARN("/dev/input nao existe");
        return;
    }
    const char * force = getenv("BELELEU_INPUT");
    struct dirent * e;
    while((e = readdir(d)) && g_ndev < MAX_DEV) {
        if(strncmp(e->d_name, "event", 5)) continue;
        char path[300];
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if(fd < 0) continue;
        unsigned long ev[NLONGS(EV_CNT)] = { 0 }, key[NLONGS(KEY_CNT)] = { 0 }, rel[NLONGS(REL_CNT)] = { 0 },
                      ab[NLONGS(ABS_CNT)] = { 0 };
        ioctl(fd, EVIOCGBIT(0, sizeof ev), ev);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key);
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof ab), ab);
        dev_t_ dv = { .fd = fd };
        bool btn = test_bit(EV_KEY, ev) && (test_bit(BTN_LEFT, key) || test_bit(BTN_TOUCH, key));
        dv.kbd = test_bit(EV_KEY, ev) && test_bit(KEY_A, key) && test_bit(KEY_ENTER, key);
        dv.rel = btn && test_bit(EV_REL, ev) && test_bit(REL_X, rel) && test_bit(REL_Y, rel);
        dv.abs = btn && test_bit(EV_ABS, ev) && test_bit(ABS_X, ab) && test_bit(ABS_Y, ab);
        if(dv.abs) {
            struct input_absinfo ai;
            if(ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0) { dv.ax_min = ai.minimum; dv.ax_max = ai.maximum; }
            if(ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0) { dv.ay_min = ai.minimum; dv.ay_max = ai.maximum; }
            if(dv.ax_max <= dv.ax_min || dv.ay_max <= dv.ay_min) dv.abs = false;
        }
        if(force && *force && !strcmp(force, path)) dv.rel = !dv.abs;
        if(!dv.kbd && !dv.rel && !dv.abs) {
            close(fd);
            continue;
        }
        char name[128] = "";
        ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
        fprintf(stderr, "[gui] entrada %s \"%s\"%s%s%s\n", path, name, dv.kbd ? " [teclado]" : "",
                dv.rel ? " [mouse]" : "", dv.abs ? " [tablet]" : "");
        g_dev[g_ndev++] = dv;
    }
    closedir(d);
}

/* --------------------------------------------------------- LVGL indev */

static void ptr_read(lv_indev_t * in, lv_indev_data_t * data)
{
    LV_UNUSED(in);
    data->point.x = g_px;
    data->point.y = g_py;
    data->state = g_left ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void kbd_read(lv_indev_t * in, lv_indev_data_t * data)
{
    LV_UNUSED(in);
    if(g_key_down) {
        data->key = g_key_last;
        data->state = LV_INDEV_STATE_RELEASED;
        g_key_down = false;
        data->continue_reading = g_kq_head != g_kq_tail;
        return;
    }
    if(g_kq_head != g_kq_tail) {
        g_key_last = g_kq[g_kq_head];
        g_kq_head = (g_kq_head + 1) % KQ;
        data->key = g_key_last;
        data->state = LV_INDEV_STATE_PRESSED;
        g_key_down = true;
        data->continue_reading = true;
        return;
    }
    data->key = g_key_last;
    data->state = LV_INDEV_STATE_RELEASED;
}

lv_obj_t * beleleu_cursor_create(void);

void input_use_wayland(void) { g_wayland = true; }

void input_init(void)
{
    if(!g_wayland) scan();
    g_px = U.w / 2;
    g_py = U.h / 2;
    U.pointer = lv_indev_create();
    lv_indev_set_type(U.pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(U.pointer, ptr_read);
    lv_indev_set_mode(U.pointer, LV_INDEV_MODE_EVENT);
    lv_indev_set_cursor(U.pointer, beleleu_cursor_create());
    lv_indev_set_scroll_limit(U.pointer, 12);

    U.keypad = lv_indev_create();
    lv_indev_set_type(U.keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(U.keypad, kbd_read);
    lv_indev_set_mode(U.keypad, LV_INDEV_MODE_EVENT);
    g_keymap = U.p.keymap;
}

int input_fds(int * fds, int max)
{
    int n = 0;
    for(int i = 0; i < g_ndev && n < max; i++) fds[n++] = g_dev[i].fd;
    return n;
}

/* objeto sob o ponteiro (ignora o cursor) */
static lv_obj_t * obj_at(int32_t x, int32_t y)
{
    lv_point_t p = { x, y };
    return lv_indev_search_obj(lv_screen_active(), &p);
}

static void do_wheel(int steps)
{
    lv_obj_t * o = obj_at(g_px, g_py);
    int32_t dy = steps * S(56);
    for(; o; o = lv_obj_get_parent(o)) {
        if(!lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) continue;
        lv_dir_t dir = lv_obj_get_scroll_dir(o);
        if(dir & LV_DIR_VER) {
            if((dy > 0 && lv_obj_get_scroll_top(o) > 0) || (dy < 0 && lv_obj_get_scroll_bottom(o) > 0)) {
                lv_obj_scroll_by_bounded(o, 0, dy, LV_ANIM_OFF);
                return;
            }
        }
        else if(dir & LV_DIR_HOR) {
            if((dy > 0 && lv_obj_get_scroll_left(o) > 0) || (dy < 0 && lv_obj_get_scroll_right(o) > 0)) {
                lv_obj_scroll_by_bounded(o, dy, 0, LV_ANIM_OFF);
                return;
            }
        }
    }
    /* sem area rolavel: avisa o app ativo (terminal usa para o historico) */
    ui_win_t * w = wm_active();
    if(w && w->on_key) w->on_key(w, steps > 0 ? LV_KEY_UP : LV_KEY_DOWN, "", MOD_SUPER | MOD_SHIFT);
}

static void do_context(void)
{
    lv_obj_t * o = obj_at(g_px, g_py);
    if(o) wm_pointer_down(o);
    lv_point_t p = { g_px, g_py };
    if(ui_popover_open()) ui_popover_close();
    for(; o; o = lv_obj_get_parent(o)) {
        lv_obj_send_event(o, UI_EVENT_CONTEXT, &p);
        if(ui_popover_open() || ui_dialog_open()) return;
        if(lv_obj_get_parent(o) == U.wins) return;    /* nao vaza da janela para a area de trabalho */
    }
}

/* --------------------------------------------- entradas vindas do Wayland */

void input_feed_key(int code, int value)
{
    if(code < 0 || code >= BTN_MISC) return;
    key_event((uint16_t)code, value);
    g_kbd_dirty = true;
}

void input_feed_motion(int32_t x, int32_t y)
{
    g_px = LV_CLAMP(0, x, U.w - 1);
    g_py = LV_CLAMP(0, y, U.h - 1);
    g_moved = true;
}

void input_feed_button(int code, bool down)
{
    if(code == BTN_LEFT) {
        g_left = down;
        g_ptr_dirty = true;
    }
    else if(code == BTN_RIGHT) {
        if(down && !g_right) g_ctx = true;
        g_right = down;
    }
}

void input_feed_wheel(int steps) { g_wheel += steps; }

/* o ponteiro/teclado saiu da janela: nada pode ficar "apertado" */
void input_feed_leave(bool keyboard)
{
    if(keyboard) {
        g_shift_l = g_shift_r = g_ctrl_l = g_ctrl_r = g_alt = g_altgr = g_meta_l = g_meta_r = false;
        g_meta_alone = false;
        g_dead = 0;
        return;
    }
    if(g_left) {
        g_left = false;
        g_ptr_dirty = true;
    }
    g_right = false;
}

void input_process(void)
{
    struct input_event ev[64];
    bool ptr_dirty = g_ptr_dirty, kbd_dirty = g_kbd_dirty, ctx = g_ctx;
    g_ptr_dirty = g_kbd_dirty = g_ctx = false;
    for(int i = 0; i < g_ndev; i++) {
        dev_t_ * d = &g_dev[i];
        for(;;) {
            ssize_t r = read(d->fd, ev, sizeof ev);
            if(r <= 0) {
                if(r < 0 && errno != EAGAIN && errno != EINTR) {   /* desconectado */
                    close(d->fd);
                    g_dev[i] = g_dev[--g_ndev];
                    i--;
                }
                break;
            }
            int n = (int)(r / (ssize_t)sizeof ev[0]);
            for(int k = 0; k < n; k++) {
                struct input_event * e = &ev[k];
                if(e->type == EV_REL && d->rel) {
                    int v = e->value;
                    if(e->code == REL_X || e->code == REL_Y) {
                        int a = v < 0 ? -v : v;
                        if(a > 4) v = v * 3 / 2;           /* aceleracao leve */
                        if(a > 12) v = v * 2;
                        if(e->code == REL_X) g_px = LV_CLAMP(0, g_px + v, U.w - 1);
                        else g_py = LV_CLAMP(0, g_py + v, U.h - 1);
                        g_moved = true;
                    }
                    else if(e->code == REL_WHEEL) g_wheel += v;
                }
                else if(e->type == EV_ABS && d->abs) {
                    if(e->code == ABS_X) {
                        g_px = (int32_t)((int64_t)(e->value - d->ax_min) * (U.w - 1) / (d->ax_max - d->ax_min));
                        g_moved = true;
                    }
                    else if(e->code == ABS_Y) {
                        g_py = (int32_t)((int64_t)(e->value - d->ay_min) * (U.h - 1) / (d->ay_max - d->ay_min));
                        g_moved = true;
                    }
                }
                else if(e->type == EV_KEY) {
                    if(e->code == BTN_LEFT || e->code == BTN_TOUCH) {
                        g_left = e->value != 0;
                        ptr_dirty = true;
                    }
                    else if(e->code == BTN_RIGHT) {
                        if(e->value == 1) ctx = true;
                        g_right = e->value != 0;
                    }
                    else if(d->kbd && e->code < BTN_MISC) {
                        key_event(e->code, e->value);
                        kbd_dirty = true;
                    }
                }
            }
        }
    }
    if(g_moved) {
        g_moved = false;
        ptr_dirty = true;
        shell_pointer_moved(g_px, g_py);
    }
    if(g_left && !g_left_prev) {
        lv_obj_t * o = obj_at(g_px, g_py);
        if(o) wm_pointer_down(o);
    }
    if(ptr_dirty || g_left != g_left_prev) lv_indev_read(U.pointer);
    g_left_prev = g_left;
    if(ctx) do_context();
    if(g_wheel) {
        do_wheel(g_wheel);
        g_wheel = 0;
    }
    if(kbd_dirty || g_kq_head != g_kq_tail) {
        /* le ate esvaziar a fila (cada tecla = pressionar + soltar) */
        int guard = 0;
        while((g_kq_head != g_kq_tail || g_key_down) && guard++ < KQ * 2) lv_indev_read(U.keypad);
    }
}

#else /* ------------------------------------------- previa no Windows */

static int g_mods_preview;
int input_mods(void) { return g_mods_preview; }
int input_last_code(void) { return 0; }
void input_set_keymap(int km) { LV_UNUSED(km); }
void input_init(void) {}
int input_fds(int * fds, int max) { LV_UNUSED(fds); LV_UNUSED(max); return 0; }
void input_process(void) {}
void input_use_wayland(void) {}
void input_feed_key(int code, int value) { LV_UNUSED(code); LV_UNUSED(value); }
void input_feed_motion(int32_t x, int32_t y) { LV_UNUSED(x); LV_UNUSED(y); }
void input_feed_button(int code, bool down) { LV_UNUSED(code); LV_UNUSED(down); }
void input_feed_wheel(int steps) { LV_UNUSED(steps); }
void input_feed_leave(bool keyboard) { LV_UNUSED(keyboard); }

#endif
