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

# Wayland (opcional): no Debian a interface roda dentro do labwc como
# "area de trabalho". Sem libwayland o binario continua so com DRM.
set(WL_SOURCES "")
pkg_check_modules(WAYLAND wayland-client)
pkg_check_modules(WLPROTO wayland-protocols)
find_program(WAYLAND_SCANNER wayland-scanner)
if(WAYLAND_FOUND AND WLPROTO_FOUND AND WAYLAND_SCANNER)
  pkg_get_variable(WLPROTO_DIR wayland-protocols pkgdatadir)
  set(WL_GEN ${CMAKE_CURRENT_BINARY_DIR}/wl-gen)
  file(MAKE_DIRECTORY ${WL_GEN})
  set(WL_XMLS
    ${WLPROTO_DIR}/stable/xdg-shell/xdg-shell.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-foreign-toplevel-management-unstable-v1.xml)
  foreach(xml ${WL_XMLS})
    get_filename_component(base ${xml} NAME_WE)
    add_custom_command(
      OUTPUT ${WL_GEN}/${base}-client-protocol.h ${WL_GEN}/${base}-protocol.c
      COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${WL_GEN}/${base}-client-protocol.h
      COMMAND ${WAYLAND_SCANNER} private-code ${xml} ${WL_GEN}/${base}-protocol.c
      DEPENDS ${xml})
    list(APPEND WL_SOURCES ${WL_GEN}/${base}-client-protocol.h ${WL_GEN}/${base}-protocol.c)
  endforeach()
  list(APPEND WL_SOURCES wl.c)
  message(STATUS "Wayland: sim (labwc)")
else()
  message(STATUS "Wayland: nao (so DRM)")
endif()

add_executable(beleleuOS_GUI main.c cursor.c ${WL_SOURCES} ${DESKTOP_SOURCES} ${FONT_SOURCES})
if(WL_SOURCES)
  target_compile_definitions(beleleuOS_GUI PRIVATE BELELEU_WAYLAND)
  target_include_directories(beleleuOS_GUI PRIVATE ${WL_GEN} ${WAYLAND_INCLUDE_DIRS})
  target_link_libraries(beleleuOS_GUI PRIVATE ${WAYLAND_LIBRARIES})
endif()
target_include_directories(beleleuOS_GUI PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/desktop ${CMAKE_CURRENT_SOURCE_DIR}/fonts ${DRM_INCLUDE_DIRS})
target_compile_options(beleleuOS_GUI PRIVATE -Wall -Wno-unused-parameter)
# crypt: senha do login (login.c); util: forkpty (app_terminal.c)
target_link_libraries(beleleuOS_GUI PRIVATE lvgl ${DRM_LIBRARIES} crypt util m pthread)
