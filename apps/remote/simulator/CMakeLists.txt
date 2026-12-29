cmake_minimum_required(VERSION 3.20)
project(QuadREC_Remote_Simulator LANGUAGES C CXX)
if(NOT WIN32)
    message(FATAL_ERROR "This viewer uses Win32. The Remote host logic tests are plain C.")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(lvgl_path "${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/lvgl__lvgl")
if(NOT EXISTS "${lvgl_path}/CMakeLists.txt")
    message(FATAL_ERROR "Run tools/remote.ps1 -Action reconfigure first to resolve the pinned LVGL sources.")
endif()
set(LV_CONF_SKIP ON CACHE BOOL "")
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "")
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "")
set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "")
add_subdirectory("${lvgl_path}" lvgl EXCLUDE_FROM_ALL)
target_compile_definitions(lvgl PUBLIC LV_COLOR_FORMAT_DEFAULT=LV_COLOR_FORMAT_RGB565 LV_USE_FS_MEMFS=1 LV_FS_MEMFS_LETTER=77
    LV_USE_STDLIB_MALLOC=LV_STDLIB_CLIB LV_USE_STDLIB_STRING=LV_STDLIB_CLIB
    LV_USE_STDLIB_SPRINTF=LV_STDLIB_CLIB LV_DEF_REFR_PERIOD=30)

enable_language(RC)
set(camera "${CMAKE_CURRENT_SOURCE_DIR}/../../../components/quadrec_camera/camera")
add_executable(QuadREC-Remote WIN32
    viewer.c simulation.c fonts.rc ../main/remote_app.c ../main/remote_input.c ../main/remote_scene.c
    ../main/remote_book.c ../main/remote_session.c ../main/remote_display.c
    "${camera}/recording_feedback.c" "${camera}/camera_metrics.c")
target_compile_options(QuadREC-Remote PRIVATE "$<$<COMPILE_LANGUAGE:C>:/utf-8;/W4;/WX>")
# Localized MSVC /showIncludes output can use a different code page from
# Ninja. Never link stale structs when a shared model or view header changes.
file(GLOB app_headers CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../main/*.h" "${CMAKE_CURRENT_SOURCE_DIR}/*.h" "${camera}/*.h")
get_target_property(app_sources QuadREC-Remote SOURCES)
foreach(source IN LISTS app_sources)
    if(source MATCHES "[.]c$")
        set_property(SOURCE "${source}" APPEND PROPERTY OBJECT_DEPENDS "${app_headers}")
    endif()
endforeach()
target_include_directories(QuadREC-Remote PRIVATE ../main . "${camera}")
target_compile_definitions(QuadREC-Remote PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
set_property(SOURCE fonts.rc PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../fonts/small.lvfont;${CMAKE_CURRENT_SOURCE_DIR}/../fonts/label.lvfont;${CMAKE_CURRENT_SOURCE_DIR}/../fonts/digits.lvfont")
target_link_libraries(QuadREC-Remote PRIVATE lvgl user32 gdi32)
enable_testing()
add_test(NAME remote-scenarios COMMAND QuadREC-Remote --check)
set_tests_properties(remote-scenarios PROPERTIES TIMEOUT 30)
