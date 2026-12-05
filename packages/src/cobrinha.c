/* cobrinha - jogo da cobrinha para o Terminal do beleleuOS.
 * Setas ou WASD movem, P pausa, Q sai. O recorde fica em ~/.cobrinha */
#include "tela.h"

#define MAXW 60
#define MAXH 22

static int W, H, px[MAXW * MAXH], py[MAXW * MAXH], len, dx, dy, fx, fy, pontos, recorde;
static char mapa[MAXH][MAXW];

static char arq_recorde[512];

static void le_recorde(void)
{
    const char * h = getenv("HOME");
    snprintf(arq_recorde, sizeof arq_recorde, "%s/.cobrinha", h ? h : ".");
    FILE * f = fopen(arq_recorde, "r");
    if(f) { if(fscanf(f, "%d", &recorde) != 1) recorde = 0; fclose(f); }
}

static void salva_recorde(void)
{
    FILE * f = fopen(arq_recorde, "w");
    if(f) { fprintf(f, "%d\n", recorde); fclose(f); }
}

static void nova_fruta(void)
{
    if(len >= W * H) return;
    do { fx = rand() % W; fy = rand() % H; } while(mapa[fy][fx]);
}

static void desenha_borda(int ox, int oy)
{
    tela_ir(ox, oy);
    fputs("┌", stdout);
    for(int x = 0; x < W * 2; x++) fputs("─", stdout);
    fputs("┐", stdout);
    for(int y = 0; y < H; y++) {
        tela_ir(ox, oy + 1 + y); fputs("│", stdout);
        tela_ir(ox + 1 + W * 2, oy + 1 + y); fputs("│", stdout);
    }
    tela_ir(ox, oy + H + 1);
    fputs("└", stdout);
    for(int x = 0; x < W * 2; x++) fputs("─", stdout);
    fputs("┘", stdout);
}

static void celula(int ox, int oy, int x, int y, const char * s)
{
    tela_ir(ox + 1 + x * 2, oy + 1 + y);
    fputs(s, stdout);
}

static int jogo(int ox, int oy)
{
    memset(mapa, 0, sizeof mapa);
    len = 3; dx = 1; dy = 0; pontos = 0;
    for(int i = 0; i < len; i++) { px[i] = W / 2 - i; py[i] = H / 2; mapa[py[i]][px[i]] = 1; }
    fputs("\x1b[2J", stdout);
    desenha_borda(ox, oy);
    for(int i = 0; i < len; i++) celula(ox, oy, px[i], py[i], i ? "▓▓" : "██");
    nova_fruta();
    celula(ox, oy, fx, fy, "()");
    int pausa = 0, ndx = dx, ndy = dy;
    long prox = tela_ms();
    for(;;) {
        tela_ir(ox, oy + H + 2);
        printf("Pontos: %-5d Recorde: %-5d %s", pontos, recorde,
               pausa ? "PAUSA - P continua      " : "setas mexem, P pausa, Q sai");
        fflush(stdout);
        int vel = 140 - len * 2;
        if(vel < 60) vel = 60;
        long agora = tela_ms();
        int k = tela_tecla(prox > agora ? (int)(prox - agora) : 0);
        if(k == K_SAIR) return 0;
        if(k == 'p' || k == 'P') { pausa = !pausa; prox = tela_ms() + vel; continue; }
        if(k == K_CIMA && dy == 0) { ndx = 0; ndy = -1; }
        if(k == K_BAIXO && dy == 0) { ndx = 0; ndy = 1; }
        if(k == K_ESQ && dx == 0) { ndx = -1; ndy = 0; }
        if(k == K_DIR && dx == 0) { ndx = 1; ndy = 0; }
        if(pausa || tela_ms() < prox) continue;
        prox = tela_ms() + vel;
        dx = ndx; dy = ndy;
        int nx = px[0] + dx, ny = py[0] + dy;
        int come = (nx == fx && ny == fy);
        /* a ponta do rabo sai antes, entao andar para onde ela estava vale */
        if(!come) mapa[py[len - 1]][px[len - 1]] = 0;
        if(nx < 0 || ny < 0 || nx >= W || ny >= H || mapa[ny][nx]) return 1;
        if(!come) celula(ox, oy, px[len - 1], py[len - 1], "  ");
        else { len++; pontos += 10; }
        memmove(&px[1], &px[0], sizeof(int) * (len - 1));
        memmove(&py[1], &py[0], sizeof(int) * (len - 1));
        px[0] = nx; py[0] = ny;
        mapa[ny][nx] = 1;
        celula(ox, oy, px[1], py[1], "▓▓");
        celula(ox, oy, nx, ny, "██");
        if(come) {
            if(len >= W * H) return 1;
            nova_fruta();
            celula(ox, oy, fx, fy, "()");
        }
    }
}

int main(void)
{
    srand((unsigned)time(NULL));
    le_recorde();
    int cols, rows;
    tela_tamanho(&cols, &rows);
    W = (cols - 2) / 2; H = rows - 4;
    if(W > MAXW) W = MAXW;
    if(H > MAXH) H = MAXH;
    if(W < 10 || H < 8) { fputs("Terminal pequeno demais (minimo 22x12).\n", stderr); return 1; }
    tela_inicio();
    int ox = (cols - (W * 2 + 2)) / 2, oy = (rows - (H + 3)) / 2;
    if(ox < 0) ox = 0;
    if(oy < 0) oy = 0;
    for(;;) {
        if(!jogo(ox, oy)) break;
        if(pontos > recorde) { recorde = pontos; salva_recorde(); }
        tela_ir(ox + W - 9, oy + H / 2);
        printf(" FIM: %d pontos ", pontos);
        tela_ir(ox + W - 13, oy + H / 2 + 1);
        fputs(" Enter joga de novo, Q sai ", stdout);
        fflush(stdout);
        int k;
        while((k = tela_tecla(-1)) != K_ENTER && k != K_SAIR) {}
        if(k == K_SAIR) break;
    }
    tela_fim();
    printf("Ate a proxima! Recorde: %d\n", recorde);
    return 0;
}
