// Splatterhouse: right stick camera speed (camera_speed option, 50-600 percent).
//
// How the stick turns the camera (traced in the recompiled code, 2026-12-11):
//  - The gameplay camera (ThirdPersonView, "Glo_BRThirdCam_StrafeCamera") turns
//    in sub_82E80C50 (yaw) and sub_82E81E48 (pitch), both methods of the camera
//    (r3). Yaw: rate = ramp (+1068, 1 -> 2 over 2 s at full tilt) x "Rot Speed
//    Modifier" (+884, 2.0) x stick; yaw += rate degrees per update. Pitch moves a
//    Z offset by stick x +884 x "Pitch Speed Above/Below Horizon" x 1/30. There is
//    no clamp on the rate: the slowness is the small 2.0 modifier (60 deg/s).
//  - The boss/sphere camera (SphereCam) turns in sub_82E84C98 with "User Yaw
//    Speed" +816, "Max User Yaw Speed" +820 and "User Pitch Speed" +836.
// Hooking those didn't work in game (never called), so the stick value they
// read is scaled instead (below).
//
// 100% = the speed you had before (the camera turns per frame, so it is
// already faster above 30 FPS; SH_CAMSPEED_FPS_FIX=1 makes 100% the console's
// speed at any frame rate instead).
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <mutex>
#include <cstdlib>
#include <cstring>

namespace
{
    constexpr uint32_t kStep = 0x82F8FF5C;   // the game's frame step (1/30 s, 1/fps with sh_fps.cpp)

    float LoadF(uint8_t* base, uint32_t a)
    {
        uint32_t u = PPC_LOAD_U32(a);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }

    bool PerFrame()
    {
        static bool on = [] {
            const char* e = std::getenv("SH_CAMSPEED_FPS_FIX");
            return !(e && *e == '1');
        }();
        return on;
    }

    // The user's factor; with frame-step correction for the per-update cameras.
    float Factor(uint8_t* base, bool perUpdate)
    {
        float k = sh::options::CameraSpeed() / 100.0f;
        if (perUpdate && !PerFrame())
        {
            float step = LoadF(base, kStep);
            if (step > 0.001f && step < 0.1f)
                k *= step * 30.0f;
        }
        return k;
    }

}

// The camera code reads the right stick through the game's input getter
// sub_8277EB10(input r3, pad r4, base r5, sub r6, minAbs r7): an int, +-100, 0
// inside the dead zone; base 2 = the right stick (sub 0 = X, 1 = Y). The cameras
// turn by value x 0.01 x their speed with no clamp, so scaling the value scales
// the turn speed. (The speed-field hooks above never ran in game: the cameras'
// update functions aren't reached that way, so this is the one used.)
namespace
{
    // Diagnostic: which game code reads the right stick, and how often it moves.
    // Each reader is the return address of its call (ctx.lr). Logged every 3 s
    // for readers that saw the stick moved since the last report.
    struct Reader
    {
        uint32_t lr = 0, axis = 0;
        uint32_t reads = 0, moving = 0, reported = 0;
        int32_t maxAbs = 0;
    };
    std::mutex s_readersLock;
    Reader s_readers[48];
    int s_readerCount = 0;
    std::chrono::steady_clock::time_point s_lastReport;

    void NoteReader(uint32_t lr, uint32_t axis, int32_t v)
    {
        std::lock_guard lock(s_readersLock);
        Reader* r = nullptr;
        for (int i = 0; i < s_readerCount; i++)
            if (s_readers[i].lr == lr && s_readers[i].axis == axis)
                r = &s_readers[i];
        if (!r)
        {
            if (s_readerCount >= int(std::size(s_readers)))
                return;
            r = &s_readers[s_readerCount++];
            r->lr = lr;
            r->axis = axis;
            sh::Log("Camera diag: new right stick reader %08X axis %c", lr, axis ? 'Y' : 'X');
        }
        r->reads++;
        if (v != 0)
        {
            r->moving++;
            r->maxAbs = std::max(r->maxAbs, v < 0 ? -v : v);
        }
        auto now = std::chrono::steady_clock::now();
        if (now - s_lastReport < std::chrono::seconds(3))
            return;
        s_lastReport = now;
        for (int i = 0; i < s_readerCount; i++)
        {
            Reader& x = s_readers[i];
            if (x.moving == x.reported)
                continue;
            sh::Log("Camera diag: reader %08X axis %c: %u reads, %u moving (+%u), max %d", x.lr, x.axis ? 'Y' : 'X',
                    x.reads, x.moving, x.moving - x.reported, x.maxAbs);
            x.reported = x.moving;
        }
    }
}

// The camera code reads the right stick through the game's input getter
// sub_8277EB10(input r3, pad r4, base r5, sub r6, minAbs r7): an int, +-100, 0
// inside the dead zone; base 2 = the right stick (sub 0 = X, 1 = Y).
extern "C" void __imp__sub_8277EB10(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8277EB10)
{
    uint32_t group = ctx.r5.u32, axis = ctx.r6.u32, lr = uint32_t(ctx.lr);
    __imp__sub_8277EB10(ctx, base);
    if (group != 2 || axis > 1)
        return;
    int32_t v = int32_t(ctx.r3.u32);
    NoteReader(lr, axis, v);
}

// The gameplay camera (sub_82E839F8, the only right stick reader in game, per
// the diagnostic run) turns the stick X value into -1..1 through the dead-zone
// remap sub_828F6710, which caps it at full tilt: scaling the stick before that
// did nothing. So the horizontal speed is applied to the remap's result, for
// that one call only (return address 82E83C1C); the yaw rate is
// value x frame step x a constant after it, with no further cap.
extern "C" void __imp__sub_828F6710(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_828F6710)
{
    uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_828F6710(ctx, base);
    if (lr != 0x82E83C1Cu)
        return;
    float k = Factor(base, true);
    static int s_logged = 0;
    if (ctx.f1.f64 != 0.0 && s_logged < 4)
    {
        s_logged++;
        sh::Log("Camera speed: horizontal %.3f x%.2f", ctx.f1.f64, k);
    }
    if (k != 1.0f)
        ctx.f1.f64 = double(float(ctx.f1.f64 * k));
}
#endif
