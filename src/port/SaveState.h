#pragma once

#include <cstdint>

// PaperBoat save states (Miyoo A30).
//
// The game is a native decomp: its state lives in ordinary .data/.bss rather
// than in one emulated RAM block, and those sections are interleaved with
// libultraship's own. port/miyooa30/gen_state_ranges.py turns the linker map into
// state_ranges.bin (the list of ranges that belong to the decomp game objects),
// which Init() loads at startup. A slot is a copy of those ranges plus a header
// carrying the table's build hash, so states from a different binary are
// rejected instead of corrupting memory.
namespace PaperboatSaveState {

// Logical position of a saved state. The memory image can only be restored in
// the process that wrote it; in a later session the game is re-entered at this
// area/position instead (assets and event data are rebuilt by the game).
struct LogicalState {
    uint32_t sessionId;
    int32_t area;
    int32_t map;
    int32_t entry;
    float x, y, z, yaw;
    int32_t isWorld;   // state was taken in gameplay (CONTEXT_WORLD)
};

// Identifies this process, so a state can tell whether it is same-session.
uint32_t SessionId();

// Loads state_ranges.bin from the working directory. Safe to call twice.
bool Init();

// True when the range table is loaded and states can be saved/loaded.
bool Ready();

// Number of slots the menu offers (1..SlotCount()).
int SlotCount();

bool SlotExists(int slot);
bool Save(int slot, const LogicalState& logical);
bool Load(int slot);
// Reads only the header/position of a slot (used for a cross-session load).
bool ReadLogical(int slot, LogicalState* out);

// Human readable reason for the last failed call.
const char* LastError();

} // namespace PaperboatSaveState
