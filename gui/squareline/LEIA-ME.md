# Export do SquareLine Studio

Coloque aqui os arquivos gerados pelo SquareLine Studio 1.5.4
(Export > Export UI Files), sem alterar: `ui.c`, `ui.h`, `ui_helpers.c/h`,
`ui_events.c/h`, `screens/`, `components/`, `images/`, `fonts/`...

O `gui/CMakeLists.txt` compila todos os `.c` desta pasta (recursivo) e
define `HAVE_SQUARELINE`; o `main.c` chama `ui_init()` depois do splash.

Configuracao do projeto SquareLine: LVGL 9.x, 1920x1080, profundidade de
cor 32 bits.
