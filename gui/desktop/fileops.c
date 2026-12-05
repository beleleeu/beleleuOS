/*
 * fileops.c - listar pastas e operacoes de arquivo (copiar, mover, excluir,
 * renomear, criar) com area de transferencia, para Arquivos e area de trabalho.
 *
 * A GUI roda como root (precisa do DRM e das entradas); as operacoes de
 * arquivo rodam como o usuario logado, para nao criar arquivos de root na
 * pasta dele e respeitar as permissoes.
 */
#include "ui.h"
#include "fileops.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int cmp_ent(const void * a, const void * b)
{
    const fs_ent_t * x = a, * y = b;
    if(x->is_dir != y->is_dir) return x->is_dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

int fs_list(const char * dir, fs_ent_t ** out, bool hidden)
{
    *out = NULL;
    DIR * d = opendir(dir);
    if(!d) return -1;
    int n = 0, cap = 64;
    fs_ent_t * v = malloc(sizeof(fs_ent_t) * cap);
    if(!v) { closedir(d); return -1; }
    struct dirent * e;
    while((e = readdir(d))) {
        if(!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if(!hidden && e->d_name[0] == '.') continue;
        if(n == cap) {
            if(cap >= 20000) break;
            fs_ent_t * nv = realloc(v, sizeof(fs_ent_t) * cap * 2);
            if(!nv) break;
            v = nv;
            cap *= 2;
        }
        fs_ent_t * it = &v[n];
        snprintf(it->name, sizeof it->name, "%s", e->d_name);
        char p[FS_PATH];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if(stat(p, &st) == 0) {
            it->is_dir = S_ISDIR(st.st_mode);
            it->size = (unsigned long long)st.st_size;
            it->mtime = st.st_mtime;
        }
        else {
            it->is_dir = false;
            it->size = 0;
            it->mtime = 0;
        }
        n++;
    }
    closedir(d);
    qsort(v, (size_t)n, sizeof v[0], cmp_ent);
    *out = v;
    return n;
}

void fs_join(char * out, size_t n, const char * dir, const char * name)
{
    if(!strcmp(dir, "/")) snprintf(out, n, "/%s", name);
    else snprintf(out, n, "%s/%s", dir, name);
}

void fs_parent(char * path)
{
    char * s = strrchr(path, '/');
    if(!s) return;
    if(s == path) path[1] = 0;
    else *s = 0;
}

bool fs_exists(const char * p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

bool fs_is_dir(const char * p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* executa como o usuario logado e espera; retorna o codigo de saida */
static int run_user(char * const argv[])
{
#ifndef _WIN32
    pid_t pid = fork();
    if(pid < 0) return -1;
    if(pid == 0) {
        if(U.uid > 0) {
            if(setgid((gid_t)U.gid) != 0 || setuid((uid_t)U.uid) != 0) _exit(126);
        }
        int devnull = open("/dev/null", O_RDWR);
        if(devnull >= 0) { dup2(devnull, 0); dup2(devnull, 1); }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    while(waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#else
    LV_UNUSED(argv);
    return 0;
#endif
}

static void give_to_user(const char * p)
{
#ifndef _WIN32
    if(U.uid > 0 && chown(p, (uid_t)U.uid, (gid_t)U.gid) != 0) LV_LOG_WARN("chown %s", p);
#else
    LV_UNUSED(p);
#endif
}

/* nome livre: "base", "base 2", "base 3"... (preserva a extensao) */
void fs_unique(char * out, size_t n, const char * dir, const char * name)
{
    fs_join(out, n, dir, name);
    if(!fs_exists(out)) return;
    char stem[200], ext[40] = "";
    snprintf(stem, sizeof stem, "%s", name);
    char * dot = strrchr(stem, '.');
    if(dot && dot != stem) {
        snprintf(ext, sizeof ext, "%s", dot);
        *dot = 0;
    }
    for(int i = 2; i < 1000; i++) {
        char nm[260];
        snprintf(nm, sizeof nm, "%s %d%s", stem, i, ext);
        fs_join(out, n, dir, nm);
        if(!fs_exists(out)) return;
    }
}

bool fs_new_folder(const char * dir, char * created, size_t n)
{
    char p[FS_PATH];
    fs_unique(p, sizeof p, dir, "Nova pasta");
#ifdef _WIN32
    int r = mkdir(p);
#else
    int r = mkdir(p, 0755);
#endif
    if(r != 0) {
        ui_notify(IC_WARN, "Não foi possível criar a pasta", strerror(errno));
        return false;
    }
    give_to_user(p);
    if(created) snprintf(created, n, "%s", p);
    return true;
}

bool fs_new_file(const char * dir, char * created, size_t n)
{
    char p[FS_PATH];
    fs_unique(p, sizeof p, dir, "Novo documento.txt");
    FILE * f = fopen(p, "wx");
    if(!f) {
        ui_notify(IC_WARN, "Não foi possível criar o arquivo", strerror(errno));
        return false;
    }
    fclose(f);
    give_to_user(p);
    if(created) snprintf(created, n, "%s", p);
    return true;
}

bool fs_rename(const char * path, const char * new_name)
{
    if(!new_name[0] || strchr(new_name, '/') || !strcmp(new_name, ".") || !strcmp(new_name, "..")) {
        ui_notify(IC_WARN, "Nome inválido", "O nome não pode ficar vazio nem conter \"/\".");
        return false;
    }
    char dir[FS_PATH], np[FS_PATH];
    snprintf(dir, sizeof dir, "%s", path);
    fs_parent(dir);
    fs_join(np, sizeof np, dir, new_name);
    if(!strcmp(np, path)) return true;
    if(fs_exists(np)) {
        ui_notify(IC_WARN, "Já existe um item com esse nome", new_name);
        return false;
    }
    if(rename(path, np) != 0) {
        ui_notify(IC_WARN, "Não foi possível renomear", strerror(errno));
        return false;
    }
    return true;
}

bool fs_delete(const char * path)
{
    char * argv[] = { "rm", "-rf", "--", (char *)path, NULL };
    if(run_user(argv) != 0 || fs_exists(path)) {
        ui_notify(IC_WARN, "Não foi possível excluir", path_base(path));
        return false;
    }
    return true;
}

static bool copy_or_move(const char * src, const char * dstdir, bool move)
{
    char dst[FS_PATH];
    char dir[FS_PATH];
    snprintf(dir, sizeof dir, "%s", src);
    fs_parent(dir);
    if(move && !strcmp(dir, dstdir)) return true;                 /* mesmo lugar */
    size_t ls = strlen(src);
    if(!strncmp(dstdir, src, ls) && (dstdir[ls] == '/' || !dstdir[ls])) {
        ui_notify(IC_WARN, "Operação impossível", "Não dá para colocar uma pasta dentro dela mesma.");
        return false;
    }
    fs_unique(dst, sizeof dst, dstdir, path_base(src));
    char * cp[] = { "cp", "-a", "--", (char *)src, dst, NULL };
    char * mv[] = { "mv", "--", (char *)src, dst, NULL };
    if(run_user(move ? mv : cp) != 0) {
        ui_notify(IC_WARN, move ? "Não foi possível mover" : "Não foi possível copiar", path_base(src));
        return false;
    }
    return true;
}

/* ----------------------------------------------- area de transferencia */

static char ** g_clip;
static int g_clip_n;
static bool g_clip_cut;

void fs_clip_set(const char * const * paths, int n, bool cut)
{
    for(int i = 0; i < g_clip_n; i++) free(g_clip[i]);
    free(g_clip);
    g_clip = n > 0 ? malloc(sizeof(char *) * n) : NULL;
    g_clip_n = 0;
    for(int i = 0; i < n && g_clip; i++) g_clip[g_clip_n++] = strdup(paths[i]);
    g_clip_cut = cut;
}

bool fs_clip_has(void) { return g_clip_n > 0; }

int fs_clip_paste(const char * dstdir)
{
    int ok = 0;
    for(int i = 0; i < g_clip_n; i++)
        if(copy_or_move(g_clip[i], dstdir, g_clip_cut)) ok++;
    if(g_clip_cut) fs_clip_set(NULL, 0, false);
    return ok;
}
