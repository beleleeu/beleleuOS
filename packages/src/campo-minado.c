/* campo-minado - abra todas as casas sem bombas.
 * Setas/WASD movem, Enter ou Espaco abre, F marca bandeira, N novo, Q sai.
 * Uso: campo-minado [facil|medio|dificil] */
#include "tela.h"

#define MW 30
#define MH 16

static int W, H, NB, bomba[MH][MW], aberta[MH][MW], marca[MH][MW], cx, cy, primeiro, abertas, marcas;

static int vizinhas(int x, int y)
{
    int n = 0;
    for(int j = -1; j <= 1; j++) for(int i = -1; i <= 1; i++) {
        int a = x + i, b = y + j;
        if(a >= 0 && b >= 0 && a < W && b < H && bomba[b][a]) n++;
    }
    return n;
}

/* as bombas so sao postas depois do 1o clique, longe dele */
static void planta(int sx, int sy)
{
    int n = 0;
    while(n < NB) {
        int x = rand() % W, y = rand() % H;
        if(bomba[y][x] || (abs(x - sx) <= 1 && abs(y - sy) <= 1)) continue;
        bomba[y][x] = 1;
        n++;
    }
}

static void abre(int x0, int y0)
{
    static int pilha[MW * MH * 8 + 1][2];   /* cada casa aberta empilha no maximo 8 */
    int n = 0;
    pilha[n][0] = x0; pilha[n][1] = y0; n++;
    while(n) {
        n--;
        int x = pilha[n][0], y = pilha[n][1];
        if(x < 0 || y < 0 || x >= W || y >= H || aberta[y][x] || marca[y][x]) continue;
        aberta[y][x] = 1;
        abertas++;
        if(vizinhas(x, y) == 0)
            for(int j = -1; j <= 1; j++) for(int i = -1; i <= 1; i++)
                if((i || j) && n < MW * MH * 8) { pilha[n][0] = x + i; pilha[n][1] = y + j; n++; }
    }
}

static void desenha(int ox, int oy, int fim, const char * msg)
{
    tela_ir(ox, oy);
    printf("Campo minado  Bombas: %-3d Bandeiras: %-3d", NB, marcas);
    for(int y = 0; y < H; y++) {
        tela_ir(ox, oy + 2 + y);
        for(int x = 0; x < W; x++) {
            int sel = (x == cx && y == cy);
            fputs(sel ? "[" : " ", stdout);
            if(aberta[y][x]) {
                int v = vizinhas(x, y);
                if(bomba[y][x]) fputs("*", stdout);
                else if(v) printf("%d", v);
                else fputs(" ", stdout);
            }
            else if(fim && bomba[y][x]) fputs(marca[y][x] ? "F" : "*", stdout);
            else if(marca[y][x]) fputs(fim ? "X" : "F", stdout);
            else fputs("░", stdout);
            fputs(sel ? "]" : " ", stdout);
        }
    }
    tela_ir(ox, oy + H + 3);
    printf("%-70s", msg);
    tela_ir(ox, oy + H + 4);
    fputs("setas movem  Enter abre  F bandeira  N novo  Q sai", stdout);
    fflush(stdout);
}

int main(int argc, char ** argv)
{
    W = 9; H = 9; NB = 10;
    if(argc > 1 && !strcmp(argv[1], "medio")) { W = 16; H = 16; NB = 40; }
    if(argc > 1 && !strcmp(argv[1], "dificil")) { W = 30; H = 16; NB = 99; }
    srand((unsigned)time(NULL));
    int cols, rows;
    tela_tamanho(&cols, &rows);
    if(cols < W * 3 || rows < H + 5) {
        if(W > 9) { W = 9; H = 9; NB = 10; }
        if(cols < W * 3 || rows < H + 5) { fputs("Terminal pequeno demais.\n", stderr); return 1; }
        fputs("Terminal pequeno: usando o modo facil.\n", stderr);
        sleep(1);
    }
    tela_inicio();
    int ox = (cols - W * 3) / 2, oy = (rows - (H + 5)) / 2;
    if(ox < 0) ox = 0;
    if(oy < 0) oy = 0;
novo:
    memset(bomba, 0, sizeof bomba); memset(aberta, 0, sizeof aberta); memset(marca, 0, sizeof marca);
    cx = W / 2; cy = H / 2; primeiro = 1; abertas = 0; marcas = 0;
    long t0 = 0;
    fputs("\x1b[2J", stdout);
    const char * msg = "Boa sorte!";
    for(;;) {
        desenha(ox, oy, 0, msg);
        int k = tela_tecla(-1);
        if(k == K_SAIR) goto fim;
        if(k == 'n' || k == 'N') goto novo;
        if(k == K_CIMA && cy > 0) cy--;
        if(k == K_BAIXO && cy < H - 1) cy++;
        if(k == K_ESQ && cx > 0) cx--;
        if(k == K_DIR && cx < W - 1) cx++;
        if((k == 'f' || k == 'F') && !aberta[cy][cx]) {
            marca[cy][cx] = !marca[cy][cx];
            marcas += marca[cy][cx] ? 1 : -1;
        }
        if(k == K_ENTER && !aberta[cy][cx] && !marca[cy][cx]) {
            if(primeiro) { planta(cx, cy); primeiro = 0; t0 = tela_ms(); }
            if(bomba[cy][cx]) {
                aberta[cy][cx] = 1;
                desenha(ox, oy, 1, "BUM! Era uma bomba. N joga de novo, Q sai.");
                break;
            }
            abre(cx, cy);
            if(abertas == W * H - NB) {
                static char m[96];
                snprintf(m, sizeof m, "Voce venceu em %ld segundos! N joga de novo, Q sai.",
                         (tela_ms() - t0) / 1000);
                desenha(ox, oy, 1, m);
                break;
            }
        }
        msg = "";
    }
    for(;;) {
        int k = tela_tecla(-1);
        if(k == 'n' || k == 'N') goto novo;
        if(k == K_SAIR) break;
    }
fim:
    tela_fim();
    return 0;
}
