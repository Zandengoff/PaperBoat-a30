#if defined(MIYOO_A30)

#include "A30Menu.h"
#include "SaveState.h"
#include "A30Font.h"
#include "A30Controls.h"

#include <imgui.h>
#include <spdlog/spdlog.h>

#include <libultraship/libultra/controller.h>

#include <ship/Context.h>
#include <ship/controller/controldeck/ControlDeck.h>
#include <ship/controller/controldevice/controller/Controller.h>
#include <ship/controller/controldevice/controller/ControllerButton.h>
#include <ship/controller/controldevice/controller/ControllerStick.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToButtonMapping.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToAxisDirectionMapping.h>
#include <ship/window/Window.h>

#include <SDL.h>

#include <cstdio>
#include <cstring>

extern "C" void GameEngine_A30OnStateLoaded(void);
extern "C" int GameEngine_A30CanSaveState(void);
extern "C" int GameEngine_A30GetLogical(PaperboatSaveState::LogicalState* out);
extern "C" void GameEngine_A30WarpTo(const PaperboatSaveState::LogicalState* in);

namespace A30Menu {
namespace {

enum Item { I_RESUME, I_SAVE, I_LOAD, I_CONTROLS, I_EXIT, I_COUNT };
const char* const kItemName[I_COUNT] = { "RESUME", "SAVE STATE", "LOAD STATE", "CONTROLS", "EXIT GAME" };

// Save/load state are hidden: the snapshots contain live host pointers and are
// only valid in the process that created them, so they cannot be carried across
// a quit/relaunch. The enum values and their handlers stay for a future
// cross-session implementation, but they are not reachable from this menu.
constexpr Item kVisibleItems[] = { I_RESUME, I_CONTROLS, I_EXIT };
constexpr int kVisibleCount = (int) (sizeof(kVisibleItems) / sizeof(kVisibleItems[0]));

constexpr int kSlotMin = 1;
constexpr int kSlotMax = 9;

bool sOpen = false;
int sCur = I_RESUME;
int sSlot = kSlotMin;
bool sConfirm = false;
char sMsg[64] = "";
uint32_t sMsgUntil = 0;

// CONTROLS screen ---------------------------------------------------------
bool sInControls = false;
int sCtrlCur = 0;
bool sCtrlListening = false;

const char* keyName(int k) {
    if (k >= 0x100) {
        return "EXTRA";
    }
    const char* n = SDL_GetScancodeName((SDL_Scancode)k);
    return (n != nullptr && n[0] != '\0') ? n : "?";
}

void say(const char* msg) {
    snprintf(sMsg, sizeof(sMsg), "%s", msg);
    sMsgUntil = (uint32_t)(ImGui::GetTime() * 1000.0) + 1800u;
    if (sMsgUntil == 0u) {
        sMsgUntil = 1u;
    }
}

bool slotUsed(int slot) {
    return PaperboatSaveState::SlotExists(slot);
}

int visibleIndex(Item item) {
    for (int i = 0; i < kVisibleCount; i++) {
        if (kVisibleItems[i] == item) {
            return i;
        }
    }
    return 0;
}

void moveSelection(int delta) {
    int i = visibleIndex((Item) sCur);
    i = (i + delta + kVisibleCount) % kVisibleCount;
    sCur = kVisibleItems[i];
    sConfirm = false;
}

// ---- drawing: same layout, colours and 8x8 bitmap font as the reference menu ----
const ImU32 C_TEXT = IM_COL32(0xEC, 0xEC, 0xEC, 255);
const ImU32 C_DIM = IM_COL32(0x80, 0x80, 0x80, 255);
const ImU32 C_SEL = IM_COL32(0xFF, 0xC0, 0x40, 255);
const ImU32 C_PANEL = IM_COL32(0x10, 0x14, 0x18, 255);
const ImU32 C_EDGE = IM_COL32(0x50, 0x58, 0x60, 255);
const ImU32 C_BAR = IM_COL32(0x28, 0x30, 0x38, 255);

int textW(const char* t, int k) {
    return (int)strlen(t) * 8 * k;
}

void drawText(ImDrawList* dl, int x, int y, int k, const char* t, ImU32 col) {
    for (; *t; t++, x += 8 * k) {
        const unsigned ch = (unsigned char)*t;
        if (ch < 0x20 || ch > 0x7E) {
            continue;
        }
        const uint8_t* g = kA30Font[ch - 0x20];
        for (int gy = 0; gy < 8; gy++) {
            for (int gx = 0; gx < 8; gx++) {
                if (g[gy] & (1u << gx)) {
                    dl->AddRectFilled(ImVec2((float)(x + gx * k), (float)(y + gy * k)),
                                      ImVec2((float)(x + gx * k + k), (float)(y + gy * k + k)), col);
                }
            }
        }
    }
}

void textCentered(ImDrawList* dl, int cy, int k, const char* t, ImU32 col) {
    drawText(dl, (640 - textW(t, k)) / 2, cy - 4 * k, k, t, col);
}

void panel(ImDrawList* dl, int x, int y, int w, int h) {
    dl->AddRectFilled(ImVec2((float)(x - 2), (float)(y - 2)), ImVec2((float)(x + w + 2), (float)(y + h + 2)), C_EDGE);
    dl->AddRectFilled(ImVec2((float)x, (float)y), ImVec2((float)(x + w), (float)(y + h)), C_PANEL);
}

void circleAt(ImDrawList* dl, int cx, int cy, int r, ImU32 col) {
    dl->AddCircleFilled(ImVec2((float)cx, (float)cy), (float)r, col);
}

void rectAt(ImDrawList* dl, int x, int y, int w, int h, ImU32 col) {
    dl->AddRectFilled(ImVec2((float)x, (float)y), ImVec2((float)(x + w), (float)(y + h)), col);
}

void roundRectAt(ImDrawList* dl, int x, int y, int w, int h, int r, ImU32 col) {
    dl->AddRectFilled(ImVec2((float)x, (float)y), ImVec2((float)(x + w), (float)(y + h)), col, (float)r);
}

void triAt(ImDrawList* dl, int cx, int cy, int s, int dir, ImU32 col) {
    for (int a = 0; a < s; a++) {
        const int half = a / 2;
        for (int b = -half; b <= half; b++) {
            const int o = a - s / 2;
            int px = cx;
            int py = cy;
            switch (dir) {
                case 0: px = cx + b; py = cy + o; break;
                case 1: px = cx + b; py = cy - o; break;
                case 2: px = cx + o; py = cy + b; break;
                default: px = cx - o; py = cy + b; break;
            }
            rectAt(dl, px, py, 1, 1, col);
        }
    }
}

void textAt(ImDrawList* dl, int cx, int cy, int k, const char* t, ImU32 col) {
    drawText(dl, cx - textW(t, k) / 2, cy - 4 * k, k, t, col);
}

const ImU32 C_WHITE = IM_COL32(255, 255, 255, 255);
const ImU32 C_INK = IM_COL32(0x20, 0x20, 0x20, 255);

// The A30's buttons, drawn like the reference screen (kit/platform/miyoo_remap.c).
int iconPad(ImDrawList* dl, int x, int cy, int b) {
    static const unsigned face[4] = { 0xD83A3A, 0xE8C030, 0x3A6AD8, 0x2E9E50 };
    const ImU32 grey = IM_COL32(0x4C, 0x53, 0x5E, 255);
    const ImU32 edge = IM_COL32(0x22, 0x26, 0x2C, 255);
    switch (b) {
        case A30Controls::PAD_A:
        case A30Controls::PAD_B:
        case A30Controls::PAD_X:
        case A30Controls::PAD_Y: {
            const unsigned c = face[b - A30Controls::PAD_A];
            circleAt(dl, x + 13, cy, 13, edge);
            circleAt(dl, x + 13, cy, 12, IM_COL32((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 255));
            textAt(dl, x + 14, cy + 1, 2, A30Controls::PadName(b),
                   b == A30Controls::PAD_B ? C_INK : C_WHITE);
            return 27;
        }
        case A30Controls::PAD_L1:
        case A30Controls::PAD_L2:
        case A30Controls::PAD_R1:
        case A30Controls::PAD_R2:
            roundRectAt(dl, x, cy - 12, 44, 24, 8, edge);
            roundRectAt(dl, x + 1, cy - 11, 42, 22, 7, grey);
            textAt(dl, x + 22, cy + 1, 2, A30Controls::PadName(b), C_WHITE);
            return 44;
        case A30Controls::PAD_START:
        case A30Controls::PAD_SELECT:
            roundRectAt(dl, x, cy - 10, 60, 20, 10, edge);
            roundRectAt(dl, x + 1, cy - 9, 58, 18, 9, grey);
            textAt(dl, x + 30, cy + 1, 1, A30Controls::PadName(b), C_WHITE);
            return 60;
        case A30Controls::PAD_DPAD:
            rectAt(dl, x + 9, cy - 13, 9, 27, edge);
            rectAt(dl, x, cy - 4, 27, 9, edge);
            rectAt(dl, x + 10, cy - 12, 7, 25, grey);
            rectAt(dl, x + 1, cy - 3, 25, 7, grey);
            circleAt(dl, x + 13, cy, 2, IM_COL32(0x6A, 0x72, 0x7E, 255));
            return 27;
        default:
            drawText(dl, x, cy - 8, 2, "-", C_DIM);
            return 16;
    }
}

// The N64's inputs, drawn like the reference screen.
void iconN64(ImDrawList* dl, int cx, int cy, int n) {
    const ImU32 grey = IM_COL32(0x90, 0x98, 0xA0, 255);
    const ImU32 dark = IM_COL32(0x40, 0x48, 0x50, 255);
    switch (n) {
        case A30Controls::N64_A:
            circleAt(dl, cx, cy, 13, IM_COL32(0x1A, 0x3A, 0x9A, 255));
            circleAt(dl, cx, cy, 12, IM_COL32(0x2E, 0x5C, 0xE0, 255));
            textAt(dl, cx + 1, cy + 1, 2, "A", C_WHITE);
            break;
        case A30Controls::N64_B:
            circleAt(dl, cx, cy, 13, IM_COL32(0x16, 0x60, 0x2E, 255));
            circleAt(dl, cx, cy, 12, IM_COL32(0x2E, 0xA6, 0x50, 255));
            textAt(dl, cx + 1, cy + 1, 2, "B", C_WHITE);
            break;
        case A30Controls::N64_START:
            circleAt(dl, cx, cy, 12, IM_COL32(0x80, 0x18, 0x18, 255));
            circleAt(dl, cx, cy, 11, IM_COL32(0xD8, 0x28, 0x28, 255));
            textAt(dl, cx + 1, cy + 1, 2, "S", C_WHITE);
            break;
        case A30Controls::N64_CUP:
        case A30Controls::N64_CDOWN:
        case A30Controls::N64_CLEFT:
        case A30Controls::N64_CRIGHT:
            circleAt(dl, cx, cy, 12, IM_COL32(0x9A, 0x7A, 0x10, 255));
            circleAt(dl, cx, cy, 11, IM_COL32(0xF0, 0xC8, 0x28, 255));
            triAt(dl, cx, cy, 11, n - A30Controls::N64_CUP, IM_COL32(0x3A, 0x2A, 0x00, 255));
            break;
        case A30Controls::N64_Z:
            roundRectAt(dl, cx - 11, cy - 13, 22, 26, 5, dark);
            roundRectAt(dl, cx - 10, cy - 12, 20, 24, 4, grey);
            textAt(dl, cx + 1, cy + 1, 2, "Z", C_INK);
            break;
        case A30Controls::N64_L:
        case A30Controls::N64_R:
            roundRectAt(dl, cx - 18, cy - 11, 36, 22, 8, dark);
            roundRectAt(dl, cx - 17, cy - 10, 34, 20, 7, grey);
            textAt(dl, cx + 1, cy + 1, 2, n == A30Controls::N64_L ? "L" : "R", C_INK);
            break;
        case A30Controls::N64_STICK:
            circleAt(dl, cx, cy, 13, dark);
            circleAt(dl, cx, cy, 12, grey);
            circleAt(dl, cx, cy, 6, IM_COL32(0x60, 0x68, 0x70, 255));
            circleAt(dl, cx - 1, cy - 1, 3, IM_COL32(0xB0, 0xB8, 0xC0, 255));
            break;
        case A30Controls::N64_DPAD:
            rectAt(dl, cx - 5, cy - 13, 11, 27, dark);
            rectAt(dl, cx - 13, cy - 5, 27, 11, dark);
            rectAt(dl, cx - 4, cy - 12, 9, 25, grey);
            rectAt(dl, cx - 12, cy - 4, 25, 9, grey);
            break;
        default:
            break;
    }
}

void drawControls(ImDrawList* dl) {
    const int rows = A30Controls::RowCount();
    const int n = rows + 1;  // + RESET TO DEFAULT
    const int pw = 600, ph = 448, px = (640 - pw) / 2, py = (480 - ph) / 2;
    panel(dl, px, py, pw, ph);
    textCentered(dl, py + 26, 3, "CONTROLS", C_TEXT);
    rectAt(dl, px + 30, py + 48, pw - 60, 2, C_EDGE);
    drawText(dl, px + 30, py + 54, 1, "N64", C_DIM);
    drawText(dl, px + pw - 30 - textW("MIYOO", 1), py + 54, 1, "MIYOO", C_DIM);

    for (int v = 0; v < n && v < 11; v++) {
        const int i = v;
        const int cy = py + 80 + v * 30;
        const bool sel = (i == sCtrlCur);
        if (sel) {
            rectAt(dl, px + 14, cy - 14, pw - 28, 28, C_BAR);
        }
        if (i == rows) {
            textCentered(dl, cy + 1, 2, "RESET TO DEFAULT", sel ? C_SEL : C_TEXT);
            continue;
        }
        const A30Controls::Row& r = A30Controls::GetRow(i);
        const bool fixed = A30Controls::IsFixed(i);
        iconN64(dl, px + 44, cy, r.n64);
        drawText(dl, px + 72, cy - 7, 2, A30Controls::N64Name(r.n64), sel ? C_SEL : fixed ? C_DIM : C_TEXT);
        if (r.what != nullptr) {
            drawText(dl, px + 72 + 8 * 2 * 8, cy - 3, 1, r.what, C_DIM);
        }
        int x = px + 396;
        if (sel && sCtrlListening) {
            if ((ImGui::GetTime() * 4.0) - (int)(ImGui::GetTime() * 4.0) < 0.5) {
                drawText(dl, x, cy - 7, 2, "PRESS...", C_SEL);
            }
            continue;
        }
        x += iconPad(dl, x, cy, r.pad);
        if (r.alt != A30Controls::PAD_NONE) {
            drawText(dl, x + 6, cy - 7, 2, "/", C_DIM);
            x += 28;
            iconPad(dl, x, cy, r.alt);
        }
    }

    const int fy = py + ph - 22;
    if (sCtrlListening) {
        textCentered(dl, fy, 2, "PRESS THE NEW BUTTON   MENU: CANCEL", C_SEL);
    } else if (sCtrlCur == rows) {
        textCentered(dl, fy, 2, "A: RESET   B: BACK", C_DIM);
    } else if (A30Controls::IsFixed(sCtrlCur)) {
        textCentered(dl, fy, 2, "FIXED   B: BACK", C_DIM);
    } else {
        textCentered(dl, fy, 2, "A: CHANGE   B: BACK", C_DIM);
    }
}
} // namespace

bool IsOpen() {
    return sOpen;
}

void SetOpen(bool open) {
    if (sOpen == open) {
        return;
    }
    sOpen = open;
    sConfirm = false;
    sInControls = false;
    sCtrlListening = false;
    sMsg[0] = '\0';
    if (open) {
        sCur = I_RESUME;
    }
}

void Toggle() {
    SetOpen(!sOpen);
}

bool HandleKey(int scancode) {
    if (!sOpen) {
        return false;
    }

    const bool home = scancode == Ship::LUS_KB_ESCAPE;
    const bool up = scancode == Ship::LUS_KB_ARROWKEY_UP;
    const bool down = scancode == Ship::LUS_KB_ARROWKEY_DOWN;
    const bool left = scancode == Ship::LUS_KB_ARROWKEY_LEFT;
    const bool right = scancode == Ship::LUS_KB_ARROWKEY_RIGHT;
    const bool ok = scancode == Ship::LUS_KB_SPACE || scancode == Ship::LUS_KB_ENTER;
    const bool back = scancode == Ship::LUS_KB_CONTROL;

    if (sInControls) {
        const int rows = A30Controls::RowCount();
        const int n = rows + 1;  // + RESET TO DEFAULT
        if (sCtrlListening) {
            sCtrlListening = false;
            int pad = -1;
            for (int p = A30Controls::PAD_A; p <= A30Controls::PAD_SELECT; p++) {
                if (A30Controls::PadScancode(p) == scancode) {
                    pad = p;
                }
            }
            if (pad > 0 && sCtrlCur < rows) {
                A30Controls::Assign(sCtrlCur, pad);
                say("CONTROLS UPDATED");
            }
            return true;
        }
        if (back || home) {
            sInControls = false;
            return true;
        }
        if (up) {
            sCtrlCur = (sCtrlCur + n - 1) % n;
        } else if (down) {
            sCtrlCur = (sCtrlCur + 1) % n;
        } else if (ok) {
            if (sCtrlCur == rows) {
                A30Controls::ResetDefaults();
                say("CONTROLS RESET");
            } else if (!A30Controls::IsFixed(sCtrlCur)) {
                sCtrlListening = true;
            }
        }
        return true;
    }

    if (home) {
        SetOpen(false);
        return true;
    }
    if (back) {
        sInControls = false;
        if (sConfirm) {
            sConfirm = false;
            return true;
        }
        SetOpen(false);
        return true;
    }
    if (up) {
        moveSelection(-1);
        return true;
    }
    if (down) {
        moveSelection(1);
        return true;
    }
    if (left || right) {
        if (sCur == I_SAVE || sCur == I_LOAD) {
            const int d = left ? -1 : 1;
            sSlot += d;
            if (sSlot < kSlotMin) {
                sSlot = kSlotMax;
            } else if (sSlot > kSlotMax) {
                sSlot = kSlotMin;
            }
            sConfirm = false;
        }
        return true;
    }
    if (!ok) {
        return true; // modal: swallow everything else
    }

    switch (sCur) {
        case I_RESUME:
            SetOpen(false);
            break;
        case I_CONTROLS:
            sInControls = true;
            sCtrlCur = 0;
            sCtrlListening = false;
            break;
        case I_SAVE:
            if (!sConfirm && slotUsed(sSlot)) {
                sConfirm = true;
                break;
            }
            {
                PaperboatSaveState::LogicalState logical = {};
                GameEngine_A30GetLogical(&logical);
                if (PaperboatSaveState::Save(sSlot, logical)) {
                    SPDLOG_INFO("[a30] saved state slot {}", sSlot);
                    char msg[48];
                    snprintf(msg, sizeof(msg), "SAVED SLOT %d", sSlot);
                    say(msg);
                    sConfirm = false;
                    SetOpen(false);
                } else {
                    SPDLOG_WARN("[a30] save failed: {}", PaperboatSaveState::LastError());
                    say(PaperboatSaveState::LastError());
                }
            }
            break;
        case I_LOAD:
            if (!slotUsed(sSlot)) {
                say("FREE SLOT");
                break;
            }
            if (!sConfirm) {
                sConfirm = true;
                break;
            }
            {
                PaperboatSaveState::LogicalState logical = {};
                if (PaperboatSaveState::ReadLogical(sSlot, &logical) &&
                    logical.sessionId != PaperboatSaveState::SessionId()) {
                    SPDLOG_INFO("[a30] slot {} is from a previous session: not supported", sSlot);
                    say("SAME SESSION ONLY");
                    break;
                }
            }
            if (PaperboatSaveState::Load(sSlot)) {
                SPDLOG_INFO("[a30] loaded state slot {}", sSlot);
                GameEngine_A30OnStateLoaded();
                char msg[48];
                snprintf(msg, sizeof(msg), "LOADED SLOT %d", sSlot);
                say(msg);
                sConfirm = false;
                SetOpen(false);
            } else {
                SPDLOG_WARN("[a30] load failed: {}", PaperboatSaveState::LastError());
                say(PaperboatSaveState::LastError());
            }
            break;
        case I_EXIT:
            if (!sConfirm) {
                sConfirm = true;
                break;
            }
            if (auto wnd = Ship::Context::GetRawInstance()->GetWindow()) {
                wnd->Close();
            }
            break;
        default:
            break;
    }
    return true;
}

void Draw() {
    if (!sOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    // The reference dims the frozen frame to 40% brightness.
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(640, 480), IM_COL32(0, 0, 0, 153));

    if (sInControls) {
        drawControls(dl);
        return;
    }

    const int pw = 420, ph = 300, px = (640 - pw) / 2, py = (480 - ph) / 2;
    panel(dl, px, py, pw, ph);
    textCentered(dl, py + 34, 3, "PAPERBOAT", C_TEXT);
    dl->AddRectFilled(ImVec2((float)(px + 30), (float)(py + 62)), ImVec2((float)(px + pw - 30), (float)(py + 64)), C_EDGE);

    for (int i = 0; i < kVisibleCount; i++) {
        const int cy = py + 100 + i * 44;
        const bool sel = kVisibleItems[i] == sCur;
        if (sel) {
            dl->AddRectFilled(ImVec2((float)(px + 20), (float)(cy - 18)), ImVec2((float)(px + pw - 20), (float)(cy + 18)),
                              C_BAR);
        }
        textCentered(dl, cy, 3, kItemName[kVisibleItems[i]], sel ? C_SEL : C_TEXT);
    }

    const int info_y = py + ph - 44;
    const bool showMsg = sMsgUntil != 0u && (uint32_t)(ImGui::GetTime() * 1000.0) < sMsgUntil;

    if (showMsg) {
        textCentered(dl, info_y, 2, sMsg, C_SEL);
    } else if (sCur == I_EXIT && sConfirm) {
        textCentered(dl, info_y, 2, "ARE YOU SURE? (A)", C_SEL);
    } else {
        textCentered(dl, info_y, 2, "A: SELECT   B/MENU: BACK", C_DIM);
    }
}

} // namespace A30Menu

extern "C" int GameEngine_A30MenuIsOpen(void) {
    return A30Menu::IsOpen() ? 1 : 0;
}

extern "C" int GameEngine_A30MenuHandleKey(int scancode) {
    return A30Menu::HandleKey(scancode) ? 1 : 0;
}

extern "C" void GameEngine_A30MenuToggle(void) {
    A30Menu::Toggle();
}

extern "C" void GameEngine_A30MenuDraw(void) {
    A30Menu::Draw();
}

#else

#include "A30Menu.h"

namespace A30Menu {
bool IsOpen() { return false; }
void SetOpen(bool) {}
void Toggle() {}
bool HandleKey(int) { return false; }
void Draw() {}
} // namespace A30Menu

extern "C" int GameEngine_A30MenuIsOpen(void) { return 0; }
extern "C" int GameEngine_A30MenuHandleKey(int) { return 0; }
extern "C" void GameEngine_A30MenuToggle(void) {}
extern "C" void GameEngine_A30MenuDraw(void) {}

#endif
