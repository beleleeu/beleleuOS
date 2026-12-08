/* Icones (Font Awesome 5 Free, solid) presentes nas fontes bl_inter_* e bl_icons_*.
 * A lista de codigos tem que bater com ICONS em tools/gen-fonts.sh. */
#ifndef BELELEU_ICONS_H
#define BELELEU_ICONS_H

#define IC_TERMINAL     "\xEF\x84\xA0" /* f120 */
#define IC_FOLDER       "\xEF\x81\xBB" /* f07b */
#define IC_FOLDER_OPEN  "\xEF\x81\xBC" /* f07c */
#define IC_FILE         "\xEF\x85\x9B" /* f15b */
#define IC_FILE_TEXT    "\xEF\x85\x9C" /* f15c */
#define IC_IMAGE        "\xEF\x80\xBE" /* f03e */
#define IC_COG          "\xEF\x80\x93" /* f013 */
#define IC_SLIDERS      "\xEF\x87\x9E" /* f1de */
#define IC_CALC         "\xEF\x87\xAC" /* f1ec */
#define IC_NOTE         "\xEF\x89\x89" /* f249 */
#define IC_EDIT         "\xEF\x81\x84" /* f044 */
#define IC_CHART        "\xEF\x88\x81" /* f201 */
#define IC_TASKS        "\xEF\x82\xAE" /* f0ae */
#define IC_INFO         "\xEF\x81\x9A" /* f05a */
#define IC_DESKTOP      "\xEF\x84\x88" /* f108 */
#define IC_WIFI         "\xEF\x87\xAB" /* f1eb */
#define IC_WIRED        "\xEF\x9B\xBF" /* f6ff */
#define IC_BAT_FULL     "\xEF\x89\x80" /* f240 */
#define IC_BAT_HALF     "\xEF\x89\x82" /* f242 */
#define IC_BAT_LOW      "\xEF\x89\x83" /* f243 */
#define IC_BAT_EMPTY    "\xEF\x89\x84" /* f244 */
#define IC_BOLT         "\xEF\x83\xA7" /* f0e7 */
#define IC_BELL         "\xEF\x83\xB3" /* f0f3 */
#define IC_POWER        "\xEF\x80\x91" /* f011 */
#define IC_REDO         "\xEF\x80\x9E" /* f01e */
#define IC_SIGNOUT      "\xEF\x8B\xB5" /* f2f5 */
#define IC_LOCK         "\xEF\x80\xA3" /* f023 */
#define IC_SEARCH       "\xEF\x80\x82" /* f002 */
#define IC_CLOSE        "\xEF\x80\x8D" /* f00d */
#define IC_WIN_MIN      "\xEF\x8B\x91" /* f2d1 */
#define IC_WIN_MAX      "\xEF\x8B\x90" /* f2d0 */
#define IC_WIN_RESTORE  "\xEF\x8B\x92" /* f2d2 */
#define IC_PLUS         "\xEF\x81\xA7" /* f067 */
#define IC_MINUS        "\xEF\x81\xA8" /* f068 */
#define IC_ARROW_LEFT   "\xEF\x81\xA0" /* f060 */
#define IC_ARROW_UP     "\xEF\x81\xA2" /* f062 */
#define IC_ARROW_RIGHT  "\xEF\x81\xA1" /* f061 */
#define IC_HOME         "\xEF\x80\x95" /* f015 */
#define IC_TRASH        "\xEF\x87\xB8" /* f1f8 */
#define IC_COPY         "\xEF\x83\x85" /* f0c5 */
#define IC_PASTE        "\xEF\x83\xAA" /* f0ea */
#define IC_CUT          "\xEF\x83\x84" /* f0c4 */
#define IC_PEN          "\xEF\x8C\x84" /* f304 */
#define IC_SAVE         "\xEF\x83\x87" /* f0c7 */
#define IC_CHECK        "\xEF\x80\x8C" /* f00c */
#define IC_CHEV_LEFT    "\xEF\x81\x93" /* f053 */
#define IC_CHEV_RIGHT   "\xEF\x81\x94" /* f054 */
#define IC_SYNC         "\xEF\x80\xA1" /* f021 */
#define IC_KEYBOARD     "\xEF\x84\x9C" /* f11c */
#define IC_USER         "\xEF\x80\x87" /* f007 */
#define IC_CPU          "\xEF\x8B\x9B" /* f2db */
#define IC_MEMORY       "\xEF\x94\xB8" /* f538 */
#define IC_DISK         "\xEF\x82\xA0" /* f0a0 */
#define IC_CLOCK        "\xEF\x80\x97" /* f017 */
#define IC_CALENDAR     "\xEF\x84\xB3" /* f133 */
#define IC_PALETTE      "\xEF\x94\xBF" /* f53f */
#define IC_GAUGE        "\xEF\x8F\xBD" /* f3fd */
#define IC_EXPAND       "\xEF\x81\xA5" /* f065 */
#define IC_COMPRESS     "\xEF\x81\xA6" /* f066 */
#define IC_ZOOM_IN      "\xEF\x80\x8E" /* f00e */
#define IC_ZOOM_OUT     "\xEF\x80\x90" /* f010 */
#define IC_DOTS         "\xEF\x85\x81" /* f141 */
#define IC_VOLUME       "\xEF\x80\xA8" /* f028 */
#define IC_FOLDER_PLUS  "\xEF\x99\x9E" /* f65e */
#define IC_WARN         "\xEF\x81\xB1" /* f071 */
#define IC_BARS         "\xEF\x83\x89" /* f0c9 */
#define IC_STORE        "\xEF\x95\x8E" /* f54e */
#define IC_GAMEPAD      "\xEF\x84\x9B" /* f11b */
#define IC_DOWNLOAD     "\xEF\x80\x99" /* f019 */
#define IC_BOX          "\xEF\x91\xA6" /* f466 */
/* so nas fontes de icones (bl_icons_*): use ui_font_icon() nesses rotulos */
#define IC_MOON         "\xEF\x86\x86" /* f186 */
#define IC_SUN          "\xEF\x86\x85" /* f185 */
#define IC_LEAF         "\xEF\x81\xAC" /* f06c */
#define IC_BLUETOOTH    "\xEF\x8A\x94" /* f294 */
#define IC_DROP         "\xEF\x81\x83" /* f043 */
#define IC_VOL_MUTE     "\xEF\x9A\xA9" /* f6a9 */
#define IC_FIREFOX      "\xEF\x89\xA9" /* f269 (marca) */
#define IC_DISCORD      "\xEF\x8E\x92" /* f392 (marca) */
#define IC_SPOTIFY      "\xEF\x86\xBC" /* f1bc (marca) */
#define IC_CHROME       "\xEF\x89\xA8" /* f268 (marca) */
#define IC_STEAM        "\xEF\x86\xB6" /* f1b6 (marca) */
#define IC_PLAY         "\xEF\x81\x8B" /* f04b */
#define IC_BRUSH        "\xEF\x87\xBC" /* f1fc */
#define IC_CODE         "\xEF\x84\xA1" /* f121 */
#define IC_GLOBE        "\xEF\x82\xAC" /* f0ac */

#endif
