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
// The step follows the real frame rate (OnFramePresented), not just 1/fps: the
// emulated game often can't hold a high target (45-70 FPS in play at 120), and
// a fixed 1/fps step then ran the whole game in slow motion. It is snapped to
// a few fixed rates and changed rarely: a step rewritten every frame broke the
// red splatterkill glow. SH_FPS_FIXED_STEP=1: always 1/fps.
#include "game.h"

#if GAME_SH
#include "gpu/renderer.h"
#include "kernel/kernel.h"
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <chrono>
#include <cmath>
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

namespace sh { bool MoviePlaying(); }   // kernel/fs.cpp: a movie file is open

namespace sh::game
{
    // Once per presented frame (kernel/gpu.cpp). The step follows the real frame
    // rate, but only as one of a few fixed values (the target, then 120/90/60/45/30
    // below it), and it changes only after the rate has sat near a new one for a
    // second (a tenth of one when the game would otherwise run in fast forward).
    // Writing a slightly different step every frame (PR 15) stopped the enemies'
    // red splatterkill glow; a steady 1/fps step keeps it.
    void OnFramePresented()
    {
        using clock = std::chrono::steady_clock;
        static clock::time_point windowStart, last;
        static uint32_t windowFrames = 0, pending = 0, pendingCount = 0;
        static const bool fixedStep = std::getenv("SH_FPS_FIXED_STEP") != nullptr;
        clock::time_point now = clock::now();
        int fps = sh::options::Fps();
        if (fixedStep || fps <= 30)
        {
            if (s_realStep != 0.0f)
            {
                s_realStep = 0.0f;
                ApplyFrameRate();
            }
            windowFrames = 0;
            windowStart = clock::time_point();
            return;
        }
        // Levels load behind a 30 FPS movie, and play starts the moment it closes:
        // go straight back to the step play last had. Measuring that took a second
        // or so, and the game ran in fast forward until then.
        static bool inMovie = false;
        static float playStep = 0.0f, heldStep = 0.0f;   // 0: the target, like s_realStep
        static clock::time_point heldSince;
        bool movie = sh::MoviePlaying();
        if (movie != inMovie)
        {
            inMovie = movie;
            if (!movie && s_realStep != playStep)
            {
                s_realStep = playStep;
                ApplyFrameRate();
                sh::Log("Frame rate: movie closed, step now 1/%.0f s", playStep > 0.0f ? 1.0f / playStep : float(fps));
            }
            pendingCount = 0;
            heldSince = windowStart = last = now;
            windowFrames = 0;
            return;
        }
        // Play's own step is one that held for 3 s outside movies (not the 1/30 of a
        // short load between two movies).
        if (movie || s_realStep != heldStep)
        {
            heldStep = s_realStep;
            heldSince = now;
        }
        else if (now - heldSince > std::chrono::seconds(3))
            playStep = heldStep;
        // A frame over 100 ms is a load or a hitch, not a frame rate: start again.
        bool stall = std::chrono::duration<double>(now - last).count() > 0.1;
        last = now;
        if (windowStart == clock::time_point() || stall)
        {
            windowStart = now;
            windowFrames = 0;
            return;
        }
        windowFrames++;
        double span = std::chrono::duration<double>(now - windowStart).count();
        uint32_t current = s_realStep > 0.0f ? uint32_t(1.0f / s_realStep + 0.5f) : uint32_t(fps);
        // Frames coming much faster than the step (play has just started after a
        // 30 FPS loading video) run the game in fast forward: don't wait for the full
        // second then, a tenth of one is enough.
        bool tooFast = span >= 0.1 && windowFrames / span > current * 1.6;
        if (span < 0.5 && !tooFast)
            return;
        double measured = windowFrames / span;
        windowStart = now;
        windowFrames = 0;

        // Nearest allowed rate.
        static const uint32_t kRates[] = { 120, 90, 60, 45, 30 };
        uint32_t best = uint32_t(fps);
        double bestDiff = std::abs(measured - double(fps));
        for (uint32_t r : kRates)
            if (r < uint32_t(fps) && std::abs(measured - double(r)) < bestDiff)
            {
                best = r;
                bestDiff = std::abs(measured - double(r));
            }
        if (best == current)
        {
            pendingCount = 0;
            return;
        }
        if (best != pending)
        {
            pending = best;
            pendingCount = 0;
        }
        if (++pendingCount < 2 && !tooFast)   // two half-second windows in a row
            return;
        pendingCount = 0;
        s_realStep = best == uint32_t(fps) ? 0.0f : 1.0f / float(best);
        ApplyFrameRate();
        sh::Log("Frame rate: step now 1/%u s (measured %.0f FPS, target %d)", best, measured, fps);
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
