cmake_minimum_required(VERSION 3.16)
project(beleleuOS_GUI C)

# LVGL 9.2.2 em ../lvgl (baixado pelo build.sh, que tambem aplica os patches do driver DRM)
set(LVGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../lvgl)
if(NOT EXISTS ${LVGL_DIR}/lvgl.h)
  message(FATAL_ERROR "LVGL nao encontrado em ${LVGL_DIR}. Rode ./build.sh")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(DRM REQUIRED libdrm)

set(CMAKE_C_STANDARD 99)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
# GNU: forkpty, seteuid, strdup...
add_compile_definitions(_GNU_SOURCE)

file(GLOB_RECURSE LVGL_SOURCES ${LVGL_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_include_directories(lvgl PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}      # lv_conf.h
  ${LVGL_DIR}                      # "lvgl.h"
  ${LVGL_DIR}/..                   # "lvgl/lvgl.h"
  ${DRM_INCLUDE_DIRS})

# Interface do beleleuOS: gui/desktop (shell, janelas, apps) + fontes geradas
# por tools/gen-fonts.sh em gui/fonts. (gui/squareline nao e mais usado.)
file(GLOB DESKTOP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/desktop/*.c)
file(GLOB FONT_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/fonts/*.c)
if(NOT FONT_SOURCES)
  message(FATAL_ERROR "gui/fonts vazio: rode tools/gen-fonts.sh")
endif()

add_executable(beleleuOS_GUI main.c cursor.c ${DESKTOP_SOURCES} ${FONT_SOURCES})
target_include_directories(beleleuOS_GUI PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/desktop ${CMAKE_CURRENT_SOURCE_DIR}/fonts ${DRM_INCLUDE_DIRS})
target_compile_options(beleleuOS_GUI PRIVATE -Wall -Wno-unused-parameter)
# crypt: senha do login (login.c); util: forkpty (app_terminal.c)
target_link_libraries(beleleuOS_GUI PRIVATE lvgl ${DRM_LIBRARIES} crypt util m pthread)
