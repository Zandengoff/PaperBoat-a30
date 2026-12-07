# Canonical CMake toolchain file for the Miyoo A30 (ARMv7 hard-float).
#
# It expects the a30-toolchain image (GCC 13.3 cross compiler, buster glibc
# 2.28 sysroot, A30 rootfs).  From the repository root:
#   cmake -S . -B build/a30 -G Ninja \
#       -DCMAKE_TOOLCHAIN_FILE=port/miyooa30/toolchain-a30.cmake -DMIYOO_A30=ON
#
# port/miyooa30/build.sh wraps this with the right Docker mounts.
#
# Compiler: GCC 13.3 cross compiler from a30-toolchain:build, built against
# the Debian buster glibc 2.28 sysroot (/opt/a30sysroot).  GCC 13 gives full
# C++20 support while keeping binary symbol versions <= GLIBC_2.28 (the A30
# itself ships glibc 2.23; the historical A30 ports used the same 2.28
# headers).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabihf-g++)

set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Allwinner A33: four Cortex-A7 cores, ARMv7-A with NEON + VFPv4.
# -mfpu must be explicit: the -march=armv7-a+neon-vfpv4 shorthand leaves the
# default FPU in place, so __ARM_NEON would stay undefined.  Verified:
# __ARM_NEON=1, real NEON codegen, ELF tags Tag_FP_arch: VFPv4 /
# Tag_Advanced_SIMD_arch: NEONv1 with Fused-MAC.
set(CMAKE_C_FLAGS_INIT "-march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -O2 -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "-march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -O2 -ffunction-sections -fdata-sections")

# Search the A30 runtime rootfs for target libraries/headers too.
set(CMAKE_FIND_ROOT_PATH /workspace/miyooa30)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)

# Static C++ runtime: the device must never need the build host's
# libstdc++.so.6.  The compiler itself is already rooted in the glibc 2.28
# sysroot, so this does not reintroduce new symbol versions.
#
# --gc-sections drops unreferenced functions from the static libstdc++ (the
# pulled-in random.o otherwise references getentropy@GLIBC_2.25, above the
# A30's glibc 2.23).  With it the sample C++20 binary needs only GLIBC_2.17.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc -Wl,--gc-sections" CACHE STRING "" FORCE)

set(THREADS_PREFER_PTHREAD_FLAG ON)
