#pragma once

#include <cstdint>

// Paper Mario's controller layout on the A30, copied from the reference port
// (kit/platform/miyoo_remap.c + game/port/port_sdl.c): each N64 input, the A30
// button that gives it and a short action label. The mapping is applied to the
// engine's control deck and persisted in saves/controls.cfg.
namespace A30Controls {

enum N64Input {
    N64_A,
    N64_B,
    N64_Z,
    N64_START,
    N64_L,
    N64_R,
    N64_CUP,
    N64_CDOWN,
    N64_CLEFT,
    N64_CRIGHT,
    N64_STICK,
    N64_DPAD,
    N64_COUNT
};

// The A30's own buttons (the ten the screen can remap), plus the fixed ones.
enum PadButton {
    PAD_NONE = 0,
    PAD_A,
    PAD_B,
    PAD_X,
    PAD_Y,
    PAD_L1,
    PAD_L2,
    PAD_R1,
    PAD_R2,
    PAD_START,
    PAD_SELECT,
    PAD_DPAD,
    PAD_COUNT
};

struct Row {
    int n64;
    int pad;
    int alt;
    const char* what;
};

int RowCount();
const Row& GetRow(int index);
const char* N64Name(int n64);   // "A", "Z", "C-UP", ...
const char* PadName(int pad);   // "A", "L1", "D-PAD", ...

bool IsFixed(int index);        // PAD_NONE / PAD_DPAD rows cannot be rebound
// Binds `pad` to the row, swapping with whichever row used it before.
void Assign(int index, int pad);
void ResetDefaults();

void Init();   // loads saves/controls.cfg (if present) and applies the mapping
void Apply();  // rewrites the control deck's keyboard mappings from the layout
void Save();

// Scancode (Ship::KbScancode) the pad button sends on this device.
int PadScancode(int pad);

} // namespace A30Controls
