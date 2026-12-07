#include "Engine.h"

#include "ShipInit.hpp"
#include "extractor/GameExtractor.h"
#include "importer/PM64TextureFactory.h"
#include "importer/Vec3sFactory.h"
#include "nlohmann/json.hpp"
#include "port/build.h"
#include "port/enhancements/PortEnhancements.h"
#include "port/interpolation/FrameInterpolation.h"
#include "port/ui/cvar_prefixes.h"
#include "port/audio/AudioVolume.h"
#include "port/os/OS.h"
#include "port/DevTools/ThreadWatchdog.h"
#include "port/TextureCache.h"
#include "port/SaveState.h"
#include "port/A30Controls.h"
#if defined(MIYOO_A30)
#include "port/A30BootScreen.h"
#endif

// Game globals/types needed by the cross-session warp (common.h is too
// macro-heavy to include in this C++ translation unit).
extern "C" {
extern GameStatus* gGameStatusPtr;
extern PlayerStatus gPlayerStatus;
}
#include "src/Companion.h"
#include "ui/PaperboatGui.hpp"
#include "ui/PaperboatModMenuWindow.h"
#ifdef __EMSCRIPTEN__
#include "port/web/WebUtils.h"
#endif
#if (defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif
#if defined(MIYOO_A30)
#include <GLES2/gl2.h>
#endif

#include <BS_thread_pool.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <fast/Fast3dWindow.h>
#include <fast/interpreter.h>
#include <fast/resource/ResourceType.h>
#include <fast/resource/factory/DisplayListFactory.h>
#include <fast/resource/factory/LightFactory.h>
#include <fast/resource/factory/MatrixFactory.h>
#include <fast/resource/factory/TextureFactory.h>
#include <fast/resource/type/Texture.h>
#include <fast/resource/factory/VertexFactory.h>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <chrono>
#include <libultraship.h>
#include <libultraship/controller/controldeck/ControlDeck.h>
#include <ship/controller/controldevice/controller/mapping/sdl/SDLButtonToAxisDirectionMapping.h>
#include <ship/controller/controldeck/ControlDeck.h>
#include <ship/controller/controldevice/controller/Controller.h>
#include <ship/controller/controldevice/controller/ControllerButton.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToButtonMapping.h>
#include <ship/controller/controldevice/controller/mapping/keyboard/KeyboardKeyToAxisDirectionMapping.h>
#include <libultraship/controller/controldevice/controller/mapping/ControllerDefaultMappings.h>
#include <mutex>
#include <optional>
#include <string_view>
#include <ship/resource/factory/BlobFactory.h>
#include <ship/audio/Audio.h>
#include <ship/audio/SDLAudioPlayer.h>
#include <ship/config/Config.h>
#include <ship/config/ConsoleVariable.h>
#include <ship/debug/Console.h>
#include <ship/debug/CrashHandler.h>
#include <ship/resource/ResourceManager.h>
#include <fast/debug/GfxDebugger.h>
#include <libultraship/bridge/audiobridge.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/bridge/controllerbridge.h>
#include <libultraship/bridge/crashhandlerbridge.h>
#include <libultraship/bridge/eventsbridge.h>
#include <libultraship/bridge/gfxbridge.h>
#include <libultraship/bridge/gfxdebuggerbridge.h>
#include <libultraship/bridge/resourcebridge.h>
#include <libultraship/bridge/windowbridge.h>
#include <ship/window/gui/Fonts.h>
#include <ship/window/gui/resource/Font.h>
#include <thread>
#include <unordered_map>
#include <vector>

// The decomp EVT script API defines a function-like `Add(VAR, VALUE)` macro that
// swallows ComponentList::Add(). Engine.cpp does not build EVT scripts, so we drop it.
#undef Add

using json = nlohmann::json;

const float imguiScaleOptionToValue[4] = { 0.75f, 1.0f, 1.5f, 2.0f };
std::shared_ptr<Fast::Fast3dWindow> gsFast3dWindow;
Ship::Context* gShipContext = nullptr;
const uint32_t defaultImGuiScale = 1;
int32_t previousImGuiScaleIndex = -1;
float previousImGuiScale = defaultImGuiScale;

namespace fs = std::filesystem;

std::vector<uint8_t*> MemoryPool;
GameEngine* GameEngine::Instance;

// Static audio thread state definition
decltype(GameEngine::mAudio) GameEngine::mAudio;

// Game audio system functions and globals
extern "C" {
void nuScCreateScheduler(uint8_t mode, uint8_t numFields);
void create_audio_system(void);
void nuAuMgr(void* arg);
Acmd* alAudioFrame(Acmd* cmdList, int32_t* cmdLen, int16_t* outBuf, int32_t outLen);
extern int32_t AlFrameSize;
extern int32_t AlMinFrameSize;
}

// Audio constants from game
#define AUDIO_SAMPLES        184
#define HARDWARE_OUTPUT_RATE 32000

// Access to the display list pointer for emitting context markers
// Gfx is already defined in libultraship's gbi.h (included via libultraship.h)
extern "C" {
extern Gfx* gMainGfxPos;
}

// nusys's count of graphics tasks the game has submitted that haven't finished drawing
extern "C" {
extern volatile uint32_t nuGfxTaskSpool;
}

static bool portArchiveExists = false;
static const std::vector<std::string> sRomArchives = { "pm64.o2r" };

typedef enum ExtractSteps {
    ES_PORT_ARCHIVE,
    ES_WINDOWS,
    ES_EXTRACT_ARGS,
    ES_EXTRACT,
    ES_VERIFY,
} ExtractSteps;

typedef enum PromptSteps {
    PS_FILE_CHECK,
    PS_LOCAL,
    PS_FIRST,
    PS_DUPE,
    PS_WAIT,
    // Web only: no folder to scan, so the user is asked outright.
    PS_WEB_CHOICE,
    PS_WEB_UPLOAD,
    PS_NONE,
} PromptSteps;

typedef enum WindowsSteps {
    WS_TEMP,
    WS_PERMS,
    WS_ONEDRIVE,
    WS_DONE,
} WindowsSteps;

static bool IsSubpath(const std::filesystem::path& path, const std::filesystem::path& base) {
    auto rel = std::filesystem::relative(path, base);
    return !rel.empty() && rel.native()[0] != '.';
}

static bool PathTestCleanup(FILE* tfile) {
    try {
        if (std::filesystem::exists("./text.txt")) {
            std::filesystem::remove("./text.txt");
        }
        if (std::filesystem::exists("./test/")) {
            std::filesystem::remove("./test/");
        }
    } catch (std::filesystem::filesystem_error const& ex) {
        return false;
    }
    return true;
}

static void CheckAndCreateModFolder() {
    try {
        std::string modsPath = Ship::Context::LocateFileAcrossAppDirs("mods", "boat");
        if (!std::filesystem::exists(modsPath)) {
            modsPath = Ship::Context::GetPathRelativeToAppDirectory("mods", "boat");
            std::string filePath = modsPath + "/custom_mod_files_go_here.txt";
            if (std::filesystem::create_directories(modsPath)) {
                std::ofstream(filePath).close();
            }
        }
    } catch (std::filesystem::filesystem_error const& ex) {
        return;
    }
}

static bool AnyRomArchiveExists() {
    for (const auto& archive : sRomArchives) {
        if (std::filesystem::exists(Ship::Context::LocateFileAcrossAppDirs(archive))) {
            return true;
        }
    }
    return false;
}

GameEngine::GameEngine() {
    const std::string assets_path = Ship::Context::LocateFileAcrossAppDirs("paperboat.o2r");
    portArchiveExists = std::filesystem::exists(assets_path);

#if defined(_WIN32) && defined(_DEBUG)
    AllocConsole();
#endif

    this->context = Ship::Context::CreateUninitializedInstance("Paperboat", "boat", "paperboat.cfg.json");
    gShipContext = this->context;

    this->context->InitLogging();
    this->context->InitConfiguration();
    this->context->InitConsoleVariables();

    this->context->InitControlDeck(std::make_shared<LUS::ControlDeck>());
#if defined(MIYOO_A30)
    // Paper Mario's controller layout (see port/A30Controls.cpp), applied to the
    // control deck and persisted; the menu's CONTROLS screen edits the same table.
    A30Controls::Init();
#endif
    this->context->InitResourceManager(
        portArchiveExists ? std::vector<std::string> { assets_path } : std::vector<std::string> {}, {}, 3
    );
    this->context->InitConsole();
    this->context->InitCrashHandler();
    this->context->InitEventSystem();

    gsFast3dWindow = std::make_shared<Fast::Fast3dWindow>(std::vector<std::shared_ptr<Ship::GuiWindow>>({}));
    this->context->InitWindow(gsFast3dWindow);
    if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
        // Prefetch a replacement's folder on its first draw. Sprites, map textures and
        // backgrounds are prefetched by whatever loads them instead.
        interpreter->SetReplacementGroupResolver([](const std::string& name) -> std::string {
            if (name.starts_with("sprites/") || name.starts_with("textures/") || name.starts_with("backgrounds/")) {
                return {};
            }
            return name.substr(0, name.find_last_of('/') + 1);
        });
    }
    this->context->InitFileDropMgr();

    PaperboatGui::SetupMenu();
#if defined(MIYOO_A30)
    // Load the save-state range table (state_ranges.bin, generated from the
    // linker map). Missing file just disables save-state support.
    if (PaperboatSaveState::Init()) {
        SPDLOG_INFO("[a30] save states ready");
    } else {
        SPDLOG_WARN("[a30] save states unavailable: {}", PaperboatSaveState::LastError());
    }
#endif

#if defined(MIYOO_A30)
    // A30: never start with the Port Menu covering the game. A stale
    // paperboat.cfg.json from another machine can persist it as visible.
    if (auto* a30Wnd = this->context->GetWindow().get()) {
        if (auto* a30Gui = a30Wnd->GetGui().get()) {
            if (auto a30Menu = a30Gui->GetGuiWindow("Port Menu")) {
                a30Menu->Hide(); // Hide() -> SetVisibility(false) -> CVar sync
            }
        }
    }
#endif // MIYOO_A30

    if (portArchiveExists) {
        fontMono = CreateFontWithSize(16.0f, "fonts/Inconsolata-Regular.ttf");
        fontMonoLarger = CreateFontWithSize(20.0f, "fonts/Inconsolata-Regular.ttf");
        fontMonoLargest = CreateFontWithSize(24.0f, "fonts/Inconsolata-Regular.ttf");
        fontStandard = CreateFontWithSize(16.0f, "fonts/Montserrat-Regular.ttf");
        fontStandardLarger = CreateFontWithSize(20.0f, "fonts/Montserrat-Regular.ttf");
        fontStandardLargest = CreateFontWithSize(24.0f, "fonts/Montserrat-Regular.ttf");
        ImGui::GetIO().FontDefault = fontStandardLarger;
    }

    previousImGuiScaleIndex = -1;
    previousImGuiScale = defaultImGuiScale;
    ScaleImGui();
}

void GameEngine::FinishInit() {
    spdlog::set_pattern("[%H:%M:%S.%e] [%s:%#] [%l] %v");
    SPDLOG_INFO(
        "Starting PaperBoat version {} (Branch: {} | Commit: {})", std::string_view(gBuildVersion),
        std::string_view(gGitBranch), std::string_view(gGitCommitHash)
    );

    auto archiveManager = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();

    for (const auto& archive : sRomArchives) {
        const auto romPath = Ship::Context::LocateFileAcrossAppDirs(archive);
        if (std::filesystem::exists(romPath)) {
            archiveManager->AddArchive(romPath);
        }
    }

    const std::string hd_path = Ship::Context::GetPathRelativeToAppDirectory("paperboat-hd.o2r");
    if (std::filesystem::exists(hd_path)) {
        SPDLOG_INFO("Loading HD asset archive: paperboat-hd.o2r");
        archiveManager->AddArchive(hd_path);
    }
    UpdateModFiles(true);

#ifdef _DEBUG
    spdlog::set_level(spdlog::level::trace);
    spdlog::flush_on(spdlog::level::trace);
#else
    spdlog::set_level(spdlog::level::info);
    spdlog::flush_on(spdlog::level::warn);
#endif

    Ship::Context::GetRawInstance()->InitAudio({ .SampleRate = 32000, .SampleLength = 1024, .DesiredBuffered = 1680 });

    // Opt in to texture path memoization.
    if (gsFast3dWindow != nullptr) {
        if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
            interpreter->SetResolvedResourceCacheEnabled(true);
        }
    }
    TextureCache_Configure();

    auto loader = Ship::Context::GetRawInstance()->GetResourceManager()->GetResourceLoader();
    loader->RegisterResourceFactory(
        std::make_shared<Ship::ResourceFactoryBinaryBlobV0>(), RESOURCE_FORMAT_BINARY, "Blob",
        static_cast<uint32_t>(Ship::ResourceType::Blob), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<PM64::ResourceFactoryBinaryTextureV0>(), RESOURCE_FORMAT_BINARY, "Texture",
        static_cast<uint32_t>(Fast::ResourceType::Texture), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<Fast::ResourceFactoryBinaryTextureV1>(), RESOURCE_FORMAT_BINARY, "Texture",
        static_cast<uint32_t>(Fast::ResourceType::Texture), 1
    );
    loader->RegisterResourceFactory(
        std::make_shared<Fast::ResourceFactoryBinaryDisplayListV0>(), RESOURCE_FORMAT_BINARY, "DisplayList",
        static_cast<uint32_t>(Fast::ResourceType::DisplayList), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<Fast::ResourceFactoryBinaryVertexV0>(), RESOURCE_FORMAT_BINARY, "Vertex",
        static_cast<uint32_t>(Fast::ResourceType::Vertex), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<Fast::ResourceFactoryBinaryLightV0>(), RESOURCE_FORMAT_BINARY, "Light",
        static_cast<uint32_t>(Fast::ResourceType::Light), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<Fast::ResourceFactoryBinaryMatrixV0>(), RESOURCE_FORMAT_BINARY, "Matrix",
        static_cast<uint32_t>(Fast::ResourceType::Matrix), 0
    );
    loader->RegisterResourceFactory(
        std::make_shared<PM64::ResourceFactoryBinaryVec3sV0>(), RESOURCE_FORMAT_BINARY, "Vec3s",
        static_cast<uint32_t>(0x56433353), 0
    );
}

bool GameEngine::GenAssetFile(bool exitOnFail) {
    return false;
}

ImFont* GameEngine::CreateFontWithSize(float size, std::string fontPath) {
    auto mImGuiIo = &ImGui::GetIO();
    ImFont* font;
    if (fontPath == "") {
        ImFontConfig fontCfg = ImFontConfig();
        fontCfg.OversampleH = fontCfg.OversampleV = 1;
        fontCfg.PixelSnapH = true;
        fontCfg.SizePixels = size;
        font = mImGuiIo->Fonts->AddFontDefault(&fontCfg);
    } else {
        auto initData = std::make_shared<Ship::ResourceInitData>();
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;

        initData->Format = RESOURCE_FORMAT_BINARY;
        initData->Type = static_cast<uint32_t>(RESOURCE_TYPE_FONT);
        initData->ResourceVersion = 0;
        initData->Path = fontPath;
        std::shared_ptr<Ship::Font> fontData = std::static_pointer_cast<Ship::Font>(
            Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(fontPath, false, initData)
        );
        font = mImGuiIo->Fonts->AddFontFromMemoryTTF(fontData->Data, fontData->DataSize, size, &config);
    }
    // FontAwesome fonts need to have their sizes reduced by 2.0f/3.0f in order to
    // align correctly
    float iconFontSize = size * 2.0f / 3.0f;
    static const ImWchar sIconsRanges[] = { ICON_MIN_FA, ICON_MAX_16_FA, 0 };
    ImFontConfig iconsConfig;
    iconsConfig.MergeMode = true;
    iconsConfig.PixelSnapH = true;
    iconsConfig.GlyphMinAdvanceX = iconFontSize;
    mImGuiIo->Fonts->AddFontFromMemoryCompressedBase85TTF(
        fontawesome_compressed_data_base85, iconFontSize, &iconsConfig, sIconsRanges
    );

    return font;
}

void GameEngine::ScaleImGui() {
    int32_t imGuiScaleIndex = CVarGetInteger("gSettings.ImGuiScale", defaultImGuiScale);
    if (imGuiScaleIndex == previousImGuiScaleIndex) {
        return;
    }

    float scale = imguiScaleOptionToValue[imGuiScaleIndex];
    float newScale = scale / previousImGuiScale;
    ImGui::GetStyle().ScaleAllSizes(newScale);
    ImGui::GetIO().FontGlobalScale = scale;
    previousImGuiScale = scale;
    previousImGuiScaleIndex = imGuiScaleIndex;
}

void GameEngine::RunExtract(int argc, char* argv[]) {
    bool extractDone = false;
    ExtractSteps extractStep = ES_PORT_ARCHIVE;
    WindowsSteps windowsStep = WS_TEMP;
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());
    auto gui = wnd->GetGui();
    bool menuWasVisible = false;
    if (gui->GetMenu()->IsVisible()) {
        menuWasVisible = true;
        gui->GetMenu()->Hide();
    }

    std::vector<std::string> args;
    if (argc > 1) {
        for (int i = 1; i < argc; i++) {
            args.push_back(argv[i]);
        }
    }

    GameExtractor extract;
    PromptSteps promptStep = PS_FILE_CHECK;
    std::atomic<bool> extracting = false;
    bool extractStarted = false;
    std::atomic<size_t> extractCount { 0 }, totalExtract { 0 };
    std::string installPath = Ship::Context::GetAppBundlePath();
    std::string file;
    std::filesystem::path ownPath;

    if (!std::filesystem::exists(Ship::Context::LocateFileAcrossAppDirs("assets"))) {
        PaperboatGui::RegisterPopup(
            "Extractor assets not found",
            "No O2R files found. Missing 'assets/' folder needed to generate O2R "
            "file.\nPlease re-extract them from the download.\n\nExiting...",
            "OK", "", [&]() {
                gsFast3dWindow = nullptr;
                context = nullptr;
                exit(1);
            }
        );
    }

    std::shared_ptr<BS::thread_pool> threadPool = std::make_shared<BS::thread_pool>(1);

#if defined(MIYOO_A30)
    // The reference port's failure screen: render it for a few frames, wait for
    // any button, then quit (port_assets_hh.c fail_screen).
    auto a30Fail = [&](const char* l1, const char* l2, const char* l3) {
        A30BootScreen::Fail(l1, l2, l3);
        for (int i = 0; i < 8; i++) {
            if (!wnd->IsFrameReady()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            wnd->HandleEvents();
            gui->StartDraw();
            wnd->StartFrame();
            wnd->RunGuiOnly();
            A30BootScreen::Draw();
            gui->EndDraw();
            wnd->EndFrame();
        }
        A30BootScreen::WaitForButton();
        threadPool = nullptr;
        gsFast3dWindow = nullptr;
        context = nullptr;
        exit(1);
    };
#endif

    while (!extractDone) {
        if (PaperboatGui::PopupsQueued() > 0 || extracting) {
            goto render;
        }

        if (extractStep == ES_EXTRACT && promptStep == PS_FIRST && extractStarted && !extracting) {
            extractStep = ES_VERIFY;
            extractCount = 0;
            totalExtract = 0;
        }

        switch (extractStep) {
            case ES_PORT_ARCHIVE: {
                if (portArchiveExists) {
#ifdef _WIN32
                    extractStep = ES_WINDOWS;
#else
                    extractStep = ES_EXTRACT;
#endif
                } else {
                    PaperboatGui::RegisterPopup(
                        !std::filesystem::exists(Ship::Context::LocateFileAcrossAppDirs("paperboat.o2r"))
                            ? "Missing paperboat.o2r"
                            : "paperboat.o2r is outdated",
                        "Please extract the paperboat.o2r from the PaperBoat download to "
                        "your folder.\n\nExiting...",
                        "OK", "", [&]() { exit(1); }
                    );
                }
                continue;
            }
            case ES_WINDOWS: {
                switch (windowsStep) {
                    case WS_TEMP: {
#ifdef _WIN32
                        char* tempVar = getenv("TEMP");
                        std::filesystem::path tempPath;
                        try {
                            tempPath = std::filesystem::canonical(tempVar);
                        } catch (std::filesystem::filesystem_error const& ex) {
                            std::string userPath = getenv("USERPROFILE");
                            userPath.append("\\AppData\\Local\\Temp");
                            tempPath = std::filesystem::canonical(userPath);
                        }
                        wchar_t buffer[MAX_PATH];
                        GetModuleFileName(NULL, buffer, _countof(buffer));
                        ownPath = std::filesystem::canonical(buffer).parent_path();
                        if (IsSubpath(ownPath, tempPath)) {
                            PaperboatGui::RegisterPopup(
                                "PaperBoat Path Error",
                                "PaperBoat is running in a temp folder.\nExtract the .zip and "
                                "run again.",
                                "OK", "", [&]() {
                                    threadPool = nullptr;
                                    gsFast3dWindow = nullptr;
                                    context = nullptr;
                                    exit(0);
                                }
                            );
                        } else {
                            windowsStep = WS_PERMS;
                        }
#endif
                        continue;
                    }
                    case WS_PERMS: {
                        FILE* tfile = fopen("./text.txt", "w");
                        std::filesystem::path tfolder = std::filesystem::path("./test/");
                        bool error = false;
                        try {
                            std::filesystem::create_directories(tfolder);
                        } catch (std::filesystem::filesystem_error const& ex) {
                            error = true;
                        }
                        if (tfile == NULL || error) {
                            PaperboatGui::RegisterPopup(
                                "PaperBoat Permissions Error",
                                "PaperBoat does not have proper file permissions.\nPlease move "
                                "it to a folder that does and run again.",
                                "OK", "", [&]() {
                                    if (tfile != NULL) {
                                        fclose(tfile);
                                    }
                                    PathTestCleanup(tfile);
                                    threadPool = nullptr;
                                    gsFast3dWindow = nullptr;
                                    context = nullptr;
                                    exit(0);
                                }
                            );
                        } else {
                            fclose(tfile);
                            if (!PathTestCleanup(tfile)) {
                                PaperboatGui::RegisterPopup(
                                    "PaperBoat Permissions Error",
                                    "PaperBoat does not have proper file permissions.\nPlease move "
                                    "it to a folder that does and run again.",
                                    "OK", "", [&]() {
                                        threadPool = nullptr;
                                        gsFast3dWindow = nullptr;
                                        context = nullptr;
                                        exit(0);
                                    }
                                );
                            }
                            windowsStep = WS_ONEDRIVE;
                        }
                        continue;
                    }
                    case WS_ONEDRIVE: {
                        if (ownPath.string().find("OneDrive") != std::string::npos) {
                            PaperboatGui::RegisterPopup(
                                "PaperBoat Path Error",
                                "PaperBoat appears to be in a OneDrive folder, which will cause "
                                "issues.\nPlease move it to a folder outside of OneDrive, like "
                                "the root of a\ndrive (e.g. \"C:\\Games\\PaperBoat\").",
                                "OK", "", [&]() {
                                    threadPool = nullptr;
                                    gsFast3dWindow = nullptr;
                                    context = nullptr;
                                    exit(0);
                                }
                            );
                        } else {
                            windowsStep = WS_DONE;
                            if (!args.empty()) {
                                extractStep = ES_EXTRACT_ARGS;
                            } else {
                                extractStep = ES_EXTRACT;
                            }
                        }
                        continue;
                    }
                    default:
                        continue;
                }
                break;
            }
            case ES_EXTRACT: {
                switch (promptStep) {
                    case PS_FILE_CHECK: {
                        if (AnyRomArchiveExists()) {
                            extractStep = ES_VERIFY;
                            continue;
                        }
#ifdef __EMSCRIPTEN__
                        promptStep = PS_WEB_CHOICE;
#else
#if defined(MIYOO_A30)
                        // Handheld first run: no mouse, so go straight to the ROM
                        // in the application directory instead of waiting on the
                        // "Generate one now?" confirmation popup. The screen is
                        // the reference port's first-start layout.
                        A30BootScreen::Start();
                        A30BootScreen::Show("Looking for your ROM", 0);
                        promptStep = PS_LOCAL;
#else
                        PaperboatGui::RegisterPopup(
                            "No O2R Files", "No O2R files found. Generate one now?", "Yes", "No",
                            [&]() { promptStep = PS_LOCAL; },
                            [&]() {
                                threadPool = nullptr;
                                gsFast3dWindow = nullptr;
                                context = nullptr;
                                exit(0);
                            }
                        );
#endif
#endif
                        continue;
                    }
#ifdef __EMSCRIPTEN__
                    case PS_WEB_CHOICE: {
                        promptStep = PS_WAIT;
                        PaperboatGui::RegisterPopup(
                            "Set Up Game Files",
                            "No game archive found.\n\nGenerate one from a Paper Mario ROM, "
                            "or load a pm64.o2r you generated earlier?",
                            "Generate from ROM", "Use existing O2R", [&]() { promptStep = PS_FIRST; },
                            [&]() { promptStep = PS_WEB_UPLOAD; }
                        );
                        continue;
                    }
                    case PS_WEB_UPLOAD: {
                        // Blocks (ASYNCIFY) until the user picks a file or cancels.
                        const std::string dest = Ship::Context::GetPathRelativeToAppDirectory("pm64.o2r");
                        if (WebFilePicker_PickInto(".o2r", dest.c_str())) {
                            extractStep = ES_VERIFY;
                        } else {
                            promptStep = PS_WEB_CHOICE;
                        }
                        continue;
                    }
#endif
                    case PS_LOCAL: {
                        extract = GameExtractor();
                        // Only ROMs config.yml has a recipe for, named by their version.
                        const auto romChoices = GameExtractor::FindSupportedRoms(
                            { installPath, Ship::Context::GetAppDirectoryPath("boat") }
                        );
                        if (!romChoices.empty()) {
                            std::string found;
                            for (const auto& choice : romChoices) {
                                args.push_back(choice.first);
                                found += "\n  " + choice.second;
                            }
#if defined(MIYOO_A30)
                            // Unattended first run: extract from the first supported
                            // ROM found next to the executable.
                            SPDLOG_INFO("MIYOO_A30: extracting game files from {}", args.front());
                            A30BootScreen::SetSubtitle(
                                std::filesystem::path(args.front()).filename().string().c_str()
                            );
                            A30BootScreen::Show("Reading the ROM", 0);
                            extractStep = ES_EXTRACT_ARGS;
#else
                            promptStep = PS_WAIT;
                            const std::string msg = "Found in the application directory:" + found
                                + "\n\nGenerate the game files from them?";
                            PaperboatGui::RegisterPopup(
                                "ROMs found", msg.c_str(), "Yes", "No", [&]() { extractStep = ES_EXTRACT_ARGS; },
                                [&]() {
                                    args.clear();
                                    promptStep = PS_FIRST;
                                }
                            );
#endif
                        } else {
#if defined(MIYOO_A30)
                            a30Fail("No Paper Mario ROM found.", "Put your USA ROM (.z64/.v64/.n64)",
                                    "anywhere on the SD card.");
#else
                            promptStep = PS_FIRST;
#endif
                        }
                        continue;
                    }
                    case PS_FIRST: {
                        const auto startExtract = [&]() {
                            extracting = true;
                            extractStarted = true;
                            file = extract.GetRomPath();
#if defined(MIYOO_A30)
                            A30BootScreen::SetSubtitle(
                                std::filesystem::path(file).filename().string().c_str()
                            );
                            A30BootScreen::Show("Extracting", 0);
#endif
                            threadPool->submit_task([&]() -> void {
                                extract.GenerateOTR(extractCount, totalExtract, "boat");
                                extracting = false;
                            });
                        };
                        if (args.empty()) {
                            promptStep = PS_WAIT;
                            extract.SelectGameFromUI([&](bool picked) {
                                if (!picked) {
                                    promptStep = PS_FILE_CHECK;
                                    return;
                                }
                                promptStep = PS_FIRST;
                                startExtract();
                            });
                            continue;
                        }
                        startExtract();
                        continue;
                    }
                    default:
                        break;
                }
                break;
            }
            case ES_EXTRACT_ARGS: {
#if !defined(__SWITCH__) && !defined(__WIIU__)
                if (args.size() == 0) {
#if defined(MIYOO_A30)
                    // The reference first start runs straight on; there is no
                    // "run PaperBoat?" prompt on the handheld.
                    extractStep = ES_VERIFY;
                    break;
#else
                    PaperboatGui::RegisterPopup(
                        "Run PaperBoat", "All files have been processed. Run PaperBoat?", "Yes", "No",
                        [&]() {
                            if (!AnyRomArchiveExists()) {
                                extractStep = ES_EXTRACT;
                                promptStep = PS_FILE_CHECK;
                            } else {
                                extractStep = ES_VERIFY;
                            }
                        },
                        [&]() {
                            threadPool = nullptr;
                            gsFast3dWindow = nullptr;
                            context = nullptr;
                            exit(0);
                        }
                    );
                    break;
#endif
                }
                file = args.at(0);
                args.erase(args.begin());
                extract = GameExtractor();
#if defined(MIYOO_A30)
                A30BootScreen::SetSubtitle(std::filesystem::path(file).filename().string().c_str());
                A30BootScreen::Show("Reading the ROM", 0);
#endif
                if (extract.RunStandalone(file)) {
                    std::string archive = "pm64.o2r";
                    if (std::filesystem::exists(Ship::Context::GetAppDirectoryPath("boat") + "/" + archive)) {
                        std::string msg = "Archive for current ROM, " + archive + ", already exists.\nExtract again?";
                        PaperboatGui::RegisterPopup("Confirm Re-extract", msg.c_str(), "Yes", "No", [&]() {
                            extracting = true;
#if defined(MIYOO_A30)
                            A30BootScreen::Show("Extracting", 0);
#endif
                            threadPool->submit_task([&]() -> void {
                                extract.GenerateOTR(extractCount, totalExtract, "boat");
                                extracting = false;
                            });
                        });
                    } else {
                        extracting = true;
#if defined(MIYOO_A30)
                        A30BootScreen::Show("Extracting", 0);
#endif
                        threadPool->submit_task([&]() -> void {
                            extract.GenerateOTR(extractCount, totalExtract, "boat");
                            extracting = false;
                        });
                    }
                } else {
#if defined(MIYOO_A30)
                    a30Fail("This isn't the expected ROM data.", "It must be the US (NTSC) cart.", nullptr);
#else
                    const std::string msg = "File\n" + file + "\nis not a ROM or does not match supported ROMs.";
                    PaperboatGui::RegisterPopup("PaperBoat ROM Error", msg.c_str());
#endif
                }
#else
                extractStep = ES_VERIFY;
#endif
                break;
            }
            case ES_VERIFY: {
                if (!AnyRomArchiveExists()) {
#if defined(MIYOO_A30)
                    a30Fail("This isn't the expected ROM data.", "It must be the US (NTSC) cart.", nullptr);
                    continue;
#else
                    if (PaperboatGui::PopupsQueued() == 0) {
                        std::string errorMsg;
                        if (!GameExtractor::sLastError.empty()) {
                            std::string wrapped = GameExtractor::sLastError;
                            const size_t wrapCol = 80;
                            size_t pos = 0;
                            while (pos + wrapCol < wrapped.size()) {
                                size_t breakAt = wrapped.rfind(' ', pos + wrapCol);
                                if (breakAt == std::string::npos || breakAt <= pos) {
                                    breakAt = pos + wrapCol;
                                }
                                wrapped.insert(breakAt, "\n");
                                pos = breakAt + 1;
                            }
                            errorMsg = "ROM extraction failed:\n\n" + wrapped
                                + "\n\nCheck logs/Paperboat.log for full details.";
                        } else {
                            errorMsg = "No ROM O2R file detected.\nPlease generate a ROM O2R "
                                       "and relaunch.";
                        }
                        PaperboatGui::RegisterPopup("Extraction Error", errorMsg.c_str(), "OK", "", [&]() {
                            threadPool = nullptr;
                            gsFast3dWindow = nullptr;
                            context = nullptr;
                            exit(0);
                        });
                    }
                    continue;
#endif
                }
#if defined(MIYOO_A30)
                if (A30BootScreen::Active()) {
                    A30BootScreen::Show("Starting the game", 99);
                }
#endif
                extractDone = true;
                continue;
            }
            default:
                break;
        }

    render:
        if (!WindowIsRunning()) {
            threadPool = nullptr;
            gsFast3dWindow = nullptr;
            context = nullptr;
            exit(0);
        }

        wnd->HandleEvents();
        UIWidgets::Colors themeColor =
            static_cast<UIWidgets::Colors>(CVarGetInteger(CVAR_SETTING("Menu.Theme"), UIWidgets::Colors::LightBlue));
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, UIWidgets::ColorValues.at(themeColor));
        ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, UIWidgets::ColorValues.at(UIWidgets::Colors::DarkGray));
        if (!wnd->IsFrameReady()) {
            ImGui::PopStyleColor(2);
            continue;
        }

#if defined(MIYOO_A30)
        if (A30BootScreen::Active() && extracting) {
            const size_t total = totalExtract.load();
            const size_t done = extractCount.load();
            int pct = total > 0 ? (int) ((uint64_t) done * 90u / (uint64_t) total) : 0;
            if (pct > 90) {
                pct = 90;
            }
            A30BootScreen::Show("Extracting", pct);
        }
#endif
        gui->StartDraw();
        wnd->StartFrame();
        wnd->RunGuiOnly();
#if !defined(MIYOO_A30)
        if (extracting && !ImGui::IsPopupOpen("ROM Extraction")) {
            ImGui::OpenPopup("ROM Extraction");
        }
        if (extracting) {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
            auto color = UIWidgets::ColorValues.at(THEME_COLOR);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(color.x, color.y, color.z, 0.6f));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(color.x, color.y, color.z, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.3f));
            if (ImGui::BeginPopupModal(
                    "ROM Extraction", NULL,
                    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
                        | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings
                ))
            {
                int phase = GameExtractor::sPhase;
                float progress = 0.0f;
                if (phase == 3) {
                    progress = 100.0f;
                } else {
                    progress = (totalExtract > 0 ? (float) extractCount / (float) totalExtract : 0.0f) * 100.0f;
                    if (progress > 100.0f) {
                        progress = 100.0f;
                    }
                }

                auto filename = std::filesystem::path(file).filename().string();
                if (phase == 3) {
                    ImGui::Text("Done!");
                } else if (phase >= 1) {
                    ImGui::Text("Processing %s...", filename.c_str());
                } else {
                    ImGui::Text("Starting up...");
                }

                std::string overlay;
                if (totalExtract > 0 && extractCount > 0) {
                    overlay = fmt::format("{:.0f}%", progress);
                } else if (phase >= 1) {
                    overlay = "Reading ROM, please wait...";
                } else {
                    overlay = "Starting up...";
                }
                ImGui::ProgressBar(progress / 100.0f, ImVec2(600.0f, 50.0f), overlay.c_str());
                ImGui::EndPopup();
            }
            ImGui::PopStyleColor(3);
            ImGui::PopStyleVar(2);
        }
#endif
#if defined(MIYOO_A30)
        A30BootScreen::Draw();
#endif
        gui->EndDraw();
        wnd->EndFrame();
        ImGui::PopStyleColor(2);
    }

#if defined(MIYOO_A30)
    if (A30BootScreen::Active()) {
        const auto showStage = [&](const char* stage, int pct, int ms) {
            A30BootScreen::Show(stage, pct);
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
            while (std::chrono::steady_clock::now() < until) {
                if (!wnd->IsFrameReady()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }
                wnd->HandleEvents();
                gui->StartDraw();
                wnd->StartFrame();
                wnd->RunGuiOnly();
                A30BootScreen::Draw();
                gui->EndDraw();
                wnd->EndFrame();
            }
        };
        showStage("Starting the game", 99, 700);
        showStage("Done", 100, 600);
        A30BootScreen::Finish();
    }
#endif

    threadPool = nullptr;

#if !defined(__SWITCH__) && !defined(__WIIU__)
    CheckAndCreateModFolder();
#endif

    if (menuWasVisible) {
        gui->GetMenu()->Show();
    }
}

void GameEngine::Create(int argc, char* argv[]) {
    const auto instance = Instance = new GameEngine();
    instance->RunExtract(argc, argv);
    instance->FinishInit();
    PaperboatGui::SetupGuiElements();
    PortEnhancements_Init();
    ShipInit::InitAll();
    instance->AudioInit();
}

bool GameEngine::sRelaunchRequested = false;

bool GameEngine::CanRelaunch() {
#if defined(_WIN32) || ((defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__))
    return true;
#else
    return false;
#endif
}

void GameEngine::RelaunchIfRequested(int argc, char* argv[]) {
    if (!sRelaunchRequested) {
        return;
    }
#ifdef _WIN32
    wchar_t exePath[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
        STARTUPINFOW si {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi {};
        if (CreateProcessW(exePath, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            SPDLOG_ERROR("Relaunch failed: CreateProcess error {}", GetLastError());
        }
    }
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
    execv(argv[0], argv);
    SPDLOG_ERROR("Relaunch failed: execv error {}", strerror(errno));
#endif
}

void GameEngine::Destroy() {
    PaperboatGui::Destroy();

    // Persist the window state (fullscreen, size, position) explicitly rather than
    // relying on Context::~Context to do it
    if (auto window = Ship::Context::GetRawInstance()->GetWindow()) {
        window->SaveWindowToConfig();
    }
    if (gShipContext != nullptr) {
        if (auto config = Ship::Context::GetRawInstance()->GetConfig()) {
            config->Save();
        }
    }

    PortEnhancements_Exit();
    AudioExit();
    for (auto ptr : MemoryPool) {
        free(ptr);
    }
    MemoryPool.clear();

    gsFast3dWindow = nullptr;
    Ship::Context::DestroyInstance();
    gShipContext = nullptr;
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("shutdown"));
}

static void ApplyDPadAsLeftStick(bool enabled) {
    auto ctx = Ship::Context::GetRawInstance();
    if (ctx == nullptr || ctx->GetControlDeck() == nullptr) {
        return;
    }
    auto controller = ctx->GetControlDeck()->GetControllerByPort(0);
    if (controller == nullptr) {
        return;
    }
    auto stick = controller->GetLeftStick();
    if (stick == nullptr) {
        return;
    }

    static const std::pair<Ship::Direction, SDL_GameControllerButton> kDPad[] = {
        { Ship::UP, SDL_CONTROLLER_BUTTON_DPAD_UP },
        { Ship::DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN },
        { Ship::LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT },
        { Ship::RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT },
    };

    for (const auto& [direction, button] : kDPad) {
        if (enabled) {
            auto mapping =
                std::make_shared<Ship::SDLButtonToAxisDirectionMapping>(0, Ship::LEFT_STICK, direction, button);
            stick->AddAxisDirectionMapping(direction, mapping);
            mapping->SaveToConfig();
        } else {
            for (auto& [id, mapping] : stick->GetAllAxisDirectionMappingByDirection(direction)) {
                if (std::dynamic_pointer_cast<Ship::SDLButtonToAxisDirectionMapping>(mapping) != nullptr) {
                    stick->ClearAxisDirectionMapping(direction, id);
                }
            }
        }
        stick->SaveAxisDirectionMappingIdsToConfig();
    }
}

void GameEngine::StartFrame() const {
    Ship::Context::GetRawInstance()->GetWindow()->HandleEvents();

    const bool altAssets = CVarGetInteger("gEnhancements.Mods.AlternateAssets", 0) != 0;
    if (altAssets != mPrevAltAssets) {
        mPrevAltAssets = altAssets;
        Ship::Context::GetRawInstance()->GetResourceManager()->SetAltAssetsEnabled(altAssets);
        //  gfx_texture_cache_clear();
        SPDLOG_INFO("Alt assets {}", altAssets ? "enabled" : "disabled");
        // Decode alt menu assets so they can draw more quickly.
        if (altAssets && gsFast3dWindow != nullptr) {
            if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
                for (const char* group : { "misc/pause/", "ui/pause/" }) {
                    interpreter->PrefetchReplacementGroup(group);
                }
            }
        }
    }

    const bool dpadAsLeftStick = CVarGetInteger(CVAR_SETTING("Controls.DPadAsLeftStick"), 0) != 0;
    if (dpadAsLeftStick != mPrevDPadAsLeftStick) {
        mPrevDPadAsLeftStick = dpadAsLeftStick;
        ApplyDPadAsLeftStick(dpadAsLeftStick);
    }

    // HD replacements upload with generated mip chains, and drawing with those hangs the GPU
    // on Adreno through zink. The devices that hit it ship with this turned off.
    const bool autoMipmaps = CVarGetInteger("gEnhancements.Mods.AutoMipmaps", 1) != 0;
    if (autoMipmaps != mPrevAutoMipmaps) {
        mPrevAutoMipmaps = autoMipmaps;
        if (gsFast3dWindow != nullptr) {
            if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
                interpreter->SetAutoMipmapsEnabled(autoMipmaps);
            }
        }
        SPDLOG_INFO("HD auto-mipmaps {}", autoMipmaps ? "enabled" : "disabled");
    }

    const bool mipmaps = CVarGetInteger("gEnhancements.Graphics.DisableMipmaps", 0) == 0;
    if (mipmaps != mPrevMipmaps) {
        mPrevMipmaps = mipmaps;
        if (gsFast3dWindow != nullptr) {
            if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
                interpreter->SetMipmapsEnabled(mipmaps);
            }
        }
        SPDLOG_INFO("Mipmaps {}", mipmaps ? "enabled" : "disabled");
    }

    using Ship::KbScancode;
    const int32_t dwScancode = Ship::Context::GetRawInstance()->GetWindow()->GetLastScancode();
    Ship::Context::GetRawInstance()->GetWindow()->SetLastScancode(-1);

    switch (dwScancode) {
        case KbScancode::LUS_KB_TAB: {
            CVarSetInteger(
                "gEnhancements.Mods.AlternateAssets", !CVarGetInteger("gEnhancements.Mods.AlternateAssets", 0)
            );
            break;
        }
        case KbScancode::LUS_KB_F4: {
            // gNextGameState = GSTATE_BOOT;
            break;
        }
        default:
            break;
    }
}

uint32_t GameEngine::GetInterpolationFPS() {
#if defined(MIYOO_A30)
    // The A30 panel mode never changes, and GetCurrentRefreshRate() goes through
    // the SDL mali backend (SDL_GetCurrentDisplayMode). This is called twice per
    // rendered frame, so query it once.
    static uint32_t sA30RefreshRate = 0;
    const auto refreshRate = []() -> uint32_t {
        if (sA30RefreshRate == 0) {
            sA30RefreshRate = Ship::Context::GetRawInstance()->GetWindow()->GetCurrentRefreshRate();
        }
        return sA30RefreshRate;
    };
#else
    const auto refreshRate = []() -> uint32_t {
        return Ship::Context::GetRawInstance()->GetWindow()->GetCurrentRefreshRate();
    };
#endif

    if (CVarGetInteger(CVAR_SETTING("MatchRefreshRate"), 0)) {
        return refreshRate();
    }

    if (CVarGetInteger(CVAR_VSYNC_ENABLED, 1)
        || !Ship::Context::GetRawInstance()->GetWindow()->CanDisableVerticalSync())
    {
        return std::min<uint32_t>(
            refreshRate(),
            CVarGetInteger(CVAR_SETTING("InterpolationFPS"), 30)
        );
    }
    return CVarGetInteger(CVAR_SETTING("InterpolationFPS"), 30);
}

// Audio

void GameEngine::AudioInit() {
    SPDLOG_INFO("Initializing audio system...");

    // NTSC: retraceCount=1 → AlFrameSize=552 (3 chunks of 184 samples)
    // Must be set before create_audio_system() which reads nusched.retraceCount
    nuScCreateScheduler(0, 1);

    OS_EnableThreadEntry((void*) nuAuMgr);

    create_audio_system();

    // Prime the queue only after the audio system exists, then let the backend
    // start consuming. On the A30 the SDL/ALSA device is opened paused, so the
    // ~1 s between opening it and this point can no longer underrun. Two target
    // buffer depths give the first scheduling delay some headroom.
    {
        const size_t frames = (size_t) AudioPlayerGetDesiredBuffered() * 2;
        std::vector<uint8_t> silence(frames * 2 * sizeof(int16_t), 0);
        AudioPlayerPlayFrame(silence.data(), silence.size());
    }
#if defined(MIYOO_A30)
    if (auto audio = Ship::Context::GetRawInstance()->GetAudio()) {
        if (auto player = std::dynamic_pointer_cast<Ship::SDLAudioPlayer>(audio->GetAudioPlayer())) {
            player->StartPlayback();
        }
    }
#endif

    ThreadWatchdog_Start();
    mAudio.running = true;

    SPDLOG_INFO("Audio system initialized");
}

void GameEngine::AudioExit() {
    if (mAudio.running) {
        SPDLOG_INFO("Shutting down audio system...");

        mAudio.running = false;

        OS_RequestThreadExit();
        port_auBackendGone();
        port_auBgmLock();
        port_auBgmUnlock();
        OS_JoinDecompThreads();
        ThreadWatchdog_Stop();

        SPDLOG_INFO("Audio system shut down");
    }
}

// Set after a state load: the display list that was in flight when the state was
// saved is now inside game memory, but its embedded host pointers (texture paths,
// vertex arrays) are stale after a reboot. Skip executing that queued list; the
// game rebuilds the next frame from its buffer base (main_loop.c resets
// gMainGfxPos every frame), so only the stale one is dropped.
static int gA30SkipCommands = 0;
static Gfx gA30EmptyDl[2] = {};

void GameEngine::RunCommands(Gfx* Commands, const std::vector<std::unordered_map<Mtx*, MtxF>>& mtx_replacements) {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());

    if (wnd == nullptr) {
        return;
    }

    auto interpreter = wnd->GetInterpreterWeak().lock().get();

    // Process window events for resize, mouse, keyboard events
    wnd->HandleEvents();

#if defined(MIYOO_A30)
    {
        static bool a30LoggedGl = false;
        if (!a30LoggedGl) {
            a30LoggedGl = true;
            SPDLOG_INFO("[a30] GL context: renderer='{}' version='{}' vendor='{}'",
                        (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION),
                        (const char*)glGetString(GL_VENDOR));
        }
    }
#endif

    interpreter->mInterpolationIndex = 0;

    for (size_t i = 0; i < mtx_replacements.size(); i++) {
        // The game has queued its next frame, so we're behind: skip to this frame's last draw
        // rather than leaving the game to skip drawing a whole frame.
        if (i + 1 < mtx_replacements.size() && nuGfxTaskSpool >= 2) {
            interpreter->mInterpolationIndex++;
            continue;
        }
        wnd->DrawAndRunGraphicsCommands(Commands, mtx_replacements[i], {});
        OS_ViNotifyPresent();
        interpreter->mInterpolationIndex++;
    }
}

void GameEngine::ProcessGfxCommands(Gfx* commands) {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());

    if (wnd == nullptr)
        return;

#if defined(MIYOO_A30)
    // Right after a state load the queued display list is the one that was in
    // flight when the state was saved; after a reboot its embedded host pointers
    // are stale, and even walking it (matrix collection) faults. Present an empty
    // frame for the queued task instead; the game rebuilds a fresh list next tick.
    if (gA30SkipCommands > 0) {
        --gA30SkipCommands;
        std::vector<std::unordered_map<Mtx*, MtxF>> empty(1);
        RunCommands(&gA30EmptyDl[0], empty);
        return;
    }
#endif

    // Set microcode handler
    wnd->SetRendererUCode(UcodeHandlers::ucode_f3dex2);

    std::vector<std::unordered_map<Mtx*, MtxF>> mtx_replacements;

    int target_fps = GetInterpolationFPS();
    static int last_fps;
    static int time;
    int fps = target_fps;
    int original_fps = 60 / 2;

    if (target_fps == 30 || original_fps > target_fps) {
        fps = original_fps;
    }

    if (last_fps != fps) {
        time = 0;
    }

    int next_original_frame = fps;
    while (time + original_fps <= next_original_frame) {
        time += original_fps;
        if (time != next_original_frame) {
            mtx_replacements.push_back(FrameInterpolation_Interpolate((float) time / next_original_frame));
        } else {
            mtx_replacements.emplace_back(); // No interpolation for key frames
        }
    }

    time -= fps;

    if (wnd != nullptr) {
        wnd->SetTargetFps(GetInterpolationFPS());
        wnd->SetMaximumFrameLatency(1);
    }
    RunCommands(commands, mtx_replacements);

    last_fps = fps;
}

static const char* sOtrSignature = "__OTR__";

// Writes one register of the shader custom-uniform file (uCustom[idx] in
// shader templates). Registers 0-1 are engine built-ins; use 2..15.
extern "C" void GameEngine_SetCustomUniform(uint8_t idx, const float values[4]) {
    gfx_set_custom_uniform(idx, values);
}

// Registers a fullscreen post-processing pass (a prism shader template in the
// o2r, e.g. "shaders/post/invert.shader"). Passes run in registration order
// over the game image at the end of each frame. Returns a handle.
extern "C" int GameEngine_RegisterPostPass(const char* o2rShaderPath) {
    return gfx_register_post_pass(o2rShaderPath);
}

extern "C" void GameEngine_UnregisterPostPass(int id) {
    gfx_unregister_post_pass(id);
}

extern "C" void GameEngine_ClearPostPasses(void) {
    gfx_clear_post_passes();
}

// Raw bytes for CPU-side consumers.
#if defined(MIYOO_A30)
extern "C" void* asset_arena_alloc(size_t size);

// Assets are copied once into the game-owned arena (see src/asset_arena.c) so
// that pointers the game stores survive a save state across processes.
static std::unordered_map<std::string, void*> sAssetArenaCache;
#endif

extern "C" void* GameEngine_GetDataExact(const char* name) {
    if (name == nullptr) {
        return nullptr;
    }
    std::string path = name;
    if (GameEngine_OTRSigCheck(name)) {
        path = path.substr(7);
    }
#if defined(MIYOO_A30)
    if (auto it = sAssetArenaCache.find(path); it != sAssetArenaCache.end()) {
        return it->second;
    }
#endif
    auto resourceMgr = Ship::Context::GetRawInstance()->GetResourceManager();
    auto res = resourceMgr->LoadResource(path, /*loadExact=*/true);
    void* raw = res != nullptr ? resourceMgr->GetResourceRawPointer(res) : nullptr;
#if defined(MIYOO_A30)
    if (raw != nullptr && res->GetPointerSize() > 0) {
        const size_t size = res->GetPointerSize();
        if (void* copy = asset_arena_alloc(size)) {
            memcpy(copy, raw, size);
            sAssetArenaCache.emplace(path, copy);
            return copy;
        }
    }
#endif
    return raw;
}

// Existence counterpart of GameEngine_GetDataExact. Callers that only need to
// know whether an asset exists (map texture names, message glyphs, optional
// "_img"/"_tlut" variants) used to call GetDataExact, which on A30 also copies
// the whole resource into the asset arena. This asks the archive index instead.
extern "C" int GameEngine_HasDataExact(const char* name) {
    if (name == nullptr) {
        return 0;
    }
    std::string path = name;
    if (GameEngine_OTRSigCheck(name)) {
        path = path.substr(7);
    }
    auto archiveManager = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
    if (archiveManager == nullptr) {
        return 0;
    }
    // ResourceManager::LoadResource() accepts a resource when the exact file
    // exists, or when a "<path>.meta" sidecar defines it.
    return (archiveManager->HasFile(path) || archiveManager->HasFile(path + ".meta")) ? 1 : 0;
}

// Size counterpart of GameEngine_GetDataExact.
extern "C" size_t GameEngine_GetSizeExact(const char* name) {
    if (name == nullptr) {
        return 0;
    }
    std::string path = name;
    if (GameEngine_OTRSigCheck(name)) {
        path = path.substr(7);
    }
    auto res = Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(path, /*loadExact=*/true);
    return res != nullptr ? res->GetPointerSize() : 0;
}

static std::shared_ptr<Fast::Texture> GetTextureExact(const char* name) {
    if (name == nullptr) {
        return nullptr;
    }
    std::string path = name;
    if (GameEngine_OTRSigCheck(name)) {
        path = path.substr(7);
    }
    return std::static_pointer_cast<Fast::Texture>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(path, /*loadExact=*/true)
    );
}

extern "C" uint16_t GameEngine_GetTexWidthExact(const char* name) {
    auto tex = GetTextureExact(name);
    return tex != nullptr ? tex->Width : 0;
}

extern "C" uint16_t GameEngine_GetTexHeightExact(const char* name) {
    auto tex = GetTextureExact(name);
    return tex != nullptr ? tex->Height : 0;
}

extern "C" uint8_t GameEngine_OTRSigCheck(const char* data) {
    if (data == nullptr) {
        return 0;
    }
    // Guard against small integers masquerading as pointers.
    // This happens when N64 code computes addresses from NULL-based buffers
    // (e.g. nuGfxZBuffer is NULL on the port, so &nuGfxZBuffer[offset] yields
    // a small integer that would crash strncmp).
    if ((uintptr_t) data < 0x10000) {
        return 0;
    }
    return strncmp(data, sOtrSignature, strlen(sOtrSignature)) == 0;
}

// C-callable wrapper for processing graphics commands
#if defined(MIYOO_A30)
// Called right after a save state has been restored into game memory. The CPU
// side of every texture/palette just changed underneath the GPU caches, so drop
// them and force the renderer to re-derive all per-frame state; without this the
// frame after a load draws with stale textures and corrupted palette data.
// Saving in the middle of a dialogue/event script captures a message printer
// (gCurrentPrintContext) and script state that is only valid for that in-flight
// conversation; restoring it resumes with a half-built printer and faults in
// _show_message. Refuse to save while a message is open.
extern "C" {
extern void* gCurrentPrintContext;
}

extern "C" int GameEngine_A30CanSaveState(void) {
    return gCurrentPrintContext == nullptr ? 1 : 0;
}

// Logical information stored alongside a state (used to tell whether the state
// was written by this process: save states are same-session only).
extern "C" int GameEngine_A30GetLogical(PaperboatSaveState::LogicalState* out) {
    if (out == nullptr || gGameStatusPtr == nullptr) {
        return 0;
    }
    out->sessionId = PaperboatSaveState::SessionId();
    out->area = gGameStatusPtr->areaID;
    out->map = gGameStatusPtr->mapID;
    out->entry = gGameStatusPtr->entryID;
    out->x = gPlayerStatus.pos.x;
    out->y = gPlayerStatus.pos.y;
    out->z = gPlayerStatus.pos.z;
    out->yaw = gGameStatusPtr->playerYaw;
    out->isWorld = (gGameStatusPtr->context == CONTEXT_WORLD) ? 1 : 0;
    return 1;
}

// Park the decomp audio thread while a state is copied in or out: the mixer reads
// the game audio heap, so it must not run on half-restored memory.
extern "C" void GameEngine_A30StateLock(void) {
    port_auBgmLock();
}

extern "C" void GameEngine_A30StateUnlock(void) {
    port_auBgmUnlock();
}

extern "C" void GameEngine_A30MsgMode(uint32_t* out) {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());
    auto interp = wnd != nullptr ? wnd->GetInterpreterWeak().lock() : nullptr;
    if (out == nullptr || interp == nullptr || interp->mRdp == nullptr) {
        return;
    }
    out[0] = (uint32_t)interp->mRdp->other_mode_l;
    out[1] = (uint32_t)interp->mRdp->other_mode_h;
    out[2] = (uint32_t)interp->mRdp->combine_mode;
}

extern "C" void GameEngine_A30OnStateLoaded(void) {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());
    if (wnd == nullptr) {
        return;
    }
    auto interp = wnd->GetInterpreterWeak().lock();
    if (interp == nullptr) {
        return;
    }
    interp->TextureCacheClear();
    if (interp->mRdp != nullptr) {
        interp->mRdp->textures_changed[0] = true;
        interp->mRdp->textures_changed[1] = true;
        interp->mRdp->palette_texture_dirty = true;
        interp->mRdp->viewport_or_scissor_changed = true;
    }
    interp->mRenderingState = {};
    gA30EmptyDl[0].words.w0 = 0xDF000000u; // G_ENDDL
    gA30EmptyDl[0].words.w1 = 0;
    // Every display list already queued was built before the state was saved and
    // contains pointers from that process (texture paths, vertex arrays). Drop
    // the whole spool plus a margin; the game rebuilds fresh lists each frame.
    gA30SkipCommands = (int)nuGfxTaskSpool + 4;
    SPDLOG_INFO("[a30] renderer state reset after state load");
}
#endif

extern "C" void GameEngine_ProcessGfxCommands(Gfx* commands) {
    GameEngine::ProcessGfxCommands(commands);
}

// Renderer calls from tick code come through here
namespace {
std::mutex sSvcMutex;
std::condition_variable sSvcCv;
void (*sSvcFn)(void*) = nullptr;
void* sSvcArg = nullptr;
std::atomic<bool> sSvcShutdown { false };
SDL_threadID sWindowThread = 0;
std::mutex sInvalidateMutex;
std::vector<const void*> sInvalidateAddrs;
} // namespace

void GameEngine::DrainRenderService() {
    if (sWindowThread == 0) {
        sWindowThread = SDL_ThreadID();
    }
    {
        std::vector<const void*> addrs;
        {
            std::lock_guard<std::mutex> lock(sInvalidateMutex);
            addrs.swap(sInvalidateAddrs);
        }
        if (!addrs.empty()) {
            if (auto interp = gsFast3dWindow != nullptr ? gsFast3dWindow->GetInterpreterWeak().lock() : nullptr) {
                for (const void* addr : addrs) {
                    interp->TextureCacheDelete(reinterpret_cast<const uint8_t*>(addr));
                }
            }
        }
    }
    std::unique_lock<std::mutex> lock(sSvcMutex);
    if (sSvcFn != nullptr) {
        auto* fn = sSvcFn;
        void* arg = sSvcArg;
        lock.unlock();
        fn(arg);
        lock.lock();
        sSvcFn = nullptr;
        sSvcCv.notify_all();
    }
}

void GameEngine::ShutdownRenderService() {
    {
        std::lock_guard<std::mutex> lock(sSvcMutex);
        sSvcShutdown.store(true, std::memory_order_release);
        sSvcFn = nullptr;
    }
    sSvcCv.notify_all();
}

extern "C" void port_runOnRenderThread(void (*fn)(void*), void* arg) {
    if (sWindowThread == 0 || SDL_ThreadID() == sWindowThread) {
        fn(arg);
        return;
    }
    std::unique_lock<std::mutex> lock(sSvcMutex);
    auto done = [] { return sSvcFn == nullptr || sSvcShutdown.load(std::memory_order_acquire); };
    if (sSvcShutdown.load(std::memory_order_acquire)) {
        return;
    }
    sSvcCv.wait(lock, done);
    if (sSvcShutdown.load(std::memory_order_acquire)) {
        return;
    }
    sSvcFn = fn;
    sSvcArg = arg;
    sSvcCv.wait(lock, done);
}

// The extraction loop's frame
void GameEngine::RenderGuiFrame() const {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());
    auto gui = Ship::Context::GetRawInstance()->GetWindow()->GetGui();
    if (wnd == nullptr || gui == nullptr || !wnd->IsFrameReady()) {
        return;
    }
    gui->StartDraw();
    wnd->StartFrame();
    wnd->RunGuiOnly();
    gui->EndDraw();
    wnd->EndFrame();
    OS_ViNotifyPresent();
}

// C-callable memory allocator
extern "C" void* GameEngine_Malloc(size_t size) {
    void* ptr = malloc(size);
    if (ptr != nullptr) {
        MemoryPool.push_back((uint8_t*) ptr);
    }
    return ptr;
}

// C-callable logging using spdlog
extern "C" void GameEngine_LogInfo(const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    SPDLOG_INFO("{}", buffer);
}

// C-callable stack trace logging using spdlog.
// Android defines __linux__ but Bionic has no backtrace().
#if (defined(__APPLE__) || defined(__linux__)) && !defined(__ANDROID__)
#define PAPERBOAT_HAVE_EXECINFO 1
#include <cxxabi.h>
#include <execinfo.h>
#endif

extern "C" void GameEngine_LogStackTrace(const char* label) {
#ifdef PAPERBOAT_HAVE_EXECINFO
    SPDLOG_INFO("Stack trace [{}]:", label ? label : "unnamed");

    void* callstack[32];
    int frames = backtrace(callstack, 32);
    char** symbols = backtrace_symbols(callstack, frames);

    if (symbols) {
        for (int i = 1; i < frames; i++) { // Skip frame 0 (this function)
            // Try to demangle C++ symbols
            char* symbol = symbols[i];
            char* demangled = nullptr;

            // macOS format: "1   Paperboat  0x00000001000abcde _Z12someFunctionv +
            // 42" Try to extract and demangle the symbol name
            char* start = strchr(symbol, '_');
            if (start) {
                char* end = strchr(start, ' ');
                if (end) {
                    size_t len = end - start;
                    char* mangled = (char*) malloc(len + 1);
                    strncpy(mangled, start, len);
                    mangled[len] = '\0';

                    int status;
                    demangled = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
                    free(mangled);
                }
            }

            if (demangled) {
                SPDLOG_INFO("  [{}] {}", i, demangled);
                free(demangled);
            } else {
                SPDLOG_INFO("  [{}] {}", i, symbol);
            }
        }
        free(symbols);
    }
#else
    SPDLOG_INFO("Stack trace [{}]: (not available on this platform)", label ? label : "unnamed");
#endif
}

extern "C" void GameEngine_PrefetchTexture(const char* path) {
    if (path != nullptr && GameEngine_OTRSigCheck(path) && gsFast3dWindow != nullptr) {
        if (auto interpreter = gsFast3dWindow->GetInterpreterWeak().lock()) {
            interpreter->PrefetchReplacement(path + 7); // past "__OTR__"
        }
    }
}

extern "C" void GameEngine_InvalidateTextureCache(const void* addr) {
    if (addr == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(sInvalidateMutex);
    sInvalidateAddrs.push_back(addr);
}

// ---------------------------------------------------------------------------
// Widescreen aspect-ratio helpers.
// ---------------------------------------------------------------------------

// Native logical dimensions are a fixed 320x240; used as a fallback when the
// interpreter is not yet available (e.g. before the first frame).
static constexpr float WS_NATIVE_WIDTH = 320.0f;
static constexpr float WS_NATIVE_HEIGHT = 240.0f;

Fast::Interpreter* GameEngine_GetInterpreter() {
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());
    if (wnd == nullptr) {
        return nullptr;
    }
    return wnd->GetInterpreterWeak().lock().get();
}

extern "C" float GameEngine_GetAspectRatio(void) {
    auto interp = GameEngine_GetInterpreter();
    return interp != nullptr ? interp->mCurDimensions.aspect_ratio : (WS_NATIVE_WIDTH / WS_NATIVE_HEIGHT);
}

// Convert an AdjX-space native X into SCISSOR-space native X.
extern "C" int16_t OTRGetScissorCoordX(float v) {
    auto interp = GameEngine_GetInterpreter();
    float nw = interp != nullptr ? (float) interp->mNativeDimensions.width : WS_NATIVE_WIDTH;
    float k = (4.0f / 3.0f) / GameEngine_GetAspectRatio();
    return (int16_t) std::lround(nw / 2 + k * (v - nw / 2));
}

extern "C" float OTRGetDimensionFromLeftEdgeForcedAspect(float v, float aspectRatio) {
    auto interp = GameEngine_GetInterpreter();
    float nw = interp != nullptr ? (float) interp->mNativeDimensions.width : WS_NATIVE_WIDTH;
    float nh = interp != nullptr ? (float) interp->mNativeDimensions.height : WS_NATIVE_HEIGHT;
    float ar = aspectRatio > 0.0f ? aspectRatio : GameEngine_GetAspectRatio();
    return (nw / 2 - nh / 2 * ar + v);
}

extern "C" float OTRGetDimensionFromRightEdgeForcedAspect(float v, float aspectRatio) {
    auto interp = GameEngine_GetInterpreter();
    float nw = interp != nullptr ? (float) interp->mNativeDimensions.width : WS_NATIVE_WIDTH;
    float nh = interp != nullptr ? (float) interp->mNativeDimensions.height : WS_NATIVE_HEIGHT;
    float ar = aspectRatio > 0.0f ? aspectRatio : GameEngine_GetAspectRatio();
    return (nw / 2 + nh / 2 * ar - v);
}

extern "C" float OTRGetDimensionFromLeftEdge(float v) {
    return OTRGetDimensionFromLeftEdgeForcedAspect(v, 0.0f);
}

extern "C" float OTRGetDimensionFromRightEdge(float v) {
    return OTRGetDimensionFromRightEdgeForcedAspect(v, 0.0f);
}

extern "C" int16_t OTRGetRectDimensionFromLeftEdge(float v) {
    return (int16_t) std::floor(OTRGetDimensionFromLeftEdge(v));
}

extern "C" int16_t OTRGetRectDimensionFromRightEdge(float v) {
    return (int16_t) std::ceil(OTRGetDimensionFromRightEdge(v));
}

extern "C" int16_t OTRGetRectDimensionFromLeftEdgeForcedAspect(float v, float aspectRatio) {
    return (int16_t) std::floor(OTRGetDimensionFromLeftEdgeForcedAspect(v, aspectRatio));
}

extern "C" int16_t OTRGetRectDimensionFromRightEdgeForcedAspect(float v, float aspectRatio) {
    return (int16_t) std::ceil(OTRGetDimensionFromRightEdgeForcedAspect(v, aspectRatio));
}

extern "C" uint32_t OTRGetGameRenderWidth(void) {
    auto interp = GameEngine_GetInterpreter();
    return interp != nullptr ? interp->mCurDimensions.width : (uint32_t) WS_NATIVE_WIDTH;
}

extern "C" uint32_t OTRGetGameRenderHeight(void) {
    auto interp = GameEngine_GetInterpreter();
    return interp != nullptr ? interp->mCurDimensions.height : (uint32_t) WS_NATIVE_HEIGHT;
}
