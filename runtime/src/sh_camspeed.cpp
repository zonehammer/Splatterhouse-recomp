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
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

namespace
{
    constexpr uint32_t kYawRemapReturn = 0x82E83C1C;     // remap of right stick X
    constexpr uint32_t kPitchRemapReturn = 0x82E83E34;   // remap of right stick Y
}

extern "C" void __imp__sub_828F6710(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_828F6710)
{
    uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_828F6710(ctx, base);
    int percent;
    if (lr == kYawRemapReturn)
        percent = sh::options::CameraSpeed();
    else if (lr == kPitchRemapReturn)
        percent = sh::options::CameraSpeedVertical();
    else
        return;
    if (percent == 100 || ctx.f1.f64 == 0.0)
        return;
    static int s_logged = 0;
    if (s_logged < 4)
    {
        s_logged++;
        sh::Log("Camera speed: %s %.3f x%d%%", lr == kYawRemapReturn ? "horizontal" : "vertical", ctx.f1.f64, percent);
    }
    ctx.f1.f64 = double(float(ctx.f1.f64 * percent / 100.0));
}
#endif
