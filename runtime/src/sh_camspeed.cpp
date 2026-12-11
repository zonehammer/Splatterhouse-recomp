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
// So around each of those calls the speed fields are scaled and then put back
// (the game's own values stay in the object; nothing is scaled twice).
//
// The gameplay camera turns per update, not per second, and the game updates
// once per frame: above 30 FPS it turned faster than on the console. The scale
// includes 30 x the frame step, so 100% is the console's speed at any frame rate
// (SH_CAMSPEED_PER_FRAME=1 keeps the old per-frame behaviour).
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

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

    void StoreF(uint8_t* base, uint32_t a, float f)
    {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        PPC_STORE_U32(a, u);
    }

    bool PerFrame()
    {
        static bool on = [] {
            const char* e = std::getenv("SH_CAMSPEED_PER_FRAME");
            return e && *e == '1';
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

    bool Sane(float v) { return v >= 0.0f && v < 1000.0f; }

    // Scales the floats at obj + offsets around a call, then restores them.
    template <size_t N, typename Call>
    void Scaled(uint8_t* base, uint32_t obj, const uint32_t (&offsets)[N], float k, const char* what, Call call)
    {
        float own[N];
        bool ok = obj >= 0x10000 && obj < 0xF0000000u && k != 1.0f;
        for (size_t i = 0; ok && i < N; i++)
        {
            own[i] = LoadF(base, obj + offsets[i]);
            ok = Sane(own[i]);
        }
        static int s_logged = 0;
        if (s_logged < 6)
        {
            s_logged++;
            sh::Log("Camera speed: %s %08X, own %.3f, x%.2f%s", what, obj, LoadF(base, obj + offsets[0]), k,
                    ok ? "" : " (not touched)");
        }
        if (!ok)
        {
            call();
            return;
        }
        for (size_t i = 0; i < N; i++)
            StoreF(base, obj + offsets[i], own[i] * k);
        call();
        for (size_t i = 0; i < N; i++)
            StoreF(base, obj + offsets[i], own[i]);
    }
}

// Gameplay camera yaw.
extern "C" void __imp__sub_82E80C50(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82E80C50)
{
    static const uint32_t kOff[] = { 884 };
    Scaled(base, ctx.r3.u32, kOff, Factor(base, true), "yaw", [&] { __imp__sub_82E80C50(ctx, base); });
}

// Gameplay camera pitch (uses a fixed 1/30 per update too).
extern "C" void __imp__sub_82E81E48(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82E81E48)
{
    static const uint32_t kOff[] = { 884 };
    Scaled(base, ctx.r3.u32, kOff, Factor(base, true), "pitch", [&] { __imp__sub_82E81E48(ctx, base); });
}

// Sphere (boss) camera: its speeds are per second already.
extern "C" void __imp__sub_82E84C98(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82E84C98)
{
    static const uint32_t kOff[] = { 816, 820, 836 };
    Scaled(base, ctx.r3.u32, kOff, Factor(base, false), "sphere", [&] { __imp__sub_82E84C98(ctx, base); });
}
#endif
