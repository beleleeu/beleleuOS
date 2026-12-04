/**
 * lv_conf.h — configuracao do LVGL 9.2.2 para o beleleuOS
 *
 * So as opcoes que diferem do padrao estao aqui; o restante vem de
 * lvgl/src/lv_conf_internal.h (valores padrao da 9.2.2).
 *
 * IMPORTANTE (causa da tela preta):
 *  - LV_COLOR_DEPTH precisa ser 32. Com 16 (padrao do template) o driver DRM
 *    pede um plano RGB565, que o virtio-gpu NAO suporta (so XRGB8888/ARGB8888).
 *    O driver falha em "Cannot find plane" ou no primeiro AtomicCommit e,
 *    com LV_USE_LOG 0, nada e mostrado.
 *  - LV_USE_LOG precisa estar ligado para os erros do driver aparecerem.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* Cor: 32 bits = DRM_FORMAT_XRGB8888 (suportado pelo virtio-gpu) */
#define LV_COLOR_DEPTH 32

/* Memoria: usar malloc da libc. 1920x1080 + imagens do SquareLine nao cabem
 * nos 64 KiB do alocador interno padrao. */
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_USE_OS   LV_OS_NONE
#define LV_DEF_REFR_PERIOD  16      /* ~60 fps */
#define LV_DPI_DEF 96

/* Logs do LVGL encaminhados ao logger do main.c (lv_log_register_print_cb) */
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 0

/* Asserts com mensagem em vez de travar em silencio */
#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1

/* Drivers Linux */
#ifndef BELELEU_HOST_PREVIEW    /* preview no PC de desenvolvimento nao tem DRM */
#define LV_USE_LINUX_DRM 1
#define LV_USE_EVDEV     1
#endif

/* Fontes Montserrat usadas normalmente pelo SquareLine. Se o export do
 * SquareLine usar outro tamanho, habilite-o aqui (o erro de link mostra
 * qual: "undefined reference to lv_font_montserrat_NN"). */
#define LV_FONT_MONTSERRAT_10 1
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_18 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_22 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_26 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_30 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_36 1
#define LV_FONT_MONTSERRAT_40 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

/* Imagens exportadas pelo SquareLine (PNG embutido ou arquivos) */
#define LV_USE_LODEPNG 1
#define LV_USE_FS_STDIO 1
#if LV_USE_FS_STDIO
    #define LV_FS_STDIO_LETTER 'A'
    #define LV_FS_STDIO_PATH ""
    #define LV_FS_STDIO_CACHE_SIZE 0
#endif

/* Sem exemplos/demos */
#define LV_BUILD_EXAMPLES 0

#endif /*LV_CONF_H*/
