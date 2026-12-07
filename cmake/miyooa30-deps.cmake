# ============================================================================
# Miyoo A30 dependency wrapper (guarded by MIYOO_A30; a no-op otherwise)
#
# The platform file and its vendored Khronos headers/shims live in
# port/miyooa30/.  A30_PLATFORM_FILE (or the A30_PLATFORM_FILE / A30DEPS
# environment variables) can still point at an out-of-tree copy while
# iterating on the build infrastructure.
# ============================================================================
if(NOT MIYOO_A30)
    return()
endif()

set(_a30_default_platform_file "${CMAKE_CURRENT_LIST_DIR}/../port/miyooa30/platform.cmake")
if(EXISTS "${_a30_default_platform_file}")
    get_filename_component(_a30_default_platform_file "${_a30_default_platform_file}" ABSOLUTE)
endif()

set(_a30_platform_file "${_a30_default_platform_file}")
if(DEFINED A30_PLATFORM_FILE AND A30_PLATFORM_FILE)
    set(_a30_platform_file "${A30_PLATFORM_FILE}")
elseif(DEFINED ENV{A30_PLATFORM_FILE} AND EXISTS "$ENV{A30_PLATFORM_FILE}")
    set(_a30_platform_file "$ENV{A30_PLATFORM_FILE}")
elseif(DEFINED ENV{A30DEPS} AND EXISTS "$ENV{A30DEPS}")
    set(_a30_platform_file "$ENV{A30DEPS}")
endif()

if(NOT EXISTS "${_a30_platform_file}")
    message(FATAL_ERROR
        "MIYOO_A30 is ON but the A30 platform file was not found at "
        "'${_a30_platform_file}'. Pass -DA30_PLATFORM_FILE=<path> or set "
        "A30_PLATFORM_FILE / A30DEPS in the environment.")
endif()

# ----------------------------------------------------------------------------
# Cortex-A7 (Allwinner A33) code generation
#
# The toolchain file seeds CMAKE_*_FLAGS with "-march=armv7-a". GCC treats an
# explicit -march as conflicting with -mcpu (the -mcpu is silently ignored),
# so drop it and let -mcpu choose the ISA; this also enables the A7's integer
# divide unit. The math flags let sqrtf become a hardware vsqrt instead of a
# libm call. -ffp-contract=fast is already the GNU default but is kept explicit.
# Deliberately no -ffast-math: the decomp's float behaviour must stay within
# normal IEEE semantics. This does not change the render resolution.
# ----------------------------------------------------------------------------
foreach(_a30_flags_var CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
    if(DEFINED ${_a30_flags_var})
        string(REGEX REPLACE "(^| )-march=[^ ]+" "" ${_a30_flags_var} "${${_a30_flags_var}}")
    endif()
endforeach()
add_compile_options(
    -mcpu=cortex-a7
    -mtune=cortex-a7
    -mfpu=neon-vfpv4
    -mfloat-abi=hard
    -fno-math-errno
    -fno-trapping-math
    -ffp-contract=fast
)

message(STATUS "Miyoo A30: including platform file ${_a30_platform_file}")
include("${_a30_platform_file}")
