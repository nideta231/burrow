cmake_minimum_required(VERSION 3.22)
project(Burrow VERSION 0.1.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(BURROW_GUI "Build the file manager window (needs SDL3 + OpenGL/GLES)" ON)
option(BURROW_VENDOR_SDL "Download and build SDL3 statically (for distros without an SDL3 package)" OFF)
option(BURROW_TESTS "Build the unit tests" ON)

add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -ffunction-sections -fdata-sections)
add_link_options(-Wl,--gc-sections -Wl,--as-needed)
add_compile_definitions(BURROW_VERSION="${PROJECT_VERSION}")
find_package(Threads REQUIRED)

# ---- Index core: no UI dependencies (scanner, query engine, search, service, CLI) ----
add_library(burrow_index STATIC
  src/index/index.cpp
  src/index/scanner.cpp
  src/index/query.cpp
  src/index/search.cpp
  src/index/engine.cpp
  src/index/service.cpp)
target_include_directories(burrow_index PUBLIC src)
target_link_libraries(burrow_index PUBLIC Threads::Threads)

# ---- File system layer: listing, mime, trash, copy/move jobs, thumbnails (no UI) ----
set(FS_SOURCES
  src/fs/dir.cpp
  src/fs/mime.cpp
  src/fs/trash.cpp
  src/fs/ops.cpp
  src/fs/places.cpp
  src/fs/launch.cpp
  src/fs/archive.cpp
  src/fs/fmt.cpp
  src/fs/du.cpp)
add_library(burrow_fs STATIC ${FS_SOURCES})
target_include_directories(burrow_fs PUBLIC src PRIVATE third_party/stb)
target_link_libraries(burrow_fs PUBLIC Threads::Threads)

if(BURROW_GUI)
  if(BURROW_VENDOR_SDL)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3 URL https://github.com/libsdl-org/SDL/releases/download/release-3.2.26/SDL3-3.2.26.tar.gz)
    FetchContent_MakeAvailable(SDL3)
    set(SDL_TARGET SDL3::SDL3-static)
  else()
    find_package(SDL3 REQUIRED CONFIG)
    set(SDL_TARGET SDL3::SDL3)
  endif()
  find_package(ZLIB REQUIRED)
  find_library(GLES_LIB GLESv2 REQUIRED)  # libglvnd / Mesa: present on every desktop distro

  set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
  add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp)
  target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS)
  target_compile_options(imgui PRIVATE -w)
  target_link_libraries(imgui PUBLIC ${SDL_TARGET})

  # The ImGui GL backend loads GL/GLES entry points itself at runtime (no link-time libGL).
  add_library(imgui_gl_es STATIC ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui_gl_es PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_compile_options(imgui_gl_es PRIVATE -w)
  target_compile_definitions(imgui_gl_es PRIVATE
    IMGUI_IMPL_OPENGL_ES3
    ImGui_ImplOpenGL3_Init=ImGui_ImplOpenGL3ES_Init
    ImGui_ImplOpenGL3_Shutdown=ImGui_ImplOpenGL3ES_Shutdown
    ImGui_ImplOpenGL3_NewFrame=ImGui_ImplOpenGL3ES_NewFrame
    ImGui_ImplOpenGL3_RenderDrawData=ImGui_ImplOpenGL3ES_RenderDrawData
    ImGui_ImplOpenGL3_CreateDeviceObjects=ImGui_ImplOpenGL3ES_CreateDeviceObjects
    ImGui_ImplOpenGL3_DestroyDeviceObjects=ImGui_ImplOpenGL3ES_DestroyDeviceObjects
    ImGui_ImplOpenGL3_UpdateTexture=ImGui_ImplOpenGL3ES_UpdateTexture
    ImGui_ImplOpenGL3_GetRenderState=ImGui_ImplOpenGL3ES_GetRenderState
    ImGui_ImplOpenGL3_InitLoader=ImGui_ImplOpenGL3ES_InitLoader)
  target_link_libraries(imgui_gl_es PUBLIC ${GLES_LIB} ${CMAKE_DL_LIBS})
  add_library(imgui_gl STATIC ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui_gl PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_compile_options(imgui_gl PRIVATE -w)
  target_link_libraries(imgui_gl PRIVATE ${CMAKE_DL_LIBS})

  # Fonts embedded into the binary (Inter: OFL-1.1, Material Symbols Rounded subsets: Apache-2.0,
  # rebuilt with tools/make_icon_fonts.py).
  function(embed_file in var out)
    file(READ ${in} hex HEX)
    string(LENGTH "${hex}" n)
    math(EXPR bytes "${n} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," arr "${hex}")
    file(WRITE ${out} "// generated from ${in}\n#pragma once\nstatic const unsigned char ${var}[] = {${arr}};\nstatic const unsigned ${var}_size = ${bytes};\n")
  endfunction()
  set(GEN ${CMAKE_BINARY_DIR}/gen)
  embed_file(${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Regular.ttf kFontRegular ${GEN}/font_regular.h)
  embed_file(${CMAKE_SOURCE_DIR}/assets/fonts/Inter-SemiBold.ttf kFontSemiBold ${GEN}/font_semibold.h)
  embed_file(${CMAKE_SOURCE_DIR}/assets/fonts/MaterialSymbolsRounded-subset.ttf kFontIcon ${GEN}/font_icon.h)
  embed_file(${CMAKE_SOURCE_DIR}/assets/fonts/MaterialSymbolsRounded-Filled-subset.ttf kFontIconFill ${GEN}/font_icon_fill.h)

  add_library(burrow_ui STATIC
    src/core/png.cpp
    src/gfx/gl_api.cpp
    src/gfx/renderer.cpp
    src/gfx/opengl_backend.cpp
    src/ui/theme.cpp
    src/ui/icons.cpp
    src/ui/fileicons.cpp
    src/ui/widgets.cpp
    src/fs/thumbs.cpp
    src/app/settings.cpp
    src/app/state.cpp
    src/app/searcher.cpp
    src/app/fileview.cpp
    src/app/dnd.cpp
    src/app/columns.cpp
    src/platform/dragout.cpp
    src/app/shell.cpp
    src/app/sidebar.cpp
    src/app/dialogs.cpp
    src/app/actions.cpp
    src/app/preview.cpp
    src/app/usage.cpp
    src/app/selftest.cpp)
  target_include_directories(burrow_ui PUBLIC src ${GEN} PRIVATE third_party/stb)
  target_link_libraries(burrow_ui PUBLIC burrow_index burrow_fs imgui imgui_gl_es imgui_gl ZLIB::ZLIB ${SDL_TARGET})

  # Dragging files out to other apps talks to the display server directly (SDL3 only receives drops).
  # Mesa's EGL already loads both libraries, so this adds no new runtime dependency.
  find_path(WAYLAND_CLIENT_INCLUDE wayland-client.h PATH_SUFFIXES wayland)
  find_library(WAYLAND_CLIENT_LIB wayland-client)
  find_path(X11_INCLUDE X11/Xlib.h)
  find_library(X11_LIB X11)
  if(WAYLAND_CLIENT_INCLUDE AND WAYLAND_CLIENT_LIB)
    target_compile_definitions(burrow_ui PRIVATE BURROW_WAYLAND)
    target_include_directories(burrow_ui PRIVATE ${WAYLAND_CLIENT_INCLUDE})
    target_link_libraries(burrow_ui PRIVATE ${WAYLAND_CLIENT_LIB})
  else()
    message(WARNING "wayland-client headers not found: dragging files out of Burrow will not work on Wayland")
  endif()
  if(X11_INCLUDE AND X11_LIB)
    target_compile_definitions(burrow_ui PRIVATE BURROW_X11)
    target_include_directories(burrow_ui PRIVATE ${X11_INCLUDE})
    target_link_libraries(burrow_ui PRIVATE ${X11_LIB})
  else()
    message(WARNING "libX11 headers not found: dragging files out of Burrow will not work on X11")
  endif()

  add_executable(burrow src/main.cpp src/cli.cpp)
  target_link_libraries(burrow PRIVATE burrow_ui)
else()
  add_executable(burrow src/cli_main.cpp src/cli.cpp)
  target_link_libraries(burrow PRIVATE burrow_index burrow_fs)
endif()

if(BURROW_TESTS)
  enable_testing()
  add_executable(burrow_tests tests/test_main.cpp tests/index_tests.cpp tests/query_tests.cpp
    tests/scanner_tests.cpp tests/fs_tests.cpp tests/du_tests.cpp tests/robustness_tests.cpp)
  target_link_libraries(burrow_tests PRIVATE burrow_index burrow_fs)
  add_test(NAME unit COMMAND burrow_tests)
endif()

install(TARGETS burrow RUNTIME DESTINATION bin)
install(FILES packaging/burrow.desktop DESTINATION share/applications RENAME io.github.nideta231.Burrow.desktop)
install(FILES packaging/burrow.svg DESTINATION share/icons/hicolor/scalable/apps RENAME io.github.nideta231.Burrow.svg)
install(FILES packaging/io.github.nideta231.Burrow.metainfo.xml DESTINATION share/metainfo)
include(GNUInstallDirs)
configure_file(packaging/burrow-index.service ${CMAKE_BINARY_DIR}/burrow-index.service @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/burrow-index.service DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/systemd/user)
