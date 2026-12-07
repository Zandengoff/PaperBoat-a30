#if defined(MIYOO_A30)

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

// [a30perf] Slim diagnostic sink.
//
// Lines are buffered in /tmp (tmpfs, no SD wear, gone on reboot) and capped:
// once the log passes the limit the oldest content is dropped and the file
// restarts with the newest events. On every in-game save the lines added since
// the previous save are APPENDED to saves/a30perf.log, next to the save files,
// so nothing collected there is lost across reboots. At boot, once the shader
// warmup table is live, the disk log is pruned of any shader lines already
// covered by that table; lines for variants still not warmed are kept.
#define A30_PERF_MAX_BYTES (256 * 1024)

// The save files live in saves/, so keep the log beside them rather than in the
// game directory. This also means one directory owns all persistent game data.
static const char* const A30_PERF_DISK_LOG = "saves/a30perf.log";
static const char* const A30_PERF_DISK_LOG_TMP = "saves/a30perf.log.tmp";

static void ensureDiskLogDirectory() {
    // Normally the save path already created this; a failed save (or a manual
    // copy of the files) must still be able to flush the RAM log.
    mkdir("saves", 0755);
}

// Set while the boot shader warmup runs, so pre-compiled variants are not
// logged as if they had been hit during play.
extern "C" int g_a30ShaderWarmup = 0;

static std::mutex sMutex;
static FILE* sFile = nullptr;

// How much of the current RAM log has already been appended to the disk copy.
// Seeded from the existing RAM log at process start so a plain restart (no
// reboot) does not append the previous session's lines twice.
static long sDiskOffset = 0;

struct DiskOffsetInit {
    DiskOffsetInit() {
        FILE* file = fopen("/tmp/a30perf.log", "rb");
        if (file != nullptr) {
            fseek(file, 0, SEEK_END);
            sDiskOffset = ftell(file);
            fclose(file);
        }
    }
};
static DiskOffsetInit sDiskOffsetInit;

static bool openLog(const char* mode) {
    sFile = fopen("/tmp/a30perf.log", mode);
    if (sFile == nullptr) {
        return false;
    }
    setvbuf(sFile, nullptr, _IOLBF, 0);
    return true;
}

extern "C" void A30PerfLog(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(sMutex);

    if (sFile == nullptr && !openLog("a")) {
        return;
    }

    if (ftell(sFile) > A30_PERF_MAX_BYTES) {
        fclose(sFile);
        if (!openLog("w")) {
            return;
        }
        fputs("[a30perf] log rotated; older lines dropped\n", sFile);
    }

    va_list args;
    va_start(args, fmt);
    vfprintf(sFile, fmt, args);
    va_end(args);
    fputc('\n', sFile);
}

// Called after a successful in-game save. Appends only the lines logged since
// the last save, so the disk copy grows instead of being overwritten; flash
// writes stay tied to saves the player was already making. The copy lands in
// saves/ next to the save file, so it survives a shutdown that clears /tmp.
extern "C" void A30PerfFlushToDisk(void) {
    std::lock_guard<std::mutex> lock(sMutex);

    if (sFile == nullptr) {
        return;
    }
    fflush(sFile);
    const long size = ftell(sFile);
    if (size <= 0) {
        return;
    }
    if (size < sDiskOffset) {
        // The RAM log rotated: whatever is there now is new content.
        sDiskOffset = 0;
    }
    if (size == sDiskOffset) {
        return;
    }

    FILE* in = fopen("/tmp/a30perf.log", "rb");
    if (in == nullptr) {
        return;
    }
    if (fseek(in, sDiskOffset, SEEK_SET) != 0) {
        fclose(in);
        return;
    }
    ensureDiskLogDirectory();
    FILE* out = fopen(A30_PERF_DISK_LOG, "ab");
    if (out == nullptr) {
        fclose(in);
        return;
    }

    bool ok = true;
    char buffer[4096];
    size_t read;
    while ((read = fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (fwrite(buffer, 1, read, out) != read) {
            ok = false;
            break;
        }
    }
    if (ferror(in)) {
        ok = false;
    }

    fflush(out);
    fsync(fileno(out));
    fclose(out);
    fclose(in);

    if (ok) {
        sDiskOffset = size;
    }
}

// Drops shader lines from the disk log whose variant is already in the boot
// warmup table, which is what "clear the disk copy" means: only once a
// variant is guaranteed to be pre-compiled does its line stop being useful.
// Other lines (hitches, rotation markers) are preserved. The file is only
// rewritten when at least one line is dropped.
extern "C" void A30PerfPruneDiskLog(const uint64_t (*ids)[2], size_t count) {
    std::lock_guard<std::mutex> lock(sMutex);

    FILE* in = fopen(A30_PERF_DISK_LOG, "rb");
    if (in == nullptr) {
        return;
    }
    FILE* out = fopen(A30_PERF_DISK_LOG_TMP, "wb");
    if (out == nullptr) {
        fclose(in);
        return;
    }

    char line[512];
    bool dropped = false;
    while (fgets(line, sizeof(line), in) != nullptr) {
        unsigned long long id0, id1;
        unsigned int ms;
        if (line[0] == '[' &&
            sscanf(line, "[a30perf] shader %ums id0=%llx id1=%llx", &ms, &id0, &id1) == 3) {
            bool covered = false;
            for (size_t i = 0; i < count; i++) {
                if (ids[i][0] == id0 && ids[i][1] == id1) {
                    covered = true;
                    break;
                }
            }
            if (covered) {
                dropped = true;
                continue;
            }
        }
        fputs(line, out);
    }

    fflush(out);
    fsync(fileno(out));
    fclose(out);
    fclose(in);

    if (!dropped) {
        remove(A30_PERF_DISK_LOG_TMP);
        return;
    }
    remove(A30_PERF_DISK_LOG);
    if (rename(A30_PERF_DISK_LOG_TMP, A30_PERF_DISK_LOG) != 0) {
        remove(A30_PERF_DISK_LOG_TMP);
    }
}

#else

extern "C" int g_a30ShaderWarmup = 0;

extern "C" void A30PerfLog(const char* fmt, ...) {
    (void) fmt;
}

extern "C" void A30PerfFlushToDisk(void) {
}

extern "C" void A30PerfPruneDiskLog(const uint64_t (*ids)[2], size_t count) {
    (void) ids;
    (void) count;
}

#endif
