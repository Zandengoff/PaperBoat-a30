#include "port/Engine.h"

#include "common.h"
#include "port/patches/Patches.h"

extern "C" {

extern IMG_BIN MsgCharImgNormal[];
extern IMG_BIN MsgCharImgTitle[];
extern IMG_BIN MsgCharImgSubtitle[];
extern PAL_BIN D_802F4560[80][8];

typedef struct GlyphSheet {
    const u8* base;
    u32 size;
    u32 glyphBytes;
    const char* prefix;
    char** paths;
    u32 count;
} GlyphSheet;

static char* sStandardPaths[0x5100 / 128];
static char* sTitlePaths[0xF60 / 96];
static char* sSubtitlePaths[0xB88 / 72];

static GlyphSheet sSheets[] = {
    { (const u8*) MsgCharImgNormal, 0x5100, 128, "__OTR__charset/charset_standard_", sStandardPaths,
      ARRAY_COUNT(sStandardPaths) },
    { (const u8*) MsgCharImgTitle, 0xF60, 96, "__OTR__charset/charset_title_", sTitlePaths, ARRAY_COUNT(sTitlePaths) },
    { (const u8*) MsgCharImgSubtitle, 0xB88, 72, "__OTR__charset/charset_subtitle_", sSubtitlePaths,
      ARRAY_COUNT(sSubtitlePaths) },
};

static char* intern_path(const char* prefix, u32 index) {
    char path[80];
    char* copy;

    snprintf(path, sizeof(path), "%s%u", prefix, index);
    if (!GameEngine_HasDataExact(path)) {
        return NULL;
    }
    copy = (char*) malloc(strlen(path) + 1);
    strcpy(copy, path);
    return copy;
}

IMG_PTR port_msg_glyph_raster(IMG_PTR glyph) {
    const u8* p = (const u8*) glyph;
    s32 i;

    for (i = 0; i < (s32) ARRAY_COUNT(sSheets); i++) {
        GlyphSheet* sheet = &sSheets[i];
        if (p >= sheet->base && p < sheet->base + sheet->size) {
            u32 index = (u32) (p - sheet->base) / sheet->glyphBytes;
            if (index >= sheet->count) {
                return glyph;
            }
            if (sheet->paths[index] == NULL) {
                // Resolve each distinct glyph to its archive path once.
                sheet->paths[index] = intern_path(sheet->prefix, index);
                if (sheet->paths[index] == NULL) {
                    sheet->paths[index] = (char*) glyph;
                }
            }
            return (IMG_PTR) sheet->paths[index];
        }
    }
    return glyph;
}

void port_msg_whiten_menu_palettes(void) {
    // Menu text uses MSG_PAL_WHITE (0x00) and the 0x30-0x35 label family, whose
    // main glyph color (entry 1) is #D5D5D5. Make it pure white; 0x31 is the
    // Star Spirits title and keeps its original tone.
    static const u8 kMenuPalettes[] = { 0x00, 0x30, 0x32, 0x33, 0x34, 0x35 };
    s32 i;

    for (i = 0; i < (s32) ARRAY_COUNT(kMenuPalettes); i++) {
        D_802F4560[kMenuPalettes[i]][1] = 0xFFFF;
    }
}

PAL_PTR port_msg_glyph_palette(PAL_PTR palette) {
    // D_802F4560 holds all 80 8-entry palettes contiguously, while
    // gDPLoadTLUT_pal16 reads 16 entries (palette n and n+1). Returning the raw
    // pointer keeps both halves correct and avoids an archive lookup per glyph.
    return palette;
}

}
