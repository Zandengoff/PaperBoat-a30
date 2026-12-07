# PaperBoat on the Miyoo A30

ARMv7 port of PaperBoat for the Miyoo A30 (Allwinner A33, Mali-400, 480x640
panel, glibc 2.23 / Linux 3.4, spruceOS).

The port keeps the desktop build untouched: everything is behind `MIYOO_A30`
(or `USE_OPENGLES`) and the submodule changes are applied as patches.

## Layout

| Path | Purpose |
| --- | --- |
| `toolchain-a30.cmake` | GCC 13.3 ARM hard-float toolchain (C++20, static libstdc++/libgcc, `--gc-sections`) |
| `platform.cmake` | SDL2/GLESv2/EGL targets and FetchContent dependencies, included from `cmake/miyooa30-deps.cmake` |
| `a30-shims.c` | `getentropy()` on `/dev/urandom` for glibc 2.23 |
| `a30-glshims.c` | ES3→ES2 entry points and `logf`/`powf` wrappers for the Mali-400 driver |
| `include/` | Vendored Khronos EGL/GLES2/GLES3/KHR headers |
| `patches/` | libultraship and Torch changes (applied to the pinned submodules) |
| `apply-patches.sh` | Initialises submodules and applies those patches |
| `build.sh` | Configures, builds, strips and packages inside the toolchain image |
| `package.py`, `launcher.sh`, `rom-config.yml` | A30PORTS release packaging |
| `Dockerfile` | Toolchain image definition (build inputs described below) |

## 1. Get the toolchain image

The build runs in `a30-toolchain:latest`, a GCC 13.3 cross compiler targeting
the A30's glibc 2.23. The image definition is in `Dockerfile`; it also needs
an `ubuntu24/` input tree that is **not** part of this repository:

```
ubuntu24/a30rootfs/miyooa30   # target root filesystem (libs, SDL2 backend)
ubuntu24/sdl2-include/include # SDL2 2.26.1 headers
ubuntu24/a30sysroot           # Debian buster armhf sysroot (glibc 2.28)
```

These contain third-party binaries and device system files, so they are not
distributed here. If you already have the image, skip this step:

```sh
cd port/miyooa30
docker build --network=host -f Dockerfile -t a30-toolchain:latest .
```

## 2. Apply the submodule patches

The port needs renderer changes in libultraship and an asset-path change in
Torch. They are stored as patches against the commits pinned by this repo:

```sh
git submodule update --init --recursive
port/miyooa30/apply-patches.sh
```

## 3. Build

```sh
port/miyooa30/build.sh
```

The script configures `build/a30`, builds the `paperboat` target, strips the
binary and writes `PaperBoat-A30.zip` in the repository root. Both `build/`
and `*.zip` are git-ignored.

Useful overrides: `A30_IMAGE`, `A30_BUILD_DIR`, `A30_JOBS`, `A30_ZIP`.
`--configure-only` stops after the CMake configure step.

### A30 graphics defaults

At startup the port registers these as fallback CVars. A value present in
`paperboat.cfg.json` always wins, so existing settings are not overwritten.

| CVar | Default | Why |
| --- | --- | --- |
| `gEnhancements.Graphics.DisableMipmaps` | `1` | N64 textures do not need generated mip chains |
| `gEnhancements.Mods.AutoMipmaps` | `0` | Only useful for HD packs; avoids extra work |
| `gSettings.TextureFilter` | `2` (None) | Nearest filtering is cheaper and authentic |
| `gSettings.2DTextureFilter` | `1` (Sharp) | Keeps sprites crisp |
| `gSettings.DialogueTextFilter` | `1` (Sharp) | Better text on the 480×640 panel |
| `gSettings.MSAAValue` | `0` | The Mali-400 is GLES2-only; MSAA is a no-op |

## 4. Install

Extract the zip into `/mnt/SDCARD/Roms/A30PORTS/` so it looks like:

```
A30PORTS/
  Paper Boat.sh
  Paper Boat/
    paperboat
    paperboat.o2r
    config.yml
    baserom.us.z64     # supplied by you
```

Launch it from **Games → Ports**. The first run extracts the ROM to
`paperboat.o2r`; that takes several minutes on the device.

The supplied ROM must be **Paper Mario (USA) v1.0**: CRC32 `A7F5CD7E`, SHA1
`3837F44CDA784B466C9A2D99DF70D77C322B97A0` (`.z64`). A byte-swapped
`.v64`/`.n64` copy of the same dump is also accepted: CRC32 `D56D1C89`, SHA1
`77693A00418A9D8971B7A005F2001D997E359BFF`. Both entries are in
`rom-config.yml`. Delete `paperboat.o2r` if you want to re-extract.

## Known limitation

The Mali-400 exposes OpenGL ES 2.0 only. `glBlitFramebuffer` is a no-op in
`a30-glshims.c`, so N64 framebuffer-copy effects (pause blur and some
transitions) are not reproduced yet; MSAA is effectively disabled. See
[`docs/A30.md`](../../docs/A30.md) for the full technical notes.
