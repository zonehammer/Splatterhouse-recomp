// Splatterhouse: God mode (god_mode option; launcher Cheats, F1 > Cheats).
//
// The disc has no cheat menu or cheat settings, but the game's own damage code
// already has a "take no damage" switch: Player::ApplyPendingDamage
// (sub_82ED3F40, Rick's pending damage, called only from the Player class)
// looks up the condition Cond_TakeNoDamage (condition 191; sub_82751D60(191)
// gives its entry in the condition table) and asks the player's condition set
// (this + 980) whether it is on (sub_8275D6E8(set, entry)). When it is, the
// game drops the pending damage and returns ("Player::ApplyPendingDamage() -
// Ignore because 'Cond_TakeNoDamage'").
//
// With God mode on, that one question - asked from inside ApplyPendingDamage,
// for condition 191 - is answered yes. Every other condition check, and every
// other character's damage, is left alone.
#include "game.h"

#if GAME_SH
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <atomic>

namespace
{
    constexpr uint32_t kConditionTable = 0x831F70D8;   // lis -31969 / lwz 28888 in sub_82751D60
    constexpr uint32_t kTakeNoDamage = 191;            // Cond_TakeNoDamage's index
    thread_local bool t_inApplyDamage = false;

    uint32_t ConditionEntry(uint8_t* base, uint32_t index)
    {
        uint32_t table = PPC_LOAD_U32(kConditionTable);
        if (!table)
            return 0;
        return PPC_LOAD_U32(table + 8) + index * 4;
    }
}

extern "C" void __imp__sub_82ED3F40(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82ED3F40)
{
    static std::atomic<bool> s_seen{ false };
    if (!s_seen.exchange(true))
        sh::Log("Cheats: Rick's damage code ran (player %08X), God mode %s", ctx.r3.u32,
                sh::options::GodMode() ? "on" : "off");
    bool was = t_inApplyDamage;
    t_inApplyDamage = sh::options::GodMode();
    __imp__sub_82ED3F40(ctx, base);
    t_inApplyDamage = was;
}

extern "C" void __imp__sub_8275D6E8(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8275D6E8)
{
    if (t_inApplyDamage && ctx.r4.u32 && ctx.r4.u32 == ConditionEntry(base, kTakeNoDamage))
    {
        static std::atomic<bool> s_logged{ false };
        if (!s_logged.exchange(true))
            sh::Log("Cheats: God mode - damage to Rick ignored (Cond_TakeNoDamage)");
        ctx.r3.u64 = 1;
        return;
    }
    __imp__sub_8275D6E8(ctx, base);
}
#endif
