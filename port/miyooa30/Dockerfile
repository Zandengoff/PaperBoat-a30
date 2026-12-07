# ============================================================================
# a30-toolchain:build — the single Miyoo A30 cross-build image.
#
# All A30 ports use this image.  It is a two-stage build:
#
#   * Stage "builder" builds GCC 13.3 for arm-linux-gnueabihf against the
#     Debian buster glibc 2.28 sysroot (the same one the old GCC 8.3 image
#     used).  This gives full C++20 support while keeping binary symbol
#     versions <= GLIBC_2.28, so the binaries still run on the A30 (glibc
#     2.23, kernel 3.4).  Building GCC from source is necessary because
#     Ubuntu 24.04's prebuilt libstdc++ is compiled against glibc 2.39 and
#     would drag in GLIBC_2.32/2.34/2.36/2.38 symbols.
#
#   * Stage 2 is the usable image: target binutils, GCC 13.3, the buster
#     sysroot, CMake 3.31.6, ninja, python3, qemu-user-static and the same
#     /workspace tree as the original scoundrel miyooa30-toolchain image.
#
# Build (the ubuntu24/ input tree is described in README.md):
#   cd port/miyooa30
#   docker build --network=host -f Dockerfile -t a30-toolchain:latest .
# ============================================================================

# ---------------------------------------------------------------------------
# Stage 1: build the cross compiler
# ---------------------------------------------------------------------------
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        binutils-arm-linux-gnueabihf \
        flex bison texinfo m4 \
        libgmp-dev libmpfr-dev libmpc-dev libisl-dev zlib1g-dev \
        wget curl xz-utils ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Buster glibc 2.28 ARM sysroot in the standard layout GCC expects:
#   /opt/a30sysroot/usr/include, /opt/a30sysroot/usr/lib, /opt/a30sysroot/lib
COPY ubuntu24/a30sysroot /opt/a30sysroot
RUN set -eux; \
    ln -sfn usr/lib /opt/a30sysroot/lib; \
    # GCC/binutils may reference Debian's cross layout paths
    # (/usr/arm-linux-gnueabihf/lib/libc.so.6 ...).  Make them resolve to the
    # buster libs inside the sysroot too.
    ln -sfn . /opt/a30sysroot/usr/arm-linux-gnueabihf; \
    test -f /opt/a30sysroot/usr/arm-linux-gnueabihf/lib/libc.so.6; \
    test -f /opt/a30sysroot/usr/include/stdio.h

WORKDIR /build

# GCC 13.3.0 source.
RUN set -eux; \
    curl -fL --retry 3 -o gcc-13.3.0.tar.xz https://ftp.gnu.org/gnu/gcc/gcc-13.3.0/gcc-13.3.0.tar.xz; \
    tar -xf gcc-13.3.0.tar.xz; \
    rm -f gcc-13.3.0.tar.xz

# Cross compiler targeting arm-linux-gnueabihf, rooted in the buster sysroot.
# Its libstdc++ is therefore compiled against glibc 2.28 headers, which is the
# whole point (no GLIBC_2.29+ symbol references from the C++ runtime).
RUN set -eux; \
    mkdir -p /build/gcc-build; \
    cd /build/gcc-build; \
    /build/gcc-13.3.0/configure \
        --target=arm-linux-gnueabihf \
        --prefix=/opt/gcc13-a30 \
        --with-sysroot=/opt/a30sysroot \
        --with-arch=armv7-a \
        --with-fpu=neon-vfpv4 \
        --with-float=hard \
        --enable-languages=c,c++ \
        --disable-multilib \
        --disable-bootstrap \
        --disable-libsanitizer \
        --disable-libssp \
        --disable-libgomp \
        --disable-libquadmath \
        --disable-libvtv \
        --disable-nls \
        --enable-threads=posix \
        --enable-__cxa_atexit \
        --enable-checking=release \
        --with-gnu-as \
        --with-gnu-ld; \
    make -j"$(nproc)"; \
    make install-strip; \
    /opt/gcc13-a30/bin/arm-linux-gnueabihf-g++ --version; \
    /opt/gcc13-a30/bin/arm-linux-gnueabihf-g++ -dumpmachine; \
    # keep the install only
    rm -rf /build/gcc-build /build/gcc-13.3.0

# ---------------------------------------------------------------------------
# Stage 2: usable image
# ---------------------------------------------------------------------------
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        binutils-arm-linux-gnueabihf \
        libgmp10 libmpfr6 libmpc3 libisl23 zlib1g \
        git curl wget ca-certificates ninja-build file patch \
        make xz-utils \
        python3 \
        qemu-user-static \
    && rm -rf /var/lib/apt/lists/*

# The GCC 13 cross compiler built against glibc 2.28.
COPY --from=builder /opt/gcc13-a30 /opt/gcc13-a30
# Keep the sysroot in the final image too (link-time + qemu -L runtime tree).
COPY --from=builder /opt/a30sysroot /opt/a30sysroot
RUN set -eux; \
    ln -sfn usr/lib /opt/a30sysroot/lib; \
    # GCC looks for $sysroot/usr/include/../arm-linux-gnueabihf helpers
    ln -sfn . /opt/a30sysroot/usr/include/arm-linux-gnueabihf; \
    test -x /opt/gcc13-a30/bin/arm-linux-gnueabihf-g++; \
    test -f /opt/a30sysroot/usr/lib/libc.so.6; \
    # Target binutils come from Ubuntu's binutils-arm-linux-gnueabihf, but a
    # from-source GCC expects them in its own prefix (and looks up "as"/"ld"
    # unprefixed on PATH).  Provide both spellings.
    mkdir -p /opt/gcc13-a30/arm-linux-gnueabihf/bin; \
    for t in as ld ld.bfd ar ranlib nm objcopy objdump strip readelf \
             addr2line c++filt gprof size strings elfedit; do \
        ln -sf "/usr/bin/arm-linux-gnueabihf-${t}" "/opt/gcc13-a30/arm-linux-gnueabihf/bin/${t}"; \
        ln -sf "/usr/bin/arm-linux-gnueabihf-${t}" "/opt/gcc13-a30/bin/${t}"; \
        ln -sf "/usr/bin/arm-linux-gnueabihf-${t}" "/usr/local/bin/${t}"; \
    done; \
    /opt/gcc13-a30/bin/arm-linux-gnueabihf-g++ -print-prog-name=as; \
    /opt/gcc13-a30/bin/arm-linux-gnueabihf-g++ -print-prog-name=ld

ENV PATH="/opt/gcc13-a30/bin:${PATH}"

# CMake >= 3.30 from the official Kitware self-extracting binary.
RUN set -eux; \
    curl -fL --retry 3 -o /tmp/cmake-3.31.6-linux-x86_64.sh \
        https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-linux-x86_64.sh; \
    chmod +x /tmp/cmake-3.31.6-linux-x86_64.sh; \
    /tmp/cmake-3.31.6-linux-x86_64.sh --skip-license --prefix=/usr/local; \
    rm -f /tmp/cmake-3.31.6-linux-x86_64.sh; \
    cmake --version | grep -q '3\.31\.6'

# A30 target tree (paths used by platform.cmake and the toolchain file).
COPY ubuntu24/a30rootfs/miyooa30 /workspace/miyooa30
COPY ubuntu24/sdl2-include/include /workspace/SDL2-2.26.1/include

# Static C++ runtime by default, so no libstdc++.so.6 from the build host can
# ever leak into the A30 binary.  (toolchain-a30.cmake sets it explicitly too.)
ENV LDFLAGS="-static-libstdc++ -static-libgcc"

WORKDIR /workspace
