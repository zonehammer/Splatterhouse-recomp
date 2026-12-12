// Splatterhouse: frame rates above the game's 30.
//
// The game steps its world by a fixed time per frame and presents every second
// vblank. Xenia's "60 FPS" patch for 4E4D07F0 (author illusion, xenia-canary/
// game-patches) changes three things, and so does this file, for any rate:
//
//  - the two time-step constants at 0x82F8FF58 (1/15, the longest step) and
//    0x82F8FF5C (1/30, the step) become 1/fps. sub_82796000 copies them into each
//    frame timer when it is set up, so the timers it set up are rewritten too: a
//    change of frame rate in the F1 menu applies straight away.
//  - in the presenter's constructor (sub_8247A368) the byte at +0xCA (202) gets the
//    constructor's fifth argument instead of 0 (0x8247A4AC: stb r30 -> stb r11):
//    the game then presents on every vblank.
//
// At 30 FPS everything stays as the game has it.
//
// The step is the real time a frame took (OnFramePresented), not 1/fps: the
// emulated game often can't hold a high target (45-70 FPS in play at 120), and
// a fixed 1/fps step then ran the whole game in slow motion. The step is
// smoothed a little and kept between 1/360 s and 1/30 s (the game's own; below
// 30 FPS it slows down as on the console). SH_FPS_FIXED_STEP=1: the old 1/fps.
#include "game.h"

#if GAME_SH
#include "gpu/renderer.h"
#include "kernel/kernel.h"
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace
{
    constexpr uint32_t kLongestStep = 0x82F8FF58;   // 1/15 s
    constexpr uint32_t kStep = 0x82F8FF5C;          // 1/30 s
    constexpr float kOwnLongest = 1.0f / 15.0f, kOwnStep = 1.0f / 30.0f;

    std::mutex s_lock;
    std::vector<uint32_t> s_timers;     // structures sub_82796000 set up
    uint32_t s_presenter = 0;           // the object sub_8247A368 built
    uint8_t s_presenterArg = 0;         // its fifth argument (the patched value)
    int s_logged = -1;
    float s_realStep = 0.0f;            // measured frame time (0 = none yet)

    void StF(uint32_t a, float f)
    {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        sh::St32(a, v);
    }
}

namespace sh::game
{
    void ApplyFrameRate()
    {
        int fps = sh::options::Fps();
        bool unlocked = fps > 30;
        // Tests: SH_FPS_NO_STEP=1 keeps the game's own time step; SH_FPS_NO_PRESENT=1
        // leaves the presenter on every second vblank.
        static const bool noStep = std::getenv("SH_FPS_NO_STEP") != nullptr;
        static const bool noPresent = std::getenv("SH_FPS_NO_PRESENT") != nullptr;
        float step = unlocked && !noStep ? (s_realStep > 0.0f ? s_realStep : 1.0f / float(fps)) : kOwnStep;
        float longest = unlocked && !noStep ? step : kOwnLongest;
        std::lock_guard lock(s_lock);
        StF(kStep, step);
        StF(kLongestStep, longest);
        for (uint32_t t : s_timers)
        {
            StF(t + 0x0, step);
            StF(t + 0x4, longest);
            StF(t + 0xC, step);
        }
        if (s_presenter)
            sh::HostPtr(s_presenter + 0xCA)[0] = unlocked && !noPresent ? s_presenterArg : 0;
        if (s_logged != fps)
        {
            s_logged = fps;
            sh::Log("Frame rate: %d FPS (time step %.5f s, %zu timers, presenter %08X%s)", fps, step, s_timers.size(),
                    s_presenter, unlocked ? ", presents every vblank" : ", the game's own");
        }
    }
}

namespace sh::game
{
    // Once per presented frame (kernel/gpu.cpp): the real frame time becomes the step.
    void OnFramePresented()
    {
        using clock = std::chrono::steady_clock;
        static clock::time_point last;
        static const bool fixedStep = std::getenv("SH_FPS_FIXED_STEP") != nullptr;
        static uint32_t frames = 0;
        clock::time_point now = clock::now();
        double dt = last == clock::time_point() ? 0.0 : std::chrono::duration<double>(now - last).count();
        last = now;
        int fps = sh::options::Fps();
        if (fixedStep || fps <= 30 || dt <= 0.0)
        {
            s_realStep = 0.0f;
            return;
        }
        float d = std::clamp(float(dt), 1.0f / 360.0f, kOwnStep);
        float prev = s_realStep > 0.0f ? s_realStep : 1.0f / float(fps);
        float step = prev + (d - prev) * 0.3f;   // smoothed
        {
            std::lock_guard lock(s_lock);
            s_realStep = step;
            StF(kStep, step);
            StF(kLongestStep, step);
            for (uint32_t t : s_timers)
            {
                StF(t + 0x0, step);
                StF(t + 0x4, step);
                StF(t + 0xC, step);
            }
        }
        if (++frames % 1800 == 0)
            sh::Log("Frame rate: real step %.5f s (%.0f FPS, target %d)", step, 1.0 / step, fps);
    }
}

// Frame timer setup: remember the structure so a frame-rate change can rewrite it.
extern "C" void __imp__sub_82796000(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82796000)
{
    uint32_t timer = ctx.r3.u32;
    __imp__sub_82796000(ctx, base);
    {
        std::lock_guard lock(s_lock);
        s_timers.push_back(timer);
    }
    sh::game::ApplyFrameRate();
}

// Presenter constructor: remember the object and the argument the 60 FPS patch stores.
extern "C" void __imp__sub_8247A368(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8247A368)
{
    uint32_t object = ctx.r3.u32;
    uint8_t arg = uint8_t(ctx.r7.u32);
    __imp__sub_8247A368(ctx, base);
    {
        std::lock_guard lock(s_lock);
        s_presenter = object;
        s_presenterArg = arg;
    }
    sh::Log("Presenter at %08X (present flag %u)", object, arg);
    sh::game::ApplyFrameRate();
}
#endif
