#!/usr/bin/env bash
# ============================================================================
# PaperBoat -> Miyoo A30 cross build.
#
# Configures (unless --configure-only is given, or CMakeCache.txt exists) and
# builds PaperBoat inside the a30-toolchain image, then generates the
# save-state range table, strips the binary and packages a release zip.
#
# Requirements:
#   * Docker
#   * the a30-toolchain image (see port/miyooa30/README.md)
#
# Usage:
#   port/miyooa30/build.sh                  # configure + build + package
#   port/miyooa30/build.sh --configure-only # configure step only
#   A30_BUILD_DIR=/tmp/pb-a30 port/miyooa30/build.sh
# ============================================================================
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="$(cd "${HERE}/../.." && pwd)"
BUILD_DIR="${A30_BUILD_DIR:-${SRC_DIR}/build/a30}"
IMAGE="${A30_IMAGE:-a30-toolchain:latest}"
JOBS="${A30_JOBS:-$(nproc)}"
ZIP_PATH="${A30_ZIP:-${SRC_DIR}/PaperBoat-A30.zip}"
CONFIGURE_ONLY=0

if [[ "${1:-}" == "--configure-only" ]]; then
    CONFIGURE_ONLY=1
fi

command -v docker >/dev/null 2>&1 || { echo "docker not found" >&2; exit 2; }
docker image inspect "${IMAGE}" >/dev/null 2>&1 || {
    echo "missing Docker image '${IMAGE}'; see port/miyooa30/README.md" >&2
    exit 2
}

mkdir -p "${BUILD_DIR}"

echo "PaperBoat Miyoo A30 build"
echo "  image:  ${IMAGE}"
echo "  source: ${SRC_DIR} -> /src"
echo "  build:  ${BUILD_DIR} -> /builddir"
echo "  jobs:   ${JOBS}"

# CMake flags shared by configure and build.  The A30 support files are read
# from the mounted source tree, so an out-of-tree iteration copy is not needed.
cmake_flags=(
    -S /src -B /builddir -G Ninja
    -DCMAKE_TOOLCHAIN_FILE=/src/port/miyooa30/toolchain-a30.cmake
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    -DCMAKE_C_COMPILER=arm-linux-gnueabihf-gcc
    -DCMAKE_CXX_COMPILER=arm-linux-gnueabihf-g++
    -DMIYOO_A30=ON
    -DA30_PLATFORM_FILE=/src/port/miyooa30/platform.cmake
    -DA30_KHRONOS_INCLUDE=/src/port/miyooa30/include
    -DA30_GLES3_INCLUDE=/src/port/miyooa30/include
    -DA30_SHIM_SOURCE=/src/port/miyooa30/a30-shims.c
    -DA30_GL_SHIM_SOURCE=/src/port/miyooa30/a30-glshims.c
)

docker run --rm \
    -v "${SRC_DIR}:/src" \
    -v "${BUILD_DIR}:/builddir" \
    "${IMAGE}" \
    bash -lc '
        set -euo pipefail

        # The source tree is bind-mounted from the host, so its owner UID does
        # not match root inside the container.
        git config --global --add safe.directory /src

        if [[ ! -f /builddir/CMakeCache.txt ]]; then
            cmake "$@" || exit $?
        else
            cmake "$@" >/dev/null || exit $?
        fi

        if [[ "'"${CONFIGURE_ONLY}"'" == "1" ]]; then
            exit 0
        fi

        ninja -C /builddir -j'"${JOBS}"' paperboat
    ' bash "${cmake_flags[@]}"

[[ "${CONFIGURE_ONLY}" == "1" ]] && exit 0

# Condense the linker map into the save-state range table (game .data/.bss
# ranges). Ships next to the executable; the port reads it at startup.
python3 "${HERE}/gen_state_ranges.py" "${BUILD_DIR}/paperboat.map" "${BUILD_DIR}/state_ranges.bin"

# Strip and package into the project directory (the zip itself is ignored by
# git).  paperboat.o2r is produced by the CMake build.
docker run --rm -v "${BUILD_DIR}:/builddir" "${IMAGE}" bash -lc '
    cp /builddir/paperboat /builddir/paperboat.stripped &&
    arm-linux-gnueabihf-strip /builddir/paperboat.stripped'

python3 "${HERE}/package.py" "${BUILD_DIR}" "${ZIP_PATH}" "${HERE}/launcher.sh"

echo "done: ${ZIP_PATH}"
