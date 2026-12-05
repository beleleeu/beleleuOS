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

/* Memoria: usar malloc da libc (o alocador interno tem so 64 KiB). */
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

/* Fontes: so as geradas em gui/fonts (Inter, Cascadia Mono, icones). As
 * Montserrat do LVGL ficam fora do binario (economia de ~1 MB). */
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_CUSTOM_DECLARE LV_FONT_DECLARE(bl_inter_14)
#define LV_FONT_DEFAULT &bl_inter_14

/* Imagens do visualizador e do papel de parede: PNG, JPG e BMP */
#define LV_USE_LODEPNG 1
#define LV_USE_TJPGD 1
#define LV_USE_BMP 1
#define LV_USE_FS_STDIO 1
#if LV_USE_FS_STDIO
    #define LV_FS_STDIO_LETTER 'A'
    #define LV_FS_STDIO_PATH ""
    #define LV_FS_STDIO_CACHE_SIZE 0
#endif

/* Cache de imagens decodificadas (papel de parede, icones): 8 MB */
#define LV_CACHE_DEF_SIZE (8 * 1024 * 1024)

/* Widgets que a interface nao usa */
#define LV_USE_CALENDAR 0
#define LV_USE_KEYBOARD 0
#define LV_USE_LOTTIE 0
#define LV_USE_SPAN 0
#define LV_USE_TABVIEW 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0
#define LV_USE_MENU 0
#define LV_USE_MSGBOX 0
#define LV_USE_SPINBOX 0
#define LV_USE_ROLLER 0
#define LV_USE_DROPDOWN 0
#define LV_USE_ANIMIMAGE 0
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_LED 0
#define LV_USE_SCALE 0

/* Sem exemplos/demos */
#define LV_BUILD_EXAMPLES 0

#endif /*LV_CONF_H*/
