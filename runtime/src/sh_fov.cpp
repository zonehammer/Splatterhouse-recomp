// Splatterhouse: field of view (field_of_view option, 50-250 percent of the game's own).
//
// The game's cameras are Gamebryo NiCameras: the view frustum (left, right, top,
// bottom as tangents at distance 1, near, far, ortho) is at camera + 288. Each
// frame the cull pass takes the camera (sub_82345560 / sub_827F1D78, r4 = the
// camera; they copy the frustum with sub_823454A8 - found with Ctrl+F7,
// projscan.txt, 2026-12-11), and the renderer draws with the same camera
// afterwards. So just before the cull, the frustum's angles are scaled: culling
// and drawing agree. The game may or may not rewrite the frustum each frame, so
// the value written is remembered and, while it's still there, the game's own
// is used again as the base (no scaling twice). Only wide perspective cameras
// (the gameplay camera, 16:9 or wider) are touched; square shadow cameras and
// render-to-texture ones stay as they are.
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
    struct Seen
    {
        float own[4];       // the game's left, right, top, bottom
        float written[4];   // what we left there
    };
    std::mutex s_lock;
    std::unordered_map<uint32_t, Seen> s_cameras;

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

    void ScaleFrustum(uint8_t* base, uint32_t camera)
    {
        if (camera < 0x10000 || camera >= 0xF0000000u)
            return;
        uint32_t f = camera + 288;
        float cur[4];
        for (int i = 0; i < 4; i++)
            cur[i] = LoadF(base, f + i * 4);
        bool ortho = PPC_LOAD_U8(f + 24) != 0;
        std::lock_guard lock(s_lock);
        auto it = s_cameras.find(camera);
        bool ours = it != s_cameras.end() && std::memcmp(cur, it->second.written, sizeof(cur)) == 0;
        const float* own = ours ? it->second.own : cur;
        // Perspective, symmetrical, wide (16:9 or wider) and sane.
        float l = own[0], r = own[1], t = own[2], b = own[3];
        if (ortho || !(r > 0 && t > 0) || l != -r || b != -t || r / t < 1.6f || r > 20 || t > 20)
            return;
        int pct = sh::options::CameraFov();
        float k = pct / 100.0f;
        float half = std::atan(t) * k;
        if (half > 1.48f)   // keep under 170 degrees
            half = 1.48f;
        float nt = std::tan(half), nr = r * (nt / t);
        float out[4] = { -nr, nr, nt, -nt };
        if (pct == 100)
            std::memcpy(out, own, sizeof(out));
        for (int i = 0; i < 4; i++)
            StoreF(base, f + i * 4, out[i]);
        Seen& s = s_cameras[camera];
        if (!ours)
            std::memcpy(s.own, cur, sizeof(cur));
        std::memcpy(s.written, out, sizeof(out));
        static int s_logged = 0;
        if (!ours && s_logged < 8)
        {
            s_logged++;
            sh::Log("FOV: camera %08X, the game's %.1f x %.1f degrees -> %d%%", camera, 2 * std::atan(r) * 57.2958f,
                    2 * std::atan(t) * 57.2958f, pct);
        }
        if (s_cameras.size() > 256)
            s_cameras.clear();
    }
}

extern "C" void __imp__sub_82345560(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82345560)
{
    ScaleFrustum(base, ctx.r4.u32);
    __imp__sub_82345560(ctx, base);
}

extern "C" void __imp__sub_827F1D78(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_827F1D78)
{
    ScaleFrustum(base, ctx.r4.u32);
    __imp__sub_827F1D78(ctx, base);
}
#endif
