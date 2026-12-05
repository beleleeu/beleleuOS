/*
 * labwc.c - mantem as margens do labwc iguais a barra e a dock
 *
 * A area de trabalho do beleleuOS e uma janela no fundo; para que janelas
 * maximizadas (Firefox, Discord...) nao cubram a barra de cima nem a dock,
 * o labwc reserva essas faixas (<margin> no rc.xml). Como a altura muda com
 * a escala, o tamanho da dock e o "esconder automaticamente", a interface
 * gera o rc.xml a partir do modelo e pede ao labwc para reler (SIGHUP).
 *
 * beleleu-wl-session cria $BELELEU_LABWC_DIR e roda "labwc -C" nele.
 * No modelo, @TOP@ e @BOTTOM@ viram os pixels reservados.
 */
#include "ui.h"

#if defined(__linux__)
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TEMPLATE "/usr/share/beleleu/labwc/rc.xml"

static char * slurp(const char * path, size_t max)
{
    FILE * f = fopen(path, "r");
    if(!f) return NULL;
    char * b = malloc(max + 1);
    size_t n = b ? fread(b, 1, max, f) : 0;
    fclose(f);
    if(b) b[n] = 0;
    return b;
}

void labwc_sync_margins(void)
{
    if(!U.wayland) return;
    const char * dir = getenv("BELELEU_LABWC_DIR");
    if(!dir || !*dir) return;

    char * tpl = slurp(TEMPLATE, 60000);
    if(!tpl) {
        LV_LOG_WARN("sem modelo %s", TEMPLATE);
        return;
    }
    char top[16], bottom[16];
    snprintf(top, sizeof top, "%d", (int)shell_top_h());
    snprintf(bottom, sizeof bottom, "%d", (int)shell_bottom_reserved());

    /* troca os marcadores */
    size_t cap = strlen(tpl) + 256;
    char * out = malloc(cap);
    if(!out) { free(tpl); return; }
    size_t o = 0;
    for(const char * p = tpl; *p && o + 20 < cap;) {
        const char * v = NULL;
        size_t skip = 0;
        if(!strncmp(p, "@TOP@", 5)) { v = top; skip = 5; }
        else if(!strncmp(p, "@BOTTOM@", 8)) { v = bottom; skip = 8; }
        if(v) {
            o += (size_t)snprintf(out + o, cap - o, "%s", v);
            p += skip;
        }
        else out[o++] = *p++;
    }
    out[o] = 0;
    free(tpl);

    char path[300], tmp[310];
    snprintf(path, sizeof path, "%s/rc.xml", dir);
    char * cur = slurp(path, 60000);
    bool same = cur && !strcmp(cur, out);
    free(cur);
    if(same) { free(out); return; }

    snprintf(tmp, sizeof tmp, "%s.novo", path);
    FILE * f = fopen(tmp, "w");
    bool ok = f && fputs(out, f) >= 0;
    if(f && fclose(f) != 0) ok = false;
    free(out);
    if(!ok || rename(tmp, path) != 0) {
        LV_LOG_WARN("nao consegui gravar %s", path);
        unlink(tmp);
        return;
    }
    const char * pid = getenv("LABWC_PID");
    int p = pid ? atoi(pid) : 0;
    if(p > 1) kill(p, SIGHUP);          /* = labwc --reconfigure */
}
#else
void labwc_sync_margins(void) {}
#endif
