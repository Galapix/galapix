# Galapix - an image viewer for large image collections
# Copyright (C) 2015 Ingo Ruhnke <grumbel@gmail.com>
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.

cmake_minimum_required(VERSION 3.16...3.31)

# Version string (CLI --version / diagnostics):
#   Packaging (nix build): -DPROJECT_VERSION_FULL=0.3.0-dev.N+gHASH from flake.nix
#   Dev (nix develop / galapix-configure): VERSION + git, same scheme — NOT git-describe.
#     flake: "${versionBase}.${revCount}+g${shortRev or dirtyShortRev or "dirty"}"
#     cmake: "${VERSION}.${rev-list --count}+g$(rev-parse --short=7)"
#
# cmake --build re-runs configure when VERSION or .git/HEAD (or index) changes
# via CMAKE_CONFIGURE_DEPENDS, so the baked version tracks commits without a
# manual reconfigure.
if(DEFINED PROJECT_VERSION_FULL AND NOT PROJECT_VERSION_FULL STREQUAL "")
  string(STRIP "${PROJECT_VERSION_FULL}" PROJECT_VERSION_FULL)
else()
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PROJECT_VERSION_FULL LIMIT_COUNT 1)
  string(STRIP "${PROJECT_VERSION_FULL}" PROJECT_VERSION_FULL)

  if(PROJECT_VERSION_FULL MATCHES "-dev")
    find_package(Git QUIET)
    set(_galapix_git_dir "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    if(Git_FOUND AND EXISTS "${_galapix_git_dir}")
      # Worktree: .git is a file "gitdir: …"
      if(NOT IS_DIRECTORY "${_galapix_git_dir}")
        file(READ "${_galapix_git_dir}" _galapix_gitfile)
        string(REGEX REPLACE "^gitdir:[ \t]*([^\r\n]+).*" "\\1" _galapix_git_dir
               "${_galapix_gitfile}")
        if(NOT IS_ABSOLUTE "${_galapix_git_dir}")
          set(_galapix_git_dir "${CMAKE_CURRENT_SOURCE_DIR}/${_galapix_git_dir}")
        endif()
      endif()

      execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-list --count HEAD
        OUTPUT_VARIABLE _galapix_git_count
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _galapix_git_count_rc
      )
      execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short=7 HEAD
        OUTPUT_VARIABLE _galapix_git_rev
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _galapix_git_rev_rc
      )
      if(_galapix_git_count_rc EQUAL 0 AND _galapix_git_rev_rc EQUAL 0
         AND NOT _galapix_git_count STREQUAL "" AND NOT _galapix_git_rev STREQUAL "")
        set(PROJECT_VERSION_FULL
            "${PROJECT_VERSION_FULL}.${_galapix_git_count}+g${_galapix_git_rev}")
        message(STATUS "Dev version from git: ${PROJECT_VERSION_FULL}")
      endif()

      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
      if(EXISTS "${_galapix_git_dir}/HEAD")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
          "${_galapix_git_dir}/HEAD")
      endif()
      if(EXISTS "${_galapix_git_dir}/index")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
          "${_galapix_git_dir}/index")
      endif()
    endif()
  endif()
endif()

# project() needs a numeric version; strip -dev / +git / similar suffixes.
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" _project_version_cmake "${PROJECT_VERSION_FULL}")
if(NOT _project_version_cmake)
  set(_project_version_cmake "0.0.0")
endif()

# Single product binary: `galapix` (version lives in VERSION / --version).
project(galapix VERSION ${_project_version_cmake} LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_TESTS "Build test cases" OFF)
option(BUILD_EXTRA "Build extra tools" OFF)
option(CLANG_TIDY "Enable clang-tidy" OFF)
option(CLANG_TIDY_FIX "Apply clang-tidy fixes to source code" OFF)

if(CLANG_TIDY)
  find_program(CLANG_TIDY_EXE NAMES clang-tidy DOC "Path to clang-tidy executable")
  if(NOT CLANG_TIDY_EXE)
    message(FATAL_ERROR "clang-tidy not found.")
  endif()
  set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXE}")
  if(CLANG_TIDY_FIX)
    list(APPEND CMAKE_CXX_CLANG_TIDY -fix)
  endif()
endif()

# The warning flags and spnav lookup below are adapted from tinycmmc.
# Copyright (C) 2019, 2022 Ingo Ruhnke <grumbel@gmail.com>
#
# This software is provided 'as-is', without any express or implied
# warranty.  In no event will the authors be held liable for any damages
# arising from the use of this software.
#
# Permission is granted to anyone to use this software for any purpose,
# including commercial applications, and to alter it and redistribute it
# freely, subject to the following restrictions:
#
# 1. The origin of this software must not be misrepresented; you must not
#    claim that you wrote the original software. If you use this software
#    in a product, an acknowledgment in the product documentation would be
#    appreciated but is not required.
# 2. Altered source versions must be plainly marked as such, and must not be
#    misrepresented as being the original software.
# 3. This notice may not be removed or altered from any source distribution.

option(WARNINGS "Switch on extra warnings" OFF)
option(WERROR "Turn warnings into errors" OFF)
set(GALAPIX_WARNINGS_CXX_FLAGS "")
if(WERROR)
  list(APPEND GALAPIX_WARNINGS_CXX_FLAGS -Werror)
endif()
if(WARNINGS)
  list(APPEND GALAPIX_WARNINGS_CXX_FLAGS -Wall -Wextra)
  if(CMAKE_COMPILER_IS_GNUCXX)
    list(APPEND GALAPIX_WARNINGS_CXX_FLAGS
      -Wcast-align
      -Wcast-qual
      -Wconversion
      -Wctor-dtor-privacy
      -Wdisabled-optimization
      -Wdouble-promotion
      -Weffc++
      -Wformat=2
      -Winit-self
      -Winvalid-pch
      -Wlogical-op
      -Wmissing-format-attribute
      -Wmissing-noreturn
      -Wno-suggest-attribute=noreturn
      -Wno-unused-parameter
      -Wnon-virtual-dtor
      -Wold-style-cast
      -Woverloaded-virtual
      -Wpacked
      -Wredundant-decls
      -Wshadow
      -Wsign-promo
      -Wstrict-null-sentinel
      -Wsuggest-override
      -Wunreachable-code
      -Wzero-as-null-pointer-constant
      -pedantic)
    if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER 8)
      list(APPEND GALAPIX_WARNINGS_CXX_FLAGS -Wint-in-bool-context)
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND GALAPIX_WARNINGS_CXX_FLAGS
      -Weverything

      # flags that we deliberately ignore
      -Wno-c++98-compat
      -Wno-c++98-compat-pedantic
      -Wno-float-equal
      -Wno-padded
      -Wno-weak-vtables
      -Wno-disabled-macro-expansion
      -Wno-documentation
      -Wno-reserved-id-macro
      -Wno-sign-conversion
      -Wno-gnu-zero-variadic-macro-arguments
      -Wno-poison-system-directories
      -Wno-reserved-identifier  # triggers on FD_ZERO() macro

      # warnings that should probably be fixed in code
      -Wno-documentation-unknown-command
      -Wno-inconsistent-missing-destructor-override
      -Wno-deprecated-dynamic-exception-spec
      -Wno-deprecated
      -Wno-switch-enum
      -Wno-covered-switch-default
      -Wno-exit-time-destructors
      -Wno-global-constructors
      -Wno-duplicate-enum
      -Wno-unused-parameter
      -Wno-old-style-cast
      -Wno-unreachable-code-break
      -Wno-double-promotion
      -Wno-unused-private-field
      -Wno-unused-exception-parameter)
  endif()
endif()

# Version header: only TUs that include it recompile on version bump.
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/galapix/version.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/src/galapix/version.hpp"
  @ONLY
)
message(STATUS "Galapix version: ${PROJECT_VERSION_FULL} (CMake PROJECT_VERSION=${PROJECT_VERSION})")

include(CheckIncludeFile)
include(GNUInstallDirs)

# GLES 2.0 is the baseline (wstdisplay treats it as such). Desktop OpenGL 3.3
# remains available when USE_OPENGLES2 is OFF (default OFF for local desktop
# builds that already have GL; the flake enables GLES).
option(USE_OPENGLES2 "Use OpenGL ES 2.0 instead of desktop OpenGL" OFF)
option(GALAPIX_BUILTIN_ONLY "Build the standalone Mandelbrot viewer" ${ANDROID})
if(ANDROID OR GALAPIX_BUILTIN_ONLY)
  set(USE_OPENGLES2 ON)
endif()
option(THREADSANITIZER "Thread Sanitizer" OFF)
option(WITH_THUMTOO "Use thumtoo as tile backend (required)" ON)
set(THUMTOO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/thumtoo" CACHE PATH
  "thumtoo source tree or install prefix (default: vendored external/thumtoo)")

if(THREADSANITIZER)
  add_compile_options(-fsanitize=thread)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
if(NOT GALAPIX_BUILTIN_ONLY)
  find_package(CURL REQUIRED)

  if(NOT CMAKE_DISABLE_FIND_PACKAGE_spnav)
    find_path(SPNAV_INCLUDE_DIRECTORY spnav.h PATHS "${SPNAV_DIR}" PATH_SUFFIXES include)
    find_library(SPNAV_LIBRARY spnav PATHS "${SPNAV_DIR}" PATH_SUFFIXES lib)
  endif()
  if(NOT CMAKE_DISABLE_FIND_PACKAGE_spnav AND SPNAV_INCLUDE_DIRECTORY AND SPNAV_LIBRARY)
    add_library(spnav::spnav UNKNOWN IMPORTED)
    set_target_properties(spnav::spnav PROPERTIES
      IMPORTED_LOCATION "${SPNAV_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${SPNAV_INCLUDE_DIRECTORY}")
    message(STATUS "Enabling Space Navigator support")
    set(GALAPIX_SPNAV_LIBRARIES spnav::spnav)
    set(GALAPIX_SPNAV_DEFINES -DHAVE_SPACE_NAVIGATOR)
    file(GLOB GALAPIX_SPNAV_SOURCES src/spnav/space_navigator.cpp)
  else()
    message(WARNING "Disabling Space Navigator support")
  endif()
endif()

# Legacy Raspberry Pi (pre-mesa / proprietary stack): headers under /opt/vc.
# Modern Pi OS and desktop GLES use mesa; that path must never shadow system
# GLES2 headers when pkg-config finds a normal glesv2.
check_include_file(/opt/vc/include/bcm_host.h HAVE_BCMHOST)
if(HAVE_BCMHOST AND NOT USE_OPENGLES2)
  message(STATUS "Legacy bcm_host.h found at /opt/vc; enabling OpenGL ES 2.0")
  set(USE_OPENGLES2 ON CACHE BOOL "Use OpenGL ES 2.0 instead of desktop OpenGL" FORCE)
endif()

if(USE_OPENGLES2)
  message(STATUS "Using OpenGL ES 2.0")
  # Prefer pkg-config (Nix, distros, modern Raspberry Pi OS / mesa).
  if(NOT ANDROID)
    pkg_check_modules(GLESV2 IMPORTED_TARGET glesv2)
  endif()
  if(TARGET PkgConfig::GLESV2)
    add_library(OpenGL::GL INTERFACE IMPORTED)
    target_link_libraries(OpenGL::GL INTERFACE PkgConfig::GLESV2)
    # Do not add /opt/vc here: it would shadow mesa GLES headers if both exist.
  else()
    # Fall back to find_library. Optional OPENGL_LIBPATH; legacy Pi uses /opt/vc/lib.
    if(HAVE_BCMHOST)
      list(APPEND CMAKE_LIBRARY_PATH /opt/vc/lib)
    endif()
    find_library(OPENGL_LIBRARIES GLESv2 ${OPENGL_LIBPATH})
    if(NOT OPENGL_LIBRARIES)
      message(FATAL_ERROR "USE_OPENGLES2 is ON but libGLESv2 was not found")
    endif()
    add_library(OpenGL::GL INTERFACE IMPORTED)
    target_link_libraries(OpenGL::GL INTERFACE ${OPENGL_LIBRARIES})
    # Proprietary stack only: GLES headers and libs live under /opt/vc.
    if(HAVE_BCMHOST)
      target_include_directories(OpenGL::GL INTERFACE /opt/vc/include)
      target_link_directories(OpenGL::GL INTERFACE /opt/vc/lib)
    endif()
  endif()
  # HAVE_OPENGLES2: galapix sources (window API, icon uploads).
  # IMGUI_IMPL_OPENGL_ES2: Dear ImGui backend uses GLES2 headers / no desktop loader.
  target_compile_definitions(OpenGL::GL INTERFACE
    HAVE_OPENGLES2
    IMGUI_IMPL_OPENGL_ES2)
  # No GLU on GLES; keep an empty target so link lines stay uniform.
  add_library(OpenGL::GLU INTERFACE IMPORTED)
else()
  set(OpenGL_GL_PREFERENCE "GLVND")
  find_package(OpenGL REQUIRED)
  # GL entry points via glad (wstdisplay); do not link GLEW.
  # OpenGL::GLU is provided by find_package(OpenGL) when present.
  if(NOT TARGET OpenGL::GLU)
    add_library(OpenGL::GLU INTERFACE IMPORTED)
  endif()
endif()

# Libraries are vendored as git subtrees in external/ and built as
# subdirectories. Each library skips find_package() for targets that
# already exist, so the order below follows the dependency graph.
# libgalapix is a shared library and links them statically.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

function(build_dependencies)
  # Let option() in the older subprojects honor the variables set here
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(BUILD_TESTS OFF)
  set(BUILD_EXTRA OFF)
  set(BUILD_BENCHMARKS OFF)
  set(WARNINGS OFF)
  set(WERROR OFF)

  if(ANDROID)
    add_library(glm::glm INTERFACE IMPORTED GLOBAL)
    target_include_directories(glm::glm INTERFACE "${GALAPIX_GLM_INCLUDE_DIR}")
  endif()
  add_subdirectory(external/geomcpp EXCLUDE_FROM_ALL)
  add_subdirectory(external/logmich EXCLUDE_FROM_ALL)
  add_subdirectory(external/sexp-cpp EXCLUDE_FROM_ALL)
  add_subdirectory(external/strutcpp EXCLUDE_FROM_ALL)
  add_subdirectory(external/babyxml EXCLUDE_FROM_ALL)
  # libexif is not a Galapix dependency, keep surf without it even when
  # thumtoo's dependencies bring it into the build environment
  set(WITH_EXIF OFF)
  # Media decoding in the full viewer goes through thumtoo.
  set(WITH_MAGICKXX OFF)
  set(MAGICKXX_FOUND FALSE)
  if(GALAPIX_BUILTIN_ONLY)
    set(WITH_STB ON)
    set(WITH_EXEC OFF)
    set(WSTDISPLAY_WITH_FREETYPE OFF)
  endif()
  add_subdirectory(external/surfcpp EXCLUDE_FROM_ALL)
  set(PRIO_USE_JSONCPP OFF)
  add_subdirectory(external/priocpp EXCLUDE_FROM_ALL)
  if(NOT GALAPIX_BUILTIN_ONLY)
    add_subdirectory(external/xdgcpp EXCLUDE_FROM_ALL)
  endif()

  # Galapix only needs the display module of wst
  set(WST_INPUT OFF)
  set(WST_GUI OFF)
  set(WST_SPRITE OFF)
  set(WST_DEMOS OFF)
  add_subdirectory(external/wst EXCLUDE_FROM_ALL)

  # Workspace entities and components (header-only)
  add_subdirectory(external/entt EXCLUDE_FROM_ALL)
endfunction()
build_dependencies()

if(BUILD_TESTS)
  add_subdirectory(external/uitest EXCLUDE_FROM_ALL)
endif()

# compile libgalapix
file(GLOB LIBGALAPIX_SOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
  src/galapix/*.cpp
  src/galapix/layouter/*.cpp
  src/job/*.cpp
  src/jobs/*.cpp
  src/lisp/*.cpp
  src/math/*.cpp
  src/network/*.cpp
  src/plugins/*.cpp
  src/surface/*.cpp
  src/tools/*.cpp
  src/util/*.cpp)
if(GALAPIX_BUILTIN_ONLY)
  list(FILTER LIBGALAPIX_SOURCES EXCLUDE REGEX "^src/(network|plugins|jobs)/")
  list(FILTER LIBGALAPIX_SOURCES EXCLUDE REGEX "^src/(galapix/(app|arg_parser|galapix|image_opener|viewer_command|size_probe_session|zoomify_tile_(job|provider))|util/exec)[.]cpp$")
  add_library(libgalapix STATIC ${LIBGALAPIX_SOURCES})
  target_compile_definitions(libgalapix PRIVATE GALAPIX_BUILTIN_ONLY)
else()
  add_library(libgalapix SHARED ${LIBGALAPIX_SOURCES})
  target_link_libraries(libgalapix PUBLIC CURL::libcurl)
endif()
set_target_properties(libgalapix PROPERTIES OUTPUT_NAME "${PROJECT_NAME}")
target_compile_options(libgalapix PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
target_compile_definitions(libgalapix PUBLIC
  -DPROJECT_NAME="${PROJECT_NAME}")
target_include_directories(libgalapix PUBLIC
  src/
  ${CMAKE_CURRENT_BINARY_DIR}/src/)
target_link_libraries(libgalapix PUBLIC
  prio::prio
  surf::surf
  strut::strut
  logmich::logmich
  sexp::sexp
  geom::geom
  wstdisplay::wstdisplay
  EnTT::EnTT
  ${GALAPIX_SPNAV_LIBRARIES}
  OpenGL::GL
  OpenGL::GLU
  Threads::Threads)

# Third-party headers: keep the project warnings (-Weffc++, WERROR) off them.
set_property(TARGET EnTT APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
  "$<TARGET_PROPERTY:EnTT,INTERFACE_INCLUDE_DIRECTORIES>")

# --- Tool icons: SVG → PNG at build time (ImGui loads PNG via SDL_image) ---
set(GALAPIX_ICON_SVG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data/icons/svg")
set(GALAPIX_ICON_PNG_DIR "${CMAKE_BINARY_DIR}/share/galapix/icons/hicolor/24x24/actions")
file(MAKE_DIRECTORY "${GALAPIX_ICON_PNG_DIR}")

set(_galapix_icon_names
  pan_tool zoom_rect_tool grid_tool move_tool
  grid grid_pin
  layout_regular layout_tight layout_random
  layout_solve layout_spiral layout_vertical
  status help)

find_program(GALAPIX_RSVG_CONVERT NAMES rsvg-convert)
find_program(GALAPIX_IM_CONVERT NAMES magick convert)

set(GALAPIX_ICON_PNGS "")
foreach(_name ${_galapix_icon_names})
  set(_svg "${GALAPIX_ICON_SVG_DIR}/${_name}.svg")
  set(_png "${GALAPIX_ICON_PNG_DIR}/${_name}.png")
  if(NOT EXISTS "${_svg}")
    message(FATAL_ERROR "Missing tool icon SVG: ${_svg}")
  endif()
  if(GALAPIX_RSVG_CONVERT)
    add_custom_command(
      OUTPUT "${_png}"
      COMMAND "${GALAPIX_RSVG_CONVERT}" -w 24 -h 24 -f png -o "${_png}" "${_svg}"
      DEPENDS "${_svg}"
      COMMENT "Rasterize ${_name}.svg (rsvg-convert)"
      VERBATIM)
  elseif(GALAPIX_IM_CONVERT)
    add_custom_command(
      OUTPUT "${_png}"
      COMMAND "${GALAPIX_IM_CONVERT}" -background none -density 192 "${_svg}" -resize 24x24 "PNG32:${_png}"
      DEPENDS "${_svg}"
      COMMENT "Rasterize ${_name}.svg (ImageMagick)"
      VERBATIM)
  else()
    message(FATAL_ERROR
      "Need rsvg-convert or ImageMagick convert to build tool icons from SVG")
  endif()
  list(APPEND GALAPIX_ICON_PNGS "${_png}")
endforeach()

add_custom_target(galapix_icons ALL DEPENDS ${GALAPIX_ICON_PNGS})

# String path for ImGui icon loader (avoid fragile -DSTRING= macros).
set(GALAPIX_DEFAULT_DATADIR "${CMAKE_BINARY_DIR}/share/galapix")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/app/galapix_paths.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/src/app/galapix_paths.hpp"
  @ONLY)
if(GALAPIX_RSVG_CONVERT)
  message(STATUS "Tool icons: SVG→PNG via ${GALAPIX_RSVG_CONVERT}")
else()
  message(STATUS "Tool icons: SVG→PNG via ${GALAPIX_IM_CONVERT}")
endif()

# Shared toolbar and renderer backends.
set(IMGUI_SOURCES
  external/imgui/imgui.cpp
  external/imgui/imgui_draw.cpp
  external/imgui/imgui_tables.cpp
  external/imgui/imgui_widgets.cpp
  external/imgui/backends/imgui_impl_sdl3.cpp
  external/imgui/backends/imgui_impl_opengl3.cpp)
add_library(libgalapix_overlay STATIC src/app/imgui_overlay.cpp ${IMGUI_SOURCES})
add_dependencies(libgalapix_overlay galapix_icons)
target_compile_options(libgalapix_overlay PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
set_source_files_properties(${IMGUI_SOURCES} PROPERTIES COMPILE_FLAGS "-w")
target_include_directories(libgalapix_overlay SYSTEM PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/external/imgui
  ${CMAKE_CURRENT_SOURCE_DIR}/external/imgui/backends)
target_include_directories(libgalapix_overlay PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/src)
target_link_libraries(libgalapix_overlay PUBLIC libgalapix)
if(GALAPIX_BUILTIN_ONLY)
  target_compile_definitions(libgalapix_overlay PRIVATE GALAPIX_BUILTIN_ONLY)
else()
  find_package(SDL3_image CONFIG REQUIRED)
  target_link_libraries(libgalapix_overlay PRIVATE xdgcpp::xdgcpp SDL3_image::SDL3_image)
endif()

if(GALAPIX_BUILTIN_ONLY)
  set(THUMTOO_LOD_ONLY ON)
  add_subdirectory("${THUMTOO_DIR}" "${CMAKE_BINARY_DIR}/thumtoo" EXCLUDE_FROM_ALL)
  target_link_libraries(libgalapix PUBLIC thumtoo_lod)
  if(ANDROID)
    find_package(nlohmann_json 3 CONFIG REQUIRED)
    target_sources(libgalapix PRIVATE
      src/thumtoo/android_remote_transport.cpp
      src/thumtoo/android_server_images.cpp
      "${THUMTOO_DIR}/src/remote_cache.cpp"
      "${THUMTOO_DIR}/src/remote_protocol.cpp"
      "${THUMTOO_DIR}/src/uri.cpp")
    target_include_directories(libgalapix PRIVATE "${THUMTOO_DIR}/src")
    target_include_directories(libgalapix_overlay PRIVATE "${THUMTOO_DIR}/src")
    target_compile_definitions(libgalapix PUBLIC GALAPIX_ANDROID_SERVER)
    target_compile_definitions(libgalapix PRIVATE THUMTOO_HAVE_REMOTE=1 THUMTOO_ANDROID_REMOTE=1)
    target_link_libraries(libgalapix PRIVATE nlohmann_json::nlohmann_json)

    add_library(galapix_builtin SHARED src/main/builtin.cpp)
    target_link_libraries(galapix_builtin PRIVATE log)
    set_target_properties(galapix_builtin PROPERTIES OUTPUT_NAME main)
  else()
    add_executable(galapix_builtin src/main/builtin.cpp)
  endif()
  target_link_libraries(galapix_builtin PRIVATE libgalapix_overlay)
  install(TARGETS galapix_builtin)
  return()
endif()
set(THUMTOO_LOD_ONLY OFF)

install(TARGETS libgalapix
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})


# Optional thumtoo tile backend (Galapix-compatible 256² JPEG pyramid).
# Tiles go through thumtoo::lod (ImageTiles), Galapix has no other tile path.
if(NOT WITH_THUMTOO)
  message(FATAL_ERROR "Galapix requires thumtoo (WITH_THUMTOO=ON): tiles use thumtoo::lod")
endif()

if(WITH_THUMTOO)
  if(NOT THUMTOO_DIR)
    message(FATAL_ERROR "WITH_THUMTOO requires THUMTOO_DIR (source or prefix)")
  endif()
  if(EXISTS "${THUMTOO_DIR}/CMakeLists.txt")
    # Build against a thumtoo source checkout.
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(THUMTOO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(THUMTOO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    # Nested thumtoo must not inherit Galapix PROJECT_VERSION_FULL (biltoo does
    # the same). Restore after add_subdirectory for our version.hpp.
    set(_galapix_saved_project_version_full "${PROJECT_VERSION_FULL}")
    unset(PROJECT_VERSION_FULL)
    add_subdirectory("${THUMTOO_DIR}" "${CMAKE_BINARY_DIR}/thumtoo" EXCLUDE_FROM_ALL)
    set(PROJECT_VERSION_FULL "${_galapix_saved_project_version_full}")
    unset(_galapix_saved_project_version_full)
    if(TARGET thumtoo)
      set(THUMTOO_TARGET thumtoo)
    elseif(TARGET thumtoo::thumtoo)
      set(THUMTOO_TARGET thumtoo::thumtoo)
    else()
      message(FATAL_ERROR "thumtoo CMake target not found in ${THUMTOO_DIR}")
    endif()
  else()
    find_path(THUMTOO_INCLUDE_DIR thumtoo/client.hpp
      HINTS "${THUMTOO_DIR}/include" "${THUMTOO_DIR}")
    find_library(THUMTOO_LIBRARY NAMES thumtoo
      HINTS "${THUMTOO_DIR}/lib" "${THUMTOO_DIR}")
    if(NOT THUMTOO_INCLUDE_DIR OR NOT THUMTOO_LIBRARY)
      message(FATAL_ERROR "Could not find thumtoo in ${THUMTOO_DIR}")
    endif()
    add_library(thumtoo_imported UNKNOWN IMPORTED)
    set_target_properties(thumtoo_imported PROPERTIES
      IMPORTED_LOCATION "${THUMTOO_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${THUMTOO_INCLUDE_DIR}")
    set(THUMTOO_TARGET thumtoo_imported)
  endif()

  target_sources(libgalapix PRIVATE
    src/thumtoo/thumtoo_callback_queue.cpp
    src/thumtoo/thumtoo_tile_provider.cpp
    src/thumtoo/thumtoo_uri.cpp)
  target_compile_definitions(libgalapix PUBLIC HAVE_THUMTOO=1)
  target_link_libraries(libgalapix PUBLIC ${THUMTOO_TARGET})
  # Treat thumtoo headers as system so -Weffc++ / WERROR do not diagnose them.
  # Mark the linked target's interface includes as system (covers add_subdirectory
  # and IMPORTED layouts) and add an explicit path as a fallback.
  set_property(TARGET ${THUMTOO_TARGET} APPEND PROPERTY
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
    "$<TARGET_PROPERTY:${THUMTOO_TARGET},INTERFACE_INCLUDE_DIRECTORIES>")
  if(EXISTS "${THUMTOO_DIR}/include")
    target_include_directories(libgalapix SYSTEM PUBLIC "${THUMTOO_DIR}/include")
  elseif(THUMTOO_INCLUDE_DIR)
    target_include_directories(libgalapix SYSTEM PUBLIC "${THUMTOO_INCLUDE_DIR}")
  endif()
  message(STATUS "thumtoo tile backend enabled (${THUMTOO_DIR})")
endif()


# Desktop application shell.
find_package(SDL3 CONFIG REQUIRED)
file(GLOB LIBGALAPIX_APP_SOURCES src/app/*.cpp)
list(APPEND LIBGALAPIX_APP_SOURCES ${GALAPIX_SPNAV_SOURCES})
list(REMOVE_ITEM LIBGALAPIX_APP_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/app/imgui_overlay.cpp")
add_library(libgalapix_app STATIC ${LIBGALAPIX_APP_SOURCES})
target_compile_options(libgalapix_app PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
target_link_libraries(libgalapix_app PUBLIC libgalapix_overlay)

add_executable(galapix src/main/main.cpp)
add_dependencies(galapix galapix_icons)
target_compile_options(galapix PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
target_compile_definitions(galapix PRIVATE ${GALAPIX_SPNAV_DEFINES})
target_link_libraries(galapix PRIVATE libgalapix_app)

install(TARGETS galapix
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

install(FILES man/galapix.1
  DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)


# compile extra
if(BUILD_EXTRA)
  file(GLOB EXTRA_SOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    extra/*.cpp)

  foreach(SRC ${EXTRA_SOURCES})
    get_filename_component(SRC_BASENAME ${SRC} NAME_WE)
    add_executable(${SRC_BASENAME} ${SRC})
    target_compile_options("${SRC_BASENAME}" PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
    # use=(["galapix", "galapix_app"] + galapix_app_deps + galapix_deps))
    target_link_libraries(${SRC_BASENAME} libgalapix)
  endforeach(SRC)

  add_executable(imagescaler ${CMAKE_CURRENT_SOURCE_DIR}/extra/imagescaler/imagescaler.cpp)
  target_compile_options(imagescaler PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
  target_link_libraries(imagescaler libgalapix)
endif()

# compile tests
if(BUILD_TESTS)
  find_package(GTest REQUIRED)

  # build automatic tests
  file(GLOB TEST_GALAPIX_SOURCES test/*_test.cpp)
  add_executable(test_galapix ${TEST_GALAPIX_SOURCES})
  target_compile_options(test_galapix PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
  target_link_libraries(test_galapix
    GTest::GTest
    GTest::Main
    libgalapix)

  # build interactive tests
  file(GLOB UITEST_GALAPIX_SOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} uitest/*_test.cpp)
  add_executable(uitest_galapix ${UITEST_GALAPIX_SOURCES})
  target_compile_options(uitest_galapix PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
  target_include_directories(uitest_galapix PRIVATE src/)
  target_link_libraries(uitest_galapix
    libgalapix
    uitest::uitest
    uitest::uitest_main)

  file(GLOB TEST_GALAPIX_APP_SOURCES test/app/*_test.cpp test/sdl/*_test.cpp)
  foreach(SRC ${TEST_GALAPIX_APP_SOURCES})
    get_filename_component(SRC_BASENAME ${SRC} NAME_WE)
    add_executable(${SRC_BASENAME} ${SRC})
    target_compile_options(${SRC_BASENAME} PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
    set_target_properties(${SRC_BASENAME} PROPERTIES OUTPUT_NAME "extra/${SRC_BASENAME}")
    target_link_libraries(${SRC_BASENAME} libgalapix)
  endforeach()

  # add 'make test' target, use 'make test ARGS="-V"' or 'ctest -V' for verbose
  enable_testing()
  add_test(NAME test_galapix
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND test_galapix)
endif()

if(BUILD_BENCHMARKS)
  find_package(benchmark REQUIRED)

  # build benchmarks
  file(GLOB BENCHMARKSOURCES benchmarks/*.cpp)
  foreach(SOURCE ${BENCHMARKSOURCES})
    get_filename_component(SOURCE_BASENAME ${SOURCE} NAME_WE)
    add_executable(${SOURCE_BASENAME} ${SOURCE})
    target_link_libraries(${SOURCE_BASENAME}
      libgalapix
      benchmark::benchmark)
    set_target_properties(${SOURCE_BASENAME} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/benchmarks/")
    target_compile_options(${SOURCE_BASENAME} PRIVATE ${GALAPIX_WARNINGS_CXX_FLAGS})
  endforeach(SOURCE)
endif()

install(FILES
  galapix.svg
  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

install(FILES
  galapix.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

# Tool icons: SVG sources + build-time PNG (see galapix_icons target)
install(DIRECTORY data/icons/svg
  DESTINATION ${CMAKE_INSTALL_DATADIR}/galapix/icons)
install(DIRECTORY "${GALAPIX_ICON_PNG_DIR}/"
  DESTINATION ${CMAKE_INSTALL_DATADIR}/galapix/icons/hicolor/24x24/actions
  OPTIONAL)

# EOF #
