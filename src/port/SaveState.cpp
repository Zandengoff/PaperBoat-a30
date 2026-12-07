#include "SaveState.h"

#include <cstdio>
#include <ctime>
#include <unistd.h>

extern "C" void GameEngine_A30StateLock(void);
extern "C" void GameEngine_A30StateUnlock(void);

#include <spdlog/spdlog.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace PaperboatSaveState {
namespace {

struct Range {
    uint32_t addr;
    uint32_t size;
};

std::vector<Range> sRanges;
uint32_t sBuildHash = 0;
bool sReady = false;
bool sTried = false;
char sError[128] = "";

constexpr uint32_t kTableMagic = 0x52534250;  // 'PBSR'
constexpr uint32_t kSlotMagic = 0x56534250;   // 'PBSV'
constexpr uint32_t kVersion = 1;
constexpr const char* kTablePath = "state_ranges.bin";
constexpr const char* kSlotDir = "saves/states";

void setError(const char* msg) {
    snprintf(sError, sizeof(sError), "%s", msg);
}

std::string slotPath(int slot) {
    return std::string(kSlotDir) + "/slot" + std::to_string(slot) + ".pbs";
}

template <typename T>
bool readAll(std::FILE* f, T* out, size_t n) {
    return std::fread(out, sizeof(T), n, f) == n;
}

template <typename T>
bool writeAll(std::FILE* f, const T* in, size_t n) {
    return std::fwrite(in, sizeof(T), n, f) == n;
}

} // namespace

uint32_t SessionId() {
    static uint32_t sSessionId = 0;
    if (sSessionId == 0) {
        sSessionId = (uint32_t)time(nullptr) ^ ((uint32_t)getpid() << 16) ^ 0x5042u;
        if (sSessionId == 0) {
            sSessionId = 1;
        }
    }
    return sSessionId;
}

bool Init() {
    if (sTried) {
        return sReady;
    }
    sTried = true;

    std::FILE* f = std::fopen(kTablePath, "rb");
    if (f == nullptr) {
        setError("state_ranges.bin missing");
        return false;
    }

    uint32_t hdr[4] = {};
    if (!readAll(f, hdr, 4) || hdr[0] != kTableMagic || hdr[1] != kVersion) {
        std::fclose(f);
        setError("state_ranges.bin not recognised");
        return false;
    }
    const uint32_t count = hdr[3];
    if (count == 0 || count > 200000) {
        std::fclose(f);
        setError("state_ranges.bin has an implausible range count");
        return false;
    }

    sRanges.resize(count);
    if (!readAll(f, sRanges.data(), count)) {
        sRanges.clear();
        std::fclose(f);
        setError("state_ranges.bin truncated");
        return false;
    }
    std::fclose(f);

    // Sanity: ranges must be non-empty and stay in the 32-bit user address space.
    for (const Range& r : sRanges) {
        if (r.size == 0 || r.addr < 0x10000u || (uint64_t)r.addr + r.size > 0xFFFFFFFFull) {
            sRanges.clear();
            setError("state_ranges.bin contains an invalid range");
            return false;
        }
    }

    sBuildHash = hdr[2];
    sReady = true;
    return true;
}

bool Ready() {
    return sReady;
}

int SlotCount() {
    return 9;
}

bool SlotExists(int slot) {
    if (slot < 1 || slot > SlotCount()) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::exists(slotPath(slot), ec);
}

bool Save(int slot, const LogicalState& logical) {
    if (!sReady) {
        setError("save states unavailable");
        return false;
    }
    if (slot < 1 || slot > SlotCount()) {
        setError("invalid slot");
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(kSlotDir, ec);

    std::FILE* f = std::fopen(slotPath(slot).c_str(), "wb");
    if (f == nullptr) {
        setError("cannot open slot file");
        return false;
    }

    uint32_t hdr[13] = { kSlotMagic,
                         kVersion,
                         sBuildHash,
                         (uint32_t)sRanges.size(),
                         logical.sessionId,
                         (uint32_t)logical.area,
                         (uint32_t)logical.map,
                         (uint32_t)logical.entry,
                         0, 0, 0, 0, (uint32_t)logical.isWorld };
    memcpy(&hdr[8], &logical.x, sizeof(float));
    memcpy(&hdr[9], &logical.y, sizeof(float));
    memcpy(&hdr[10], &logical.z, sizeof(float));
    memcpy(&hdr[11], &logical.yaw, sizeof(float));
    bool ok = writeAll(f, hdr, 13);
    if (ok) {
        size_t total = 0;
        for (const Range& r : sRanges) {
            total += 8 + r.size;
        }
        std::vector<uint8_t> payload;
        payload.reserve(total);
        // Park the audio mixer while game memory is being read: the decomp's audio
        // thread must not run on a half-copied heap.
        GameEngine_A30StateLock();
        for (const Range& r : sRanges) {
            const uint8_t* meta = reinterpret_cast<const uint8_t*>(&r);
            payload.insert(payload.end(), meta, meta + 8);
            const uint8_t* bytes = reinterpret_cast<const uint8_t*>(r.addr);
            payload.insert(payload.end(), bytes, bytes + r.size);
        }
        GameEngine_A30StateUnlock();
        ok = std::fwrite(payload.data(), 1, payload.size(), f) == payload.size();
    }
    if (std::fclose(f) != 0) {
        ok = false;
    }
    if (!ok) {
        std::filesystem::remove(slotPath(slot), ec);
        setError("write failed");
        return false;
    }

    return true;
}

bool ReadLogical(int slot, LogicalState* out) {
    if (out == nullptr || slot < 1 || slot > SlotCount()) {
        return false;
    }
    std::FILE* f = std::fopen(slotPath(slot).c_str(), "rb");
    if (f == nullptr) {
        return false;
    }
    uint32_t hdr[13] = {};
    const bool ok = readAll(f, hdr, 13) && hdr[0] == kSlotMagic && hdr[1] == kVersion;
    std::fclose(f);
    if (!ok) {
        return false;
    }
    out->sessionId = hdr[4];
    out->area = (int32_t)hdr[5];
    out->map = (int32_t)hdr[6];
    out->entry = (int32_t)hdr[7];
    memcpy(&out->x, &hdr[8], sizeof(float));
    memcpy(&out->y, &hdr[9], sizeof(float));
    memcpy(&out->z, &hdr[10], sizeof(float));
    memcpy(&out->yaw, &hdr[11], sizeof(float));
    out->isWorld = (int32_t)hdr[12];
    return true;
}

bool Load(int slot) {
    if (!sReady) {
        setError("save states unavailable");
        return false;
    }
    if (slot < 1 || slot > SlotCount()) {
        setError("invalid slot");
        return false;
    }

    std::FILE* f = std::fopen(slotPath(slot).c_str(), "rb");
    if (f == nullptr) {
        setError("slot is empty");
        return false;
    }

    uint32_t hdr[13] = {};
    if (!readAll(f, hdr, 13) || hdr[0] != kSlotMagic || hdr[1] != kVersion) {
        std::fclose(f);
        setError("not a PaperBoat save state");
        return false;
    }
    if (hdr[2] != sBuildHash) {
        std::fclose(f);
        setError("state was made by a different build");
        return false;
    }
    if (hdr[3] != sRanges.size()) {
        std::fclose(f);
        setError("state range count mismatch");
        return false;
    }

    // Read the whole payload first (slow SD I/O), validate it against the range
    // table, then apply it with the audio mixer parked.
    size_t total = 0;
    for (const Range& r : sRanges) {
        total += 8 + r.size;
    }
    std::vector<uint8_t> payload(total);
    const bool got = std::fread(payload.data(), 1, total, f) == total;
    const bool extra = got && std::fgetc(f) != EOF;
    std::fclose(f);
    if (!got) {
        setError("state is truncated");
        return false;
    }
    if (extra) {
        setError("state is corrupt");
        return false;
    }

    size_t off = 0;
    for (const Range& r : sRanges) {
        uint32_t meta[2] = {};
        memcpy(meta, payload.data() + off, 8);
        off += 8;
        if (meta[0] != r.addr || meta[1] != r.size) {
            setError("state is corrupt");
            return false;
        }
        off += r.size;
    }

    GameEngine_A30StateLock();
    off = 0;
    for (const Range& r : sRanges) {
        off += 8;
        memcpy(reinterpret_cast<void*>(r.addr), payload.data() + off, r.size);
        off += r.size;
    }
    GameEngine_A30StateUnlock();
    return true;
}

const char* LastError() {
    return sError;
}

} // namespace PaperboatSaveState

