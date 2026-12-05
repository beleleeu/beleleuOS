/*
 * app_calc.c - calculadora (teclado e mouse)
 *
 * Expressao com + - x / % e parenteses, avaliada com precedencia (descida
 * recursiva). Historico das ultimas contas na propria janela.
 */
#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char expr[128];
    lv_obj_t * expr_lbl, * res_lbl, * hist;
    bool just_eval;
} calc_t;

/* ------------------------------------------------------------ avaliacao */

typedef struct { const char * s; bool err; } pz_t;

static double p_expr(pz_t * p);

static void skip(pz_t * p) { while(*p->s == ' ') p->s++; }

static double p_num(pz_t * p)
{
    skip(p);
    if(*p->s == '(') {
        p->s++;
        double v = p_expr(p);
        skip(p);
        if(*p->s == ')') p->s++;
        return v;
    }
    if(*p->s == '-') { p->s++; return -p_num(p); }
    char * end;
    double v = strtod(p->s, &end);
    if(end == p->s) { p->err = true; return 0; }
    p->s = end;
    skip(p);
    if(*p->s == '%') { p->s++; v /= 100.0; }
    return v;
}

static double p_term(pz_t * p)
{
    double v = p_num(p);
    for(;;) {
        skip(p);
        char c = *p->s;
        if(c == '*' || c == 'x') { p->s++; v *= p_num(p); }
        else if(c == '/') {
            p->s++;
            double d = p_num(p);
            if(d == 0) { p->err = true; return 0; }
            v /= d;
        }
        else return v;
    }
}

static double p_expr(pz_t * p)
{
    double v = p_term(p);
    for(;;) {
        skip(p);
        if(*p->s == '+') { p->s++; v += p_term(p); }
        else if(*p->s == '-') { p->s++; v -= p_term(p); }
        else return v;
    }
}

static bool evaluate(const char * e, double * out)
{
    char buf[160];
    size_t j = 0;
    for(size_t i = 0; e[i] && j < sizeof buf - 1; i++) buf[j++] = e[i] == ',' ? '.' : e[i];
    buf[j] = 0;
    pz_t p = { buf, false };
    double v = p_expr(&p);
    skip(&p);
    if(p.err || *p.s || !isfinite(v)) return false;
    *out = v;
    return true;
}

static void fmt_num(double v, char * out, size_t n)
{
    if(fabs(v) < 1e15 && fabs(v - llround(v)) < 1e-9) snprintf(out, n, "%lld", (long long)llround(v));
    else snprintf(out, n, "%.10g", v);
    for(char * c = out; *c; c++) if(*c == '.') *c = ',';
}

/* --------------------------------------------------------------- tela */

static void show(calc_t * c)
{
    lv_label_set_text(c->expr_lbl, c->expr[0] ? c->expr : "0");
    double v;
    char r[48] = "";
    if(c->expr[0] && evaluate(c->expr, &v)) {
        fmt_num(v, r, sizeof r);
        char t[52];
        snprintf(t, sizeof t, "= %s", r);
        lv_label_set_text(c->res_lbl, t);
    }
    else lv_label_set_text(c->res_lbl, "");
}

static void press(calc_t * c, const char * k)
{
    size_t n = strlen(c->expr);
    if(!strcmp(k, "C")) { c->expr[0] = 0; c->just_eval = false; }
    else if(!strcmp(k, "<")) { if(n) c->expr[n - 1] = 0; c->just_eval = false; }
    else if(!strcmp(k, "=")) {
        double v;
        if(!c->expr[0]) return;
        if(evaluate(c->expr, &v)) {
            char r[48], line[200];
            fmt_num(v, r, sizeof r);
            snprintf(line, sizeof line, "%s = %s", c->expr, r);
            lv_obj_t * l = ui_label(c->hist, line, U.f_small, TX_DIM);
            lv_obj_move_to_index(l, 0);
            while(lv_obj_get_child_count(c->hist) > 6) lv_obj_delete(lv_obj_get_child(c->hist, -1));
            snprintf(c->expr, sizeof c->expr, "%s", r);
            c->just_eval = true;
        }
        else {
            lv_label_set_text(c->res_lbl, "Expressão inválida");
            return;
        }
    }
    else {
        bool digit = (k[0] >= '0' && k[0] <= '9') || k[0] == ',';
        if(c->just_eval && digit) c->expr[0] = 0;
        c->just_eval = false;
        if(n + strlen(k) < sizeof c->expr - 1) strcat(c->expr, k);
    }
    show(c);
}

static void btn_cb(lv_event_t * e)
{
    ui_win_t * w = lv_event_get_user_data(e);
    lv_obj_t * b = lv_event_get_current_target(e);
    press(w->data, lv_label_get_text(lv_obj_get_child(b, 0)));
}

static bool on_key(ui_win_t * w, uint32_t key, const char * utf8, int mods)
{
    calc_t * c = w->data;
    if(mods & (MOD_CTRL | MOD_ALT)) return false;
    if(key == LV_KEY_ENTER) { press(c, "="); return true; }
    if(key == LV_KEY_BACKSPACE) { press(c, "<"); return true; }
    if(key == LV_KEY_ESC || key == LV_KEY_DEL) { press(c, "C"); return true; }
    if(utf8 && utf8[0] && !utf8[1]) {
        char ch = utf8[0];
        if(strchr("0123456789+-*/x%(),.", ch)) {
            char k[2] = { ch == '.' ? ',' : ch == '*' ? 'x' : ch, 0 };
            press(c, k);
            return true;
        }
        if(ch == '=') { press(c, "="); return true; }
    }
    return false;
}

static void on_close(ui_win_t * w) { free(w->data); }

void app_calc(ui_win_t * w, const char * arg)
{
    LV_UNUSED(arg);
    calc_t * c = calloc(1, sizeof *c);
    w->data = c;
    w->on_key = on_key;
    w->on_close = on_close;

    lv_obj_t * body = w->body;
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, S(12), 0);
    lv_obj_set_style_pad_row(body, S(8), 0);

    c->hist = ui_col(body, S(2));
    lv_obj_set_flex_align(c->hist, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_height(c->hist, S(40));
    lv_obj_remove_flag(c->hist, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(c->hist, LV_FLEX_FLOW_COLUMN_REVERSE);

    c->expr_lbl = ui_label(body, "0", U.f_title, TX_NORMAL);
    lv_obj_set_width(c->expr_lbl, lv_pct(100));
    lv_obj_set_style_text_align(c->expr_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(c->expr_lbl, LV_LABEL_LONG_DOT);
    c->res_lbl = ui_label(body, "", U.f_big, TX_ACCENT);
    lv_obj_set_width(c->res_lbl, lv_pct(100));
    lv_obj_set_style_text_align(c->res_lbl, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t * grid = ui_box(body);
    lv_obj_set_width(grid, lv_pct(100));
    lv_obj_set_flex_grow(grid, 1);
    static const int32_t cols[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const int32_t rows[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                    LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(grid, cols, rows);
    lv_obj_set_style_pad_row(grid, S(6), 0);
    lv_obj_set_style_pad_column(grid, S(6), 0);
    static const char * K[] = { "C", "(", ")", "/", "7", "8", "9", "x", "4", "5", "6", "-",
                                "1", "2", "3", "+", "0", ",", "<", "=" };
    for(int i = 0; i < 20; i++) {
        bool op = strchr("/x-+", K[i][0]) && K[i][1] == 0;
        bool eq = !strcmp(K[i], "=");
        lv_obj_t * b = ui_btn_text(grid, NULL, K[i], eq, btn_cb, w);
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, i % 4, 1, LV_GRID_ALIGN_STRETCH, i / 4, 1);
        lv_obj_t * l = lv_obj_get_child(b, 0);
        lv_obj_set_style_text_font(l, U.f_big, 0);
        if(op) lv_obj_add_style(l, ui_st_accent(), 0);
    }
    show(c);
}
