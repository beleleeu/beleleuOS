cmake_minimum_required(VERSION 3.16)
project(beleleuOS_GUI C)

# LVGL 9.2.2 em ../lvgl (baixado pelo build.sh, que tambem aplica o patch do driver DRM)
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

file(GLOB_RECURSE LVGL_SOURCES ${LVGL_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_include_directories(lvgl PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}      # lv_conf.h
  ${LVGL_DIR}                      # "lvgl.h"
  ${LVGL_DIR}/..                   # "lvgl/lvgl.h" (alguns exports do SquareLine)
  ${DRM_INCLUDE_DIRS})

# Export do SquareLine Studio (Export > Export UI Files) em gui/squareline/
file(GLOB_RECURSE UI_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/squareline/*.c)
set(UI_INCLUDE_DIRS "")
foreach(src ${UI_SOURCES})
  get_filename_component(d ${src} DIRECTORY)
  list(APPEND UI_INCLUDE_DIRS ${d})
endforeach()
list(REMOVE_DUPLICATES UI_INCLUDE_DIRS)

# Sem export do SquareLine, usa a area de trabalho propria (gui/desktop)
if(NOT UI_SOURCES)
  file(GLOB DESKTOP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/desktop/*.c)
  set(UI_SOURCES ${DESKTOP_SOURCES})
  set(USING_DESKTOP 1)
endif()

add_executable(beleleuOS_GUI main.c cursor.c ${UI_SOURCES})
target_include_directories(beleleuOS_GUI PRIVATE ${UI_INCLUDE_DIRS} ${DRM_INCLUDE_DIRS})
if(NOT USING_DESKTOP)
  target_compile_definitions(beleleuOS_GUI PRIVATE HAVE_SQUARELINE)
  list(LENGTH UI_SOURCES n)
  message(STATUS "beleleuOS: export SquareLine com ${n} arquivos .c")
else()
  message(STATUS "beleleuOS: usando a area de trabalho gui/desktop")
endif()
target_link_libraries(beleleuOS_GUI PRIVATE lvgl ${DRM_LIBRARIES} m pthread)
