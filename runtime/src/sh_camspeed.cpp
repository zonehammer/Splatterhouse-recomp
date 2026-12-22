// Splatterhouse: right stick camera speed, EXPERIMENTAL (camera_speed for
// horizontal, 50-600 percent; camera_speed_vertical, 25-200 percent).
//
// The gameplay camera (sub_82E839F8, the only right stick reader in game, found
// with a diagnostic run) reads the stick (sub_8277EB10, +-100) and remaps each
// axis to -1..1 through the dead-zone remap sub_828F6710, which caps it at full
// tilt, so scaling the stick itself can't go faster. Each axis's result of that
// remap is scaled instead, for the camera's two calls only (by return address):
// X then drives yaw at value x frame step x a constant, Y the pitch with "User
// Pitch Speed" (+836), with no further cap. A factor above zero never inverts.
// 100% = as the game has it (nothing changed).
//
// Frame rate: the camera turns its yaw by value x step x constant per update
// and then applies that times the step again (+972 -> +992), so the step counts
// twice and at N FPS left/right turning ran at 30/N of the console's speed. The
// horizontal value is multiplied by (1/30) / step to cancel that, whatever the
// preset (testers: "slower at 40, worse at 60, a crawl at 120").
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <cstring>

namespace
{
    constexpr uint32_t kYawRemapReturn = 0x82E83C1C;     // remap of right stick X
    constexpr uint32_t kPitchRemapReturn = 0x82E83E34;   // remap of right stick Y
    constexpr uint32_t kStep = 0x82F8FF5C;               // the game's frame step (sh_fps.cpp)

    // 1 at 30 FPS, 2 at 60, 4 at 120 ...
    double FrameRateFactor(uint8_t* base)
    {
        uint32_t u = PPC_LOAD_U32(kStep);
        float step;
        std::memcpy(&step, &u, 4);
        if (!(step > 0.001f && step < 0.05f))
            return 1.0;
        return (1.0 / 30.0) / double(step);
    }
}

extern "C" void __imp__sub_828F6710(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_828F6710)
{
    uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_828F6710(ctx, base);
    double k;
    if (lr == kYawRemapReturn)
        k = sh::options::CameraSpeed() / 100.0 * FrameRateFactor(base);
    else if (lr == kPitchRemapReturn)
        k = sh::options::CameraSpeedVertical() / 100.0;
    else
        return;
    if (k == 1.0 || ctx.f1.f64 == 0.0)
        return;
    static int s_logged = 0;
    if (s_logged < 4)
    {
        s_logged++;
        sh::Log("Camera speed: %s %.3f x%.2f", lr == kYawRemapReturn ? "horizontal" : "vertical", ctx.f1.f64, k);
    }
    ctx.f1.f64 = double(float(ctx.f1.f64 * k));
}
#endif
