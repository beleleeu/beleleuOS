/*
 * imgutil.c - decodifica PNG/JPG/BMP UMA vez (decodificadores do LVGL) e
 * escala para um buffer proprio. O cache de imagens do LVGL fica desligado
 * (economia de RAM), entao sem isto uma imagem seria decodificada de novo a
 * cada redesenho - lento em maquina fraca.
 */
#include "ui.h"
#include "src/draw/lv_image_decoder_private.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PIXELS (16u * 1024u * 1024u)   /* 16 MP (64 MB) no maximo */

static uint32_t px_at(const lv_draw_buf_t * b, int32_t x, int32_t y)
{
    const uint8_t * row = b->data + (size_t)y * b->header.stride;
    switch(b->header.cf) {
        case LV_COLOR_FORMAT_ARGB8888:
        case LV_COLOR_FORMAT_XRGB8888: {
            uint32_t v;
            memcpy(&v, row + (size_t)x * 4, 4);
            return b->header.cf == LV_COLOR_FORMAT_XRGB8888 ? (v | 0xFF000000u) : v;
        }
        case LV_COLOR_FORMAT_RGB888: {
            const uint8_t * p = row + (size_t)x * 3;   /* B, G, R */
            return 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
        }
        case LV_COLOR_FORMAT_RGB565: {
            uint16_t v;
            memcpy(&v, row + (size_t)x * 2, 2);
            uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, bl = v & 31;
            return 0xFF000000u | (r * 255 / 31) << 16 | (g * 255 / 63) << 8 | (bl * 255 / 31);
        }
        default:
            return 0xFFFF00FFu;
    }
}

static bool cf_ok(lv_color_format_t cf)
{
    return cf == LV_COLOR_FORMAT_ARGB8888 || cf == LV_COLOR_FORMAT_XRGB8888 ||
           cf == LV_COLOR_FORMAT_RGB888 || cf == LV_COLOR_FORMAT_RGB565;
}

/* Retorna pixels ARGB8888 (malloc) ou NULL com a mensagem em err. */
uint32_t * img_decode(const char * path, int32_t * w, int32_t * h, char * err, size_t errn)
{
    char src[300];
    snprintf(src, sizeof src, "A:%s", path);
    lv_image_header_t hd;
    if(lv_image_decoder_get_info(src, &hd) != LV_RESULT_OK) {
        snprintf(err, errn, "Formato de imagem não suportado ou arquivo corrompido.");
        return NULL;
    }
    if((uint64_t)hd.w * hd.h > MAX_PIXELS || hd.w == 0 || hd.h == 0) {
        snprintf(err, errn, "Imagem grande demais (%ux%u). Limite: 16 megapixels.", (unsigned)hd.w, (unsigned)hd.h);
        return NULL;
    }
    lv_image_decoder_dsc_t d;
    memset(&d, 0, sizeof d);
    if(lv_image_decoder_open(&d, src, NULL) != LV_RESULT_OK) {
        snprintf(err, errn, "Não foi possível decodificar a imagem.");
        return NULL;
    }
    int32_t iw = d.header.w, ih = d.header.h;
    uint32_t * out = malloc((size_t)iw * ih * 4);
    if(!out) {
        lv_image_decoder_close(&d);
        snprintf(err, errn, "Memória insuficiente para abrir a imagem.");
        return NULL;
    }
    bool ok = false;
    if(d.decoded && d.decoded->data && (int32_t)d.decoded->header.w >= iw && (int32_t)d.decoded->header.h >= ih &&
       cf_ok(d.decoded->header.cf)) {
        for(int32_t y = 0; y < ih; y++)
            for(int32_t x = 0; x < iw; x++) out[(size_t)y * iw + x] = px_at(d.decoded, x, y);
        ok = true;
    }
    else {
        /* decodificador por partes (JPG, BMP) */
        lv_area_t full = { 0, 0, iw - 1, ih - 1 };
        lv_area_t da;
        da.x1 = da.y1 = LV_COORD_MIN;
        da.x2 = da.y2 = LV_COORD_MIN;
        int guard = 0;
        while(lv_image_decoder_get_area(&d, &full, &da) == LV_RESULT_OK && guard++ < 1000000) {
            const lv_draw_buf_t * b = d.decoded;
            if(!b || !b->data || !cf_ok(b->header.cf)) break;
            for(int32_t y = da.y1; y <= da.y2 && y < ih; y++) {
                if(y < 0) continue;
                for(int32_t x = da.x1; x <= da.x2 && x < iw; x++) {
                    if(x < 0) continue;
                    out[(size_t)y * iw + x] = px_at(b, x - da.x1, y - da.y1);
                }
            }
            ok = true;
        }
    }
    lv_image_decoder_close(&d);
    /* Os pixels ja foram copiados: tira o arquivo do cache do LVGL. Senao a
     * imagem decodificada inteira fica ocupando RAM a toa e, na 2a vez que o
     * mesmo arquivo e aberto (ex.: reaplicar o papel de parede), o cache
     * devolvia pixels errados (fundo de cor lisa) - visto na previa. */
    lv_image_cache_drop(src);
    if(!ok) {
        free(out);
        snprintf(err, errn, "Não foi possível decodificar a imagem.");
        return NULL;
    }
    *w = iw;
    *h = ih;
    return out;
}

/* Escala (bilinear simples) para dw x dh. cover: preenche cortando; senao cabe inteiro. */
uint32_t * img_scale(const uint32_t * src, int32_t sw, int32_t sh, int32_t dw, int32_t dh)
{
    if(dw <= 0 || dh <= 0) return NULL;
    uint32_t * out = malloc((size_t)dw * dh * 4);
    if(!out) return NULL;
    for(int32_t y = 0; y < dh; y++) {
        int32_t fy = (int32_t)(((int64_t)y * sh << 8) / dh);
        int32_t y0 = fy >> 8, wy = fy & 255;
        int32_t y1 = y0 + 1 < sh ? y0 + 1 : y0;
        for(int32_t x = 0; x < dw; x++) {
            int32_t fx = (int32_t)(((int64_t)x * sw << 8) / dw);
            int32_t x0 = fx >> 8, wx = fx & 255;
            int32_t x1 = x0 + 1 < sw ? x0 + 1 : x0;
            uint32_t a = src[(size_t)y0 * sw + x0], b = src[(size_t)y0 * sw + x1];
            uint32_t c = src[(size_t)y1 * sw + x0], d = src[(size_t)y1 * sw + x1];
            uint32_t r = 0;
            for(int sh_ = 0; sh_ < 32; sh_ += 8) {
                int32_t ca = (a >> sh_) & 255, cb = (b >> sh_) & 255, cc = (c >> sh_) & 255, cd = (d >> sh_) & 255;
                int32_t top = ca + (((cb - ca) * wx) >> 8);
                int32_t bot = cc + (((cd - cc) * wx) >> 8);
                r |= (uint32_t)(top + (((bot - top) * wy) >> 8)) << sh_;
            }
            out[(size_t)y * dw + x] = r;
        }
    }
    return out;
}

/* Envolve pixels (malloc) num lv_image_dsc_t; libere com img_dsc_free. */
lv_image_dsc_t * img_dsc_wrap(uint32_t * px, int32_t w, int32_t h, bool alpha)
{
    lv_image_dsc_t * d = calloc(1, sizeof *d);
    if(!d) return NULL;
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = alpha ? LV_COLOR_FORMAT_ARGB8888 : LV_COLOR_FORMAT_XRGB8888;
    d->header.w = (uint32_t)w;
    d->header.h = (uint32_t)h;
    d->header.stride = (uint32_t)w * 4;
    d->data_size = (uint32_t)w * h * 4;
    d->data = (const uint8_t *)px;
    return d;
}

void img_dsc_free(lv_image_dsc_t * d)
{
    if(!d) return;
    lv_image_cache_drop(d);
    free((void *)d->data);
    free(d);
}

static void dsc_free_cb(lv_event_t * e)
{
    img_dsc_free(lv_event_get_user_data(e));
}

/* lv_image que libera o buffer junto com o objeto */
void img_attach(lv_obj_t * img, lv_image_dsc_t * d)
{
    lv_image_set_src(img, d);
    lv_obj_add_event_cb(img, dsc_free_cb, LV_EVENT_DELETE, d);
}
