/*
 * apps_ext.c - lista de aplicativos: os internos (ui.c) + os externos de
 * verdade instalados no sistema (Firefox, Discord, Spotify...).
 *
 * Um app externo so entra na lista se o executavel existir no PATH; nada de
 * icone de app que nao abre. As janelas deles (Wayland) chegam do labwc pelo
 * protocolo wlr-foreign-toplevel (wl.c chama ui_xw_update/ui_xw_closed); com
 * isso a dock mostra o ponto de "aberto", foca, minimiza e fecha.
 *
 * Janela de um app que nao esta no catalogo (ex.: algo instalado pelo
 * terminal) ganha uma entrada propria enquanto estiver aberta, com o nome do
 * app_id, so para aparecer na dock - nao da para fixar porque nao sabemos
 * como abrir de novo.
 */
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#include <unistd.h>
#endif

extern const app_t ui_builtin_apps[];
extern const int ui_n_builtin_apps;

app_t ui_apps[MAX_APPS];
int ui_n_apps;

typedef struct {
    const char * id, * name, * icon;
    uint32_t c1, c2;
    const char * bins;       /* executaveis aceitos, em ordem de preferencia */
    const char * wl_ids;
} ext_def_t;

static const ext_def_t CATALOG[] = {
    { "navegador", "Navegador",  IC_GLOBE,   0x7DB4FF, 0x1F6FEB, "beleleu-navegador",
      "org.beleleu.Navegador|beleleu-navegador" },
    { "firefox",  "Firefox",     IC_FIREFOX, 0xFFB341, 0xE8461E, "firefox-esr|firefox",
      "firefox-esr|firefox|org.mozilla.firefox|Navigator" },
    { "chromium", "Chromium",    IC_CHROME,  0x7DB4FF, 0x1A62D8, "chromium|chromium-browser", "chromium|chromium-browser" },
    { "discord",  "Discord",     IC_DISCORD, 0x8C9EFF, 0x4752C4, "discord|Discord", "discord|Discord" },
    { "spotify",  "Spotify",     IC_SPOTIFY, 0x3BE477, 0x12873B, "spotify", "spotify|Spotify" },
    { "steam",    "Steam",       IC_STEAM,   0x4B7FB0, 0x16202D, "steam", "steam|Steam" },
    { "vlc",      "VLC",         IC_PLAY,    0xFFA449, 0xE0640B, "vlc", "vlc|org.videolan.VLC" },
    { "office",   "LibreOffice", IC_FILE_TEXT, 0x4FC08D, 0x14794A, "libreoffice",
      "libreoffice|soffice|libreoffice-startcenter|libreoffice-writer|libreoffice-calc|libreoffice-impress" },
    { "gimp",     "GIMP",        IC_BRUSH,   0xB7A48F, 0x5C4B3A, "gimp", "gimp|gimp-2.10|org.gimp.GIMP" },
    { "vscode",   "VS Code",     IC_CODE,    0x4FB3F6, 0x0B6BC2, "code", "code|Code|code-url-handler" },
};
#define N_CATALOG (int)(sizeof CATALOG / sizeof CATALOG[0])

/* caminho do executavel encontrado (o exec aponta para ca) */
static char g_exec[MAX_APPS][128];
/* apps "so janela" criados em tempo de execucao */
static char g_dyn_id[MAX_APPS][16], g_dyn_name[MAX_APPS][40], g_dyn_wl[MAX_APPS][64];

static bool find_bin(const char * list, char * out, size_t n)
{
#ifndef _WIN32
    const char * dirs[] = { "/usr/local/bin", "/usr/bin", "/bin", "/usr/games", "/snap/bin", NULL };
    char tmp[160];
    snprintf(tmp, sizeof tmp, "%s", list);
    for(char * save = NULL, * b = strtok_r(tmp, "|", &save); b; b = strtok_r(NULL, "|", &save))
        for(int d = 0; dirs[d]; d++) {
            char p[200];
            snprintf(p, sizeof p, "%s/%s", dirs[d], b);
            if(access(p, X_OK) == 0) {
                snprintf(out, n, "%s", p);
                return true;
            }
        }
    return false;
#else
    /* previa no Windows: finge que os principais estao instalados */
    if(strstr(list, "navegador") || strstr(list, "firefox") || strstr(list, "discord") || strstr(list, "spotify")) {
        snprintf(out, n, "%s", list);
        return true;
    }
    return false;
#endif
}

static bool id_matches(const char * list, const char * app_id);

static void set_catalog_app(int k, const ext_def_t * d)
{
    ui_apps[k] = (app_t){
        .id = d->id, .name = d->name, .icon = d->icon, .build = NULL,
        .w = 0, .h = 0, .multi = true, .in_menu = true, .c1 = d->c1, .c2 = d->c2,
        .exec = g_exec[k], .wl_ids = d->wl_ids,
    };
}

/* procura no disco os apps do catalogo que ainda nao estao na lista;
 * os indices ja existentes nao mudam (a dock e as janelas guardam indices) */
bool ui_apps_rescan(void)
{
    bool added = false;
    for(int i = 0; i < N_CATALOG; i++) {
        const ext_def_t * d = &CATALOG[i];
        if(ui_app_index(d->id) >= 0) continue;
        char exe[128];
        if(!find_bin(d->bins, exe, sizeof exe)) continue;
        /* ja havia janela dele como app "so janela": vira o app de verdade */
        int k = -1;
        for(int j = ui_n_builtin_apps; j < ui_n_apps; j++)
            if(!ui_apps[j].exec && ui_apps[j].wl_ids && id_matches(d->wl_ids, ui_apps[j].wl_ids)) { k = j; break; }
        if(k < 0) {
            if(ui_n_apps >= MAX_APPS) break;
            k = ui_n_apps++;
        }
        snprintf(g_exec[k], sizeof g_exec[0], "%s", exe);
        set_catalog_app(k, d);
        added = true;
    }
    return added;
}

void ui_apps_init(void)
{
    static bool done;
    if(done) return;
    done = true;
    ui_n_apps = 0;
    for(int i = 0; i < ui_n_builtin_apps && ui_n_apps < MAX_APPS; i++) ui_apps[ui_n_apps++] = ui_builtin_apps[i];
#ifndef _WIN32
    /* "Instalar beleleuOS" so no live (o instalador some do sistema instalado) */
    int k = ui_app_index("instalar");
    if(k >= 0)
        ui_apps[k].in_menu = access("/run/live/medium", F_OK) == 0 &&
                             access("/usr/lib/beleleu/beleleu-instalar", X_OK) == 0;
#endif
    ui_apps_rescan();
}

int ui_app_index(const char * id)
{
    for(int i = 0; i < ui_n_apps; i++)
        if(!strcmp(ui_apps[i].id, id)) return i;
    return -1;
}

bool ui_ext_catalog(const char * id, const char ** name, const char ** icon, uint32_t * c1, uint32_t * c2)
{
    for(int i = 0; i < N_CATALOG; i++)
        if(!strcmp(CATALOG[i].id, id)) {
            if(name) *name = CATALOG[i].name;
            if(icon) *icon = CATALOG[i].icon;
            if(c1) *c1 = CATALOG[i].c1;
            if(c2) *c2 = CATALOG[i].c2;
            return true;
        }
    return false;
}

/* ------------------------------------------------------ janelas externas */

typedef struct {
    void * h;
    char app_id[64];
    bool active, minimized;
    int app;                 /* indice em ui_apps ou -1 */
} xwin_t;

#define MAX_XW 48
static xwin_t g_xw[MAX_XW];
static int g_nxw;
static ui_xw_ops_t g_ops;

void ui_xw_set_ops(const ui_xw_ops_t * ops) { g_ops = *ops; }

static bool id_matches(const char * list, const char * app_id)
{
    if(!list || !app_id[0]) return false;
    const char * p = list;
    size_t n = strlen(app_id);
    while(*p) {
        const char * e = strchr(p, '|');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if(len == n && !strncasecmp(p, app_id, n)) return true;
        if(!e) break;
        p = e + 1;
    }
    return false;
}

/* entrada "so janela" para um app_id desconhecido */
static int dyn_app(const char * app_id)
{
    for(int i = ui_n_builtin_apps; i < ui_n_apps; i++)
        if(id_matches(ui_apps[i].wl_ids, app_id)) return i;
    if(ui_n_apps >= MAX_APPS) return -1;
    int k = ui_n_apps;
    snprintf(g_dyn_wl[k], sizeof g_dyn_wl[0], "%s", app_id);
    /* id interno: "x:" + comeco do app_id (nao colide com os do catalogo) */
    snprintf(g_dyn_id[k], sizeof g_dyn_id[0], "x:%.13s", app_id);
    /* nome: ultimo pedaco de "org.algo.Nome", com a primeira letra maiuscula */
    const char * base = strrchr(app_id, '.');
    base = base && base[1] ? base + 1 : app_id;
    snprintf(g_dyn_name[k], sizeof g_dyn_name[0], "%s", base);
    g_dyn_name[k][0] = (char)toupper((unsigned char)g_dyn_name[k][0]);
    ui_apps[k] = (app_t){
        .id = g_dyn_id[k], .name = g_dyn_name[k], .icon = IC_BOX, .build = NULL,
        .multi = true, .in_menu = false, .c1 = 0x8A94A6, .c2 = 0x4B5563,
        .exec = NULL, .wl_ids = g_dyn_wl[k],
    };
    ui_n_apps++;
    return k;
}

static int app_for(const char * app_id)
{
    if(!app_id[0] || !strcmp(app_id, "beleleu-desktop")) return -1;   /* a propria interface */
    for(int i = ui_n_builtin_apps; i < ui_n_apps; i++)
        if(id_matches(ui_apps[i].wl_ids, app_id)) return i;
    return dyn_app(app_id);
}

static xwin_t * xw_find(void * h)
{
    for(int i = 0; i < g_nxw; i++) if(g_xw[i].h == h) return &g_xw[i];
    return NULL;
}

void ui_xw_update(void * h, const char * app_id, const char * title, bool active, bool minimized)
{
    LV_UNUSED(title);
    xwin_t * w = xw_find(h);
    if(!w) {
        if(g_nxw >= MAX_XW) return;
        w = &g_xw[g_nxw++];
        memset(w, 0, sizeof *w);
        w->h = h;
        w->app = -1;
    }
    bool changed = strcmp(w->app_id, app_id) || w->active != active || w->minimized != minimized;
    if(!changed && w->app >= 0) return;          /* so o titulo mudou: a dock nao muda */
    snprintf(w->app_id, sizeof w->app_id, "%s", app_id);
    w->active = active;
    w->minimized = minimized;
    w->app = app_for(w->app_id);
    shell_dock_refresh();
}

void ui_xw_closed(void * h)
{
    xwin_t * w = xw_find(h);
    if(!w) return;
    *w = g_xw[--g_nxw];
    shell_dock_refresh();
}

int ui_ext_windows(int app)
{
    int n = 0;
    for(int i = 0; i < g_nxw; i++) if(g_xw[i].app == app) n++;
    return n;
}

bool ui_ext_active(int app)
{
    for(int i = 0; i < g_nxw; i++) if(g_xw[i].app == app && g_xw[i].active && !g_xw[i].minimized) return true;
    return false;
}

bool ui_ext_all_minimized(int app)
{
    bool any = false;
    for(int i = 0; i < g_nxw; i++)
        if(g_xw[i].app == app) {
            any = true;
            if(!g_xw[i].minimized) return false;
        }
    return any;
}

const char * ui_ext_active_name(void)
{
    for(int i = 0; i < g_nxw; i++)
        if(g_xw[i].active && !g_xw[i].minimized && g_xw[i].app >= 0) return ui_apps[g_xw[i].app].name;
    return NULL;
}

void ui_ext_launch(int app)
{
    if(!ui_app_external(app) || !ui_apps[app].exec) return;
    char * argv[] = { (char *)ui_apps[app].exec, NULL };
    if(run_argv(argv, false) != 0) ui_notify(IC_WARN, "Não foi possível abrir", ui_apps[app].name);
}

void ui_ext_click(int app, bool toggle)
{
    int n = ui_ext_windows(app);
    if(n == 0 || !g_ops.activate) {
        ui_ext_launch(app);
        return;
    }
    /* em foco: minimiza todas; senao traz todas (a ultima recebe o foco) */
    bool active = toggle && ui_ext_active(app);
    for(int i = 0; i < g_nxw; i++) {
        if(g_xw[i].app != app) continue;
        if(active) { if(g_ops.minimize) g_ops.minimize(g_xw[i].h); }
        else g_ops.activate(g_xw[i].h);
    }
}

void ui_ext_minimize_others(int keep)
{
    if(!g_ops.minimize) return;
    for(int i = 0; i < g_nxw; i++)
        if(g_xw[i].app != keep && !g_xw[i].minimized) g_ops.minimize(g_xw[i].h);
}

void ui_ext_show_all(void)
{
    if(!g_ops.activate) return;
    for(int i = 0; i < g_nxw; i++) if(g_xw[i].minimized) g_ops.activate(g_xw[i].h);
}

void ui_ext_close(int app)
{
    if(!g_ops.close) return;
    for(int i = 0; i < g_nxw; i++) if(g_xw[i].app == app) g_ops.close(g_xw[i].h);
}
