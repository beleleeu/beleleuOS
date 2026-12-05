/*
 * app_terminal.c - terminal (pty + emulador VT100/ANSI pequeno)
 *
 *  - o shell roda como o usuario logado, na pasta pedida (arg) ou na pessoal
 *  - suporta o que o ash/vi/top do busybox usam: movimento de cursor, apagar
 *    linha/tela, regiao de rolagem, inserir/apagar linhas e caracteres, tela
 *    alternativa, consulta de posicao. Cores sao ignoradas (texto no tom do tema).
 *  - historico de 1000 linhas: roda do mouse ou Shift+PgUp/PgDn
 *  - so redesenha as linhas que mudaram; sem cursor piscando (CPU parada)
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#endif

#define MAXC 256
#define MAXR 120
#define HIST 1000
#define MAX_TERMS 16

typedef struct {
    ui_win_t * w;
    int fd, pid;
    bool dead;
    int rows, cols;
    uint32_t * scr;            /* rows*MAXC */
    uint32_t * alt;            /* tela alternativa salva */
    bool in_alt;
    uint32_t (*hist)[MAXC];    /* anel de linhas que sairam por cima */
    int h_head, h_n;
    int view;                  /* linhas de historico acima (0 = ao vivo) */
    int cx, cy, sx, sy;        /* cursor e cursor salvo */
    int top, bot;              /* regiao de rolagem */
    bool wrap_pending, cur_vis;
    /* parser */
    int st;                    /* 0 normal, 1 ESC, 2 CSI, 3 OSC, 4 charset */
    int par[16], np;
    bool priv;
    uint32_t u8;               /* decodificacao UTF-8 */
    int u8n;
    bool dirty[MAXR];
    lv_obj_t * area, * lines[MAXR], * cursor;
    int32_t cw, lh;
} term_t;

static term_t * g_terms[MAX_TERMS];
static int g_nt;

#define CELL(t, r, c) ((t)->scr[(r) * MAXC + (c)])

/* --------------------------------------------------------------- tela */

static void mark(term_t * t, int r) { if(r >= 0 && r < t->rows) t->dirty[r] = true; }
static void mark_all(term_t * t) { for(int r = 0; r < t->rows; r++) t->dirty[r] = true; }

static void clear_cells(term_t * t, int r, int c0, int c1)
{
    for(int c = c0; c < c1 && c < MAXC; c++) CELL(t, r, c) = ' ';
    mark(t, r);
}

static void push_hist(term_t * t, int r)
{
    if(t->in_alt) return;
    int idx = (t->h_head + t->h_n) % HIST;
    if(t->h_n == HIST) t->h_head = (t->h_head + 1) % HIST;
    else t->h_n++;
    memcpy(t->hist[idx], &CELL(t, r, 0), sizeof(uint32_t) * MAXC);
}

static void scroll_up(term_t * t, int n)
{
    for(; n > 0; n--) {
        if(t->top == 0) push_hist(t, 0);
        memmove(&CELL(t, t->top, 0), &CELL(t, t->top + 1, 0), sizeof(uint32_t) * MAXC * (t->bot - t->top));
        clear_cells(t, t->bot, 0, MAXC);
    }
    for(int r = t->top; r <= t->bot; r++) mark(t, r);
}

static void scroll_down(term_t * t, int n)
{
    for(; n > 0; n--) {
        memmove(&CELL(t, t->top + 1, 0), &CELL(t, t->top, 0), sizeof(uint32_t) * MAXC * (t->bot - t->top));
        clear_cells(t, t->top, 0, MAXC);
    }
    for(int r = t->top; r <= t->bot; r++) mark(t, r);
}

static void newline(term_t * t)
{
    if(t->cy == t->bot) scroll_up(t, 1);
    else if(t->cy < t->rows - 1) t->cy++;
}

static void put(term_t * t, uint32_t ch)
{
    if(t->wrap_pending) {
        t->wrap_pending = false;
        t->cx = 0;
        newline(t);
    }
    CELL(t, t->cy, t->cx) = ch;
    mark(t, t->cy);
    if(t->cx >= t->cols - 1) t->wrap_pending = true;
    else t->cx++;
}

static void clamp_cursor(term_t * t)
{
    t->cx = LV_CLAMP(0, t->cx, t->cols - 1);
    t->cy = LV_CLAMP(0, t->cy, t->rows - 1);
    t->wrap_pending = false;
}

static void reset(term_t * t)
{
    for(int r = 0; r < MAXR; r++) for(int c = 0; c < MAXC; c++) CELL(t, r, c) = ' ';
    t->cx = t->cy = t->sx = t->sy = 0;
    t->top = 0;
    t->bot = t->rows - 1;
    t->cur_vis = true;
    t->wrap_pending = false;
    mark_all(t);
}

/* ------------------------------------------------------------ parser */

static void reply(term_t * t, const char * s)
{
#ifdef __linux__
    if(t->fd >= 0 && write(t->fd, s, strlen(s)) < 0) {}
#else
    LV_UNUSED(t);
    LV_UNUSED(s);
#endif
}

static int P(term_t * t, int i, int def) { return i < t->np && t->par[i] > 0 ? t->par[i] : def; }

static void csi(term_t * t, char f)
{
    int n = P(t, 0, 1);
    switch(f) {
        case 'A': t->cy -= n; if(t->cy < t->top && t->cy + n >= t->top) t->cy = t->top; clamp_cursor(t); break;
        case 'B': case 'e': t->cy += n; if(t->cy > t->bot && t->cy - n <= t->bot) t->cy = t->bot; clamp_cursor(t); break;
        case 'C': case 'a': t->cx += n; clamp_cursor(t); break;
        case 'D': t->cx -= n; clamp_cursor(t); break;
        case 'E': t->cx = 0; t->cy += n; clamp_cursor(t); break;
        case 'F': t->cx = 0; t->cy -= n; clamp_cursor(t); break;
        case 'G': case '`': t->cx = n - 1; clamp_cursor(t); break;
        case 'd': t->cy = n - 1; clamp_cursor(t); break;
        case 'H': case 'f': t->cy = P(t, 0, 1) - 1; t->cx = P(t, 1, 1) - 1; clamp_cursor(t); break;
        case 'J': {
            int m = t->np ? t->par[0] : 0;
            if(m == 0) { clear_cells(t, t->cy, t->cx, MAXC); for(int r = t->cy + 1; r < t->rows; r++) clear_cells(t, r, 0, MAXC); }
            else if(m == 1) { clear_cells(t, t->cy, 0, t->cx + 1); for(int r = 0; r < t->cy; r++) clear_cells(t, r, 0, MAXC); }
            else for(int r = 0; r < t->rows; r++) clear_cells(t, r, 0, MAXC);
            break;
        }
        case 'K': {
            int m = t->np ? t->par[0] : 0;
            if(m == 0) clear_cells(t, t->cy, t->cx, MAXC);
            else if(m == 1) clear_cells(t, t->cy, 0, t->cx + 1);
            else clear_cells(t, t->cy, 0, MAXC);
            break;
        }
        case 'L': if(t->cy >= t->top && t->cy <= t->bot) { int s = t->top; t->top = t->cy; scroll_down(t, LV_MIN(n, t->bot - t->cy + 1)); t->top = s; } break;
        case 'M': if(t->cy >= t->top && t->cy <= t->bot) { int s = t->top; t->top = t->cy; bool a = t->in_alt; t->in_alt = true; scroll_up(t, LV_MIN(n, t->bot - t->cy + 1)); t->in_alt = a; t->top = s; } break;
        case 'S': scroll_up(t, n); break;
        case 'T': scroll_down(t, n); break;
        case 'P': {
            uint32_t * row = &CELL(t, t->cy, 0);
            n = LV_MIN(n, t->cols - t->cx);
            memmove(row + t->cx, row + t->cx + n, sizeof(uint32_t) * (t->cols - t->cx - n));
            for(int c = t->cols - n; c < t->cols; c++) row[c] = ' ';
            mark(t, t->cy);
            break;
        }
        case '@': {
            uint32_t * row = &CELL(t, t->cy, 0);
            n = LV_MIN(n, t->cols - t->cx);
            memmove(row + t->cx + n, row + t->cx, sizeof(uint32_t) * (t->cols - t->cx - n));
            for(int c = t->cx; c < t->cx + n; c++) row[c] = ' ';
            mark(t, t->cy);
            break;
        }
        case 'X': clear_cells(t, t->cy, t->cx, LV_MIN(t->cx + n, t->cols)); break;
        case 'r':
            t->top = P(t, 0, 1) - 1;
            t->bot = P(t, 1, t->rows) - 1;
            if(t->top < 0 || t->bot >= t->rows || t->top >= t->bot) { t->top = 0; t->bot = t->rows - 1; }
            t->cx = t->cy = 0;
            break;
        case 's': t->sx = t->cx; t->sy = t->cy; break;
        case 'u': t->cx = t->sx; t->cy = t->sy; clamp_cursor(t); break;
        case 'n':
            if(P(t, 0, 0) == 6) { char b[32]; snprintf(b, sizeof b, "\x1b[%d;%dR", t->cy + 1, t->cx + 1); reply(t, b); }
            else if(P(t, 0, 0) == 5) reply(t, "\x1b[0n");
            break;
        case 'c': if(!t->priv) reply(t, "\x1b[?6c"); break;
        case 'h': case 'l': {
            bool on = f == 'h';
            for(int i = 0; i < t->np && t->priv; i++) {
                if(t->par[i] == 25) { t->cur_vis = on; mark(t, t->cy); }
                else if(t->par[i] == 1049 || t->par[i] == 47 || t->par[i] == 1047) {
                    if(on && !t->in_alt) {
                        memcpy(t->alt, t->scr, sizeof(uint32_t) * MAXR * MAXC);
                        t->sx = t->cx; t->sy = t->cy;
                        t->in_alt = true;
                        for(int r = 0; r < t->rows; r++) clear_cells(t, r, 0, MAXC);
                    }
                    else if(!on && t->in_alt) {
                        memcpy(t->scr, t->alt, sizeof(uint32_t) * MAXR * MAXC);
                        t->in_alt = false;
                        t->cx = t->sx; t->cy = t->sy;
                        clamp_cursor(t);
                        mark_all(t);
                    }
                }
            }
            break;
        }
        default: break;   /* m (cores) e outros: ignorados */
    }
}

static void feed(term_t * t, unsigned char b)
{
    switch(t->st) {
        case 1:   /* ESC */
            t->st = 0;
            switch(b) {
                case '[': t->st = 2; t->np = 0; t->priv = false; memset(t->par, 0, sizeof t->par); return;
                case ']': t->st = 3; return;
                case '(': case ')': case '*': case '+': t->st = 4; return;
                case '7': t->sx = t->cx; t->sy = t->cy; return;
                case '8': t->cx = t->sx; t->cy = t->sy; clamp_cursor(t); return;
                case 'D': newline(t); return;
                case 'E': t->cx = 0; newline(t); return;
                case 'M': if(t->cy == t->top) scroll_down(t, 1); else if(t->cy > 0) t->cy--; return;
                case 'c': reset(t); return;
                default: return;
            }
        case 2:   /* CSI */
            if(b >= '0' && b <= '9') {
                if(t->np == 0) t->np = 1;
                int * p = &t->par[t->np - 1];
                if(*p < 10000) *p = *p * 10 + (b - '0');
                return;
            }
            if(b == ';') { if(t->np == 0) t->np = 1; if(t->np < 16) t->np++; return; }
            if(b == '?' || b == '>' || b == '=') { t->priv = true; return; }
            if(b >= 0x20 && b < 0x40) return;   /* intermediarios */
            t->st = 0;
            csi(t, (char)b);
            return;
        case 3:   /* OSC: ate BEL ou ESC \ */
            if(b == 7) t->st = 0;
            else if(b == 0x1b) t->st = 1;
            return;
        case 4: t->st = 0; return;
        default: break;
    }

    if(t->u8n) {   /* continuacao UTF-8 */
        if((b & 0xC0) == 0x80) {
            t->u8 = (t->u8 << 6) | (b & 0x3F);
            if(--t->u8n == 0) put(t, t->u8);
            return;
        }
        t->u8n = 0;
    }
    if(b >= 0xC0) {
        if(b >= 0xF0) { t->u8 = b & 0x07; t->u8n = 3; }
        else if(b >= 0xE0) { t->u8 = b & 0x0F; t->u8n = 2; }
        else { t->u8 = b & 0x1F; t->u8n = 1; }
        return;
    }
    if(b >= 0x80) return;
    switch(b) {
        case 0x1b: t->st = 1; return;
        case '\r': t->cx = 0; t->wrap_pending = false; return;
        case '\n': case 0x0b: case 0x0c: t->wrap_pending = false; newline(t); return;
        case '\b': if(t->cx > 0) t->cx--; t->wrap_pending = false; return;
        case '\t': t->cx = LV_MIN((t->cx / 8 + 1) * 8, t->cols - 1); return;
        case 7: case 0: case 0x0e: case 0x0f: return;
        default: if(b >= 0x20) put(t, b); return;
    }
}

/* ------------------------------------------------------------ desenho */

static int u8put(uint32_t c, char * o)
{
    if(c < 0x80) { o[0] = (char)c; return 1; }
    if(c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if(c < 0x10000) { o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 63));
    o[2] = (char)(0x80 | ((c >> 6) & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static const uint32_t * line_at(term_t * t, int r)
{
    /* com view > 0 as primeiras linhas vem do historico */
    int from_hist = t->view - r;
    if(from_hist > 0) return t->hist[(t->h_head + t->h_n - from_hist) % HIST];
    return &CELL(t, r - t->view, 0);
}

static void render(term_t * t)
{
    char buf[MAXC * 4 + 1];
    for(int r = 0; r < t->rows; r++) {
        if(!t->dirty[r] || !t->lines[r]) continue;
        t->dirty[r] = false;
        const uint32_t * ln = line_at(t, r);
        int end = t->cols;
        while(end > 0 && ln[end - 1] == ' ') end--;
        int k = 0;
        for(int c = 0; c < end; c++) {
            uint32_t ch = ln[c];
            if(ch < 0x20 || ch == 0x7f) ch = ' ';
            k += u8put(ch, buf + k);
        }
        buf[k] = 0;
        lv_label_set_text(t->lines[r], buf);
    }
    bool show = t->cur_vis && t->view == 0 && !t->dead;
    if(show) {
        lv_obj_remove_flag(t->cursor, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(t->cursor, t->cx * t->cw, t->cy * t->lh);
    }
    else lv_obj_add_flag(t->cursor, LV_OBJ_FLAG_HIDDEN);
}

static void set_view(term_t * t, int v)
{
    v = LV_CLAMP(0, v, t->h_n);
    if(v == t->view) return;
    t->view = v;
    mark_all(t);
    render(t);
}

/* ------------------------------------------------------------ geometria */

static void layout(term_t * t)
{
    lv_obj_update_layout(t->area);
    int32_t aw = lv_obj_get_content_width(t->area), ah = lv_obj_get_content_height(t->area);
    int cols = LV_CLAMP(10, aw / t->cw, MAXC);
    int rows = LV_CLAMP(3, ah / t->lh, MAXR);
    if(cols == t->cols && rows == t->rows && t->lines[0]) return;

    /* linhas que sobram em cima vao para o historico */
    if(t->rows && rows < t->rows && t->cy >= rows) {
        int sh = t->cy - rows + 1;
        for(int i = 0; i < sh; i++) push_hist(t, i);
        memmove(t->scr, &CELL(t, sh, 0), sizeof(uint32_t) * MAXC * (t->rows - sh));
        for(int r = t->rows - sh; r < MAXR; r++) for(int c = 0; c < MAXC; c++) CELL(t, r, c) = ' ';
        t->cy -= sh;
    }
    for(int r = rows; r < MAXR; r++) if(t->lines[r]) { lv_obj_delete(t->lines[r]); t->lines[r] = NULL; }
    for(int r = 0; r < rows; r++) {
        if(!t->lines[r]) {
            t->lines[r] = lv_label_create(t->area);
            lv_obj_set_style_text_font(t->lines[r], U.f_mono, 0);
            lv_label_set_long_mode(t->lines[r], LV_LABEL_LONG_CLIP);
            lv_label_set_text_static(t->lines[r], "");
            lv_obj_remove_flag(t->lines[r], LV_OBJ_FLAG_CLICKABLE);
        }
        lv_obj_set_size(t->lines[r], cols * t->cw + 1, t->lh);
        lv_obj_set_pos(t->lines[r], 0, r * t->lh);
    }
    t->rows = rows;
    t->cols = cols;
    t->top = 0;
    t->bot = rows - 1;
    clamp_cursor(t);
    mark_all(t);
#ifdef __linux__
    if(t->fd >= 0) {
        struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
        ioctl(t->fd, TIOCSWINSZ, &ws);
    }
#endif
    render(t);
}

static void on_resize(ui_win_t * w) { layout(w->data); }
static void size_cb(lv_event_t * e) { term_t * t = lv_event_get_user_data(e); if(t->area) layout(t); }

/* -------------------------------------------------------------- teclado */

static void send(term_t * t, const char * s) { t->view = 0; mark_all(t); reply(t, s); }

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    term_t * t = w->data;
    /* roda do mouse (input.c) */
    if(mods == (MOD_SUPER | MOD_SHIFT) && (key == LV_KEY_UP || key == LV_KEY_DOWN) && utf8 && !utf8[0]) {
        set_view(t, t->view + (key == LV_KEY_UP ? 3 : -3));
        return true;
    }
    if(mods & MOD_SUPER) return false;
    if(t->dead) { if(key == LV_KEY_ENTER) wm_close(w); return true; }
    bool alt = mods & MOD_ALT, ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT;
    const char * seq = NULL;
    switch(key) {
        case LV_KEY_ENTER: seq = "\r"; break;
        case LV_KEY_BACKSPACE: seq = ctrl ? "\x08" : "\x7f"; break;
        case LV_KEY_ESC: seq = "\x1b"; break;
        case LV_KEY_DEL: seq = "\x1b[3~"; break;
        case LV_KEY_UP: seq = "\x1b[A"; break;
        case LV_KEY_DOWN: seq = "\x1b[B"; break;
        case LV_KEY_RIGHT: seq = ctrl ? "\x1b[1;5C" : "\x1b[C"; break;
        case LV_KEY_LEFT: seq = ctrl ? "\x1b[1;5D" : "\x1b[D"; break;
        case LV_KEY_HOME: seq = "\x1b[H"; break;
        case LV_KEY_END: seq = "\x1b[F"; break;
        case LV_KEY_NEXT: seq = "\t"; break;
        case LV_KEY_PREV: seq = "\x1b[Z"; break;
        default: break;
    }
#ifdef __linux__
    if(!seq && key == 0) {
        int code = input_last_code();
        if(code == KEY_PAGEUP && shift) { set_view(t, t->view + t->rows / 2); return true; }
        if(code == KEY_PAGEDOWN && shift) { set_view(t, t->view - t->rows / 2); return true; }
        static const struct { int c; const char * s; } F[] = {
            { KEY_PAGEUP, "\x1b[5~" }, { KEY_PAGEDOWN, "\x1b[6~" }, { KEY_INSERT, "\x1b[2~" },
            { KEY_F1, "\x1bOP" }, { KEY_F2, "\x1bOQ" }, { KEY_F3, "\x1bOR" }, { KEY_F4, "\x1bOS" },
            { KEY_F5, "\x1b[15~" }, { KEY_F6, "\x1b[17~" }, { KEY_F7, "\x1b[18~" }, { KEY_F8, "\x1b[19~" },
            { KEY_F9, "\x1b[20~" }, { KEY_F10, "\x1b[21~" }, { KEY_F11, "\x1b[23~" }, { KEY_F12, "\x1b[24~" },
        };
        for(size_t i = 0; i < sizeof F / sizeof F[0]; i++) if(F[i].c == code) seq = F[i].s;
    }
#endif
    if(seq) {
        if(alt && seq[0] != 0x1b) reply(t, "\x1b");
        send(t, seq);
        return true;
    }
    if(!utf8 || !utf8[0]) return false;
    if(ctrl) {
        char c = utf8[0];
        if(utf8[1]) return true;
        if(c >= 'a' && c <= 'z') c = (char)(c - 'a' + 1);
        else if(c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 1);
        else if(c == ' ' || c == '2' || c == '@') c = 0;
        else if(c == '[' || c == '3') c = 0x1b;
        else if(c == '\\' || c == '4') c = 0x1c;
        else if(c == ']' || c == '5') c = 0x1d;
        else if(c == '/' || c == '7' || c == '_') c = 0x1f;
        else return true;
        char b[3] = { 0 };
        int k = 0;
        if(alt) b[k++] = 0x1b;
        b[k++] = c;
#ifdef __linux__
        t->view = 0;
        mark_all(t);
        if(t->fd >= 0 && write(t->fd, b, (size_t)k) < 0) {}
#endif
        return true;
    }
    if(alt) reply(t, "\x1b");
    send(t, utf8);
    return true;
}

/* ------------------------------------------------------- processo/loop */

static void close_later(void * u) { ui_win_t * w = u; wm_close(w); }

static void proc_ended(term_t * t)
{
    t->dead = true;
#ifdef __linux__
    if(t->fd >= 0) { close(t->fd); t->fd = -1; }
    if(t->pid > 0) { waitpid(t->pid, NULL, WNOHANG); t->pid = -1; }
#endif
    /* "exit" no shell fecha a janela, como num terminal comum */
    lv_async_call(close_later, t->w);
}

int term_fds(int * fds, int max)
{
    int n = 0;
    for(int i = 0; i < g_nt && n < max; i++) if(g_terms[i]->fd >= 0) fds[n++] = g_terms[i]->fd;
    return n;
}

void term_poll(void)
{
#ifdef __linux__
    unsigned char buf[8192];
    for(int i = 0; i < g_nt; i++) {
        term_t * t = g_terms[i];
        if(t->fd < 0 || t->dead) continue;
        int budget = 16;   /* nao trava a interface com saida enorme (ex.: cat de arquivo grande) */
        bool got = false;
        while(budget--) {
            ssize_t r = read(t->fd, buf, sizeof buf);
            if(r > 0) {
                for(ssize_t k = 0; k < r; k++) feed(t, buf[k]);
                got = true;
                continue;
            }
            if(r < 0 && (errno == EAGAIN || errno == EINTR)) break;
            proc_ended(t);     /* EIO: o shell saiu */
            break;
        }
        if(got) {
            if(t->view) { t->view = 0; mark_all(t); }
            render(t);
        }
    }
#endif
}

static void on_close(ui_win_t * w)
{
    term_t * t = w->data;
    lv_async_call_cancel(close_later, w);
    for(int i = 0; i < g_nt; i++)
        if(g_terms[i] == t) { memmove(&g_terms[i], &g_terms[i + 1], sizeof(g_terms[0]) * (g_nt - i - 1)); g_nt--; break; }
#ifdef __linux__
    if(t->pid > 0) {
        kill(-t->pid, SIGHUP);
        kill(t->pid, SIGHUP);
        waitpid(t->pid, NULL, WNOHANG);
    }
    if(t->fd >= 0) close(t->fd);
#endif
    free(t->scr);
    free(t->alt);
    free(t->hist);
    free(t);
}

#ifdef __linux__
static bool spawn(term_t * t, const char * dir)
{
    struct winsize ws = { (unsigned short)t->rows, (unsigned short)t->cols, 0, 0 };
    const char * shell = "/bin/sh";
    struct passwd * pw = getpwnam(U.user);
    if(pw && pw->pw_shell && pw->pw_shell[0] && access(pw->pw_shell, X_OK) == 0) shell = pw->pw_shell;
    int fd;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if(pid < 0) return false;
    if(pid == 0) {
        for(int k = 3; k < 256; k++) close(k);
        if(getuid() == 0 && U.uid > 0) {
            if(setgid((gid_t)U.gid) != 0 || setuid((uid_t)U.uid) != 0) _exit(126);
        }
        /* "run:comando" (vem da Loja): roda o programa na pasta pessoal e,
         * quando ele termina, deixa um shell aberto na mesma janela */
        const char * run = (dir && !strncmp(dir, "run:", 4)) ? dir + 4 : NULL;
        if(run) dir = NULL;
        if(!dir || chdir(dir) != 0) if(chdir(U.home) != 0 && chdir("/") != 0) {}
        setenv("TERM", "vt102", 1);
        setenv("HOME", U.home, 1);
        setenv("USER", U.user, 1);
        setenv("LOGNAME", U.user, 1);
        setenv("SHELL", shell, 1);
        setenv("PATH", "/opt/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        if(run) {
            char cmd[256];
            snprintf(cmd, sizeof cmd, "%s; echo; echo '[programa terminou - este terminal continua aberto]'; exec %s -l",
                     run, shell);
            execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
            _exit(127);
        }
        execl(shell, "-sh", (char *)NULL);
        execl("/bin/sh", "-sh", (char *)NULL);
        _exit(127);
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    t->fd = fd;
    t->pid = pid;
    return true;
}
#endif

void app_terminal(ui_win_t * w, const char * arg)
{
    term_t * t = calloc(1, sizeof *t);
    t->fd = -1;
    t->pid = -1;
    t->w = w;
    t->scr = malloc(sizeof(uint32_t) * MAXR * MAXC);
    t->alt = malloc(sizeof(uint32_t) * MAXR * MAXC);
    t->hist = malloc(sizeof(*t->hist) * HIST);
    w->data = t;
    w->on_key = on_key;
    w->on_close = on_close;
    w->on_resize = on_resize;
    if(!t->scr || !t->alt || !t->hist) {
        ui_label(w->body, "Memória insuficiente para o terminal.", NULL, TX_DANGER);
        return;
    }
    t->cw = lv_font_get_glyph_width(U.f_mono, 'M', 0);
    t->lh = lv_font_get_line_height(U.f_mono);
    if(t->cw < 1) t->cw = 8;

    t->area = ui_box(w->body);
    lv_obj_set_size(t->area, lv_pct(100), lv_pct(100));
    lv_obj_add_style(t->area, ui_st_field(), 0);
    lv_obj_set_style_radius(t->area, 0, 0);
    lv_obj_set_style_border_width(t->area, 0, 0);
    lv_obj_set_style_pad_hor(t->area, S(8), 0);
    lv_obj_set_style_pad_ver(t->area, S(6), 0);
    lv_obj_set_style_text_font(t->area, U.f_mono, 0);
    lv_obj_add_flag(t->area, LV_OBJ_FLAG_CLICKABLE | NO_HOVER);
    lv_obj_add_event_cb(t->area, size_cb, LV_EVENT_SIZE_CHANGED, t);

    t->cursor = ui_box(t->area);
    lv_obj_add_flag(t->cursor, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(t->cursor, t->cw, t->lh);
    lv_obj_set_style_bg_color(t->cursor, C(ui_accent()), 0);
    lv_obj_set_style_bg_opa(t->cursor, LV_OPA_70, 0);

    t->rows = 0;
    t->cols = 0;
    for(int r = 0; r < MAXR; r++) for(int c = 0; c < MAXC; c++) CELL(t, r, c) = ' ';
    t->cur_vis = true;
    layout(t);
    reset(t);

#ifdef __linux__
    if(!spawn(t, arg)) {
        const char * m = "Não foi possível abrir o shell (forkpty falhou).";
        for(const char * p = m; *p; p++) feed(t, (unsigned char)*p);
        t->dead = true;
    }
    else if(g_nt < MAX_TERMS) g_terms[g_nt++] = t;
#else
    LV_UNUSED(arg);
    const char * m = "beleleu@beleleuOS:~$ (o terminal funciona so no beleleuOS)";
    for(const char * p = m; *p; p++) feed(t, (unsigned char)*p);
#endif
    char title[160];
    if(arg && !strncmp(arg, "run:", 4)) snprintf(title, sizeof title, "Terminal — %s", arg + 4);
    else snprintf(title, sizeof title, "Terminal — %s", U.user[0] ? U.user : "beleleu");
    wm_set_title(w, title);
    render(t);
}
