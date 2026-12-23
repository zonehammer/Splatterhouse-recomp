// Splatterhouse: the mask screen shows every mask's own picture.
//
// The screen (data\swf\sh_menu_01\mask_tattoo.gfx) has a picture holder for each
// mask, and one frame per mask that shows its holder and hides the one before.
// Frame 8 forgets to hide the 6th, and frames 10 and 11 mix up the 9th. The 6th lies
// on top, so it covers every mask after it. The original game never had that many.
// The movie also fills only 13 of its 20 holders, and would wait forever for a 14th.
//
// The game gets a corrected copy of the player's own file, kept beside the saves; the
// extracted disc stays as it is. The game reads the copy unpacked, as it does DLC.
//
// Masks missing until the screen is opened again: before the DLC, the game reads the list of
// its own extra mask (unlockablemasks\xbox360\x360_exclusive_mask.xml, sub_8279E028)
// into a block of exactly its size, and parses it as text without an end. With
// leftovers of other data behind it, that fails; with nothing listed it then gives up
// on the DLC too (sub_8291C5E8). The DLC's own lists get a byte more and a 0
// (sub_8291BB98), so this one does now too.
#include "game.h"

#if GAME_SH
#include "../../launcher/maskfile.h"
#include "log.h"
#include "ppc_context.h"

#include <algorithm>
#include <mutex>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    using sh::mask::Bytes;

    uint32_t Le32(const Bytes& d, size_t at)
    {
        return d[at] | d[at + 1] << 8 | d[at + 2] << 16 | uint32_t(d[at + 3]) << 24;
    }

    void Grow(Bytes& d, size_t at, size_t by)
    {
        const uint32_t v = Le32(d, at) + uint32_t(by);
        for (int i = 0; i < 4; i++)
            d[at + i] = uint8_t(v >> (8 * i));
    }

    // Finds the tag in [at, end) that holds `inside`: where its 32-bit length is, 0 if
    // it has none. `body` becomes the start of its content.
    size_t LongTagAround(const Bytes& d, size_t at, size_t end, size_t inside, size_t& body)
    {
        while (at + 6 <= end)
        {
            const uint32_t head = d[at] | d[at + 1] << 8;
            const bool isLong = (head & 63) == 63;
            const size_t start = at + (isLong ? 6 : 2), size = isLong ? Le32(d, at + 2) : head & 63;
            if (size > end - start)
                return 0;
            if (inside >= start && inside < start + size)
            {
                body = start;
                return isLong ? at + 2 : 0;
            }
            at = start + size;
        }
        return 0;
    }

    // The one place `what` occurs, or npos.
    size_t Only(const Bytes& d, const Bytes& what)
    {
        auto it = std::search(d.begin(), d.end(), what.begin(), what.end());
        if (it == d.end() || std::search(it + 1, d.end(), what.begin(), what.end()) != d.end())
            return std::string::npos;
        return size_t(it - d.begin());
    }

    void Replace(Bytes& d, size_t at, size_t length, const Bytes& with)
    {
        d.erase(d.begin() + at, d.begin() + at + length);
        d.insert(d.begin() + at, with.begin(), with.end());
    }

    bool CorrectMovie(Bytes& d)
    {
        // Frames 8 to 11. "84 06 09 <depth> 00 04" shows a holder, "89 06 .. 00" hides it, "40 00" ends a frame.
        const Bytes frames = { 0x40, 0, 0x84, 6, 9, 0x1B, 0, 4,
                               0x40, 0, 0x84, 6, 9, 0x19, 0, 4, 0x89, 6, 9, 0x1B, 0, 0x69, 0, 0x40, 0x10, 0, 0,
                               0x40, 0, 0x89, 6, 9, 0x19, 0, 0x69, 0, 0x40, 0x10, 0, 0,
                               0x40, 0, 0x84, 6, 9, 0x15, 0, 4, 0x84, 6, 9, 0x17, 0, 4 };
        const Bytes corrected = { 0x40, 0, 0x84, 6, 9, 0x1B, 0, 4, 0x89, 6, 9, 0x1D, 0, 0x69, 0, 0x40, 0x10, 0, 0,
                                  0x40, 0, 0x84, 6, 9, 0x19, 0, 4, 0x89, 6, 9, 0x1B, 0, 0x69, 0, 0x40, 0x10, 0, 0,
                                  0x40, 0, 0x84, 6, 9, 0x17, 0, 4, 0x89, 6, 9, 0x19, 0, 0x69, 0, 0x40, 0x10, 0, 0,
                                  0x40, 0, 0x84, 6, 9, 0x15, 0, 4, 0x89, 6, 9, 0x17, 0, 0x69, 0, 0x40, 0x10, 0, 0 };
        // The script: DLC_MC = [{mc:dlc1_mc}, ... {mc:dlc13_mc}], pushed last to first, then the count.
        const Bytes list = { 0x96, 6, 0, 8, 0, 8, 1, 8, 0x1C, 0x1C, 0x96, 5, 0, 7, 1, 0, 0, 0, 0x43 };
        const Bytes count = { 0x96, 7, 0, 7, 13, 0, 0, 0, 8, 0x29, 0x40, 0x3C };

        const size_t framesAt = Only(d, frames), listAt = Only(d, list), countAt = Only(d, count);
        if (d.size() < 32 || d[0] != 'G' || d[1] != 'F' || d[2] != 'X' || Le32(d, 4) != d.size() ||
            framesAt == std::string::npos || listAt == std::string::npos || countAt == std::string::npos ||
            !(listAt < countAt && countAt < framesAt))
            return false;

        const size_t firstTag = 8 + (5 + (d[8] >> 3) * 4 + 7) / 8 + 4;
        size_t sprite = 0, script = 0;
        const size_t spriteLength = LongTagAround(d, firstTag, d.size(), framesAt, sprite);
        if (!spriteLength || listAt < sprite)
            return false;
        const size_t scriptLength = LongTagAround(d, sprite + 4, sprite + Le32(d, spriteLength), listAt, script);
        if (!scriptLength || countAt >= script + Le32(d, scriptLength))
            return false;

        Bytes all = { 0x96, 2, 0, 8, 0 };                               // push 'DLC_MC'
        for (int n = 20; n > 13; n--)
        {
            const std::string holder = "dlc" + std::to_string(n) + "_mc";
            all.insert(all.end(), { 0x96, 12, 0, 8, 1, 0 });            // push 'mc', '<holder>'
            all.insert(all.end(), holder.begin(), holder.end());
            all.insert(all.end(), { 0, 0x1C, 0x96, 5, 0, 7, 1, 0, 0, 0, 0x43 });
        }
        all.insert(all.end(), { 0x96, 4, 0, 8, 1, 8, 0x1C });
        all.insert(all.end(), list.begin() + 9, list.end());

        // Back to front, so the places found stay right.
        Replace(d, framesAt, frames.size(), corrected);
        d[countAt + 4] = 20;
        Replace(d, listAt, list.size(), all);
        const size_t scriptGrew = all.size() - list.size(), grew = scriptGrew + corrected.size() - frames.size();
        Grow(d, scriptLength, scriptGrew);
        Grow(d, spriteLength, grew);
        Grow(d, 4, grew);
        return true;
    }
}

namespace sh::maskmenu
{
    // The file to open for `host`: the corrected copy for the mask screen, else `host`.
    fs::path Substitute(const fs::path& host, const fs::path& hddDir)
    {
        std::string name = host.filename().string();
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(tolower(c)); });
        if (name != "mask_tattoo.gfx")
            return host;

        static std::once_flag once;
        static fs::path copy;
        std::call_once(once, [&] {
            Bytes movie = mask::ReadFile(host);
            if (mask::IsPacked(movie))
            {
                const Bytes packed = std::move(movie);
                movie.clear();
                if (!mask::Unpack(packed, movie))
                    movie.clear();
            }
            std::error_code ec;
            const fs::path to = hddDir / "menu" / "mask_tattoo.gfx";
            fs::create_directories(to.parent_path(), ec);
            if (movie.empty() || !CorrectMovie(movie))
                Log("Mask screen: this version of mask_tattoo.gfx isn't known, left as it is");
            else if (!mask::WriteFile(to, movie.data(), movie.size()))
                Log("Mask screen: can't write the corrected copy, left as it is");
            else
            {
                copy = to;
                Log("Mask screen: using a corrected copy, so each mask shows its own picture");
            }
        });
        return copy.empty() ? host : copy;
    }
}

// void* Allocate(size)
extern "C" void __imp__sub_822A47D8(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_822A47D8)
{
    constexpr uint32_t kMaskListReturn = 0x8279E0E0;   // the call in sub_8279E028
    if (uint32_t(ctx.lr) != kMaskListReturn)
        return __imp__sub_822A47D8(ctx, base);
    const uint32_t size = ctx.r3.u32;
    ctx.r3.u64 = size + 1;
    __imp__sub_822A47D8(ctx, base);
    if (ctx.r3.u32)
        PPC_STORE_U8(ctx.r3.u32 + size, 0);
}
#endif
