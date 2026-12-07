#include <fast/Fast3dWindow.h>
#include <fast/interpreter.h>
#include <libultraship.h>

#include <chrono>
#include <mutex>
#include <unordered_map>

#if defined(MIYOO_A30)
extern "C" int g_a30ShaderWarmup;
extern "C" void A30PerfPruneDiskLog(const uint64_t (*ids)[2], size_t count);
#endif

#include "Engine.h"
#include "port/DevTools/ThreadWatchdog.h"
#include "port/interpolation/FrameInterpolation.h"
#include "port/os/OS.h"

#ifdef __EMSCRIPTEN__
#include <SDL2/SDL.h>
#include "port/web/WebUtils.h"
#endif
#ifdef __ANDROID__
// Redefines main() to SDL_main(), which SDLActivity calls into. The game data
// is unpacked before this process starts, by GameAssets.kt.
#include <SDL2/SDL_main.h>
#endif

MtxF sInterpolationMatrixStack[0x1000];
MtxF* gInterpolationMatrix = &sInterpolationMatrixStack[0];

extern "C" {
void load_engine_data(void);
void init_game_globals(void);
int get_game_mode(void);

void Graphics_EnableNusysThreads(void);
void Graphics_Start(void);

#if defined(MIYOO_A30)
extern "C" void damage_indicator_prefetch(void);
extern "C" void A30MenuIcon_Ensure(void);
#endif
void* Graphics_TaskFromList(const void* osTask);
uint32_t Graphics_TaskFlags(const void* nuTask);
int32_t Graphics_ShouldCapturePrevFrame(void);
void Graphics_DrawFrame(Gfx* backgroundList, Gfx* mainList, int32_t capturePrevFrame);
}

#define NU_SC_SWAPBUFFER 0x0001 /* nusys.h */
#define NU_SC_NORDP      0x0002

namespace {

struct InterpPair {
    int prev = -1;
    int curr = -1;
    bool should = false;
    bool capturePrevFrame = true;
};
std::mutex sInterpMutex;
std::unordered_map<const void*, InterpPair> sTaskInterp;
Gfx* sPendingNoSwap = nullptr;
InterpPair sPendingNoSwapPair;

InterpPair TakePair(const void* nuTask) {
    std::lock_guard<std::mutex> lock(sInterpMutex);
    InterpPair pair;
    auto it = sTaskInterp.find(nuTask);
    if (it != sTaskInterp.end()) {
        pair = it->second;
        sTaskInterp.erase(it);
    }
    return pair;
}

int ServiceRcp() {
    OSTask* task = OS_SpTakePendingTask();
    if (task == nullptr) {
        return 0;
    }
    const void* nuTask = Graphics_TaskFromList(task);
    const uint32_t flags = Graphics_TaskFlags(nuTask);
    InterpPair pair = TakePair(nuTask);
    Gfx* list = (Gfx*) task->t.data_ptr;

    if (flags & NU_SC_SWAPBUFFER) {
        FrameInterpolation_BeginRenderPass(pair.prev, pair.curr, pair.should);
        Graphics_DrawFrame(sPendingNoSwap, list, pair.capturePrevFrame);
        FrameInterpolation_ReleasePair(pair.prev, pair.curr);
        if (sPendingNoSwap != nullptr) {
            FrameInterpolation_ReleasePair(sPendingNoSwapPair.prev, sPendingNoSwapPair.curr);
            sPendingNoSwap = nullptr;
        }
    } else {
        if (sPendingNoSwap != nullptr) {
            FrameInterpolation_ReleasePair(sPendingNoSwapPair.prev, sPendingNoSwapPair.curr);
        }
        sPendingNoSwap = list;
        sPendingNoSwapPair = pair;
    }

    if (!(flags & NU_SC_NORDP)) {
        OS_SendEventMesg(OS_EVENT_DP);
    }
    OS_SendEventMesg(OS_EVENT_SP);
    return 1;
}

} // namespace

extern "C" void port_nuGfxOnSubmit(void* nuTask) {
    InterpPair pair;
    FrameInterpolation_GetRecordingPair(&pair.prev, &pair.curr, &pair.should);
    FrameInterpolation_ClaimPair(pair.prev, pair.curr);
    pair.capturePrevFrame = Graphics_ShouldCapturePrevFrame() != 0;
    if (Graphics_TaskFlags(nuTask) & NU_SC_SWAPBUFFER) {
        FrameInterpolation_StopRecord();
    }
    std::lock_guard<std::mutex> lock(sInterpMutex);
    auto [it, inserted] = sTaskInterp.emplace(nuTask, pair);
    if (!inserted) {
        FrameInterpolation_ReleasePair(it->second.prev, it->second.curr);
        it->second = pair;
    }
}

#ifdef _WIN32
int SDL_main(int argc, char** argv) {
#else
#if defined(__cplusplus) && defined(PLATFORM_IOS)
extern "C"
#endif
#if defined(MIYOO_A30)
extern "C" int GameEngine_A30MenuIsOpen(void);
#endif

    int main(int argc, char* argv[]) {
#endif
#ifdef __EMSCRIPTEN__
    // Everything the engine writes lives under /storage, an IndexedDB mount.
    // Both calls must precede anything that looks for a file there.
    WebCache_Mount("/storage");
    WebCache_Load();
#endif

    Graphics_EnableNusysThreads();
    GameEngine::Create(argc, argv);
#if defined(MIYOO_A30)
    SPDLOG_INFO("[a30] engine create done");
#endif

    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow());

    // Initialize game systems
#if defined(MIYOO_A30)
    SPDLOG_INFO("[a30] init_game_globals begin");
#endif
    init_game_globals();
#if defined(MIYOO_A30)
    SPDLOG_INFO("[a30] init_game_globals done");
    SPDLOG_INFO("[a30] load_engine_data begin");
#endif
    load_engine_data();
#if defined(MIYOO_A30)
    SPDLOG_INFO("[a30] load_engine_data done");
    SPDLOG_INFO("[a30] Graphics_Start begin");
#endif

    Graphics_Start();
#if defined(MIYOO_A30)
    SPDLOG_INFO("[a30] Graphics_Start done");
    damage_indicator_prefetch();
    A30MenuIcon_Ensure();
    {
        // The A30 compiles a GLSL program the first time a combiner variant is
        // drawn (19-33 ms on Mali-400), which shows up as a hitch when a new
        // object enters view. Pre-warm the variants observed across the world
        // so those compiles happen during boot instead.
        static const uint64_t kShaderIds[][2] = {
            { 0x08018000ull, 0x1fffe000001ull }, { 0x70007000ull, 0x1fffe000001ull },
            { 0x07080708ull, 0x1fffe000001ull }, { 0x20d1000818a0000ull, 0x1fffe000011ull },
            { 0x20d1000818a0000ull, 0x1fffe000811ull }, { 0x80000108ull, 0x1fffe800005ull },
            { 0x80000708ull, 0x1fffe800005ull }, { 0x70007000ull, 0x1ffff800000ull },
            { 0x07080708ull, 0x1fffe000005ull }, { 0x07080708ull, 0x1fffe800001ull },
            { 0x07080708ull, 0x1ffff000001ull }, { 0x07080708ull, 0x1ffff000005ull },
            { 0x70007000ull, 0x1ffff000001ull }, { 0x8010000ull, 0x1ffff000001ull },
            { 0x10001000ull, 0x1ffff000000ull }, { 0x70007000ull, 0x1ffff000000ull },
            { 0x07080708ull, 0x1ffff800001ull }, { 0x8010801ull, 0x1ffff800005ull },
            { 0xd0002d21a0000a08ull, 0x1fffe000213ull }, { 0x8010108ull, 0x1fffe000001ull },
                    { 0x10001000ull, 0x1fffe000000ull },
            { 0x10001000ull, 0x1fffe000001ull },
            { 0x10001000ull, 0x1fffe800000ull },
            { 0x10001000ull, 0x1fffe800001ull },
            { 0x10001000ull, 0x1ffff000001ull },
            { 0x10001000ull, 0x1ffff800000ull },
            { 0x10001000ull, 0x1ffff800001ull },
            { 0x10008000ull, 0x1fffe000001ull },
            { 0x10008000ull, 0x1fffe800000ull },
            { 0x10008000ull, 0x1fffe800200ull },
            { 0x1080108ull, 0x1fffe000001ull },
            { 0x1081000ull, 0x1fffe800001ull },
            { 0x1081000ull, 0x1ffff800001ull },
            { 0x1088000ull, 0x1fffe000001ull },
            { 0x1088000ull, 0x1fffe800001ull },
            { 0x1088000ull, 0x1ffff800001ull },
            { 0x10c7000ull, 0x1fffe010001ull },
            { 0x10c7000ull, 0x1fffe010041ull },
            { 0x10dd00007082821ull, 0x1fffe000011ull },
            { 0x10dd00007082821ull, 0x1ffff000011ull },
            { 0x20d1000818a0000ull, 0x1fffe000a11ull },
            { 0x70007000ull, 0x1fffe000000ull },
            { 0x70007000ull, 0x1fffe800000ull },
            { 0x70007000ull, 0x1ffff800001ull },
            { 0x70007000ull, 0x1ffff800005ull },
            { 0x70007000ull, 0x1ffff820000ull },
            { 0x70008000ull, 0x1fffe000000ull },
            { 0x7080708ull, 0x1fffe000000ull },
            { 0x7080708ull, 0x1fffe800000ull },
            { 0x7080708ull, 0x1ffff800000ull },
            { 0x7080708ull, 0x1ffff800005ull },
            { 0x70d070d080a080aull, 0x1fffe000011ull },
            { 0x70d070d080a080aull, 0x1fffe080010ull },
            { 0x70d070d080a080aull, 0x1ffff800010ull },
            { 0x70d070d8f8a8f8aull, 0x1fffe820011ull },
            { 0x70d070d8f8a8f8aull, 0x1ffff060010ull },
            { 0x70d070d8f8a8f8aull, 0x1ffff820011ull },
            { 0x80000708ull, 0x1ffff000005ull },
            { 0x80000708ull, 0x1ffff800005ull },
            { 0x80000807ull, 0x1fffe010005ull },
            { 0x80000807ull, 0x1ffff010005ull },
            { 0x80001000ull, 0x1fffe000001ull },
            { 0x80008000ull, 0x1fffe000001ull },
            { 0x80008000ull, 0x1fffe800000ull },
            { 0x80008000ull, 0x1fffe800001ull },
            { 0x80008000ull, 0x1fffe800005ull },
            { 0x80008000ull, 0x1ffff800000ull },
            { 0x80008000ull, 0x1ffff800005ull },
            { 0x8000c000ull, 0x1fffe000001ull },
            { 0x8010000ull, 0x1fffe000001ull },
            { 0x8010108ull, 0x1ffff000001ull },
            { 0x8010708ull, 0x1fffe000001ull },
            { 0x8010708ull, 0x1ffff000001ull },
            { 0x8010801ull, 0x1fffe800001ull },
            { 0x8010801ull, 0x1fffe800005ull },
            { 0x8010801ull, 0x1ffff800001ull },
            { 0x8011000ull, 0x1fffe000101ull },
            { 0x801170cull, 0x1fffe000101ull },
            { 0x801170cull, 0x1fffe000105ull },
            { 0x801170cull, 0x1ffff000101ull },
            { 0x801170cull, 0x1ffff000105ull },
            { 0x801181cull, 0x1fffe000001ull },
            { 0x8018000ull, 0x1fffe800001ull },
            { 0x8018000ull, 0x1fffe800005ull },
            { 0x818c1000ull, 0x1fffe000001ull },
            { 0x818c1000ull, 0x1ffff000001ull },
            { 0xc0001000ull, 0x1fffe000001ull },
            { 0xc0001000ull, 0x1fffe800000ull },
            { 0xc0001000ull, 0x1ffff000001ull },
            { 0xc0001000ull, 0x1ffff800000ull },
            { 0xc0008281ull, 0x1fffe800000ull },
            { 0xc0008281ull, 0x1fffe800200ull },
            { 0xd000010d07080708ull, 0x1fffe000010ull },
            { 0xd000010d07080708ull, 0x1fffe000011ull },
            { 0xd000010d07080708ull, 0x1fffe800010ull },
            { 0xd000010d70007000ull, 0x1fffe000011ull },
            { 0xd000010d80000708ull, 0x1fffe000011ull },
            { 0xd0002d21a0000a08ull, 0x1fffe000013ull },
            { 0xd000d000818a2821ull, 0x1fffe000011ull },
            { 0xd000d000a0002a21ull, 0x1fffe000013ull },
            { 0xd000d000a0002a21ull, 0x1fffe800013ull },
            { 0xd000d000a000a000ull, 0x1fffe800013ull },
            { 0xd000d328010a0108ull, 0x1fffe000213ull },
            { 0xd000d328a0000108ull, 0x1fffe000213ull },
            { 0x10008000ull, 0x1ffff000001ull },
            { 0x10c7000ull, 0x1ffff010001ull },
            { 0x10c7000ull, 0x1ffff010041ull },
            { 0x20dd000818a818aull, 0x1ffff800011ull },
            { 0x7080708ull, 0x1ffff000000ull },
            { 0x70d210d080a080aull, 0x1fffe000011ull },
            { 0x8011000ull, 0x1fffe000001ull },
            { 0x8011000ull, 0x1ffff000001ull },
            { 0x8011000ull, 0x1ffff000101ull },
            { 0x8012108ull, 0x1fffe000001ull },
            { 0x8012108ull, 0x1ffff000001ull },
            { 0xd000210d07080708ull, 0x1fffe000010ull },
            { 0xd000210d07080708ull, 0x1fffe800010ull },
            { 0xd0002d21010a0a08ull, 0x1fffe000213ull },
            { 0xd000d00070002107ull, 0x1fffe000010ull },
            { 0xd000d00070002107ull, 0x1fffe800010ull },
            { 0x8000c000ull, 0x1ffff000001ull },
            { 0x8018000ull, 0x1ffff800001ull },
            { 0x10002721ull, 0x1fffe000001ull },
            { 0x1080708ull, 0x1fffe800001ull },
            { 0x1080708ull, 0x1ffff800001ull },
            { 0x1082721ull, 0x1fffe000001ull },
            { 0x20dd000a1a8a1a8ull, 0x1ffff800f11ull },
            { 0x20dd1dc881a0808ull, 0x1fffe000011ull },
            { 0x70d070d080a080aull, 0x1ffff800012ull },
            { 0x70dd0000108c000ull, 0x1fffe000211ull },
            { 0x80000708ull, 0x1fffe000005ull },
            { 0x80001000ull, 0x1ffff000001ull },
            { 0x801181cull, 0x1ffff000001ull },
            { 0xd0004d32818a818aull, 0x1fffe000a11ull },
            { 0xd000d00007080708ull, 0x1fffe000012ull },
            { 0xd000d00007080708ull, 0x1fffe800012ull },
            { 0xd000d00007080708ull, 0x1ffff000012ull },
            { 0xd000d00007080708ull, 0x1ffff800012ull },
            { 0xd000d00007080708ull, 0x1ffff800017ull },
            { 0xd000d00070007000ull, 0x1ffff800012ull },
            { 0xd000d00070007000ull, 0x1ffff800013ull },
            { 0x100000000000ull, 0x1ffff810010ull },
            { 0x1080108ull, 0x1fffe800001ull },
            { 0x1080108ull, 0x1ffff000001ull },
            { 0x108181cull, 0x1fffe000001ull },
            { 0x1082821ull, 0x1fffe000001ull },
            { 0x1088000ull, 0x1ffff000001ull },
            { 0x10ad0000000c000ull, 0x1fffe000011ull },
            { 0x10c7000ull, 0x1fffe810001ull },
            { 0x10c7000ull, 0x1fffe810041ull },
            { 0x10d2d2180000808ull, 0x1fffe000011ull },
            { 0x10d2d2180008000ull, 0x1fffe000011ull },
            { 0x10d2d2180008000ull, 0x1ffff000011ull },
            { 0x121dd2d1080a080aull, 0x1ffff800011ull },
            { 0x18d282107080000ull, 0x1fffe000011ull },
            { 0x20d1dda8108a000ull, 0x1fffe000011ull },
            { 0x20d2d2ca10a818aull, 0x1fffe000011ull },
            { 0x20dd000818a2721ull, 0x1fffe000a11ull },
            { 0x7000070d00008f8aull, 0x1ffff060015ull },
            { 0x70001000ull, 0x1fffe000021ull },
            { 0x7010708ull, 0x1ffff800000ull },
            { 0x70d070d080a080aull, 0x1fffe000010ull },
            { 0x70d070d080a080aull, 0x1ffff800011ull },
            { 0x70d070d080a080aull, 0x1ffff800013ull },
            { 0x70d070d8f8a8f8aull, 0x1fffe060010ull },
            { 0x70d070d8f8a8f8aull, 0x1fffe820010ull },
            { 0x70d070d8f8a8f8aull, 0x1fffe820810ull },
            { 0x70d070d8f8a8f8aull, 0x1ffff060012ull },
            { 0x70d070d8f8a8f8aull, 0x1ffff820010ull },
            { 0x70d070d8f8a8f8aull, 0x1ffff820012ull },
            { 0x70dd0008a1a818cull, 0x1fffe000011ull },
            { 0x80008000ull, 0x1fffe000045ull },
            { 0x80008000ull, 0x1ffff000001ull },
            { 0x8018000ull, 0x1ffff000001ull },
            { 0x8018000ull, 0x1ffff800005ull },
            { 0xa0d2d10aa8cc8a8ull, 0x1fffe000011ull },
            { 0xc0008281ull, 0x1fffe000000ull },
            { 0xc0008281ull, 0x1ffff800000ull },
            { 0xc000d0000000a108ull, 0x1fffe000011ull },
            { 0xd000010d07080708ull, 0x1ffff000010ull },
            { 0xd000010d07080708ull, 0x1ffff000011ull },
            { 0xd000010d07080708ull, 0x1ffff800010ull },
            { 0xd000010d70007000ull, 0x1ffff000011ull },
            { 0xd000010d80000708ull, 0x1ffff000011ull },
            { 0xd000070d80001218ull, 0x1ffff880015ull },
            { 0xd000080da0002821ull, 0x1fffe000013ull },
            { 0xd000121d80008b8aull, 0x1ffff800015ull },
            { 0xd000210d07080708ull, 0x1ffff000010ull },
            { 0xd000210d07080708ull, 0x1ffff800010ull },
            { 0xd000820d8000181cull, 0x1fffe000011ull },
            { 0xd000d00007080708ull, 0x1ffff800013ull },
            { 0xd000d00070002107ull, 0x1ffff000010ull },
            { 0xd000d00070002107ull, 0x1ffff800010ull },
            { 0xd000d00070007000ull, 0x1ffff820012ull },
            { 0xd000d00080000708ull, 0x1ffff800017ull },
            { 0xd000d000a0000108ull, 0x1fffe000011ull },
            { 0xd000d2dc818a818aull, 0x1fffe000a11ull },
            { 0xd000dd170a010a08ull, 0x1ffff800011ull },
            { 0xd000dd17a0000a08ull, 0x1ffff800015ull },
            { 0x20d3d32818a818aull, 0x1fffe000011ull },
            { 0x20d3d32818a818aull, 0x1fffe000c11ull },
            { 0xc0008000ull, 0x1fffe800000ull },
            { 0xc0008281ull, 0x1ffff000000ull },
            { 0x1080108ull, 0x1ffff800001ull },
            { 0x1080801ull, 0x1ffff000001ull },
            { 0x7010708ull, 0x1ffff800001ull },
            { 0x80000108ull, 0x1ffff800005ull },
            { 0x8018000ull, 0x1fffe000005ull },
            { 0xa1a82d2c0000818aull, 0x1fffe000011ull },
            { 0xc0008000ull, 0x1ffff800000ull },
};
        g_a30ShaderWarmup = 1;
        if (auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(Ship::Context::GetRawInstance()->GetWindow())) {
            if (auto interpreter = wnd->GetInterpreterWeak().lock()) {
                for (const auto& ids : kShaderIds) {
                    interpreter->LookupOrCreateShaderProgram(ids[0], ids[1]);
                }
            }
        }
        g_a30ShaderWarmup = 0;
        // The disk copy keeps variants until the warmup above covers them.
        A30PerfPruneDiskLog(kShaderIds, sizeof(kShaderIds) / sizeof(kShaderIds[0]));
    }
#endif

    while (wnd->IsRunning()) {
        ThreadWatchdog_Beat(WATCHDOG_MAIN_LOOP);
#if defined(MIYOO_A30)
        // In-game menu: freeze the simulation (no game tick, no new display
        // lists) and just present the menu over the last frame.
        if (GameEngine_A30MenuIsOpen() != 0) {
            GameEngine::Instance->StartFrame();
            GameEngine::Instance->RenderGuiFrame();
            SDL_Delay(16);
            continue;
        }
#endif
        GameEngine::Instance->StartFrame();
        OS_SiService();
        GameEngine::DrainRenderService();
        if (!ServiceRcp()) {
            if (ThreadWatchdog_IsStalled(WATCHDOG_GAME_TICK)) {
                GameEngine::Instance->RenderGuiFrame();
                SDL_Delay(16);
                continue;
            }
            SDL_Delay(1);
        }
#if defined(MIYOO_A30)
        // Second input pump: a press made while the frame was being drawn is
        // otherwise held until the next StartFrame(), adding a frame of lag.
        wnd->HandleEvents();
#endif
#ifdef __EMSCRIPTEN__
        // A tab can close without warning, so sync periodically, not just on exit.
        static uint32_t lastSync = 0;
        const uint32_t now = SDL_GetTicks();
        if (now - lastSync > 5000) {
            lastSync = now;
            WebCache_Save();
        }
#endif
    }

    OS_RequestThreadExit();
    GameEngine::ShutdownRenderService();
    OS_BeginShutdown();
    OS_StopViTicker();

    GameEngine::Instance->Destroy();
    GameEngine::RelaunchIfRequested(argc, argv);
#ifdef __EMSCRIPTEN__
    // Destroy() wrote the config after the last periodic sync. Not awaited: the
    // write finishes in the page after the runtime exits.
    WebCache_SaveNoWait();
#endif
    return 0;
}
