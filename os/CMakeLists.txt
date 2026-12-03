# LAF OS
# Copyright (C) 2018-2025  Igara Studio S.A.
# Copyright (C) 2012-2018  David Capello

######################################################################
# Common source code

set(LAF_OS_SOURCES
  common/event_queue.cpp
  common/main.cpp
  common/system.cpp
  dnd.cpp
  error.cpp
  event.cpp
  none/system.cpp
  window.cpp)
if(WIN32)
  list(APPEND LAF_OS_SOURCES
    win/color_space.cpp
    win/dnd.cpp
    win/event_queue.cpp
    win/keys.cpp
    win/system.cpp
    win/winapi.cpp
    win/window.cpp
    win/window_dde.cpp
    win/wintab.cpp)

  # Support IME to input CJK characters
  IF (LAF_WITH_IME)
    list(APPEND LAF_OS_SOURCES
      win/ime_manager.cpp)
  endif()
elseif(APPLE)
  find_library(COCOA_LIBRARY Cocoa)
  find_library(CARBON_LIBRARY Carbon)
  if(COCOA_LIBRARY)
    list(APPEND LAF_OS_SOURCES
      osx/app.mm
      osx/app_delegate.mm
      osx/dnd.mm
      osx/color_space.mm
      osx/event_queue.mm
      osx/keys.mm
      osx/logger.mm
      osx/menus.mm
      osx/system.mm
      osx/view.mm
      osx/window.mm
      gl/gl_context_nsgl.mm)
  endif()
elseif(LAF_LINUX_BACKEND STREQUAL "wayland")
  list(APPEND LAF_OS_SOURCES
    wayland/cursor.cpp
    wayland/data_device.cpp
    wayland/decode.cpp
    wayland/event_queue.cpp
    wayland/keys.cpp
    wayland/shm_buffer.cpp
    wayland/system.cpp
    wayland/tablet.cpp
    wayland/text_input.cpp
    wayland/wayland.cpp
    wayland/window.cpp)
else()
  list(APPEND LAF_OS_SOURCES
    x11/dnd.cpp
    x11/event_queue.cpp
    x11/keys.cpp
    x11/monitor.cpp
    x11/screen.cpp
    x11/system.cpp
    x11/window.cpp
    x11/x11.cpp
    x11/xinput.cpp)
endif()

######################################################################
# Skia backend

if(LAF_BACKEND STREQUAL "skia")
  if(APPLE)
    add_definitions(-Wno-c++14-extensions)
  endif()
  list(APPEND LAF_OS_SOURCES
    skia/skia_color_space.cpp
    skia/skia_gl.cpp
    skia/skia_surface.cpp
    skia/skia_system.cpp
    skia/skia_window.cpp)
  if(WIN32)
    list(APPEND LAF_OS_SOURCES
      skia/skia_window_win.cpp)
  elseif(APPLE)
    list(APPEND LAF_OS_SOURCES
      skia/skia_window_osx.mm)
  elseif(LAF_LINUX_BACKEND STREQUAL "wayland")
    list(APPEND LAF_OS_SOURCES
      skia/skia_window_wayland.cpp)
  else()
    list(APPEND LAF_OS_SOURCES
      skia/skia_window_x11.cpp)
  endif()
endif()

######################################################################

add_library(laf-os ${LAF_OS_SOURCES})
target_link_libraries(laf-os laf-gfx laf-base)
if(LAF_WITH_CLIP)
  target_link_libraries(laf-os clip)
  target_compile_definitions(laf-os PUBLIC
    LAF_WITH_CLIP)
endif()

set(LAF_OS_PLATFORM_LIBS)
if(WIN32)
  list(APPEND LAF_OS_PLATFORM_LIBS
    kernel32 user32 gdi32 comdlg32 ole32 winmm
    shlwapi psapi wininet comctl32 dbghelp dwmapi
    msimg32)

  # Support IME to input CJK characters
  IF (LAF_WITH_IME)
    target_compile_definitions(laf-os PUBLIC
      LAF_WITH_IME)
    list(APPEND LAF_OS_PLATFORM_LIBS
      imm32)
  endif()

  # Don't define min/max() macros when including <windows.h>
  target_compile_options(laf-os PRIVATE -DNOMINMAX)

  # To include wacom header files
  target_include_directories(laf-os PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
elseif(APPLE)
  if(COCOA_LIBRARY)
    list(APPEND LAF_OS_PLATFORM_LIBS
      ${COCOA_LIBRARY}
      ${CARBON_LIBRARY})
  endif()

  target_compile_options(laf-os PRIVATE
    -Wno-ignored-attributes
    -Wno-unused-result
    -Wno-deprecated-declarations
    -Werror=inconsistent-missing-override
    # Use Automatic Reference Counting
    -fobjc-arc)
elseif(LAF_LINUX_BACKEND STREQUAL "wayland")
  find_package(Threads REQUIRED)
  list(APPEND LAF_OS_PLATFORM_LIBS ${CMAKE_THREAD_LIBS_INIT})

  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LAF_WAYLAND REQUIRED IMPORTED_TARGET
    wayland-client wayland-cursor xkbcommon)
  pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
  pkg_get_variable(WAYLAND_SCANNER wayland-scanner wayland_scanner)
  if(NOT WAYLAND_PROTOCOLS_DIR OR NOT WAYLAND_SCANNER)
    message(FATAL_ERROR "wayland-protocols and wayland-scanner are required")
  endif()

  # Generate the client code for the protocols we use.
  set(_laf_wl_dir "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
  file(MAKE_DIRECTORY "${_laf_wl_dir}")
  set(_laf_wl_protocols
    "stable/xdg-shell/xdg-shell.xml"
    "unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
    "unstable/xdg-output/xdg-output-unstable-v1.xml"
    "unstable/text-input/text-input-unstable-v3.xml"
    "staging/cursor-shape/cursor-shape-v1.xml"
    "stable/viewporter/viewporter.xml"
    "stable/linux-dmabuf/linux-dmabuf-v1.xml|unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml"
    "staging/fractional-scale/fractional-scale-v1.xml"
    "staging/xdg-dialog/xdg-dialog-v1.xml"
    "staging/xdg-toplevel-icon/xdg-toplevel-icon-v1.xml"
    "staging/xdg-activation/xdg-activation-v1.xml"
    "unstable/pointer-gestures/pointer-gestures-unstable-v1.xml"
    # cursor-shape-v1 references zwp_tablet_tool_v2
    "stable/tablet/tablet-v2.xml|unstable/tablet/tablet-unstable-v2.xml")
  foreach(_proto ${_laf_wl_protocols})
    # Pick the first existing alternative (protocols move from
    # unstable/staging to stable between wayland-protocols versions).
    string(REPLACE "|" ";" _alternatives "${_proto}")
    set(_xml "")
    foreach(_alt ${_alternatives})
      if(NOT _xml AND EXISTS "${WAYLAND_PROTOCOLS_DIR}/${_alt}")
        set(_xml "${WAYLAND_PROTOCOLS_DIR}/${_alt}")
      endif()
    endforeach()
    if(NOT _xml)
      message(FATAL_ERROR "Wayland protocol not found: ${_proto}")
    endif()
    get_filename_component(_name "${_xml}" NAME_WE)
    # tablet-unstable-v2 and tablet-v2 define the same interfaces
    if(_name STREQUAL "tablet-unstable-v2")
      set(_name "tablet-v2")
    elseif(_name STREQUAL "linux-dmabuf-unstable-v1")
      set(_name "linux-dmabuf-v1")
    endif()
    set(_header "${_laf_wl_dir}/${_name}-client-protocol.h")
    set(_code "${_laf_wl_dir}/${_name}-protocol.c")
    add_custom_command(
      OUTPUT "${_header}" "${_code}"
      COMMAND "${WAYLAND_SCANNER}" client-header "${_xml}" "${_header}"
      COMMAND "${WAYLAND_SCANNER}" private-code "${_xml}" "${_code}"
      DEPENDS "${_xml}"
      VERBATIM)
    target_sources(laf-os PRIVATE "${_header}" "${_code}")
  endforeach()
  target_include_directories(laf-os PRIVATE "${_laf_wl_dir}")
  list(APPEND LAF_OS_PLATFORM_LIBS PkgConfig::LAF_WAYLAND)
  target_compile_definitions(laf-os PUBLIC LAF_WAYLAND=1)

  # GPU acceleration with Vulkan (only if Skia was compiled with it)
  if(LAF_BACKEND STREQUAL "skia" AND SKIA_USE_VULKAN)
    find_package(Vulkan REQUIRED)
    target_sources(laf-os PRIVATE wayland/vulkan.cpp wayland/vulkan_cache.cpp)
    target_compile_definitions(laf-os PUBLIC LAF_WAYLAND_VULKAN=1)
    list(APPEND LAF_OS_PLATFORM_LIBS Vulkan::Vulkan)
  endif()

  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(laf-os PRIVATE -Werror=suggest-override)
  endif()
else()
  find_package(Threads REQUIRED)
  list(APPEND LAF_OS_PLATFORM_LIBS ${CMAKE_THREAD_LIBS_INIT})

  target_compile_definitions(laf-os PUBLIC LAF_X11=1)
  find_package(X11 REQUIRED)
  target_include_directories(laf-os PRIVATE ${X11_INCLUDE_DIR})
  list(APPEND LAF_OS_PLATFORM_LIBS ${X11_LIBRARIES})
  if(NOT X11_Xcursor_FOUND)
    message(FATAL_ERROR "Xcursor library not found")
  endif()
  if(NOT X11_Xinput_FOUND)
    message(FATAL_ERROR "Xinput library not found")
  endif()
  if(NOT X11_Xrandr_FOUND)
    message(FATAL_ERROR "Xrandr library not found")
  endif()
  list(APPEND LAF_OS_PLATFORM_LIBS ${X11_Xcursor_LIB} ${X11_Xrandr_LIB})

  check_library_exists(X11 XOpenIM "${X11_LIB_SEARCH_PATH}" XIM_FOUND)

  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(laf-os PRIVATE -Werror=suggest-override)
  endif()
endif()

target_link_libraries(laf-os ${LAF_OS_PLATFORM_LIBS})

if(LAF_BACKEND STREQUAL "skia")
  target_link_libraries(laf-os skia)
endif()

set(_LAF_BACKEND_INITIAL_LINK_FLAGS "")
if(MSVC)
  # Linking with "wsetargv.obj" to add support to expand filename
  # wildcards in argc/argv.
  if(LAF_BACKEND STREQUAL "skia")
    set(_LAF_BACKEND_INITIAL_LINK_FLAGS "-LINK wsetargv.obj -ENTRY:\"wWinMainCRTStartup\"")
  else()
    set(_LAF_BACKEND_INITIAL_LINK_FLAGS "-LINK wsetargv.obj -ENTRY:\"wmainCRTStartup\"")
  endif()
endif()
set(LAF_BACKEND_LINK_FLAGS "${_LAF_BACKEND_INITIAL_LINK_FLAGS}"
  CACHE STRING "Extra flags to link an application that uses laf-os")
mark_as_advanced(LAF_BACKEND_LINK_FLAGS)

if(LAF_WITH_TESTS)
  laf_find_tests(. laf-os)
endif()
