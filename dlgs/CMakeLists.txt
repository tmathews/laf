# laf-dlgs
# Copyright (C) 2024-2025  Igara Studio S.A.

add_library(laf-dlgs file_dialog.cpp)
target_link_libraries(laf-dlgs laf-base)

if(WIN32)
  target_sources(laf-dlgs PRIVATE win/file_dialog_win.cpp)
elseif(APPLE)
  target_sources(laf-dlgs PRIVATE file_dialog_osx.mm)
elseif(LAF_LINUX_BACKEND STREQUAL "wayland")
  # Use the xdg-desktop-portal FileChooser (through D-Bus). If there is
  # no portal, show() fails and the app can use its own file selector.
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LAF_DLGS_DEPS REQUIRED IMPORTED_TARGET dbus-1 wayland-client wayland-protocols)
  pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
  pkg_get_variable(WAYLAND_SCANNER wayland-scanner wayland_scanner)

  # xdg-foreign to give the portal our window as the parent
  set(_dlgs_wl_dir "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
  set(_xml "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-foreign/xdg-foreign-unstable-v2.xml")
  add_custom_command(
    OUTPUT "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-client-protocol.h"
           "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-protocol.c"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_dlgs_wl_dir}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${_xml}" "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-client-protocol.h"
    COMMAND "${WAYLAND_SCANNER}" private-code "${_xml}" "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-protocol.c"
    DEPENDS "${_xml}"
    VERBATIM)
  target_sources(laf-dlgs PRIVATE
    file_dialog_portal.cpp
    "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-client-protocol.h"
    "${_dlgs_wl_dir}/xdg-foreign-unstable-v2-protocol.c")
  target_include_directories(laf-dlgs PRIVATE "${_dlgs_wl_dir}")
  target_compile_definitions(laf-dlgs PRIVATE LAF_DLGS_PORTAL=1 LAF_DLGS_WAYLAND=1)
  target_link_libraries(laf-dlgs PkgConfig::LAF_DLGS_DEPS)
else()
  target_sources(laf-dlgs PRIVATE file_dialog_x11.cpp)
  target_compile_definitions(laf-dlgs PRIVATE LAF_X11=1)
endif()

if(LAF_WITH_DLGS_PROC)
  add_executable(laf-dlgs-proc win/dlgs_process.cpp)
  target_link_libraries(laf-dlgs-proc laf-base laf-dlgs)
  set_target_properties(laf-dlgs-proc PROPERTIES
    OUTPUT_NAME ${LAF_DLGS_PROC_NAME})

  target_compile_definitions(laf-dlgs PRIVATE
    -DLAF_DLGS_PROC_NAME="${LAF_DLGS_PROC_NAME}")
  target_sources(laf-dlgs PRIVATE win/file_dialog_win_safe.cpp)
endif()
