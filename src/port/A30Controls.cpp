#if defined(MIYOO_A30)

#include "A30Controls.h"

#include <spdlog/spdlog.h>

#include <libultraship/libultra/controller.h>

#include <ship/Context.h>
#include <ship/controller/controldeck/ControlDeck.h>
#include <ship/controller/controldevice/controller/Controller.h>
#include <ship/controller/controldevice/controller/ControllerButton.h>
#include <ship/controller/controldevice/controller/ControllerStick.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToAxisDirectionMapping.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToButtonMapping.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace A30Controls {
namespace {

// Paper Mario's layout: game/port/port_sdl.c in the reference port.
struct RowDef {
    int n64;
    int pad;
    int alt;
    const char* what;
};

RowDef sDefs[N64_COUNT] = {
    { N64_A, PAD_A, PAD_NONE, "JUMP, TALK" },
    { N64_B, PAD_B, PAD_NONE, "HAMMER" },
    { N64_Z, PAD_Y, PAD_NONE, "PARTNER" },
    { N64_R, PAD_L2, PAD_NONE, "PAGE, TABS" },
    { N64_START, PAD_START, PAD_NONE, "PAUSE" },
    { N64_CUP, PAD_R2, PAD_SELECT, "STATUS BAR" },
    { N64_CDOWN, PAD_X, PAD_NONE, "ABILITY" },
    { N64_CLEFT, PAD_L1, PAD_NONE, "MENU" },
    { N64_CRIGHT, PAD_R1, PAD_NONE, "MENU" },
    { N64_L, PAD_NONE, PAD_NONE, nullptr },
    { N64_STICK, PAD_DPAD, PAD_NONE, "MOVE" },
    { N64_DPAD, PAD_NONE, PAD_NONE, nullptr },
};

const int kPadScancode[PAD_COUNT] = {
    0,
    Ship::LUS_KB_SPACE,
    Ship::LUS_KB_CONTROL,
    Ship::LUS_KB_SHIFT,
    Ship::LUS_KB_ALT,
    Ship::LUS_KB_E,
    Ship::LUS_KB_TAB,
    Ship::LUS_KB_T,
    Ship::LUS_KB_BACKSPACE,
    Ship::LUS_KB_ENTER,
    Ship::LUS_KB_CONTROL + 0x100,
    0,
};

const char* const kPadName[PAD_COUNT] = {
    "-", "A", "B", "X", "Y", "L1", "L2", "R1", "R2", "START", "SELECT", "D-PAD",
};

const char* const kN64Name[N64_COUNT] = {
    "A", "B", "Z", "START", "L", "R", "C-UP", "C-DOWN", "C-LEFT", "C-RIGHT", "STICK", "D-PAD",
};

constexpr const char* kCfgPath = "saves/controls.cfg";

void resetRows() {
    for (int i = 0; i < N64_COUNT; i++) {
        sDefs[i].pad = 0;
    }
    // Restore from the reference table.
    static const int defPad[N64_COUNT] = { PAD_A, PAD_B, PAD_Y, PAD_L2, PAD_START, PAD_R2,
                                           PAD_X, PAD_L1, PAD_R1, PAD_NONE, PAD_DPAD, PAD_NONE };
    static const int defAlt[N64_COUNT] = { PAD_NONE, PAD_NONE, PAD_NONE, PAD_NONE, PAD_NONE, PAD_SELECT,
                                           PAD_NONE, PAD_NONE, PAD_NONE, PAD_NONE, PAD_NONE, PAD_NONE };
    for (int i = 0; i < N64_COUNT; i++) {
        sDefs[i].pad = defPad[i];
        sDefs[i].alt = defAlt[i];
    }
}

CONTROLLERBUTTONS_T buttonFor(int n64) {
    switch (n64) {
        case N64_A: return BTN_A;
        case N64_B: return BTN_B;
        case N64_Z: return BTN_Z;
        case N64_START: return BTN_START;
        case N64_L: return BTN_L;
        case N64_R: return BTN_R;
        case N64_CUP: return BTN_CUP;
        case N64_CDOWN: return BTN_CDOWN;
        case N64_CLEFT: return BTN_CLEFT;
        case N64_CRIGHT: return BTN_CRIGHT;
        default: return 0;
    }
}

} // namespace

int RowCount() {
    return N64_COUNT;
}

const Row& GetRow(int index) {
    static const Row empty = { N64_L, PAD_NONE, PAD_NONE, nullptr };
    if (index < 0 || index >= N64_COUNT) {
        return empty;
    }
    static Row out;
    out.n64 = sDefs[index].n64;
    out.pad = sDefs[index].pad;
    out.alt = sDefs[index].alt;
    out.what = sDefs[index].what;
    return out;
}

const char* N64Name(int n64) {
    return (n64 >= 0 && n64 < N64_COUNT) ? kN64Name[n64] : "?";
}

const char* PadName(int pad) {
    return (pad >= 0 && pad < PAD_COUNT) ? kPadName[pad] : "?";
}

int PadScancode(int pad) {
    return (pad >= 0 && pad < PAD_COUNT) ? kPadScancode[pad] : 0;
}

bool IsFixed(int index) {
    if (index < 0 || index >= N64_COUNT) {
        return true;
    }
    return sDefs[index].pad == PAD_NONE || sDefs[index].pad == PAD_DPAD;
}

void Assign(int index, int pad) {
    if (index < 0 || index >= N64_COUNT || pad <= PAD_A || pad > PAD_SELECT) {
        return;
    }
    // Swap with the row that already uses that button.
    for (int i = 0; i < N64_COUNT; i++) {
        if (i == index) {
            continue;
        }
        if (sDefs[i].pad == pad) {
            sDefs[i].pad = sDefs[index].pad;
        }
        if (sDefs[i].alt == pad) {
            sDefs[i].alt = PAD_NONE;
        }
    }
    sDefs[index].pad = pad;
    sDefs[index].alt = PAD_NONE;
    Apply();
    Save();
}

void ResetDefaults() {
    resetRows();
    Apply();
    Save();
    SPDLOG_INFO("[a30] controls reset to the Paper Mario layout");
}

void Apply() {
    auto context = Ship::Context::GetRawInstance();
    if (context == nullptr) {
        return;
    }
    auto controlDeck = context->GetControlDeck();
    if (controlDeck == nullptr) {
        return;
    }
    auto ctrl = controlDeck->GetControllerByPort(0);
    if (ctrl == nullptr) {
        return;
    }

    ctrl->ClearAllMappingsForDeviceType(Ship::PhysicalDeviceType::Keyboard);

    auto addButton = [&](CONTROLLERBUTTONS_T bitmask, int scancode) {
        if (bitmask == 0 || scancode == 0) {
            return;
        }
        if (auto btn = ctrl->GetButton(bitmask)) {
            auto mapping = std::make_shared<Ship::KeyboardKeyToButtonMapping>(0, bitmask,
                                                                             static_cast<Ship::KbScancode>(scancode));
            btn->AddButtonMapping(mapping);
            mapping->SaveToConfig();
            btn->SaveButtonMappingIdsToConfig();
        }
    };

    for (int i = 0; i < N64_COUNT; i++) {
        if (sDefs[i].n64 == N64_STICK || sDefs[i].n64 == N64_DPAD) {
            continue;
        }
        const CONTROLLERBUTTONS_T btn = buttonFor(sDefs[i].n64);
        addButton(btn, PadScancode(sDefs[i].pad));
        if (sDefs[i].alt != PAD_NONE) {
            addButton(btn, PadScancode(sDefs[i].alt));
        }
    }

    addButton(BTN_DUP, Ship::LUS_KB_ARROWKEY_UP);
    addButton(BTN_DDOWN, Ship::LUS_KB_ARROWKEY_DOWN);
    addButton(BTN_DLEFT, Ship::LUS_KB_ARROWKEY_LEFT);
    addButton(BTN_DRIGHT, Ship::LUS_KB_ARROWKEY_RIGHT);

    if (auto ls = ctrl->GetLeftStick()) {
        auto addAxis = [&](Ship::Direction dir, int scancode) {
            auto mapping = std::make_shared<Ship::KeyboardKeyToAxisDirectionMapping>(
                0, Ship::LEFT_STICK, dir, static_cast<Ship::KbScancode>(scancode));
            ls->AddAxisDirectionMapping(dir, mapping);
            mapping->SaveToConfig();
            ls->SaveAxisDirectionMappingIdsToConfig();
        };
        addAxis(Ship::UP, Ship::LUS_KB_ARROWKEY_UP);
        addAxis(Ship::DOWN, Ship::LUS_KB_ARROWKEY_DOWN);
        addAxis(Ship::LEFT, Ship::LUS_KB_ARROWKEY_LEFT);
        addAxis(Ship::RIGHT, Ship::LUS_KB_ARROWKEY_RIGHT);
    }
}

void Save() {
    std::error_code ec;
    std::filesystem::create_directories("saves", ec);
    std::FILE* f = std::fopen(kCfgPath, "w");
    if (f == nullptr) {
        return;
    }
    std::fputs("# A30 controls: <N64 input>=<pad button>\n", f);
    for (int i = 0; i < N64_COUNT; i++) {
        std::fprintf(f, "%s=%s\n", kN64Name[sDefs[i].n64], kPadName[sDefs[i].pad]);
    }
    std::fclose(f);
}

void Init() {
    resetRows();
    if (std::FILE* f = std::fopen(kCfgPath, "r")) {
        char line[96];
        while (std::fgets(line, sizeof(line), f)) {
            char* eq = std::strchr(line, '=');
            if (line[0] == '#' || eq == nullptr) {
                continue;
            }
            *eq = 0;
            char* val = eq + 1;
            char* end = val + std::strlen(val);
            while (end > val && (end[-1] == '\n' || end[-1] == '\r')) {
                --end;
            }
            *end = 0;

            int n64 = -1;
            int pad = -1;
            for (int i = 0; i < N64_COUNT; i++) {
                if (std::strcmp(line, kN64Name[i]) == 0) {
                    n64 = i;
                }
            }
            for (int p = 0; p < PAD_COUNT; p++) {
                if (std::strcmp(val, kPadName[p]) == 0) {
                    pad = p;
                }
            }
            if (n64 < 0) {
                continue;
            }
            for (int i = 0; i < N64_COUNT; i++) {
                if (sDefs[i].n64 == n64) {
                    sDefs[i].pad = (pad >= 0) ? pad : PAD_NONE;
                    sDefs[i].alt = PAD_NONE;
                }
            }
        }
        std::fclose(f);
    }
    Apply();
    SPDLOG_INFO("[a30] controls: Paper Mario layout applied");
}

} // namespace A30Controls

#else

#include "A30Controls.h"

namespace A30Controls {
int RowCount() { return 0; }
const Row& GetRow(int) { static Row r = {}; return r; }
const char* N64Name(int) { return "?"; }
const char* PadName(int) { return "?"; }
bool IsFixed(int) { return true; }
void Assign(int, int) {}
void ResetDefaults() {}
void Init() {}
void Apply() {}
void Save() {}
int PadScancode(int) { return 0; }
} // namespace A30Controls

#endif
