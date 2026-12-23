// Rick's own colours: skin, jeans and shoes, and paint on them. The launcher's Rick page
// (maskmaker.h) saves them in <hdd>\rick\rick.paint; the game then gets copies of Rick's
// models with them in (runtime/src/sh_rick.cpp). The disc's files are never changed.
//
// Rick is in several files: his model, his torn off arm, the pieces he bursts into, and the
// head that comes with each mask. All name their textures alike (rick_body_base.dds ..), so
// a texture is known by its name. They are DXT1; a copy keeps each texture's kind, size and
// place in the file, and only the blocks that differ are written.
#pragma once

#include "maskpaint.h"

#include <cctype>

namespace sh::rick
{
    namespace fs = std::filesystem;
    using mask::Bytes;
    using mask::Look;
    using mask::Picture;

    enum Group { kSkin, kJeans, kShoes, kGroups };

    // The textures that can be painted on. white: how light each is at its lightest (mask::White
    // of what the model shows of it), so that every file gets the same colours.
    struct Known { const char* name; int w, h; Group group; float white; };
    inline constexpr Known kPainted[] = {
        { "rick_body_base", 2048, 1024, kSkin, 125 },
        { "rick_mask_base", 512, 512, kSkin, 108 },   // head and neck, with his first mask on it
        { "rick_lowerbody_base", 512, 512, kJeans, 84 },
        { "rick_globeshoes_base", 256, 256, kShoes, 217 },
    };
    inline constexpr int kSheets = int(std::size(kPainted));
    // Wounds and his Berserker shape: the skin in them takes the skin's colour.
    inline constexpr Known kWounds[] = {
        { "rick_damage_base", 0, 0, kSkin, 125 },
        { "rick_explosive_base", 0, 0, kSkin, 150 },
        { "bezerker_base", 0, 0, kSkin, 150 },
    };

    // "Rick_BODY_BASE.dds" as "rick_body_base"
    inline std::string Plain(std::string name)
    {
        name.erase(0, name.find_last_of("/\\") + 1);
        name.resize(std::min(name.size(), name.find_last_of('.')));
        for (char& c : name)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return name;
    }

    inline bool Inside(const float (*shape)[2], int n, float x, float y)
    {
        bool in = false;
        for (int i = 0, j = n - 1; i < n; j = i++)
            if ((shape[i][1] > y) != (shape[j][1] > y) && x < (shape[j][0] - shape[i][0]) * (y - shape[i][1]) / (shape[j][1] - shape[i][1]) + shape[i][0])
                in = !in;
        return in;
    }
    // Where the look goes on a texture (mask::Mix).
    inline Bytes Weight(const Known& known, const Picture& m)
    {
        const std::string name = known.name;
        if (known.group != kSkin)
            return {};
        // Skin by its colour: neither bone (yellower, paler) nor gore (redder, stronger).
        auto step = [](float a, float b, float v) { return std::clamp((v - a) / (b - a), 0.0f, 1.0f); };
        auto skin = [&](const uint8_t* p, bool gore) {
            const float hi = float(std::max({ p[0], p[1], p[2] })), lo = float(std::min({ p[0], p[1], p[2] })), range = hi - lo;
            if (hi < 12 || range < 1 || p[0] < hi)
                return 0.0f;
            const float hue = 60 * (float(p[1]) - float(p[2])) / range, full = range / hi;
            float w = step(0.16f, 0.24f, full) * (1 - step(27, 33, hue));
            if (gore)
                w *= (1 - step(0.56f, 0.68f, full)) * step(4, 10, hue) * step(0.2f, 0.34f, hi / 255);
            return w;
        };
        // His first mask, on the head's texture.
        static constexpr float kMask[][2] = { { .118f, .50f }, { .128f, .40f }, { .165f, .28f }, { .24f, .16f }, { .36f, .078f }, { .50f, .055f }, { .64f, .078f },
            { .76f, .16f }, { .835f, .28f }, { .872f, .40f }, { .875f, .50f }, { .868f, .62f }, { .83f, .72f }, { .808f, .81f }, { .73f, .85f }, { .62f, .873f },
            { .50f, .885f }, { .38f, .873f }, { .27f, .85f }, { .197f, .80f }, { .18f, .70f }, { .13f, .60f } };
        // The bone claws, on the body's.
        static constexpr float kClaw[][2] = { { .826f, -.01f }, { .864f, -.01f }, { .894f, .10f }, { .898f, .36f }, { .858f, .436f }, { .836f, .43f }, { .818f, .36f }, { .81f, .28f }, { .814f, .12f } };
        const bool head = name == "rick_mask_base", body = name == "rick_body_base";
        Bytes out(size_t(m.w) * m.h, 255);
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++)
            {
                const float u = (x + 0.5f) / m.w, v = (y + 0.5f) / m.h;
                float w = 1;
                if (head)
                {
                    // Its edge isn't quite the shape's: there the colour decides.
                    if (Inside(kMask, int(std::size(kMask)), 0.5f + (u - 0.5f) * 1.12f, 0.47f + (v - 0.47f) * 1.12f))
                        w = 0;
                    else if (Inside(kMask, int(std::size(kMask)), u, v))
                        w = skin(m.At(x, y), false);
                }
                else if (body)
                {
                    if (Inside(kClaw, int(std::size(kClaw)), u, v))
                        w = 0;                                  // the bone claws
                    else if (u > 0.40f && u < 0.60f && v > 0.16f && v < 0.41f)
                        w = skin(m.At(x, y), false);            // a small mask, unused
                }
                else
                    w = skin(m.At(x, y), true);
                out[size_t(y) * m.w + x] = uint8_t(w * 255);
            }
        return out;
    }

    // ---- What the player made: "SHRICK1", the looks, the paint of each texture ----
    inline fs::path PaintFile(const fs::path& hddDir) { return hddDir / "rick" / "rick.paint"; }
    struct Paint
    {
        std::array<Look, 3> looks;
        std::array<Picture, kSheets> paint;

        bool Load(const fs::path& file)
        {
            const Bytes b = mask::ReadFile(file);
            size_t want = 8 + 5 * kGroups, at = 8;
            for (const Known& k : kPainted)
                want += size_t(k.w) * k.h * 4;
            if (b.size() != want || std::memcmp(b.data(), "SHRICK1", 8))
                return false;
            for (int g = 0; g < kGroups; g++, at += 5)
                looks[size_t(g)] = { { b[at], b[at + 1], b[at + 2] }, std::min<int>(b[at + 3], 100), std::clamp<int>(b[at + 4], 30, 200) };
            for (int i = 0; i < kSheets; i++)
            {
                Picture& p = paint[size_t(i)] = Picture(kPainted[i].w, kPainted[i].h);
                std::memcpy(p.rgba.data(), &b[at], p.rgba.size());
                at += p.rgba.size();
            }
            return true;
        }
        bool Save(const fs::path& file) const
        {
            Bytes out{ 'S', 'H', 'R', 'I', 'C', 'K', '1', 0 };
            for (const Look& l : looks)
                out.insert(out.end(), { l.tint.r, l.tint.g, l.tint.b, uint8_t(l.strength), uint8_t(l.brightness) });
            for (const Picture& p : paint)
                out.insert(out.end(), p.rgba.begin(), p.rgba.end());
            return mask::WriteFile(file, out.data(), out.size());
        }
    };

    // ---- His models ----
    class Rick : public mask::Model
    {
    public:
        std::vector<mask::Sheet> sheets;

        // For the Rick page: his model as he stands, whole.
        bool LoadBody(Bytes data, std::string& error)
        {
            if (!Read(std::move(data), error))
                return false;
            error = "it isn't the model of Rick this version understands";
            parts.clear();
            sheets.assign(size_t(kSheets), {});
            // Without the pieces under the skin, the claws and the Berserker, which the game shows in their time.
            static const char* const kShown[] = { "brawlerDickies", "brawlerBelt", "L_leg", "R_leg", "globe_showes", "rick_neck", "rick_head_geo", "l_eye",
                                                  "r_eye", "torso_piece", "L_Arm_geo", "R_FlankDmgExt", "L_FlankDmgExt", "R_ShldrDmgExt" };
            for (uint32_t b = 0; b < m_blocks.size(); b++)
            {
                std::string texture;
                uint32_t pixels = 0;
                if (m_types[m_blocks[b].type] != "NiMesh")
                    continue;
                const uint32_t named = U32(m_blocks[b].at);
                const std::string name = named < m_strings.size() ? m_strings[named] : "";
                if (std::none_of(std::begin(kShown), std::end(kShown), [&](const char* k) { return name == k; }) || !Colours(b, texture, pixels))
                    continue;
                mask::Part part;
                if (!Shape(b, part))
                    continue;
                for (int i = 0; i < kSheets; i++)
                    if (Plain(texture) == kPainted[i].name)
                        part.sheet = i;
                if (part.sheet < 0)
                    part.skin = Decode(pixels);
                else if (mask::Sheet& s = sheets[size_t(part.sheet)]; !s.base)
                {
                    const Known& k = kPainted[part.sheet];
                    s.base = Decode(pixels);
                    if (s.base.w != k.w || s.base.h != k.h)
                        return false;
                    s.weight = Weight(k, s.base), s.white = k.white, s.look = k.group;
                }
                if (part.sheet >= 0 || part.skin)
                    parts.push_back(std::move(part));
            }
            for (const mask::Sheet& s : sheets)
                if (!s.base)
                    return false;
            error.clear();
            return true;
        }

        // A file of the game with the player's colours in: true if `out` holds a changed copy, unpacked.
        bool Repaint(Bytes data, const Paint& now, Bytes& out)
        {
            std::string error;
            if (!Read(std::move(data), error))
                return false;
            std::vector<uint32_t> done;
            for (const Block_& b : m_blocks)
            {
                if (m_types[b.type] != "NiSourceTexture" || b.size < 21)
                    continue;
                const uint32_t file = U32(b.at + 13), pixels = U32(b.at + 17);
                if (file >= m_strings.size() || (!Is(pixels, "NiPixelData") && !Is(pixels, kPersistent)) ||
                    std::find(done.begin(), done.end(), pixels) != done.end())
                    continue;
                const std::string name = Plain(m_strings[file]);
                for (int i = 0; i < kSheets; i++)
                    if (name == kPainted[i].name && Texture(pixels, kPainted[i], now.looks[size_t(kPainted[i].group)], &now.paint[size_t(i)]))
                        done.push_back(pixels);
                for (const Known& k : kWounds)
                    if (name == k.name && Texture(pixels, k, now.looks[size_t(k.group)], nullptr))
                        done.push_back(pixels);
            }
            if (done.empty())
                return false;
            out = std::move(m_data);
            return true;
        }

        // Where each size of a texture is, from its first pixel: block (0, 0), and how wide a row is in blocks.
        struct Level { int w, h; size_t at; uint32_t wide, x, y; };
        std::vector<Level> Levels(uint32_t block) const
        {
            const mask::Model::Block_& b = m_blocks[block];
            const bool persistent = m_types[b.type] == kPersistent;
            const size_t list = kFormat + (persistent ? 16 : 12);
            const uint32_t mips = std::min(U32(b.at + 63), 12u);
            std::vector<Level> all;
            size_t at = 0;
            for (uint32_t i = 0; i < mips; i++)
            {
                Level l{ int(U32(b.at + list + 12 * i)), int(U32(b.at + list + 12 * i + 4)), U32(b.at + list + 12 * i + 8), 0, 0, 0 };
                const uint32_t bw = uint32_t(std::max(1, l.w / 4)), bh = uint32_t(std::max(1, l.h / 4));
                l.wide = bw;
                if (persistent)
                {
                    // The Xbox 360's own places: each size in full tiles of 32 x 32 blocks. Those of 16
                    // pixels and less share one tile, each at its own spot in it.
                    l.wide = (bw + 31) & ~31u;
                    if (i && std::min(l.w, l.h) <= 16)
                    {
                        const uint32_t spot = l.w >= l.h ? uint32_t(l.h) : uint32_t(l.w);   // 16, 8, 4 ..: by its shorter side
                        if (spot < 4)
                            break;   // smaller than a block: too small to be seen
                        (l.w > l.h ? l.y : l.x) = spot / 4;
                        l.at = at;
                        all.push_back(l);
                        continue;
                    }
                    l.at = at;
                    at += size_t(l.wide) * ((bh + 31) & ~31u) * 8;
                }
                all.push_back(l);
            }
            return all;
        }
        // The first pixel of a texture in the file, and the file's bytes.
        size_t Pixels(uint32_t block) const
        {
            const bool persistent = m_types[m_blocks[block].type] == kPersistent;
            return m_blocks[block].at + kFormat + (persistent ? 32 : 20) + 12 * size_t(U32(m_blocks[block].at + 63));
        }

    private:
        bool Texture(uint32_t block, const Known& known, const Look& look, const Picture* paint)
        {
            Picture was = Decode(block), now;
            if (!was)
                return false;
            Picture layer = paint ? *paint : Picture(was.w, was.h);
            while (layer.w > was.w)
                layer = Smaller(layer);
            while (layer.w < was.w)
                layer = Larger(layer);
            if (layer.h != was.h)
                return false;   // another layout under the same name
            mask::Mix(was, layer, Weight(known, was), look, known.white, now);

            const bool tiled = m_types[m_blocks[block].type] == kPersistent;
            const size_t first = Pixels(block), end = m_blocks[block].at + m_blocks[block].size;
            bool changed = false;
            for (const Level& l : Levels(block))
            {
                while (now.w > l.w || now.h > l.h)
                    now = mask::Half(now), was = mask::Half(was);
                for (int by = 0; by < std::max(1, l.h / 4); by++)
                    for (int bx = 0; bx < std::max(1, l.w / 4); bx++)
                    {
                        uint8_t a[16][4], b[16][4];
                        mask::Block(was, bx, by, a), mask::Block(now, bx, by, b);
                        if (!std::memcmp(a, b, sizeof(a)))
                            continue;
                        const uint32_t x = uint32_t(bx) + l.x, y = uint32_t(by) + l.y;
                        const size_t at = first + l.at + size_t(tiled ? mask::Tiled(x, y, l.wide, 3) : y * l.wide + x) * 8;
                        if (at + 8 > end)
                            continue;
                        mask::EncodeBlock(b, &m_data[at]);
                        changed = true;
                    }
            }
            return changed;
        }
        static Picture Larger(const Picture& m)
        {
            Picture out(m.w * 2, m.h * 2);
            for (int y = 0; y < out.h; y++)
                for (int x = 0; x < out.w; x++)
                    std::memcpy(out.At(x, y), m.At(x / 2, y / 2), 4);
            return out;
        }
        // Half the size, the paint's colours weighed by how much there is of them.
        static Picture Smaller(const Picture& m)
        {
            Picture out(m.w / 2, m.h / 2);
            for (int y = 0; y < out.h; y++)
                for (int x = 0; x < out.w; x++)
                {
                    int sum[4] = {};
                    for (int k = 0; k < 4; k++)
                    {
                        const uint8_t* p = m.At(x * 2 + k % 2, y * 2 + k / 2);
                        for (int c = 0; c < 3; c++)
                            sum[c] += p[c] * p[3];
                        sum[3] += p[3];
                    }
                    uint8_t* to = out.At(x, y);
                    for (int c = 0; c < 3 && sum[3]; c++)
                        to[c] = uint8_t(sum[c] / sum[3]);
                    to[3] = uint8_t(sum[3] / 4);
                }
            return out;
        }
    };
}
