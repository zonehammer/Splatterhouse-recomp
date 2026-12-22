// Splatterhouse: all five European languages, whatever the console region.
//
// The game picks its text file (data\localization\<language>.xml) in sub_827B65E0:
// the console's language must be in the list of the console's region (table at
// 0x82F90128, region index from sub_82EF2E00, which reads XGetGameRegion), else
// it takes English. Only Europe's list has German and Italian; the one our
// region free answer (0xFFFF) falls into is English, French, Spanish.
// That one check gets Europe's list here. XGetGameRegion stays as it is, so the
// region's other user (sub_828257B0, "NA" / "JPN" / "EU") doesn't change.
#include "game.h"

#if GAME_SH
#include "log.h"
#include "ppc_context.h"

namespace
{
    constexpr uint32_t kLanguageCheckReturn = 0x827B6610;   // the call in sub_827B65E0
    constexpr uint32_t kRegionEurope = 2;                   // English, French, Italian, German, Spanish
}

// bool GetRegionIndex(uint32_t* index)
extern "C" void __imp__sub_82EF2E00(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82EF2E00)
{
    uint32_t lr = uint32_t(ctx.lr), index = ctx.r3.u32;
    __imp__sub_82EF2E00(ctx, base);
    if (lr != kLanguageCheckReturn)
        return;
    PPC_STORE_U32(index, kRegionEurope);
    static bool s_logged = false;
    if (!s_logged)
    {
        s_logged = true;
        sh::Log("Language: using the European list (English, French, Italian, German, Spanish)");
    }
}
#endif
