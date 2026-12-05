/*
 * liquid.c - "vidro liquido" do beleleuOS
 *
 * Desfocar em tempo real o que esta atras de cada vidro custaria caro demais
 * sem 3D. Entao o desfoque e feito UMA vez, quando o papel de parede muda:
 *
 *   papel de parede -> reduz 8x (media) -> 3 passadas de desfoque em caixa
 *   -> satura um pouco -> amplia de volta (bilinear + pontilhado Bayer)
 *
 * e cada barra/dock/menu/janela desenha o pedaco dessa imagem que fica atras
 * dela (so uma copia de pixels), mais uma tinta translucida com um brilho no
 * alto e uma borda clara. Detalhes honestos:
 *  - so o papel de parede aparece desfocado; janelas atras de outra janela nao;
 *  - custa ~4 MB de RAM a 1366x768 (8 MB a 1920x1080) enquanto ligado;
 *  - desligado no modo Ultra leve e com fundo de cor solida (nada a desfocar).
 *  Modos: LIQUID_BLUR = so o desfoque com tinta lisa (fosco, mais legivel);
 *         LIQUID_FULL = cores mais vivas, brilho, reflexo e borda clara.
 */
#include "ui.h"
#include "fileops.h"
#include "src/misc/lv_area_private.h"   /* lv_area_intersect */

#include <stdlib.h>
#include <string.h>

#define BD_DIV 8

static lv_image_dsc_t * g_backdrop;

bool ui_liquid_on(void)
{
    return g_backdrop && U.p.liquid != LIQUID_OFF && U.p.perf != PERF_ULTRA;
}

/* ------------------------------------------------- imagem desfocada */

static void box_blur(int * a, int * tmp, int w, int h, int r)
{
    /* horizontal: a -> tmp */
    for(int y = 0; y < h; y++) {
        for(int c = 0; c < 3; c++) {
            int sum = 0;
            for(int k = -r; k <= r; k++) sum += a[(y * w + LV_CLAMP(0, k, w - 1)) * 3 + c];
            for(int x = 0; x < w; x++) {
                tmp[(y * w + x) * 3 + c] = sum / (2 * r + 1);
                int out = LV_CLAMP(0, x - r, w - 1), in = LV_CLAMP(0, x + r + 1, w - 1);
                sum += a[(y * w + in) * 3 + c] - a[(y * w + out) * 3 + c];
            }
        }
    }
    /* vertical: tmp -> a */
    for(int x = 0; x < w; x++) {
        for(int c = 0; c < 3; c++) {
            int sum = 0;
            for(int k = -r; k <= r; k++) sum += tmp[(LV_CLAMP(0, k, h - 1) * w + x) * 3 + c];
            for(int y = 0; y < h; y++) {
                a[(y * w + x) * 3 + c] = sum / (2 * r + 1);
                int out = LV_CLAMP(0, y - r, h - 1), in = LV_CLAMP(0, y + r + 1, h - 1);
                sum += tmp[(in * w + x) * 3 + c] - tmp[(out * w + x) * 3 + c];
            }
        }
    }
}

static lv_image_dsc_t * backdrop_make(const lv_image_dsc_t * wall, bool full)
{
    const int W = (int)wall->header.w, H = (int)wall->header.h;
    if(W <= 0 || H <= 0 || !wall->data) return NULL;
    const int stride = wall->header.stride ? (int)wall->header.stride / 4 : W;
    const uint32_t * src = (const uint32_t *)wall->data;
    const int sw = (W + BD_DIV - 1) / BD_DIV, sh = (H + BD_DIV - 1) / BD_DIV;

    int * a = malloc((size_t)sw * sh * 3 * sizeof(int));
    int * tmp = malloc((size_t)sw * sh * 3 * sizeof(int));
    uint32_t * out = malloc((size_t)W * H * 4);
    if(!a || !tmp || !out) {
        free(a);
        free(tmp);
        free(out);
        LV_LOG_WARN("vidro liquido: sem memoria");
        return NULL;
    }

    /* 1. reduz por media de blocos */
    for(int sy = 0; sy < sh; sy++) {
        for(int sx = 0; sx < sw; sx++) {
            int r = 0, g = 0, b = 0, n = 0;
            for(int y = sy * BD_DIV; y < (sy + 1) * BD_DIV && y < H; y++) {
                const uint32_t * line = src + (size_t)y * stride;
                for(int x = sx * BD_DIV; x < (sx + 1) * BD_DIV && x < W; x++) {
                    uint32_t p = line[x];
                    r += (p >> 16) & 255;
                    g += (p >> 8) & 255;
                    b += p & 255;
                    n++;
                }
            }
            int * d = a + (sy * sw + sx) * 3;
            d[0] = r / n;
            d[1] = g / n;
            d[2] = b / n;
        }
    }

    /* 2. tres caixas ~ desfoque gaussiano; 3. completo: satura 45% e clareia um
     * pouco (cor "viva" de liquido); so desfoque: satura 10% (fosco neutro) */
    for(int i = 0; i < 3; i++) box_blur(a, tmp, sw, sh, 2);
    const int sat = full ? 145 : 110, lift = full ? 10 : 0;
    for(int i = 0; i < sw * sh; i++) {
        int * d = a + i * 3;
        int lum = (d[0] * 77 + d[1] * 150 + d[2] * 29) >> 8;
        for(int c = 0; c < 3; c++) d[c] = LV_CLAMP(0, lum + (d[c] - lum) * sat / 100 + lift, 255);
    }
    free(tmp);

    /* 4. amplia (bilinear, ponto fixo 8 bits) com pontilhado contra faixas */
    static const int8_t BAYER[4][4] = { {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5} };
    for(int y = 0; y < H; y++) {
        int fy = ((y * 2 + 1) * 256) / (2 * BD_DIV) - 128;   /* centro do pixel, em 1/256 */
        if(fy < 0) fy = 0;
        int y0 = fy >> 8, wy = fy & 255;
        if(y0 >= sh - 1) { y0 = sh - 1; wy = 0; }
        int y1 = y0 + (y0 < sh - 1);
        uint32_t * line = out + (size_t)y * W;
        for(int x = 0; x < W; x++) {
            int fx = ((x * 2 + 1) * 256) / (2 * BD_DIV) - 128;
            if(fx < 0) fx = 0;
            int x0 = fx >> 8, wx = fx & 255;
            if(x0 >= sw - 1) { x0 = sw - 1; wx = 0; }
            int x1 = x0 + (x0 < sw - 1);
            const int * p00 = a + (y0 * sw + x0) * 3, * p01 = a + (y0 * sw + x1) * 3;
            const int * p10 = a + (y1 * sw + x0) * 3, * p11 = a + (y1 * sw + x1) * 3;
            int dz = BAYER[y & 3][x & 3] * 16 - 120;          /* -120..120 em 1/256 */
            uint32_t px = 0xFF000000u;
            for(int c = 0; c < 3; c++) {
                int top = p00[c] * (256 - wx) + p01[c] * wx;
                int bot = p10[c] * (256 - wx) + p11[c] * wx;
                int v = (top * (256 - wy) + bot * wy) >> 8;    /* em 1/256 */
                v = (v + dz + 128) >> 8;
                px |= (uint32_t)LV_CLAMP(0, v, 255) << (16 - 8 * c);
            }
            line[x] = px;
        }
    }
    free(a);
    return img_dsc_wrap(out, W, H, false);
}

void ui_liquid_update(const lv_image_dsc_t * wall)
{
    bool was = ui_liquid_on();
    lv_image_dsc_t * old = g_backdrop;
    g_backdrop = NULL;
    if(wall && U.p.liquid != LIQUID_OFF && U.p.perf != PERF_ULTRA) {
        uint32_t t0 = lv_tick_get();
        g_backdrop = backdrop_make(wall, U.p.liquid == LIQUID_FULL);
        if(g_backdrop) LV_LOG_USER("vidro liquido: fundo desfocado em %u ms", (unsigned)lv_tick_elaps(t0));
    }
    img_dsc_free(old);
    /* o fundo dos estilos (opaco ou translucido) depende de haver o desfoque */
    if(was != ui_liquid_on()) ui_styles_apply();
}

/* --------------------------------------------------------- desenho */

/* recuo da linha i (0 = borda) num canto de raio r: menor k com o centro do
 * pixel dentro do circulo, em inteiros: (2r-2k-1)^2 + (2r-2i-1)^2 <= 4r^2 */
static int32_t corner_inset(int32_t r, int32_t i)
{
    int64_t dy = 2 * r - 2 * i - 1, lim = 4 * (int64_t)r * r;
    for(int32_t k = 0; k < r; k++) {
        int64_t dx = 2 * r - 2 * k - 1;
        if(dx * dx + dy * dy <= lim) return k;
    }
    return r;
}

static void draw_part(lv_layer_t * layer, const lv_draw_image_dsc_t * id, const lv_area_t * full,
                      const lv_area_t * part, const lv_area_t * clip)
{
    if(part->y1 > part->y2 || part->x1 > part->x2) return;
    if(!lv_area_intersect(&layer->_clip_area, part, clip)) return;
    lv_draw_image(layer, id, full);
}

static lv_color_t mix(uint32_t a, uint32_t b, lv_opa_t amount_a)
{
    return lv_color_mix(lv_color_hex(a), lv_color_hex(b), amount_a);
}

/* opacidade do vidro escolhida em Aparencia (40..100, 80 = padrao) */
static lv_opa_t glass_scale(int v)
{
    int g = U.p.glass_opa;
    if(g < 40) g = 40;
    if(g > 100) g = 100;
    v = v * g / 80;
    return (lv_opa_t)(v > 250 ? 250 : v);
}

static void liquid_draw_cb(lv_event_t * e)
{
    if(!ui_liquid_on()) return;
    lv_obj_t * o = lv_event_get_current_target(e);
    lv_layer_t * layer = lv_event_get_layer(e);
    bool panel = (bool)(intptr_t)lv_event_get_user_data(e);
    const theme_t * t = T();
    bool light = U.p.theme == 1;

    lv_area_t a;
    lv_obj_get_coords(o, &a);
    /* dock ampliada: o fundo cresce para os lados (transform_width) */
    lv_area_increase(&a, lv_obj_get_style_transform_width(o, LV_PART_MAIN),
                     lv_obj_get_style_transform_height(o, LV_PART_MAIN));
    int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    if(w <= 0 || h <= 0) return;
    int32_t r = lv_obj_get_style_radius(o, LV_PART_MAIN);
    if(r > LV_MIN(w, h) / 2) r = LV_MIN(w, h) / 2;
    /* mesma regra do LVGL: a opacidade do objeto (e dos pais) multiplica tudo */
    lv_opa_t opa = lv_obj_get_style_opa_recursive(o, LV_PART_MAIN);
    if(opa <= LV_OPA_MIN) return;

    /* 1. papel de parede desfocado, recortado no formato arredondado */
    lv_draw_image_dsc_t id;
    lv_draw_image_dsc_init(&id);
    id.src = g_backdrop;
    id.opa = opa;
    lv_area_t full = { 0, 0, (int32_t)g_backdrop->header.w - 1, (int32_t)g_backdrop->header.h - 1 };
    lv_area_t clip = layer->_clip_area;
    lv_area_t band = { a.x1, a.y1 + r, a.x2, a.y2 - r };
    draw_part(layer, &id, &full, &band, &clip);
    for(int32_t i = 0; i < r;) {
        int32_t in = corner_inset(r, i), j = i + 1;
        while(j < r && corner_inset(r, j) == in) j++;   /* junta linhas de mesmo recuo */
        lv_area_t top = { a.x1 + in, a.y1 + i, a.x2 - in, a.y1 + j - 1 };
        lv_area_t bot = { a.x1 + in, a.y2 - j + 1, a.x2 - in, a.y2 - i };
        draw_part(layer, &id, &full, &top, &clip);
        draw_part(layer, &id, &full, &bot, &clip);
        i = j;
    }
    layer->_clip_area = clip;

    uint32_t base = panel ? t->window : t->glass;
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = r;
    rd.bg_opa = opa;
    rd.border_width = 1;

    if(U.p.liquid != LIQUID_FULL) {
        /* 2a. so desfoque: tinta lisa e borda normal do tema (vidro fosco) */
        rd.bg_color = lv_color_hex(base);
        rd.bg_opa = LV_OPA_MIX2(panel ? (light ? 215 : 225) : glass_scale(light ? 175 : 165), opa);
        rd.border_color = lv_color_hex(t->edge);
        rd.border_opa = opa;
        lv_draw_rect(layer, &rd, &a);
        return;
    }

    /* 2b. completo: tinta mais fina com brilho descendo do alto, borda clara */
    lv_opa_t tint = panel ? (light ? 200 : 210) : glass_scale(light ? 135 : 120);
    rd.bg_color = mix(0xFFFFFF, base, light ? 130 : 55);
    rd.bg_grad.dir = LV_GRAD_DIR_VER;
    rd.bg_grad.stops_count = 2;
    rd.bg_grad.stops[0].color = rd.bg_color;
    rd.bg_grad.stops[0].opa = (lv_opa_t)LV_MIN(255, tint + 25);
    rd.bg_grad.stops[0].frac = 0;
    rd.bg_grad.stops[1].color = lv_color_hex(base);
    rd.bg_grad.stops[1].opa = tint;
    rd.bg_grad.stops[1].frac = panel ? 90 : 255;   /* janela: brilho so no topo */
    rd.border_color = light ? lv_color_hex(t->edge) : lv_color_white();
    rd.border_opa = LV_OPA_MIX2(light ? LV_OPA_COVER : (panel ? 50 : 70), opa);
    lv_draw_rect(layer, &rd, &a);

    /* 3. reflexo: linha de luz logo abaixo da borda de cima (a "lamina" do
     * liquido) e um brilho fraco subindo da borda de baixo */
    if(h > 2 * r + 4 || r == 0) {
        lv_draw_rect_dsc_t hl;
        lv_draw_rect_dsc_init(&hl);
        hl.bg_opa = LV_OPA_TRANSP;
        hl.radius = r > 1 ? r - 1 : 0;
        hl.border_width = 1;
        hl.border_side = LV_BORDER_SIDE_TOP;
        hl.border_color = lv_color_white();
        hl.border_opa = LV_OPA_MIX2(light ? 200 : 110, opa);
        lv_area_t in = { a.x1 + 1, a.y1 + 1, a.x2 - 1, a.y2 - 1 };
        lv_draw_rect(layer, &hl, &in);

        if(!panel) {
            /* faixa da largura toda com os cantos de baixo arredondados; o
             * degrade comeca transparente, entao os cantos de cima nao aparecem */
            int32_t gh = LV_MAX(LV_MIN(h / 3, S(14)), 2 * r);
            if(gh > h) gh = h;
            lv_draw_rect_dsc_t gl;
            lv_draw_rect_dsc_init(&gl);
            gl.radius = r;
            gl.bg_opa = opa;
            gl.bg_color = lv_color_white();
            gl.bg_grad.dir = LV_GRAD_DIR_VER;
            gl.bg_grad.stops_count = 2;
            gl.bg_grad.stops[0].color = lv_color_white();
            gl.bg_grad.stops[0].opa = LV_OPA_TRANSP;
            gl.bg_grad.stops[0].frac = 0;
            gl.bg_grad.stops[1].color = lv_color_white();
            gl.bg_grad.stops[1].opa = light ? 40 : 28;
            gl.bg_grad.stops[1].frac = 255;
            lv_area_t ga = { a.x1 + 1, a.y2 - gh, a.x2 - 1, a.y2 - 1 };
            if(ga.x1 < ga.x2 && ga.y1 < ga.y2) lv_draw_rect(layer, &gl, &ga);
        }
    }
}

void ui_liquid_attach(lv_obj_t * o, bool panel)
{
    /* nao registra duas vezes no mesmo objeto (ui_glass/ui_panel repetidos) */
    uint32_t n = lv_obj_get_event_count(o);
    for(uint32_t i = 0; i < n; i++) {
        lv_event_dsc_t * d = lv_obj_get_event_dsc(o, i);
        if(lv_event_dsc_get_cb(d) == liquid_draw_cb) return;
    }
    lv_obj_add_event_cb(o, liquid_draw_cb, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)panel);
}
