#if defined(MIYOO_A30)

#include "port/A30BootScreen.h"

#include <imgui.h>

#include <SDL2/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <unordered_set>
#include <utility>
#include <vector>

#include <zip.h>
#include <yaml-cpp/yaml.h>

#include "port/A30Font.h"
#include "port/Engine.h"

#include <fast/interpreter.h>
#include <fast/backends/gfx_rendering_api.h>

// src/port/decode_yay0.c: the title/party blocks in the ROM are Yay0-compressed.
extern "C" void decode_yay0(void* src, void* dst);

namespace A30BootScreen {
namespace {

bool sActive = false;
char sSub[96] = "Looking on the SD card";
char sStage[64] = "Looking for your ROM";
char sL1[96] = "First start: building the game";
char sL2[96] = "data from your ROM.";
char sL3[64] = "";
char sFoot[64] = "This happens once.";
int sPct = 0;

// Colours sampled from the Paper Mario title artwork: cream paper, ink outline,
// wordmark red and the gold star accent.
constexpr ImU32 kInk = IM_COL32(58, 42, 30, 255);
constexpr ImU32 kPaper = IM_COL32(249, 238, 214, 255);
constexpr ImU32 kCream = IM_COL32(243, 227, 196, 255);
constexpr ImU32 kRed = IM_COL32(184, 58, 46, 255);
constexpr ImU32 kYellow = IM_COL32(224, 168, 28, 255);
constexpr ImU32 kWarn = IM_COL32(139, 46, 31, 255);
constexpr ImU32 kDim = IM_COL32(120, 96, 74, 255);

int textW(const char* t, int k) {
    return (int) strlen(t) * 8 * k;
}

void drawText(ImDrawList* dl, int x, int y, int k, const char* t, ImU32 col) {
    for (; *t; t++, x += 8 * k) {
        const unsigned ch = (unsigned char) *t;
        if (ch < 0x20 || ch > 0x7E) {
            continue;
        }
        const uint8_t* g = kA30Font[ch - 0x20];
        for (int gy = 0; gy < 8; gy++) {
            for (int gx = 0; gx < 8; gx++) {
                if (g[gy] & (1u << gx)) {
                    dl->AddRectFilled(ImVec2((float) (x + gx * k), (float) (y + gy * k)),
                                      ImVec2((float) (x + gx * k + k), (float) (y + gy * k + k)), col);
                }
            }
        }
    }
}

// Left-aligned label with a soft paper-tone shadow.
void label(ImDrawList* dl, int x, int y, int k, ImU32 col, const char* s) {
    drawText(dl, x + 2 * k, y + 2 * k, k, s, IM_COL32(255, 255, 255, 90));
    drawText(dl, x, y, k, s, col);
}

void copyText(char* dst, size_t size, const char* src) {
    snprintf(dst, size, "%s", src != nullptr ? src : "");
}

uint32_t le32(const uint8_t* p) {
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

uint32_t be32(const uint8_t* p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

// assets/yaml/us/title_screen.yml
constexpr long kTitleBlockOffset = 0x27DA76C;
constexpr size_t kTitleLogoSubOffset = 0x2210;
constexpr size_t kTitleLogoBytes = 200 * 112 * 4;
constexpr size_t kYay0MaxDecompressed = 0x40000;

struct RomSource {
    std::filesystem::path path;
    bool swapped = false;
    bool valid = false;
    long size = 0;
};

// Find the user's supported ROM once. The title block's Yay0 signature also
// tells us whether the dump is z64 order or a 16-bit-swapped v64.
RomSource& romSource() {
    static RomSource rom;
    static bool tried = false;
    if (tried) {
        return rom;
    }
    tried = true;

    namespace fs = std::filesystem;
    for (const auto& entry : fs::directory_iterator(fs::current_path())) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::string ext = entry.path().extension().string();
        for (char& c : ext) {
            c = (char) tolower((unsigned char) c);
        }
        if (ext != ".z64" && ext != ".v64" && ext != ".n64") {
            continue;
        }

        FILE* f = fopen(entry.path().string().c_str(), "rb");
        if (f == nullptr) {
            continue;
        }
        if (fseek(f, 0, SEEK_END) != 0) {
            fclose(f);
            continue;
        }
        const long fileSize = ftell(f);
        if (fileSize < kTitleBlockOffset + 16) {
            fclose(f);
            continue;
        }
        if (fseek(f, kTitleBlockOffset, SEEK_SET) != 0) {
            fclose(f);
            continue;
        }
        uint8_t header[16];
        const bool haveHeader = fread(header, 1, sizeof(header), f) == sizeof(header);
        fclose(f);

        static const uint8_t kYay0[4] = { 'Y', 'a', 'y', '0' };
        if (haveHeader && memcmp(header, kYay0, 4) == 0) {
            rom.path = entry.path();
            rom.swapped = false;
            rom.size = fileSize;
            rom.valid = true;
            return rom;
        }
        uint8_t swappedMagic[4] = { header[1], header[0], header[3], header[2] };
        if (haveHeader && memcmp(swappedMagic, kYay0, 4) == 0) {
            rom.path = entry.path();
            rom.swapped = true;
            rom.size = fileSize;
            rom.valid = true;
            return rom;
        }
    }
    return rom;
}

bool readRomAt(long offset, size_t length, std::vector<uint8_t>& out) {
    RomSource& rom = romSource();
    if (!rom.valid || offset < 0 || offset >= rom.size) {
        return false;
    }
    const long available = rom.size - offset;
    if ((long) length > available) {
        length = (size_t) available;
    }
    FILE* f = fopen(rom.path.string().c_str(), "rb");
    if (f == nullptr) {
        return false;
    }
    out.resize(length);
    const bool ok = fseek(f, offset, SEEK_SET) == 0 && fread(out.data(), 1, length, f) == length;
    fclose(f);
    if (!ok) {
        return false;
    }
    if (rom.swapped) {
        for (size_t i = 0; i + 1 < out.size(); i += 2) {
            std::swap(out[i], out[i + 1]);
        }
    }
    return true;
}

bool decompressRomBlock(long offset, std::vector<uint8_t>& out) {
    std::vector<uint8_t> src;
    if (!readRomAt(offset, kYay0MaxDecompressed, src)) {
        return false;
    }
    if (src.size() < 16 || memcmp(src.data(), "Yay0", 4) != 0) {
        return false;
    }
    const uint32_t size = be32(src.data() + 4);
    if (size == 0 || size > kYay0MaxDecompressed) {
        return false;
    }
    out.resize(size);
    decode_yay0(src.data(), out.data());
    return true;
}

// The wordmark is a texture in the ROM archive. It is decoded at run time; no
// artwork is stored in the project.
struct Logo {
    bool tried = false;
    bool valid = false;
    uint32_t nextTry = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
    ImTextureID texture = 0;
};

Logo& logoState() {
    static Logo logo;
    return logo;
}

bool loadLogoFromRom(Logo& logo) {
    std::vector<uint8_t> block;
    if (!decompressRomBlock(kTitleBlockOffset, block)) {
        return false;
    }
    if (block.size() < kTitleLogoSubOffset + kTitleLogoBytes) {
        return false;
    }
    logo.rgba.assign(block.begin() + (ptrdiff_t) kTitleLogoSubOffset,
                     block.begin() + (ptrdiff_t) (kTitleLogoSubOffset + kTitleLogoBytes));
    logo.width = 200;
    logo.height = 112;
    logo.valid = true;
    return true;
}

void loadLogo() {
    Logo& logo = logoState();
    if (logo.valid) {
        return;
    }
    // The archive appears while the first run is extracting; retry once a
    // second so the wordmark shows up as soon as it can be read.
    const uint32_t now = SDL_GetTicks();
    if (logo.tried && now < logo.nextTry) {
        return;
    }
    logo.tried = true;
    logo.nextTry = now + 1000;

    const std::filesystem::path archive = std::filesystem::current_path() / "pm64.o2r";
    if (!std::filesystem::exists(archive)) {
        loadLogoFromRom(logo);
        return;
    }

    int error = 0;
    zip_t* zip = zip_open(archive.string().c_str(), ZIP_RDONLY, &error);
    if (zip == nullptr) {
        loadLogoFromRom(logo);
        return;
    }

    std::vector<uint8_t> raw;
    zip_stat_t stat {};
    if (zip_stat(zip, "title_screen/title_logo_img", 0, &stat) == 0 && stat.size > 80 &&
        stat.size < (zip_uint64_t) (64u * 1024u * 1024u))
    {
        raw.resize((size_t) stat.size);
        zip_file_t* file = zip_fopen(zip, "title_screen/title_logo_img", 0);
        if (file != nullptr) {
            zip_uint64_t done = 0;
            while (done < stat.size) {
                const zip_int64_t n = zip_fread(file, raw.data() + done, stat.size - done);
                if (n <= 0) {
                    break;
                }
                done += (zip_uint64_t) n;
            }
            if (done != stat.size) {
                raw.clear();
            }
            zip_fclose(file);
        }
    }
    zip_close(zip);

    if (raw.size() >= 80) {
        const uint32_t width = le32(raw.data() + 0x44);
        const uint32_t height = le32(raw.data() + 0x48);
        const uint32_t bytes = le32(raw.data() + 0x4C);
        if (width == 200 && height == 112 && bytes == width * height * 4u &&
            raw.size() >= 80 + bytes)
        {
            logo.rgba.assign(raw.begin() + 80, raw.begin() + 80 + bytes);
            logo.width = 200;
            logo.height = 112;
            logo.valid = true;
        }
    }

    if (!logo.valid) {
        loadLogoFromRom(logo);
    }
}

struct SpriteIcon {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
    ImTextureID texture = 0;
};

uint64_t spriteExactHash(const SpriteIcon& icon) {
    uint64_t hash = 1469598103934665603ull;
    for (const uint8_t value : icon.rgba) {
        hash = (hash ^ value) * 1099511628211ull;
    }
    return hash;
}

// 8x8 alpha-weighted luminance hash; similar character frames land within a
// few bits, so sampling can avoid showing the same character twice.
uint64_t spritePerceptualHash(const SpriteIcon& icon) {
    if (icon.width <= 0 || icon.height <= 0) {
        return 0;
    }
    uint64_t bits = 0;
    uint32_t luminance[64] = {};
    for (int gy = 0; gy < 8; gy++) {
        for (int gx = 0; gx < 8; gx++) {
            const int x0 = gx * icon.width / 8;
            const int x1 = (gx + 1) * icon.width / 8;
            const int y0 = gy * icon.height / 8;
            const int y1 = (gy + 1) * icon.height / 8;
            uint64_t sum = 0;
            uint64_t count = 0;
            for (int y = y0; y < y1; y++) {
                for (int x = x0; x < x1; x++) {
                    const size_t p = ((size_t) y * icon.width + x) * 4;
                    const uint32_t alpha = icon.rgba[p + 3];
                    sum += ((uint32_t) icon.rgba[p] + icon.rgba[p + 1] + icon.rgba[p + 2]) / 3 * alpha / 255;
                    count++;
                }
            }
            luminance[gy * 8 + gx] = count != 0 ? (uint32_t) (sum / count) : 0;
        }
    }
    uint64_t total = 0;
    for (const uint32_t value : luminance) {
        total += value;
    }
    const uint32_t average = (uint32_t) (total / 64);
    for (int i = 0; i < 64; i++) {
        if (luminance[i] > average) {
            bits |= 1ull << i;
        }
    }
    return bits;
}

bool isDuplicateIcon(const SpriteIcon& icon, const std::vector<SpriteIcon>& icons) {
    const uint64_t exact = spriteExactHash(icon);
    const uint64_t perceptual = spritePerceptualHash(icon);
    for (const auto& other : icons) {
        if (other.width != icon.width || other.height != icon.height) {
            continue;
        }
        if (spriteExactHash(other) == exact) {
            return true;
        }
        const uint64_t distance = perceptual ^ spritePerceptualHash(other);
        if (__builtin_popcountll(distance) <= 4) {
            return true;
        }
    }
    return false;
}

ImTextureID uploadRgbaTexture(const std::vector<uint8_t>& rgba, int width, int height) {
    if (rgba.empty() || width <= 0 || height <= 0) {
        return 0;
    }
    Fast::Interpreter* interpreter = GameEngine_GetInterpreter();
    if (interpreter == nullptr) {
        return 0;
    }
    Fast::GfxRenderingAPI* api = interpreter->GetCurrentRenderingAPI();
    if (api == nullptr) {
        return 0;
    }
    const uint32_t id = api->NewTexture();
    api->SelectTexture(0, id);
    api->SetSamplerParameters(0, false, 0, 0); // point filtering, clamp
    api->UploadTexture(rgba.data(), (uint32_t) width, (uint32_t) height);
    return reinterpret_cast<ImTextureID>((intptr_t) id);
}

// Decode one NPC sprite bank (Yay0-compressed PM64 sprite data) and append its
// first usable raster. Layout follows
// external/torch/src/factories/pm64/SpriteFactory.cpp.
bool appendNpcSprite(const YAML::Node& node, std::vector<SpriteIcon>& icons, std::unordered_set<long>& seen) {
    if (!node["offset"]) {
        return false;
    }
    const long offset = (long) node["offset"].as<uint32_t>();
    std::vector<uint8_t> blob;
    if (!decompressRomBlock(offset, blob) || blob.size() < 16) {
        return false;
    }

    const uint32_t rastersOffset = be32(blob.data() + 0);
    const uint32_t palettesOffset = be32(blob.data() + 4);
    if (rastersOffset == 0 || palettesOffset == 0 || rastersOffset >= blob.size()) {
        return false;
    }

    std::vector<std::vector<uint8_t>> palettes;
    for (size_t i = 0; palettesOffset + i * 4 + 4 <= blob.size(); i++) {
        const uint32_t at = be32(blob.data() + palettesOffset + i * 4);
        if (at == 0xFFFFFFFF) {
            break;
        }
        if ((size_t) at + 32 <= blob.size()) {
            palettes.emplace_back(blob.begin() + (ptrdiff_t) at, blob.begin() + (ptrdiff_t) (at + 32));
        }
    }
    if (palettes.empty()) {
        return false;
    }

    for (size_t i = 0;; i++) {
        const size_t listAt = (size_t) rastersOffset + i * 4;
        if (listAt + 4 > blob.size()) {
            break;
        }
        const uint32_t entry = be32(blob.data() + listAt);
        if (entry == 0xFFFFFFFF) {
            break;
        }
        if ((size_t) entry + 8 > blob.size()) {
            break;
        }

        const uint32_t image = be32(blob.data() + entry);
        const int width = blob[entry + 4];
        const int height = blob[entry + 5];
        const int paletteIndex = (int8_t) blob[entry + 6];
        if (width <= 0 || height <= 0 || width > 64 || height > 64) {
            continue;
        }
        const size_t rowBytes = ((size_t) width + 1) / 2;
        const size_t bytes = rowBytes * (size_t) height;
        if ((size_t) image + bytes > blob.size()) {
            continue;
        }
        if (!seen.insert((long) image).second) {
            continue;
        }

        const auto& palette =
            palettes[(paletteIndex >= 0 && paletteIndex < (int) palettes.size()) ? (size_t) paletteIndex : 0];
        SpriteIcon icon;
        icon.width = width;
        icon.height = height;
        icon.rgba.resize((size_t) width * height * 4);
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const uint8_t packed = blob[(size_t) image + (size_t) y * rowBytes + x / 2];
                const uint8_t index = (x & 1) == 0 ? (packed >> 4) : (packed & 0x0F);
                const size_t pi = (size_t) index * 2;
                const uint16_t color = (uint16_t) ((palette[pi] << 8) | palette[pi + 1]);
                const size_t p = ((size_t) y * width + x) * 4;
                icon.rgba[p + 0] = (uint8_t) (((color >> 11) & 0x1F) * 255 / 31);
                icon.rgba[p + 1] = (uint8_t) (((color >> 6) & 0x1F) * 255 / 31);
                icon.rgba[p + 2] = (uint8_t) (((color >> 1) & 0x1F) * 255 / 31);
                icon.rgba[p + 3] = (color & 1) ? 255 : 0;
            }
        }
        if (!isDuplicateIcon(icon, icons)) {
            icons.push_back(std::move(icon));
        }
        return true; // one representative frame per bank
    }
    return false;
}

void appendNpcSprites(std::vector<SpriteIcon>& icons, size_t maxIcons) {
    const auto path = std::filesystem::current_path() / "assets/yaml/us/sprites.yml";
    if (!std::filesystem::exists(path)) {
        return;
    }
    YAML::Node doc;
    try {
        doc = YAML::LoadFile(path.string());
    } catch (...) {
        return;
    }
    if (!doc.IsMap()) {
        return;
    }
    std::unordered_set<long> seen;
    size_t bankIndex = 0;
    for (auto it : doc) {
        if (icons.size() >= maxIcons) {
            break;
        }
        if (!it.first.IsScalar() || !it.second.IsMap()) {
            continue;
        }
        const std::string key = it.first.as<std::string>();
        if (key.rfind("npc_sprite_", 0) != 0) {
            continue;
        }
        // Sprite banks come in runs for the same character; sampling every
        // third bank spreads the set across different characters.
        if ((bankIndex++ % 1) != 0) {
            continue;
        }
        const YAML::Node node = it.second;
        if (!node["type"] || node["type"].as<std::string>() != "PM64:SPRITE") {
            continue;
        }
        appendNpcSprite(node, icons, seen);
    }
}

// Character HUD icons from assets/yaml/us/ui.yml: 32x32 (Mario 16x16) CI4
// rasters with 16-colour RGBA16 palettes at direct ROM offsets. Decoded at
// runtime for the background; nothing is stored in the project.
std::vector<SpriteIcon>& collageState() {
    static std::vector<SpriteIcon> icons;
    static bool tried = false;
    if (tried) {
        return icons;
    }
    tried = true;

    struct SpriteDef {
        long raster;
        long palette;
        int width;
        int height;
        bool hasDisabledPalette;
    };
    static const SpriteDef kDefs[] = {
        { 0x977F0, 0x97870, 16, 16, false }, // Mario head
        { 0x97AD0, 0x97CD0, 32, 32, false }, // Goombario
        { 0x97D10, 0x97F10, 32, 32, false }, // Kooper
        { 0x97F50, 0x98150, 32, 32, false }, // Bombette
        { 0x98190, 0x98390, 32, 32, false }, // Parakarry
        { 0x983D0, 0x985D0, 32, 32, false }, // Bow
        { 0x98610, 0x98810, 32, 32, false }, // Watt
        { 0x98850, 0x98A50, 32, 32, false }, // Sushie
        { 0x94C90, 0x94E90, 32, 32, false }, // Star Spirit
        { 0x963B0, 0x965B0, 32, 32, false }, // Eldstar
        { 0x965F0, 0x967F0, 32, 32, false }, // Mamar
        { 0x96830, 0x96A30, 32, 32, false }, // Skolar
        { 0x96A70, 0x96C70, 32, 32, false }, // Muskular
        { 0x96CB0, 0x96EB0, 32, 32, false }, // Misstar
        { 0x96EF0, 0x970F0, 32, 32, false }, // Klevar
        { 0x97130, 0x97330, 32, 32, false }, // Kalmar
    };

    for (const auto& def : kDefs) {
        std::vector<uint8_t> raster;
        std::vector<uint8_t> palette;
        const size_t rowBytes = ((size_t) def.width + 1) / 2;
        const size_t paletteBytes = def.hasDisabledPalette ? 64 : 32;
        if (!readRomAt(def.raster, rowBytes * (size_t) def.height, raster) || raster.size() < rowBytes * (size_t) def.height) {
            continue;
        }
        if (!readRomAt(def.palette, paletteBytes, palette) || palette.size() < paletteBytes) {
            continue;
        }

        // Two palettes per character where the game provides a disabled variant,
        // which gives the background roughly three dozen distinct sprites.
        const size_t variants = def.hasDisabledPalette ? 2 : 1;
        for (size_t variant = 0; variant < variants; variant++) {
            const uint8_t* pal = palette.data() + variant * 32;
            SpriteIcon icon;
            icon.width = def.width;
            icon.height = def.height;
            icon.rgba.resize((size_t) def.width * def.height * 4);
            for (int y = 0; y < def.height; y++) {
                for (int x = 0; x < def.width; x++) {
                    const uint8_t packed = raster[y * rowBytes + x / 2];
                    const uint8_t index = (x & 1) == 0 ? (packed >> 4) : (packed & 0x0F);
                    const uint16_t color =
                        (uint16_t) ((pal[index * 2] << 8) | pal[index * 2 + 1]);
                    const size_t i = ((size_t) y * def.width + x) * 4;
                    icon.rgba[i + 0] = (uint8_t) (((color >> 11) & 0x1F) * 255 / 31);
                    icon.rgba[i + 1] = (uint8_t) (((color >> 6) & 0x1F) * 255 / 31);
                    icon.rgba[i + 2] = (uint8_t) (((color >> 1) & 0x1F) * 255 / 31);
                    icon.rgba[i + 3] = (color & 1) ? 255 : 0;
                }
            }
            icons.push_back(std::move(icon));
        }
    }

    // Only character sprites: real NPC sprite banks (Goombas, Koopas, Toads,
    // enemies, ...), one frame per bank, decoded from the ROM at runtime.
    appendNpcSprites(icons, 220);
    return icons;
}

// Shared coarse mosaic blitter. The boot screen's ImGui budget is small, so
// cells are downsampled and merged into horizontal runs.
void drawMosaic(ImDrawList* dl, const std::vector<uint8_t>& rgba, int srcW, int srcH, int x, int y, int width,
                int alpha, int cell) {
    if (rgba.empty() || srcW <= 0 || srcH <= 0 || width <= 0 || cell < 1) {
        return;
    }
    const int height = width * srcH / srcW;
    const int cols = (srcW + cell - 1) / cell;
    const int rows = (srcH + cell - 1) / cell;

    for (int by = 0; by < rows; by++) {
        const int sy0 = by * srcH / rows;
        const int sy1 = (by + 1) * srcH / rows;
        int runStart = -1;
        uint32_t runColor = 0;
        for (int bx = 0; bx <= cols; bx++) {
            uint32_t color = 0;
            bool opaque = false;
            if (bx < cols) {
                const int sx0 = bx * srcW / cols;
                const int sx1 = (bx + 1) * srcW / cols;
                uint32_t r = 0, g = 0, b = 0, a = 0, n = 0;
                for (int sy = sy0; sy < sy1; sy++) {
                    const uint8_t* row = rgba.data() + (size_t) sy * srcW * 4;
                    for (int sx = sx0; sx < sx1; sx++) {
                        const uint8_t* p = row + (size_t) sx * 4;
                        r += p[0];
                        g += p[1];
                        b += p[2];
                        a += p[3];
                        n++;
                    }
                }
                if (n != 0 && a / n >= 64) {
                    r = (r / n) & 0xF8u;
                    g = (g / n) & 0xF8u;
                    b = (b / n) & 0xF8u;
                    // ImGui packs IM_COL32 as 0xAABBGGRR.
                    color = (b << 16) | (g << 8) | r;
                    opaque = true;
                }
            }

            const bool same = bx < cols && opaque && runStart >= 0 && color == runColor;
            if (!same) {
                if (runStart >= 0) {
                    const int x0 = x + runStart * width / cols;
                    const int x1 = x + bx * width / cols;
                    const int y0 = y + by * height / rows;
                    const int y1 = y + (by + 1) * height / rows;
                    dl->AddRectFilled(ImVec2((float) x0, (float) y0), ImVec2((float) x1, (float) y1),
                                      runColor | ((uint32_t) alpha << 24));
                }
                if (opaque) {
                    runStart = bx;
                    runColor = color;
                } else {
                    runStart = -1;
                }
            }
        }
    }
}

void drawLogo(ImDrawList* dl, int x, int y, int width) {
    Logo& logo = logoState();
    loadLogo();
    if (!logo.valid || logo.width <= 0 || logo.height <= 0) {
        return;
    }
    if (logo.texture == 0) {
        logo.texture = uploadRgbaTexture(logo.rgba, logo.width, logo.height);
    }
    const int height = width * logo.height / logo.width;
    if (logo.texture != 0) {
        dl->AddImage(logo.texture, ImVec2((float) x, (float) y), ImVec2((float) (x + width), (float) (y + height)));
    } else {
        drawMosaic(dl, logo.rgba, logo.width, logo.height, x, y, width, 255, 3);
    }
}

void drawCollage(ImDrawList* dl) {
    auto& icons = collageState();
    if (icons.empty()) {
        return;
    }

    // Upload once, then draw exact pixels with AddImage (one quad per copy).
    for (auto& icon : icons) {
        if (icon.texture == 0) {
            icon.texture = uploadRgbaTexture(icon.rgba, icon.width, icon.height);
        }
    }

    // Tile many copies across the panel with overlap so there is little bare
    // background left. Sizes and alphas alternate to avoid an obvious grid.
    constexpr int kCols = 13;
    int rows = 8;
    // Use at most one cell per unique sprite so nothing repeats.
    while (rows > 4 && (size_t) rows * kCols > icons.size()) {
        rows--;
    }
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < kCols; col++) {
            const int n = row * kCols + col;
            const int size = 84 + (n % 3) * 10;
            // Spacing is smaller than the sprite size, so the art overlaps.
            const int x = col * 50 - (row & 1) * 20 - 10;
            const int y = row * 56 - 12;
            const int alpha = 80 + (n % 5) * 14;
            const auto& icon = icons[(size_t) n % icons.size()];
            if (icon.texture == 0) {
                continue;
            }
            const int height = size * icon.height / icon.width;
            dl->AddImage(icon.texture, ImVec2((float) x, (float) y), ImVec2((float) (x + size), (float) (y + height)),
                         ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, alpha));
        }
    }
}

void chrome(ImDrawList* dl) {
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(640, 4), kRed);

    // Cream card with a red rule, matching the wordmark's paper banner.
    dl->AddRectFilled(ImVec2(6, 6), ImVec2(166, 162), kPaper);
    dl->AddRect(ImVec2(6, 6), ImVec2(166, 162), kRed, 0.0f, 0, 2.0f);

    Logo& logo = logoState();
    if (logo.valid) {
        // centre the wordmark inside the 160x156 card
        const int width = 148;
        const int height = width * logo.height / logo.width;
        drawLogo(dl, 6 + (160 - width) / 2, 6 + (156 - height) / 2, width);
    } else {
        // First run before any ROM data can be read: keep the card occupied with
        // a font wordmark; the real logo replaces it as soon as decoding works.
        const int w1 = textW("PAPER", 4);
        const int w2 = textW("MARIO", 4);
        drawText(dl, 86 - w1 / 2, 48, 4, "PAPER", kRed);
        drawText(dl, 86 - w2 / 2, 92, 4, "MARIO", kInk);
        const int w3 = textW("A30 PORT", 2);
        drawText(dl, 86 - w3 / 2, 138, 2, "A30 PORT", kDim);
    }
}

void background(ImDrawList* dl) {
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(640, 480), IM_COL32(250, 240, 220, 255),
                                IM_COL32(250, 240, 220, 255), IM_COL32(228, 207, 170, 255),
                                IM_COL32(228, 207, 170, 255));
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(640, 40), IM_COL32(255, 249, 235, 255),
                                IM_COL32(255, 249, 235, 255), IM_COL32(255, 249, 235, 0),
                                IM_COL32(255, 249, 235, 0));
    drawCollage(dl);
    // Soft paper card behind the status column; the sprite collage still fills
    // the margins and the space around it. The failure screen needs less room.
    const float cardBottom = sPct < 0 ? 150.0f : 352.0f;
    dl->AddRectFilled(ImVec2(172, 10), ImVec2(628, cardBottom), IM_COL32(249, 238, 214, 150), 6.0f);
}

} // namespace

void Start() {
    if (sActive) {
        return;
    }
    sActive = true;
    copyText(sSub, sizeof(sSub), "Looking on the SD card");
    copyText(sStage, sizeof(sStage), "Looking for your ROM");
    copyText(sL1, sizeof(sL1), "First start: building the game");
    copyText(sL2, sizeof(sL2), "data from your ROM.");
    copyText(sL3, sizeof(sL3), "");
    copyText(sFoot, sizeof(sFoot), "This happens once.");
    sPct = 0;
}

void Finish() {
    sActive = false;
}

bool Active() {
    return sActive;
}

void SetSubtitle(const char* name) {
    snprintf(sSub, sizeof(sSub), "%.60s", name != nullptr ? name : "");
}

void Show(const char* stage, int pct) {
    if (stage != nullptr) {
        copyText(sStage, sizeof(sStage), stage);
        copyText(sL3, sizeof(sL3), stage);
    }
    sPct = pct;
}

void Fail(const char* l1, const char* l2, const char* l3) {
    sActive = true;
    if (strcmp(sSub, "Looking on the SD card") == 0) {
        sSub[0] = 0;
    }
    copyText(sL1, sizeof(sL1), l1);
    copyText(sL2, sizeof(sL2), l2);
    copyText(sL3, sizeof(sL3), l3);
    copyText(sFoot, sizeof(sFoot), "Press any button to quit.");
    sPct = -1;
}

void Draw() {
    if (!sActive) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    background(dl);
    chrome(dl);

    loadLogo();
    const int tx = 180;
    const int bw = 628 - tx - 8;

    label(dl, tx, 24, 3, kRed, "FIRST-RUN SETUP");
    label(dl, tx, 60, 2, kInk, "GAME DATA EXTRACTION");

    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", sPct < 0 ? 0 : sPct);
    label(dl, tx, 86, 5, kInk, pct);

    // Progress track and bar.
    dl->AddRectFilled(ImVec2((float) tx, 138.0f), ImVec2((float) (tx + bw), 168.0f), kCream);
    dl->AddRect(ImVec2((float) tx, 138.0f), ImVec2((float) (tx + bw), 168.0f), kRed, 0.0f, 0, 2.0f);
    const int inner = bw - 8;
    const int fill = inner * (sPct < 0 ? 0 : sPct) / 100;
    if (sPct >= 0 && fill > 0) {
        dl->AddRectFilled(ImVec2((float) (tx + 4), 142.0f), ImVec2((float) (tx + 4 + fill), 164.0f), kYellow);
        dl->AddRectFilled(ImVec2((float) (tx + 4), 142.0f), ImVec2((float) (tx + 4 + fill), 146.0f), kPaper);
    }

    if (sPct < 0) {
        label(dl, tx, 24, 3, kRed, sL1);
        label(dl, tx, 74, 2, kInk, sL2);
        label(dl, tx, 102, 2, kInk, sL3);
        label(dl, tx, 130, 2, kInk, sFoot);
        return;
    }

    label(dl, tx, 182, 2, kInk, sStage[0] ? sStage : sL3);
    if (sSub[0]) {
        char name[64];
        snprintf(name, sizeof(name), "%s", sSub);
        label(dl, tx, 210, 2, kRed, name);
    }

    label(dl, tx, 254, 2, kWarn, "EXTRACTION CAN TAKE");
    label(dl, tx, 280, 2, kWarn, "10 OR MORE MINUTES");
    label(dl, tx, 316, 2, kRed, "DO NOT POWER OFF");
}

void WaitForButton() {
    SDL_Event ev;
    while (SDL_WaitEvent(&ev)) {
        if (ev.type == SDL_KEYDOWN || ev.type == SDL_QUIT || ev.type == SDL_CONTROLLERBUTTONDOWN ||
            ev.type == SDL_JOYBUTTONDOWN) {
            return;
        }
    }
}

} // namespace A30BootScreen

#endif // MIYOO_A30
