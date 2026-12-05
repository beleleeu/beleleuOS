#ifndef BELELEU_FILEOPS_H
#define BELELEU_FILEOPS_H
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define FS_PATH 1024

typedef struct {
    char name[256];
    bool is_dir;
    unsigned long long size;
    time_t mtime;
} fs_ent_t;

int fs_list(const char * dir, fs_ent_t ** out, bool hidden);   /* -1 erro; libere com free */
void fs_join(char * out, size_t n, const char * dir, const char * name);
void fs_parent(char * path);
bool fs_exists(const char * p);
bool fs_is_dir(const char * p);
void fs_unique(char * out, size_t n, const char * dir, const char * name);
bool fs_new_folder(const char * dir, char * created, size_t n);
bool fs_new_file(const char * dir, char * created, size_t n);
bool fs_rename(const char * path, const char * new_name);
bool fs_delete(const char * path);
void fs_clip_set(const char * const * paths, int n, bool cut);
bool fs_clip_has(void);
int fs_clip_paste(const char * dstdir);

/* imagens (imgutil.c) */
#include "lvgl.h"
uint32_t * img_decode(const char * path, int32_t * w, int32_t * h, char * err, size_t errn);
uint32_t * img_scale(const uint32_t * src, int32_t sw, int32_t sh, int32_t dw, int32_t dh);
lv_image_dsc_t * img_dsc_wrap(uint32_t * px, int32_t w, int32_t h, bool alpha);
void img_dsc_free(lv_image_dsc_t * d);
void img_attach(lv_obj_t * img, lv_image_dsc_t * d);

#endif
