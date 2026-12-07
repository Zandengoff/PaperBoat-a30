#include "common.h"

// ---------------------------------------------------------------------------
// Asset arena.
//
// Game code reaches archive assets through LOAD_ASSET -> GameEngine_GetDataExact,
// which used to hand back the resource manager's own buffer (host heap). Those
// pointers end up inside game structures, so a save state restored in a later
// process pointed at memory that had been freed or reused. Copying each asset
// into this arena (which lives in the game's own BSS, and therefore inside the
// save-state ranges) makes every such pointer stable and restorable.
// ---------------------------------------------------------------------------

#define ASSET_ARENA_SIZE (12 * 1024 * 1024)

BSS u8 gAssetArena[ASSET_ARENA_SIZE] ALIGNED(16);
static size_t sAssetArenaUsed;

void* asset_arena_alloc(size_t size) {
    size = (size + 15u) & ~(size_t)15u;
    if (sAssetArenaUsed + size > sizeof(gAssetArena)) {
        return nullptr;
    }
    void* p = &gAssetArena[sAssetArenaUsed];
    sAssetArenaUsed += size;
    return p;
}

size_t asset_arena_used(void) {
    return sAssetArenaUsed;
}

size_t asset_arena_size(void) {
    return sizeof(gAssetArena);
}
