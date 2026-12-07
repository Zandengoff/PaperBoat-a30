# Paper Boat — Miyoo A30

A Miyoo A30 port of [PaperBoat](https://github.com/HarbourMasters/PaperBoat), the
native Paper Mario 64 decompilation port built on libultraship and Torch.

This repository is the A30 fork. The upstream project, its documentation and
its releases live here: **https://github.com/HarbourMasters/PaperBoat**

> [!IMPORTANT]
> **AI Disclosure — this is a heavily AI-assisted fork.**
>
> The A30 platform integration, the
> build system and toolchain plumbing, the libultraship/Torch patches, the
> device menu and boot/extraction UI, much of the port-specific C/C++ code, and
> this documentation were produced largely with AI coding agents under human
> direction, review, and hardware testing.
>
> AI-generated code can be incorrect, insecure, incomplete, or incompatible
> with your device or setup. Treat this port as experimental. The human
> maintainer is responsible for what is published here, but no warranty of any
> kind is provided. Review the code before relying on it.
>
> This fork is **not** endorsed by, affiliated with, or supported by Harbour
> Masters, Nintendo, or the upstream PaperBoat maintainers. If you are not
> comfortable with AI-generated code, use the upstream project instead.

## What this is

- A port of PaperBoat to the **Miyoo A30** (ARMv7, Mali-400, 480×640 panel,
  glibc 2.23 / Linux 3.4, spruceOS).
- The desktop, macOS and console builds are left untouched; all A30 work is
  behind `MIYOO_A30`.
- **No ROM, game assets, or copyrighted files are included.** You must supply
  your own supported Paper Mario 64 US dump.
- Not affiliated with Nintendo or Harbour Masters.

## A30 port features

- 640×480 virtual framebuffer rendered and rotated into the A30's 480×640
  panel, with a GLES2 path for the Mali-400.
- Correct depth attachment and scene ordering (the original packed
  depth/stencil attachment silently failed on this driver).
- Full-framebuffer fades and overlays, plus present-time handling for the N64
  overscan bars.
- Shader warm-up during boot and prefetched damage-label assets to avoid
  first-use hitching.
- Handheld boot/extraction flow with on-screen progress and failure screens.
- In-game menu (**HOME**): RESUME, CONTROLS, EXIT GAME.
- Persisted controller mapping tailored to the A30.
- A30 graphics defaults for mipmaps, texture filtering and MSAA, applied only
  when `paperboat.cfg.json` does not already set them.
- Asset-existence checks that avoid loading resources just to test for them.

Technical notes and verified results: [`docs/A30.md`](docs/A30.md)

## Install

### ROM requirements

| | |
| --- | --- |
| Game | Paper Mario (USA) |
| Revision | 1.0 |
| CRC32 | `A7F5CD7E` |
| SHA1 | `3837F44CDA784B466C9A2D99DF70D77C322B97A0` |
| Format | `.z64` (big-endian) |

The port also accepts a byte-swapped `.v64`/`.n64` copy of the same ROM
(CRC32 `D56D1C89`, SHA1 `77693A00418A9D8971B7A005F2001D997E359BFF`).
`config.yml` maps both to the same assets.

1. Download `PaperBoat-A30.zip` from this repository's
   [Releases](https://github.com/Zandengoff/PaperBoat-a30/releases).
2. Extract it into `/mnt/SDCARD/Roms/A30PORTS/`.
3. Put your supported `baserom.us.z64` in the `Paper Boat/` directory.
4. Launch **Paper Boat** from **Games → Ports**.

Expected layout:

```
A30PORTS/
  Paper Boat.sh
  Paper Boat/
    paperboat
    paperboat.o2r
    config.yml
    baserom.us.z64     # supplied by you
```

The first launch extracts the ROM to `paperboat.o2r`, which takes several
minutes on the device. The included `config.yml` accepts the standard US dump
and the alternate US dump used during development.

## Controls

| Action | A30 control |
| --- | --- |
| Move | Analog stick / D-pad |
| Jump, talk | A |
| Hammer | B |
| Partner | Y |
| Ability | X |
| Menus | L1 / R1 |
| Page, tabs | L2 |
| Status bar | R2 or Select |
| Pause | Start |
| In-game menu | HOME |

Controls can be rebound from **HOME → CONTROLS**.

## Build from source

The A30 build needs a GCC 13.3 ARM cross toolchain and the A30 root
filesystem, packaged as the `a30-toolchain` Docker image.

```sh
git submodule update --init --recursive
port/miyooa30/apply-patches.sh
port/miyooa30/build.sh
```

Full requirements, layout and troubleshooting:
[`port/miyooa30/README.md`](port/miyooa30/README.md)

The libultraship and Torch changes are kept as patches in
`port/miyooa30/patches/` so a normal clone can reproduce the working tree.

## Known limitations

- The Mali-400 is OpenGL ES 2.0 only. N64 framebuffer-copy effects (pause blur
  and some transitions) are not reproduced yet, and MSAA is effectively
  disabled.
- This is a work-in-progress port; expect rough edges and verify behaviour on
  your own device.

## Upstream and credits

- [HarbourMasters/PaperBoat](https://github.com/HarbourMasters/PaperBoat) —
  upstream project, builds and releases
- [pmret/papermario](https://github.com/pmret/papermario) — Paper Mario 64
  decompilation
- [bates64/papermario-dx](https://github.com/bates64/papermario-dx) — Paper
  Mario DX
- [Kenix3/libultraship](https://github.com/Kenix3/libultraship) — runtime and
  renderer
- [HarbourMasters/Torch](https://github.com/HarbourMasters/Torch) — asset
  extraction

See [`LICENSE`](LICENSE) for the upstream license.
