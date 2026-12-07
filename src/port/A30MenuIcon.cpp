#if defined(MIYOO_A30)

// Port of the Jet Set Radio A30 menu-artwork helper (a30/src/jsr_icon.c):
// find the game's wordmark in the data, then publish it as spruceOS menu
// artwork next to the port folder:
//   <game folder>/../Imgs/<game folder>.png
//   <game folder>/../Imgs/<game folder>.qoi
//
// PaperBoat's logo is already a texture in the ROM archive: the OTEX resource
// "title_screen/title_logo_img" (RGBA32, 200x112, alpha present).  The archive
// is read with libzip, the 80-byte OTEX header is skipped, and the pixels are
// written as PNG + QOI.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <zip.h>
#include <zlib.h>

namespace {

constexpr unsigned kExpectedWidth = 200;
constexpr unsigned kExpectedHeight = 112;
constexpr size_t kOtexHeaderSize = 80;
constexpr const char* kLogoEntry = "title_screen/title_logo_img";

uint32_t be32(const uint8_t* p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

uint32_t le32(const uint8_t* p) {
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

bool readArchiveEntry(const std::string& path, const char* name, std::vector<uint8_t>& out) {
    int error = 0;
    zip_t* archive = zip_open(path.c_str(), ZIP_RDONLY, &error);
    if (archive == nullptr) {
        return false;
    }

    bool ok = false;
    zip_stat_t stat {};
    if (zip_stat(archive, name, 0, &stat) == 0 && stat.size > kOtexHeaderSize &&
        stat.size < (zip_uint64_t) (64u * 1024u * 1024u))
    {
        out.resize((size_t) stat.size);
        zip_file_t* file = zip_fopen(archive, name, 0);
        if (file != nullptr) {
            zip_uint64_t done = 0;
            while (done < stat.size) {
                const zip_int64_t n = zip_fread(file, out.data() + done, stat.size - done);
                if (n <= 0) {
                    break;
                }
                done += (zip_uint64_t) n;
            }
            ok = done == stat.size;
            zip_fclose(file);
        }
    }

    zip_close(archive);
    return ok;
}

// OTEX texture resource: 80-byte header, then width/height/size at 0x40..0x4B
// and the raw RGBA32 pixels.
bool decodeLogo(const std::vector<uint8_t>& raw, unsigned& width, unsigned& height, std::vector<uint8_t>& rgba) {
    if (raw.size() < kOtexHeaderSize) {
        return false;
    }
    // 0x40 is the resource type; dimensions and payload size follow.
    width = le32(raw.data() + 0x44);
    height = le32(raw.data() + 0x48);
    const uint32_t bytes = le32(raw.data() + 0x4C);
    if (width == 0 || height == 0 || width > 4096 || height > 4096 ||
        bytes != width * height * 4u ||
        raw.size() < kOtexHeaderSize + bytes)
    {
        return false;
    }
    rgba.assign(raw.begin() + (ptrdiff_t) kOtexHeaderSize,
                raw.begin() + (ptrdiff_t) (kOtexHeaderSize + bytes));
    return true;
}

int pngChunk(FILE* f, const char* type, const uint8_t* data, uint32_t len) {
    uint8_t head[8];
    uint8_t crc[4];
    put_be32(head, len);
    memcpy(head + 4, type, 4);
    if (fwrite(head, 1, sizeof(head), f) != sizeof(head)) {
        return -1;
    }
    if (len != 0 && fwrite(data, 1, len, f) != len) {
        return -1;
    }
    uLong sum = crc32(0L, (const Bytef*) type, 4);
    if (len != 0) {
        sum = crc32(sum, data, len);
    }
    put_be32(crc, (uint32_t) sum);
    return fwrite(crc, 1, sizeof(crc), f) == sizeof(crc) ? 0 : -1;
}

bool writePng(const std::string& path, unsigned width, unsigned height, const std::vector<uint8_t>& rgba) {
    const size_t stride = (size_t) width * 4;
    const size_t rawSize = (stride + 1) * height;
    std::vector<uint8_t> raw(rawSize);
    for (unsigned y = 0; y < height; y++) {
        uint8_t* row = raw.data() + (stride + 1) * y;
        row[0] = 0;
        memcpy(row + 1, rgba.data() + (size_t) y * stride, stride);
    }

    uLongf zlen = compressBound((uLong) rawSize);
    std::vector<uint8_t> z(zlen);
    if (compress2(z.data(), &zlen, raw.data(), (uLong) rawSize, 6) != Z_OK) {
        return false;
    }

    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    uint8_t ihdr[13];
    put_be32(ihdr, width);
    put_be32(ihdr + 4, height);
    ihdr[8] = 8;
    ihdr[9] = 6; // RGBA
    ihdr[10] = ihdr[11] = ihdr[12] = 0;

    FILE* f = fopen(path.c_str(), "wb");
    bool ok = f != nullptr && fwrite(sig, 1, sizeof(sig), f) == sizeof(sig) &&
              pngChunk(f, "IHDR", ihdr, sizeof(ihdr)) == 0 &&
              pngChunk(f, "IDAT", z.data(), (uint32_t) zlen) == 0 &&
              pngChunk(f, "IEND", nullptr, 0) == 0;
    if (f != nullptr && fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

bool writeQoi(const std::string& path, unsigned width, unsigned height, const std::vector<uint8_t>& rgba) {
    FILE* f = fopen(path.c_str(), "wb");
    if (f == nullptr) {
        return false;
    }
    uint8_t header[14] = { 'q', 'o', 'i', 'f', 0, 0, 0, 0, 0, 0, 0, 0, 4, 0 };
    put_be32(header + 4, width);
    put_be32(header + 8, height);
    bool ok = fwrite(header, 1, sizeof(header), f) == sizeof(header);
    for (size_t i = 0; ok && i < (size_t) width * height; i++) {
        uint8_t op[5] = { 0xff, rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], rgba[i * 4 + 3] };
        ok = fwrite(op, 1, sizeof(op), f) == sizeof(op);
    }
    static const uint8_t end[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
    if (ok && fwrite(end, 1, sizeof(end), f) != sizeof(end)) {
        ok = false;
    }
    if (fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

// Skip the work when the artwork was already published by an earlier launch.
bool alreadyPublished(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (f == nullptr) {
        return false;
    }
    uint8_t head[24];
    const size_t got = fread(head, 1, sizeof(head), f);
    fclose(f);
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    return got == sizeof(head) && memcmp(head, sig, 8) == 0 && be32(head + 12) == 0x49484452u &&
           be32(head + 16) == kExpectedWidth && be32(head + 20) == kExpectedHeight;
}

} // namespace

extern "C" void A30MenuIcon_Ensure(void) {
    namespace fs = std::filesystem;

    const fs::path gameDir = fs::current_path();
    const fs::path archive = gameDir / "pm64.o2r";
    // The launcher cd's into the game folder, so the spruce artwork sits in
    // A30PORTS/Imgs/<game folder>.png.
    const fs::path imgsDir = gameDir.parent_path() / "Imgs";
    const std::string name = gameDir.filename().string();
    if (name.empty()) {
        return;
    }
    const std::string pngPath = (imgsDir / (name + ".png")).string();
    if (alreadyPublished(pngPath)) {
        return;
    }

    std::vector<uint8_t> raw;
    if (!readArchiveEntry(archive.string(), kLogoEntry, raw)) {
        return;
    }
    unsigned width = 0, height = 0;
    std::vector<uint8_t> rgba;
    if (!decodeLogo(raw, width, height, rgba) || width != kExpectedWidth || height != kExpectedHeight) {
        return;
    }

    std::error_code ec;
    fs::create_directories(imgsDir, ec);
    if (ec) {
        return;
    }

    if (writePng(pngPath, width, height, rgba)) {
        writeQoi((imgsDir / (name + ".qoi")).string(), width, height, rgba);
    }
}

#endif
