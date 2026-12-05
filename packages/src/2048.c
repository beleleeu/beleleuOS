/* 2048 - junte os numeros iguais ate chegar a 2048. Setas ou WASD, U desfaz
 * uma jogada, N novo jogo, Q sai. O recorde fica em ~/.2048 */
#include "tela.h"

static int g[4][4], ant[4][4], pontos, pontos_ant, recorde, pode_desfazer;
static char arq[512];

static void le_recorde(void)
{
    const char * h = getenv("HOME");
    snprintf(arq, sizeof arq, "%s/.2048", h ? h : ".");
    FILE * f = fopen(arq, "r");
    if(f) { if(fscanf(f, "%d", &recorde) != 1) recorde = 0; fclose(f); }
}

static void salva_recorde(void)
{
    FILE * f = fopen(arq, "w");
    if(f) { fprintf(f, "%d\n", recorde); fclose(f); }
}

static void sorteia(void)
{
    int livres[16], n = 0;
    for(int i = 0; i < 16; i++) if(!g[i / 4][i % 4]) livres[n++] = i;
    if(!n) return;
    int i = livres[rand() % n];
    g[i / 4][i % 4] = (rand() % 10) ? 2 : 4;
}

/* empurra uma linha para a esquerda; devolve se mudou */
static int empurra(int * c[4])
{
    int v[4] = {0}, n = 0, mudou = 0;
    for(int i = 0; i < 4; i++) if(*c[i]) v[n++] = *c[i];
    for(int i = 0; i + 1 < n; i++) {
        if(v[i] == v[i + 1]) {
            v[i] *= 2;
            pontos += v[i];
            memmove(&v[i + 1], &v[i + 2], sizeof(int) * (size_t)(n - i - 2));
            v[--n] = 0;
        }
    }
    for(int i = 0; i < 4; i++) {
        if(*c[i] != v[i]) mudou = 1;
        *c[i] = v[i];
    }
    return mudou;
}

static int move(int k)
{
    int mudou = 0;
    for(int a = 0; a < 4; a++) {
        int * c[4];
        for(int b = 0; b < 4; b++) {
            switch(k) {
                case K_ESQ:   c[b] = &g[a][b]; break;
                case K_DIR:   c[b] = &g[a][3 - b]; break;
                case K_CIMA:  c[b] = &g[b][a]; break;
                default:      c[b] = &g[3 - b][a]; break;
            }
        }
        mudou |= empurra(c);
    }
    return mudou;
}

static int travado(void)
{
    for(int y = 0; y < 4; y++) for(int x = 0; x < 4; x++) {
        if(!g[y][x]) return 0;
        if(x < 3 && g[y][x] == g[y][x + 1]) return 0;
        if(y < 3 && g[y][x] == g[y + 1][x]) return 0;
    }
    return 1;
}

static int maior(void)
{
    int m = 0;
    for(int i = 0; i < 16; i++) if(g[i / 4][i % 4] > m) m = g[i / 4][i % 4];
    return m;
}

static void desenha(int ox, int oy, const char * msg)
{
    static const char * linha[3] = {
        "┌───────┬───────┬───────┬───────┐",
        "├───────┼───────┼───────┼───────┤",
        "└───────┴───────┴───────┴───────┘",
    };
    tela_ir(ox, oy);
    printf("2048   Pontos: %-7d Recorde: %-7d", pontos, recorde);
    for(int y = 0; y < 4; y++) {
        tela_ir(ox, oy + 2 + y * 4);
        fputs(linha[y ? 1 : 0], stdout);
        for(int r = 0; r < 3; r++) {
            tela_ir(ox, oy + 3 + y * 4 + r);
            for(int x = 0; x < 4; x++) {
                fputs("│", stdout);
                int v = g[y][x];
                if(r == 1 && v) printf("%5d  ", v);
                else if(v >= 128) fputs(r == 0 ? " ░░░░░ " : " ░░░░░ ", stdout);
                else fputs("       ", stdout);
            }
            fputs("│", stdout);
        }
    }
    tela_ir(ox, oy + 18);
    fputs(linha[2], stdout);
    tela_ir(ox, oy + 20);
    printf("%-60s", msg);
    tela_ir(ox, oy + 21);
    fputs("setas/WASD jogam   U desfaz   N novo jogo   Q sai", stdout);
    fflush(stdout);
}

int main(void)
{
    srand((unsigned)time(NULL));
    le_recorde();
    int cols, rows;
    tela_tamanho(&cols, &rows);
    if(cols < 50 || rows < 22) { fputs("Terminal pequeno demais (minimo 50x22).\n", stderr); return 1; }
    tela_inicio();
    int ox = (cols - 52) / 2, oy = (rows - 22) / 2;
    if(ox < 0) ox = 0;
    if(oy < 0) oy = 0;
novo:
    memset(g, 0, sizeof g);
    pontos = 0; pode_desfazer = 0;
    sorteia(); sorteia();
    int ganhou = 0;
    const char * msg = "";
    fputs("\x1b[2J", stdout);
    for(;;) {
        desenha(ox, oy, msg);
        int k = tela_tecla(-1);
        if(k == K_SAIR) break;
        if(k == 'n' || k == 'N') goto novo;
        if((k == 'u' || k == 'U') && pode_desfazer) {
            memcpy(g, ant, sizeof g); pontos = pontos_ant; pode_desfazer = 0;
            msg = "Jogada desfeita.";
            continue;
        }
        if(k != K_CIMA && k != K_BAIXO && k != K_ESQ && k != K_DIR) continue;
        int tmp[4][4], tp = pontos;
        memcpy(tmp, g, sizeof g);
        if(!move(k)) { msg = "Nada mexe para esse lado."; continue; }
        memcpy(ant, tmp, sizeof g); pontos_ant = tp; pode_desfazer = 1;
        sorteia();
        msg = "";
        if(pontos > recorde) { recorde = pontos; salva_recorde(); }
        if(!ganhou && maior() >= 2048) { ganhou = 1; msg = "2048! Voce venceu. Pode continuar jogando."; }
        if(travado()) {
            desenha(ox, oy, "Sem jogadas. U desfaz, N joga de novo, Q sai.");
            int r;
            while((r = tela_tecla(-1)) != 'n' && r != 'N' && r != 'u' && r != 'U' && r != K_SAIR) {}
            if(r == K_SAIR) break;
            if(r == 'n' || r == 'N') goto novo;
            memcpy(g, ant, sizeof g); pontos = pontos_ant; pode_desfazer = 0;
            msg = "Jogada desfeita.";
        }
    }
    tela_fim();
    printf("Fim de jogo: %d pontos (recorde %d)\n", pontos, recorde);
    return 0;
}
