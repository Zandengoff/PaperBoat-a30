# ============================================================================
# platform.cmake
#
# Miyoo A30 (ARMv7-A, hard-float, NEON/VFPv4) dependency platform file for
# PaperBoat.
#
# Included from PaperBoat's cmake/miyooa30-deps.cmake when the project is
# configured with -DMIYOO_A30=ON.  It has to run *before*
# add_subdirectory(external/libultraship) because libultraship's own CMake
# calls find_package(SDL2/libzip/nlohmann_json/tinyxml2/spdlog REQUIRED) while
# it is being configured.
#
# Provided here:
#   * imported SDL2::SDL2 / SDL2::SDL2main, GLESv2 and EGL targets backed by
#     the Miyoo A30 root filesystem (plus Khronos GLES3 headers)
#   * a cross-built static bzip2 1.0.8 and a BZip2::BZip2 target for libzip
#   * FetchContent-built libzip 1.11.4, nlohmann_json 3.12.0, tinyxml2 11.0.0,
#     spdlog 1.16.0 and yaml-cpp 0.9.0
#   * the cross Debian ARM zlib, deliberately *not* rebuilt
#
# The SDL2 headers and target root filesystem are expected inside the
# a30-toolchain:latest image; the Khronos headers and runtime shims are
# vendored next to this file.  Every path is a cache variable so it can be
# overridden from the command line.
# ============================================================================

if(_A30_PLATFORM_FILE_INCLUDED)
    return()
endif()
set(_A30_PLATFORM_FILE_INCLUDED TRUE)

if(NOT MIYOO_A30)
    message(FATAL_ERROR
        "platform.cmake was included without -DMIYOO_A30=ON; "
        "it is only meant for the Miyoo A30 cross build.")
endif()

# ----------------------------------------------------------------------------
# Locations
# ----------------------------------------------------------------------------
set(A30_SYSROOT "/workspace/miyooa30"
    CACHE PATH "Miyoo A30 target root filesystem")
set(A30_LIBDIR "${A30_SYSROOT}/usr/miyoo/lib"
    CACHE PATH "Miyoo A30 runtime libraries directory")
set(A30_GLIBDIR "${A30_SYSROOT}/usr/lib"
    CACHE PATH "Miyoo A30 OpenGL ES / EGL libraries directory")

set(A30_SDL2_INCLUDE_DIR "/workspace/SDL2-2.26.1/include"
    CACHE PATH "SDL2 2.26.1 headers")
set(A30_SDL2_LIBRARY "${A30_LIBDIR}/libSDL2-2.0.so.0"
    CACHE FILEPATH "SDL2 runtime library for the A30")

# Khronos EGL/GLES2/GLES3/KHR headers.  The a30-toolchain image ships only
# SDL2's include/ directory (no src/video/khronos tree), so a minimal set is
# vendored in include/ next to this file.
set(A30_KHRONOS_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/include"
    CACHE PATH "Khronos EGL/GLES2/KHR headers (also holds GLES3/gl3.h)")
set(A30_GLES3_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/include"
    CACHE PATH "Vendored Khronos GLES3 headers (GLES3/gl3.h)")
if(NOT EXISTS "${A30_GLES3_INCLUDE}/GLES3/gl3.h")
    # Older out-of-tree builds mounted these at /a30build/include.
    set(A30_KHRONOS_INCLUDE "/a30build/include")
    set(A30_GLES3_INCLUDE "/a30build/include")
endif()

set(A30_GLESv2_LIBRARY "${A30_GLIBDIR}/libGLESv2.so.2"
    CACHE FILEPATH "ARM Mali GLESv2 library")
set(A30_EGL_LIBRARY "${A30_GLIBDIR}/libEGL.so.1"
    CACHE FILEPATH "ARM Mali EGL library")

# zlib 1.2.11 comes from the GCC 13 cross sysroot (/opt/a30sysroot), not from
# the image's host /usr: the Ubuntu 24.04 image has no armhf zlib development
# package installed.  Fall back to the old buster multiarch layout in case the
# platform file is ever used with that image.
set(A30_ZLIB_INCLUDE_DIR "/opt/a30sysroot/usr/include"
    CACHE PATH "Cross zlib headers (GCC 13 sysroot)")
set(A30_ZLIB_LIBRARY "/opt/a30sysroot/usr/lib/libz.a"
    CACHE FILEPATH "Cross zlib static library")
if(NOT EXISTS "${A30_ZLIB_INCLUDE_DIR}/zlib.h")
    set(A30_ZLIB_INCLUDE_DIR "/usr/include")
    set(A30_ZLIB_LIBRARY "/usr/lib/arm-linux-gnueabihf/libz.a")
endif()

foreach(_a30_path IN ITEMS
        "${A30_SDL2_INCLUDE_DIR}/SDL.h"
        "${A30_SDL2_LIBRARY}"
        "${A30_KHRONOS_INCLUDE}/KHR/khrplatform.h"
        "${A30_GLES3_INCLUDE}/GLES3/gl3.h"
        "${A30_GLESv2_LIBRARY}"
        "${A30_EGL_LIBRARY}"
        "${A30_ZLIB_INCLUDE_DIR}/zlib.h"
        "${A30_ZLIB_LIBRARY}")
    if(NOT EXISTS "${_a30_path}")
        message(FATAL_ERROR "Miyoo A30 dependency file missing: ${_a30_path}")
    endif()
endforeach()

message(STATUS "Miyoo A30: sysroot ${A30_SYSROOT}")
message(STATUS "Miyoo A30: cross compiler ${CMAKE_C_COMPILER} (${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}), "
    "target ${CMAKE_SYSTEM_PROCESSOR}")

# ----------------------------------------------------------------------------
# Global compile/link setup
# ----------------------------------------------------------------------------
include(FetchContent)

# CMake 3.31 refuses cmake_minimum_required() below 3.5 unless this is raised;
# several of the fetched projects still declare an older floor.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

# libultraship declares option(USE_OPENGLES ...) and its linux.cmake file
# links ImGui against the GLESv2 library when it is enabled.
set(USE_OPENGLES ON CACHE BOOL "Use OpenGL ES (Miyoo A30)" FORCE)
add_compile_definitions(USE_OPENGLES=1 MIYOO_A30=1)

# GCC 8.3 reports __cplusplus == 201709L for -std=gnu++2a, which makes
# nlohmann_json >= 3.12 believe it is compiling as C++20 and use char8_t /
# std::u8string_view (not implemented by this compiler).  Pin the library to
# its C++17 code paths.  This is a define-only workaround; the real blocker is
# that the PaperBoat sources need features GCC 8 does not implement at all.
add_compile_definitions(JSON_HAS_CPP_17 JSON_HAS_CPP_14)

# Keep the host's desktop OpenGL / Vulkan out of the cross build.  The A30
# uses GLESv2 through the imported target below.
set(CMAKE_DISABLE_FIND_PACKAGE_OpenGL TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)

# The build-time library paths (/workspace/miyooa30/...) do not exist on the
# device, and the deployable binary should resolve SDL2/GLESv2 through the
# loader's normal search path.
set(CMAKE_SKIP_RPATH TRUE)

# Khronos headers: GLES2/EGL/KHR from the SDL2 tree, GLES3/gl3.h vendored next
# to this file.
include_directories(SYSTEM
    "${A30_KHRONOS_INCLUDE}"
    "${A30_GLES3_INCLUDE}")

# Let plain -lSDL2 / -lGLESv2 style link lines resolve to the A30 rootfs too.
link_directories("${A30_LIBDIR}" "${A30_GLIBDIR}")

# ----------------------------------------------------------------------------
# SDL2 imported target + a tiny SDL2 package config for find_package(SDL2)
# ----------------------------------------------------------------------------
if(NOT TARGET SDL2::SDL2)
    add_library(SDL2::SDL2 SHARED IMPORTED GLOBAL)
    set_target_properties(SDL2::SDL2 PROPERTIES
        IMPORTED_LOCATION "${A30_SDL2_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${A30_SDL2_INCLUDE_DIR}")
endif()
if(NOT TARGET SDL2::SDL2main)
    add_library(SDL2::SDL2main INTERFACE IMPORTED GLOBAL)
    set_target_properties(SDL2::SDL2main PROPERTIES
        INTERFACE_LINK_LIBRARIES SDL2::SDL2)
endif()
set(SDL2_INCLUDE_DIRS "${A30_SDL2_INCLUDE_DIR}")
set(SDL2_LIBRARIES SDL2::SDL2)
set(SDL2_VERSION 2.26.1)

# Some libultraship headers use the distribution-style "#include <SDL2/SDL.h>"
# rather than "#include <SDL.h>", but the SDL2 source tree only ships
# include/SDL.h.  Create a small SDL2/ directory of symlinks inside the build
# tree and put it on the include path so both spellings resolve.
set(_a30_sdl2_compat "${CMAKE_BINARY_DIR}/a30-sdl2")
file(MAKE_DIRECTORY "${_a30_sdl2_compat}/SDL2")
file(GLOB _a30_sdl2_headers "${A30_SDL2_INCLUDE_DIR}/*.h")
foreach(_a30_hdr IN LISTS _a30_sdl2_headers)
    get_filename_component(_a30_hdr_name "${_a30_hdr}" NAME)
    if(NOT EXISTS "${_a30_sdl2_compat}/SDL2/${_a30_hdr_name}")
        file(CREATE_LINK "${_a30_hdr}" "${_a30_sdl2_compat}/SDL2/${_a30_hdr_name}" SYMBOLIC)
    endif()
endforeach()
include_directories(SYSTEM "${_a30_sdl2_compat}")

# libultraship's linux.cmake does find_package(SDL2 REQUIRED) in config mode.
set(_a30_pkgdir "${CMAKE_BINARY_DIR}/a30-cmake")
file(MAKE_DIRECTORY "${_a30_pkgdir}")
file(WRITE "${_a30_pkgdir}/SDL2Config.cmake"
"# Generated by PaperBoat platform.cmake for the Miyoo A30 cross build.
set(SDL2_FOUND TRUE)
set(SDL2_VERSION 2.26.1)
set(SDL2_INCLUDE_DIRS \"${A30_SDL2_INCLUDE_DIR}\")
set(SDL2_LIBRARIES SDL2::SDL2)
if(NOT TARGET SDL2::SDL2)
  add_library(SDL2::SDL2 SHARED IMPORTED)
  set_target_properties(SDL2::SDL2 PROPERTIES
    IMPORTED_LOCATION \"${A30_SDL2_LIBRARY}\"
    INTERFACE_INCLUDE_DIRECTORIES \"${A30_SDL2_INCLUDE_DIR}\")
endif()
if(NOT TARGET SDL2::SDL2main)
  add_library(SDL2::SDL2main INTERFACE IMPORTED)
  set_target_properties(SDL2::SDL2main PROPERTIES
    INTERFACE_LINK_LIBRARIES SDL2::SDL2)
endif()
")
set(SDL2_DIR "${_a30_pkgdir}" CACHE PATH "SDL2 package directory (Miyoo A30)" FORCE)

# ----------------------------------------------------------------------------
# OpenGL ES / EGL
#
# libultraship's cmake/dependencies/linux.cmake links ImGui against
# ${OPENGL_GLESv2_LIBRARY}, while src/CMakeLists.txt links the plain name
# "GLESv2".  Provide both: an imported target called GLESv2 and the absolute
# paths in the OPENGL_* variables used by its linux dependency file.
# ----------------------------------------------------------------------------
if(NOT TARGET GLESv2)
    # libMali has no SONAME, so linking its absolute path records a
    # DT_NEEDED entry of "/workspace/.../libGLESv2.so.2" which does not exist
    # on the device.  -l:libGLESv2.so.2 records the plain device filename.
    add_library(GLESv2 INTERFACE IMPORTED GLOBAL)
    set_target_properties(GLESv2 PROPERTIES
        INTERFACE_LINK_LIBRARIES "-l:libGLESv2.so.2"
        INTERFACE_INCLUDE_DIRECTORIES
            "${A30_KHRONOS_INCLUDE};${A30_GLES3_INCLUDE}")
endif()
if(NOT TARGET EGL)
    add_library(EGL SHARED IMPORTED GLOBAL)
    set_target_properties(EGL PROPERTIES
        IMPORTED_LOCATION "${A30_EGL_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${A30_KHRONOS_INCLUDE}")
endif()

unset(OPENGL_GLESv2_LIBRARY CACHE)
set(OPENGL_GLESv2_LIBRARY "-l:libGLESv2.so.2" CACHE STRING
    "GLESv2 library used by libultraship/ImGui" FORCE)
set(OPENGL_egl_LIBRARY "${A30_EGL_LIBRARY}" CACHE FILEPATH
    "EGL library for the Miyoo A30" FORCE)

# ----------------------------------------------------------------------------
# zlib: cross Debian ARM zlib, NOT rebuilt
#
# torch unconditionally declares a "zlib" FetchContent dependency in its
# non-EMSCRIPTEN/ANDROID branch.  Redirect that FetchContent name at a stub
# source tree so nothing is downloaded, and expose the resulting zlibstatic
# target torch expects on top of the system ZLIB::ZLIB.
# ----------------------------------------------------------------------------
set(ZLIB_INCLUDE_DIR "${A30_ZLIB_INCLUDE_DIR}" CACHE PATH "" FORCE)
set(ZLIB_LIBRARY "${A30_ZLIB_LIBRARY}" CACHE FILEPATH "" FORCE)
set(ZLIB_LIBRARY_RELEASE "${A30_ZLIB_LIBRARY}" CACHE FILEPATH "" FORCE)
set(ZLIB_LIBRARY_DEBUG "${A30_ZLIB_LIBRARY}" CACHE FILEPATH "" FORCE)
find_package(ZLIB REQUIRED)
message(STATUS "Miyoo A30: zlib ${ZLIB_VERSION_STRING} from ${ZLIB_LIBRARY}")

set(_a30_zlib_stub "${CMAKE_BINARY_DIR}/a30-stubs/zlib")
file(WRITE "${_a30_zlib_stub}/CMakeLists.txt"
"# Generated by PaperBoat platform.cmake.
# torch FetchContent-declares 'zlib' and links 'zlibstatic'.  The Miyoo A30
# build uses the cross Debian ARM zlib instead of rebuilding it, so this stub
# source tree (selected via FETCHCONTENT_SOURCE_DIR_ZLIB) only provides the
# alias target torch expects.
add_library(zlibstatic INTERFACE)
target_link_libraries(zlibstatic INTERFACE ZLIB::ZLIB)
")
set(FETCHCONTENT_SOURCE_DIR_ZLIB "${_a30_zlib_stub}" CACHE PATH
    "Use the cross zlib instead of a fetched rebuild" FORCE)
FetchContent_Declare(zlib
    GIT_REPOSITORY https://github.com/madler/zlib.git
    GIT_TAG v1.3.1
    OVERRIDE_FIND_PACKAGE)
FetchContent_MakeAvailable(zlib)

# ----------------------------------------------------------------------------
# bzip2 1.0.8 (no CMake of its own: compile the library sources directly)
# ----------------------------------------------------------------------------
FetchContent_Declare(bzip2
    URL https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz
    URL_HASH SHA256=ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(bzip2)

add_library(bzip2 STATIC
    "${bzip2_SOURCE_DIR}/blocksort.c"
    "${bzip2_SOURCE_DIR}/huffman.c"
    "${bzip2_SOURCE_DIR}/crctable.c"
    "${bzip2_SOURCE_DIR}/randtable.c"
    "${bzip2_SOURCE_DIR}/compress.c"
    "${bzip2_SOURCE_DIR}/decompress.c"
    "${bzip2_SOURCE_DIR}/bzlib.c")
target_include_directories(bzip2 PUBLIC "${bzip2_SOURCE_DIR}")
set_target_properties(bzip2 PROPERTIES
    OUTPUT_NAME bz2
    POSITION_INDEPENDENT_CODE ON)
add_library(BZip2::BZip2 ALIAS bzip2)

# Point FindBZip2 (used by libzip) at the in-tree bzip2.  The library does not
# exist yet at configure time, which is fine: libzip links the BZip2::BZip2
# target above, and CMake orders the build accordingly.
set(BZIP2_INCLUDE_DIR "${bzip2_SOURCE_DIR}" CACHE PATH "" FORCE)
set(BZIP2_LIBRARIES "${CMAKE_BINARY_DIR}/libbz2.a" CACHE FILEPATH "" FORCE)
set(BZIP2_INCLUDE_DIRS "${bzip2_SOURCE_DIR}")
message(STATUS "Miyoo A30: bzip2 1.0.8 static from ${bzip2_SOURCE_DIR}")

# ----------------------------------------------------------------------------
# FetchContent dependencies that libultraship/torch look up with
# find_package(... REQUIRED).  OVERRIDE_FIND_PACKAGE makes the fetched targets
# satisfy those calls (same mechanism PaperBoat uses for Emscripten).
# ----------------------------------------------------------------------------
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_TESTING OFF CACHE BOOL "Disable tests for the A30 cross build" FORCE)

# tinyxml2 11.0.0 (libultraship's streamed XML resources)
set(tinyxml2_BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_Declare(tinyxml2
    GIT_REPOSITORY https://github.com/leethomason/tinyxml2.git
    GIT_TAG 11.0.0
    GIT_SHALLOW TRUE
    OVERRIDE_FIND_PACKAGE)

# nlohmann_json 3.12.0
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE
    OVERRIDE_FIND_PACKAGE)

# spdlog 1.16.0, bundled fmt (matches the Linux/Emscripten builds)
set(SPDLOG_FMT_EXTERNAL OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.16.0
    GIT_SHALLOW TRUE
    OVERRIDE_FIND_PACKAGE)

# yaml-cpp 0.9.0 (the version torch itself pins; PaperBoat links yaml-cpp)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
set(YAML_USE_SYSTEM_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(yaml-cpp
    GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
    GIT_TAG yaml-cpp-0.9.0
    GIT_SHALLOW TRUE)

# libzip 1.11.4: static, zlib + our bzip2, no crypto / lzma / zstd / tools.
set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_REGRESS OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_DOC OFF CACHE BOOL "" FORCE)
set(BUILD_OSSFUZZ OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LIBZIP_DO_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(ENABLE_LZMA OFF CACHE BOOL "" FORCE)
set(ENABLE_ZSTD OFF CACHE BOOL "" FORCE)
set(ENABLE_COMMONCRYPTO OFF CACHE BOOL "" FORCE)
set(ENABLE_GNUTLS OFF CACHE BOOL "" FORCE)
set(ENABLE_MBEDTLS OFF CACHE BOOL "" FORCE)
set(ENABLE_OPENSSL OFF CACHE BOOL "" FORCE)
set(ENABLE_WINDOWS_CRYPTO OFF CACHE BOOL "" FORCE)
FetchContent_Declare(libzip
    GIT_REPOSITORY https://github.com/nih-at/libzip.git
    GIT_TAG v1.11.4
    GIT_SHALLOW TRUE
    OVERRIDE_FIND_PACKAGE)

FetchContent_MakeAvailable(tinyxml2 nlohmann_json spdlog yaml-cpp libzip)

# libultraship's public headers (ship/resource/archive/O2rArchive.h) include
# "zip.h" directly, but libultraship links libzip privately, so its include
# directories do not propagate to the Paperboat target.  Make libzip's source
# headers and the generated zipconf.h visible to every target.
include_directories(SYSTEM
    "${libzip_SOURCE_DIR}/lib"
    "${libzip_BINARY_DIR}")

message(STATUS "Miyoo A30: dependencies configured "
    "(SDL2 ${SDL2_VERSION}, GLESv2 ${A30_GLESv2_LIBRARY}, "
    "zlib ${ZLIB_VERSION_STRING}, bzip2 1.0.8, libzip 1.11.4, "
    "nlohmann_json 3.12.0, tinyxml2 11.0.0, spdlog 1.16.0, yaml-cpp 0.9.0)")
message(STATUS "Miyoo A30: FetchContent sources: "
    "bzip2, libzip, nlohmann_json, tinyxml2, spdlog, yaml-cpp "
    "(zlib redirected to the cross toolchain)")

# ----------------------------------------------------------------------------
# Device runtime shims (getentropy)
#
# The A30 runs glibc 2.23 on Linux 3.4: the getentropy() symbol and the
# getrandom(2) syscall do not exist there.  The GCC 13 static libstdc++.a was
# built against the glibc 2.28 sysroot, so its <random> support object
# references getentropy@GLIBC_2.25.  Linking this shim makes that reference
# resolve locally, so the final executable never asks the device loader for
# GLIBC_2.25.
#
# The library is linked with WHOLE_ARCHIVE: user libraries are expanded before
# the static libstdc++.a on GCC's link line, so a plain archive member would
# not be pulled in (at that point nothing references getentropy yet) and the
# linker would bind the reference to libc.so.6's versioned GLIBC_2.25 symbol.
# ----------------------------------------------------------------------------
set(A30_SHIM_SOURCE "${CMAKE_CURRENT_LIST_DIR}/a30-shims.c"
    CACHE FILEPATH "Miyoo A30 getentropy shim source")
if(NOT EXISTS "${A30_SHIM_SOURCE}")
    set(A30_SHIM_SOURCE "/a30build/a30-shims.c")
endif()
if(NOT EXISTS "${A30_SHIM_SOURCE}")
    message(FATAL_ERROR "Miyoo A30: getentropy shim source not found")
endif()

# Mali-400 (A30) is GLES2-only, but libultraship's GLES backend references a
# few ES3 entry points.  a30-glshims.c forwards those it can to the OES/EXT
# variants the driver exports and no-ops the rest.
set(A30_GL_SHIM_SOURCE "${CMAKE_CURRENT_LIST_DIR}/a30-glshims.c"
    CACHE FILEPATH "Miyoo A30 GLES3->GLES2 shim source")
if(NOT EXISTS "${A30_GL_SHIM_SOURCE}")
    set(A30_GL_SHIM_SOURCE "/a30build/a30-glshims.c")
endif()
if(NOT EXISTS "${A30_GL_SHIM_SOURCE}")
    message(FATAL_ERROR "Miyoo A30: GL shim source not found")
endif()

add_library(a30shims STATIC "${A30_SHIM_SOURCE}" "${A30_GL_SHIM_SOURCE}")
set_target_properties(a30shims PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The platform file is included before add_executable(${PROJECT_NAME}), so the
# target does not exist yet.  Schedule the link at the end of the directory
# scope, when it does.
function(_a30_link_shims)
    set(_a30_exe "")
    if(TARGET Paperboat)
        set(_a30_exe Paperboat)
    elseif(TARGET paperboat)
        set(_a30_exe paperboat)
    endif()

    if(_a30_exe)
        target_link_libraries(${_a30_exe} PRIVATE
            "$<LINK_LIBRARY:WHOLE_ARCHIVE,a30shims>"
            ${CMAKE_DL_LIBS})
        # libultraship's interpreter uses dladdr(); libdl is a separate DSO on
        # this glibc (2.28 sysroot / 2.23 device), so it must be named
        # explicitly.  The deployed binary is called "paperboat".
        set_target_properties(${_a30_exe} PROPERTIES OUTPUT_NAME paperboat)
    else()
        message(WARNING
            "Miyoo A30: no Paperboat executable target found; "
            "the getentropy shim was not linked")
    endif()
endfunction()
cmake_language(DEFER CALL _a30_link_shims)
