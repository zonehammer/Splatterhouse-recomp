// The game's mask models: reading them, repainting them and writing them back as a mask
// pack of the player's own. Plain C++17, no platform code; the window is maskmaker.h.
//
// A mask is a Gamebryo 20.5 NIF with the head's pieces (mask, skin, hair, eyes), each an
// NiMesh with its index and vertex streams and its textures. The DLC packs hold it as it
// is, big or little endian. The disc's own files are compressed (magic 0FF512ED): blocks
// of 32 KB, each its own LZX stream, their unpacked sizes in the header.
//
// Colours are DXT1: plain in NiPixelData, tiled as the Xbox 360's graphics chip wants them
// in NiPersistentSrcTextureRendererData. A repainted texture is always written as plain
// NiPixelData, which the game takes for either (as the PS3 mask, ps3mask.h).
//
// Nothing of the game is stored with the launcher: the masks come from the player's own files.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "mspack/mspack.h"
#include "mspack/lzx.h"

namespace sh::mask
{
    namespace fs = std::filesystem;
    using Bytes = std::vector<uint8_t>;

    inline Bytes ReadFile(const fs::path& p)
    {
        std::ifstream f(p, std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    inline bool WriteFile(const fs::path& p, const void* data, size_t n)
    {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        return f.write(static_cast<const char*>(data), std::streamsize(n)) && f.flush();
    }

    // ---- The disc's compressed files ----
    namespace detail
    {
        struct Pipe { const uint8_t* in; size_t left; Bytes* out; };
        inline int Read(mspack_file* f, void* to, int n)
        {
            Pipe& p = *reinterpret_cast<Pipe*>(f);
            const size_t take = std::min(p.left, size_t(n));
            std::memcpy(to, p.in, take);
            p.in += take, p.left -= take;
            return int(take);
        }
        inline int Write(mspack_file* f, void* from, int n)
        {
            Pipe& p = *reinterpret_cast<Pipe*>(f);
            p.out->insert(p.out->end(), static_cast<uint8_t*>(from), static_cast<uint8_t*>(from) + n);
            return n;
        }
        inline void* Alloc(mspack_system*, size_t n) { return std::calloc(1, n); }
        inline void Free(void* p) { std::free(p); }
        inline void Copy(void* from, void* to, size_t n) { std::memcpy(to, from, n); }
        inline void Message(mspack_file*, const char*, ...) {}
    }
    inline bool IsPacked(const Bytes& d) { return d.size() > 20 && d[0] == 0x0F && d[1] == 0xF5 && d[2] == 0x12 && d[3] == 0xED; }
    inline bool Unpack(const Bytes& d, Bytes& out)
    {
        constexpr size_t kBlock = 32768;
        const uint32_t blocks = uint32_t(d[13] << 16 | d[14] << 8 | d[15]) >> 6;
        const size_t header = 12 + (32 + 20 * size_t(blocks) + 31) / 32 * 4;   // 20 bits for each block's size
        if (!blocks || header + 2 > d.size() || (blocks - 1) * kBlock >= d.size())
            return false;
        mspack_system sys{};
        sys.read = detail::Read, sys.write = detail::Write, sys.alloc = detail::Alloc;
        sys.free = detail::Free, sys.copy = detail::Copy, sys.message = detail::Message;
        out.clear();
        for (uint32_t b = 0; b < blocks; b++)
        {
            const size_t bit = 32 + 20 * size_t(b), at = 12 + bit / 8;
            const uint32_t three = uint32_t(d[at] << 16 | d[at + 1] << 8 | d[at + 2]), want = bit % 8 ? three & 0xFFFFF : three >> 4;
            const size_t before = out.size(), end = std::min((b + 1) * kBlock, d.size());
            Bytes in;
            size_t o = b ? b * kBlock : header;
            for (size_t have = 0; have < want && o + 2 <= end; have += 32768)
            {
                const size_t n = size_t(d[o] << 8 | d[o + 1]);
                if (!n || o + 2 + n > end)
                    break;
                in.insert(in.end(), d.begin() + o + 2, d.begin() + o + 2 + n);
                o += 2 + n;
            }
            in.resize(in.size() + 2);
            detail::Pipe from{ in.data(), in.size(), nullptr }, to{ nullptr, 0, &out };
            lzxd_stream* lzx = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&from), reinterpret_cast<mspack_file*>(&to), 17, 0, 32768, off_t(want), 0);
            if (!lzx)
                return false;
            const int error = lzxd_decompress(lzx, off_t(want));
            lzxd_free(lzx);
            if (error || out.size() - before != want)
                return false;
        }
        return true;
    }

    // ---- Pictures ----
    struct Picture   // RGBA, 4 bytes a pixel
    {
        int w = 0, h = 0;
        Bytes rgba;
        Picture() = default;
        Picture(int w_, int h_) : w(w_), h(h_), rgba(size_t(w_) * h_ * 4) {}
        uint8_t* At(int x, int y) { return &rgba[(size_t(y) * w + x) * 4]; }
        const uint8_t* At(int x, int y) const { return &rgba[(size_t(y) * w + x) * 4]; }
        explicit operator bool() const { return w > 0; }
    };

    // Where block (x, y) of an Xbox 360 tiled texture is, in blocks. wide: its width in
    // blocks, rounded up to 32; log: 3 for 8-byte blocks, 4 for 16.
    inline uint32_t Tiled(uint32_t x, uint32_t y, uint32_t wide, uint32_t log)
    {
        const uint32_t macro = ((x >> 5) + (y >> 5) * (wide >> 5)) << (log + 7);
        const uint32_t micro = ((x & 7) + ((y & 14) << 2)) << log;
        const uint32_t o = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 1) << 4);
        return (((o & ~511u) << 3) + ((y & 16) << 7) + ((o & 448) << 2) + ((((y & 8) >> 2) + (x >> 3)) & 3) * 64 + (o & 63)) >> log;
    }
    inline std::array<int, 3> From565(uint32_t c) { return { int(c >> 11) * 255 / 31, int(c >> 5 & 63) * 255 / 63, int(c & 31) * 255 / 31 }; }
    inline uint32_t To565(const float* c)
    {
        auto part = [](float v, int top) { return uint32_t(std::lround(std::clamp(v, 0.0f, 255.0f) * top / 255)); };
        return part(c[0], 31) << 11 | part(c[1], 63) << 5 | part(c[2], 31);
    }
    inline Picture DecodeDxt1(const uint8_t* data, size_t size, int w, int h, bool tiled)
    {
        Picture out(w, h);
        const uint32_t bw = uint32_t(w) / 4, bh = uint32_t(h) / 4, wide = (bw + 31) & ~31u;
        for (uint32_t by = 0; by < bh; by++)
            for (uint32_t bx = 0; bx < bw; bx++)
            {
                const size_t at = size_t(tiled ? Tiled(bx, by, wide, 3) : by * bw + bx) * 8;
                if (at + 8 > size)
                    continue;
                const uint8_t* b = data + at;
                const uint32_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
                std::array<int, 3> p[4] = { From565(c0), From565(c1) };
                for (int i = 0; i < 3; i++)
                    if (c0 > c1)
                        p[2][i] = (p[0][i] * 2 + p[1][i]) / 3, p[3][i] = (p[0][i] + p[1][i] * 2) / 3;
                    else
                        p[2][i] = (p[0][i] + p[1][i]) / 2, p[3][i] = 0;
                for (int k = 0; k < 16; k++)
                {
                    const auto& c = p[b[4 + k / 4] >> (k % 4 * 2) & 3];
                    uint8_t* to = out.At(int(bx) * 4 + k % 4, int(by) * 4 + k / 4);
                    to[0] = uint8_t(c[0]), to[1] = uint8_t(c[1]), to[2] = uint8_t(c[2]), to[3] = 255;
                }
            }
        return out;
    }
    // Four by four pixels as a DXT1 block of the opaque kind: ends along the colours' main direction.
    inline void EncodeBlock(const uint8_t (&px)[16][4], uint8_t* to)
    {
        float mean[3] = {}, cov[6] = {}, axis[3] = { 0.58f, 0.58f, 0.58f };
        for (auto& p : px)
            for (int i = 0; i < 3; i++)
                mean[i] += p[i] / 16.0f;
        for (auto& p : px)
        {
            const float r = p[0] - mean[0], g = p[1] - mean[1], b = p[2] - mean[2];
            cov[0] += r * r, cov[1] += r * g, cov[2] += r * b, cov[3] += g * g, cov[4] += g * b, cov[5] += b * b;
        }
        // Start from the widest channel's row, so that opposite channels don't cancel out.
        const int top = cov[0] >= cov[3] && cov[0] >= cov[5] ? 0 : cov[3] >= cov[5] ? 1 : 2;
        const float rows[3][3] = { { cov[0], cov[1], cov[2] }, { cov[1], cov[3], cov[4] }, { cov[2], cov[4], cov[5] } };
        if (rows[top][top] > 0.01f)
            std::copy(rows[top], rows[top] + 3, axis);
        for (int n = 0; n < 8; n++)
        {
            float v[3];
            for (int i = 0; i < 3; i++)
                v[i] = rows[i][0] * axis[0] + rows[i][1] * axis[1] + rows[i][2] * axis[2];
            const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (len < 0.001f)
                break;
            for (int i = 0; i < 3; i++)
                axis[i] = v[i] / len;
        }
        const float len = std::max(0.001f, std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]));
        float lo = 1e9f, hi = -1e9f, ends[2][3];
        for (auto& p : px)
        {
            const float t = ((p[0] - mean[0]) * axis[0] + (p[1] - mean[1]) * axis[1] + (p[2] - mean[2]) * axis[2]) / len;
            lo = std::min(lo, t), hi = std::max(hi, t);
        }
        for (int i = 0; i < 3; i++)
            ends[0][i] = mean[i] + axis[i] / len * hi, ends[1][i] = mean[i] + axis[i] / len * lo;
        uint32_t c0 = To565(ends[0]), c1 = To565(ends[1]), bits = 0;
        if (c0 < c1)
            std::swap(c0, c1);
        if (c0 != c1)   // equal ends: every pixel takes the first
        {
            std::array<int, 3> p[4] = { From565(c0), From565(c1) };
            for (int i = 0; i < 3; i++)
                p[2][i] = (p[0][i] * 2 + p[1][i]) / 3, p[3][i] = (p[0][i] + p[1][i] * 2) / 3;
            for (int k = 0; k < 16; k++)
            {
                int best = 0, bestD = 1 << 30;
                for (int c = 0; c < 4; c++)
                {
                    int d = 0;
                    for (int i = 0; i < 3; i++)
                        d += (p[c][i] - px[k][i]) * (p[c][i] - px[k][i]);
                    if (d < bestD)
                        best = c, bestD = d;
                }
                bits |= uint32_t(best) << (k * 2);
            }
        }
        const uint32_t both = c0 | c1 << 16;
        for (int i = 0; i < 4; i++)
            to[i] = uint8_t(both >> (i * 8)), to[4 + i] = uint8_t(bits >> (i * 8));
    }
    inline void Block(const Picture& m, int bx, int by, uint8_t (&px)[16][4])
    {
        for (int k = 0; k < 16; k++)   // the smallest sizes repeat their pixels
            std::memcpy(px[k], m.At((bx * 4 + k % 4) % m.w, (by * 4 + k / 4) % m.h), 4);
    }
    inline void EncodeDxt1(const Picture& m, uint8_t* to, size_t room)
    {
        uint8_t px[16][4];
        for (int by = 0; by < std::max(1, m.h / 4); by++)
            for (int bx = 0; bx < std::max(1, m.w / 4); bx++, to += 8, room -= 8)
            {
                if (room < 8)
                    return;
                Block(m, bx, by, px);
                EncodeBlock(px, to);
            }
    }
    inline Picture Half(const Picture& m)
    {
        Picture out(std::max(1, m.w / 2), std::max(1, m.h / 2));
        for (int y = 0; y < out.h; y++)
            for (int x = 0; x < out.w; x++)
                for (int i = 0; i < 4; i++)
                {
                    const int x1 = std::min(x * 2 + 1, m.w - 1), y1 = std::min(y * 2 + 1, m.h - 1);
                    out.At(x, y)[i] = uint8_t((m.At(x * 2, y * 2)[i] + m.At(x1, y * 2)[i] + m.At(x * 2, y1)[i] + m.At(x1, y1)[i] + 2) / 4);
                }
        return out;
    }
    // A DXT3 .dds file, for the mask menu.
    inline Bytes Dds(const Picture& m)
    {
        Bytes out(128 + size_t(m.w) * m.h);
        auto put = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; i++)
                out[at + i] = uint8_t(v >> (i * 8));
        };
        std::memcpy(out.data(), "DDS ", 4);
        put(4, 124), put(8, 0x81007), put(12, uint32_t(m.h)), put(16, uint32_t(m.w)), put(20, uint32_t(m.w * m.h));
        put(76, 32), put(80, 4), std::memcpy(&out[84], "DXT3", 4), put(108, 0x1000);
        uint8_t px[16][4], *to = &out[128];
        for (int by = 0; by < m.h / 4; by++)
            for (int bx = 0; bx < m.w / 4; bx++, to += 16)
            {
                Block(m, bx, by, px);
                for (int k = 0; k < 16; k++)
                    to[k / 2] |= uint8_t((px[k][3] >> 4) << (k % 2 * 4));
                EncodeBlock(px, to + 8);
            }
        return out;
    }

    // ---- The model ----
    struct Vertex { float u, v, x, y, z, nx, ny, nz; };   // x forward (out of the face), y to its left, z up
    struct Part
    {
        std::vector<Vertex> verts;
        std::vector<uint16_t> tris;
        Picture skin;
        int sheet = -1;   // which paintable picture it wears, if one
    };
    class Model
    {
    public:
        std::vector<Part> parts;
        Picture paintable;   // the mask's own colours

        bool Load(Bytes data, std::string& error)
        {
            if (!Read(std::move(data), error))
                return false;
            error = "it isn't a mask model this version understands";
            if (!Meshes())
                return false;
            error.clear();
            return true;
        }

        // The model with the mask's colours replaced (the same size as `paintable`).
        Bytes Repainted(const Picture& now) const
        {
            const Block_& b = m_blocks[m_texture];
            const bool persistent = m_types[b.type] == kPersistent;
            const uint8_t* d = m_data.data() + b.at;
            const uint32_t mips = U32(b.at + 63);
            const size_t list = kFormat + (persistent ? 16 : 12);
            // Its bytes; the console kinds give the size with and without padding, in either order.
            uint32_t pixels = U32(b.at + list + 12 * mips);
            if (persistent)
                pixels = std::min(pixels, U32(b.at + list + 12 * mips + 4));

            Bytes block(d, d + kFormat);
            std::fill(block.begin() + 14, block.begin() + 18, uint8_t(0));   // not tiled
            Put32(block, U32(b.at + 59)), Put32(block, mips), Put32(block, U32(b.at + 67));
            block.insert(block.end(), d + list, d + list + 12 * mips);
            Put32(block, pixels), Put32(block, 1);
            const size_t start = block.size();
            block.resize(start + pixels);
            Picture level = now;
            for (uint32_t i = 0; i < mips; i++)
            {
                const uint32_t offset = U32(b.at + list + 12 * i + 8);
                if (offset < pixels)
                    EncodeDxt1(level, &block[start + offset], pixels - offset);
                level = Half(level);
            }

            Bytes out(m_data.begin(), m_data.begin() + m_typesAt);
            const uint16_t kinds = uint16_t(m_types.size());
            uint16_t kind = b.type;
            for (uint16_t i = 0; persistent && i <= kinds; i++)
                if (kind = i; i < kinds && m_types[i] == "NiPixelData")
                    break;
            Put16(out, kind == kinds ? kinds + 1 : kinds);
            out.insert(out.end(), m_data.begin() + m_typesAt + 2, m_data.begin() + m_indexAt);
            if (kind == kinds)
            {
                Put32(out, 11);
                for (char c : std::string("NiPixelData"))
                    out.push_back(uint8_t(c));
            }
            for (size_t i = 0; i < m_blocks.size(); i++)
                Put16(out, i == m_texture ? kind : U16(m_indexAt + 2 * i));
            for (size_t i = 0; i < m_blocks.size(); i++)
                Put32(out, i == m_texture ? uint32_t(block.size()) : uint32_t(m_blocks[i].size));
            out.insert(out.end(), m_data.begin() + m_indexAt + 6 * m_blocks.size(), m_data.begin() + m_blocks[0].at);
            for (size_t i = 0; i < m_blocks.size(); i++)
            {
                const Block_& from = m_blocks[i];
                if (i == m_texture)
                    out.insert(out.end(), block.begin(), block.end());
                else
                    out.insert(out.end(), m_data.begin() + from.at, m_data.begin() + from.at + from.size);
                if (persistent && m_types[from.type] == "NiSourceTexture" && from.size >= 21 && U32(from.at + 17) == m_texture)
                    out.back() = 0;   // Persist Render Data off, or the game looks for the kind of texture it had
            }
            const Block_& last = m_blocks.back();
            out.insert(out.end(), m_data.begin() + last.at + last.size, m_data.end());
            return out;
        }

    protected:   // rickfile.h reads the rest of Rick with these
        struct Block_ { uint16_t type; size_t at, size; };
        static constexpr size_t kFormat = 59;   // the pixel format: 4 + 1 + 4 + 4 + 1 + 4 + 1 + 4 channels of 10
        static constexpr const char* kPersistent = "NiPersistentSrcTextureRendererData";
        Bytes m_data;
        bool m_little = false;
        std::vector<std::string> m_types, m_strings;
        std::vector<Block_> m_blocks;
        size_t m_typesAt = 0, m_indexAt = 0, m_texture = 0;

        bool Read(Bytes data, std::string& error)
        {
            if (IsPacked(data))
            {
                Bytes plain;
                if (!Unpack(data, plain))
                {
                    error = "the file couldn't be unpacked";
                    return false;
                }
                data = std::move(plain);
            }
            m_data = std::move(data);
            error = "it isn't a model this version understands";
            return Parse();
        }

        // Past the end reads as a number nothing accepts.
        uint32_t U32(size_t at) const
        {
            if (at + 4 > m_data.size())
                return 0xFFFFFFFF;
            const uint8_t* p = &m_data[at];
            return m_little ? uint32_t(p[3]) << 24 | p[2] << 16 | p[1] << 8 | p[0] : uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3];
        }
        uint16_t U16(size_t at) const
        {
            if (at + 2 > m_data.size())
                return 0xFFFF;
            return uint16_t(m_little ? m_data[at + 1] << 8 | m_data[at] : m_data[at] << 8 | m_data[at + 1]);
        }
        float F32(size_t at) const
        {
            const uint32_t u = U32(at);
            float f;
            std::memcpy(&f, &u, 4);
            return std::isfinite(f) ? f : 0;
        }
        void Put16(Bytes& o, uint32_t v) const
        {
            o.push_back(uint8_t(m_little ? v : v >> 8)), o.push_back(uint8_t(m_little ? v >> 8 : v));
        }
        void Put32(Bytes& o, uint32_t v) const
        {
            for (int i = 0; i < 4; i++)
                o.push_back(uint8_t(v >> (m_little ? i * 8 : 24 - i * 8)));
        }
        bool Text(size_t& at, std::string& to) const
        {
            const uint32_t n = U32(at);
            if (n > 4096 || at + 4 + n > m_data.size())
                return false;
            to.assign(reinterpret_cast<const char*>(m_data.data()) + at + 4, n);
            at += 4 + n;
            return true;
        }
        bool Is(uint32_t block, const char* type) const { return block < m_blocks.size() && m_types[m_blocks[block].type] == type; }

        bool Parse()
        {
            const Bytes& d = m_data;
            const size_t line = size_t(std::find(d.begin(), d.begin() + std::min<size_t>(d.size(), 128), uint8_t('\n')) - d.begin());
            if (d.size() < 256 || line >= 128 || std::memcmp(d.data(), "Gamebryo", 8))
                return false;
            size_t i = line + 5;
            m_little = d[i] != 0;
            const uint32_t blocks = d[i + 5] | d[i + 6] << 8 | d[i + 7] << 16 | uint32_t(d[i + 8]) << 24;   // always little endian
            m_typesAt = i += 9;
            const uint16_t kinds = U16(i);
            i += 2;
            if (!blocks || blocks > 10000 || kinds > 1000)
                return false;
            m_types.assign(kinds, {});
            for (auto& t : m_types)
                if (!Text(i, t))
                    return false;
            m_indexAt = i;
            i += 6 * size_t(blocks);
            const uint32_t strings = U32(i);
            i += 8;
            if (strings > 10000)
                return false;
            m_strings.assign(strings, {});
            for (auto& t : m_strings)
                if (!Text(i, t))
                    return false;
            const uint32_t groups = U32(i);
            if (groups > 10000)
                return false;
            i += 4 + 4 * size_t(groups);
            m_blocks.clear();
            for (uint32_t b = 0; b < blocks; b++)
            {
                const Block_ next{ uint16_t(U16(m_indexAt + 2 * b) & 0x7FFF), i, U32(m_indexAt + 2 * size_t(blocks) + 4 * b) };
                if (next.type >= kinds || next.size > d.size() || i + next.size > d.size())
                    return false;
                m_blocks.push_back(next);
                i += next.size;
            }
            return true;
        }

        // The colours of a mesh: its NiTexturingProperty's first texture. Its name, and the block with the pixels.
        bool Colours(uint32_t mesh, std::string& name, uint32_t& pixels) const
        {
            size_t i = m_blocks[mesh].at + 4;                       // past the name
            const size_t end = m_blocks[mesh].at + m_blocks[mesh].size;
            uint32_t n = U32(i);
            if (n > 1000)
                return false;
            i += 4 + 4 * size_t(n) + 4 + 2 + 12 + 36 + 4;           // extra data, controller, flags, place
            n = U32(i);
            if (n > 100)
                return false;
            for (uint32_t p = 0; p < n && i + 8 + 4 * p <= end; p++)
            {
                const uint32_t property = U32(i + 4 + 4 * p);
                if (!Is(property, "NiTexturingProperty"))
                    continue;
                size_t t = m_blocks[property].at + 4;
                t += 4 + 4 * size_t(std::min(U32(t), 1000u)) + 4 + 2 + 4;   // extra data, controller, flags, texture count
                const uint32_t source = U32(t + 1);
                if (t >= m_data.size() || !m_data[t] || !Is(source, "NiSourceTexture"))
                    continue;
                const uint32_t file = U32(m_blocks[source].at + 13);
                pixels = U32(m_blocks[source].at + 17);
                name = file < m_strings.size() ? m_strings[file] : "";
                return Is(pixels, "NiPixelData") || Is(pixels, kPersistent);
            }
            return false;
        }
        Picture Decode(uint32_t block) const
        {
            const Block_& b = m_blocks[block];
            const bool persistent = m_types[b.type] == kPersistent;
            const size_t list = kFormat + (persistent ? 16 : 12);
            const uint32_t mips = U32(b.at + 63), w = U32(b.at + list), h = U32(b.at + list + 4);
            const size_t data = list + 12 * size_t(mips) + (persistent ? 16 : 8);
            auto power = [](uint32_t v) { return v >= 4 && v <= 2048 && !(v & (v - 1)); };
            if (U32(b.at) != 4 || !mips || mips > 12 || !power(w) || !power(h) || data >= b.size ||
                (!persistent && data + U32(b.at + list + 12 * mips) > b.size))
                return {};
            return DecodeDxt1(&m_data[b.at + data], b.size - data, int(w), int(h), persistent);
        }

        // A mesh's triangles and corners. Its streams come after it: the triangles, then the corners.
        // 72 bytes a corner: place in the picture, place, direction ...; 80 has a second place in a picture first.
        bool Shape(uint32_t mesh, Part& part) const
        {
            for (uint32_t s = mesh + 1; s < m_blocks.size() && m_types[m_blocks[s].type] != "NiMesh"; s++)
            {
                if (m_types[m_blocks[s].type].rfind("NiDataStream", 0))
                    continue;
                const size_t at = m_blocks[s].at, end = at + m_blocks[s].size;
                const uint32_t size = U32(at), regions = U32(at + 8), count = U32(at + 16), fields = U32(at + 20);
                const size_t data = at + 24 + 4 * size_t(std::min(fields, 100u));
                if (regions != 1 || count > 65535 || data + size > end)
                    continue;
                const uint32_t wide = fields == 7 ? 72 : fields == 8 ? 80 : 0;
                if (fields == 1 && size == count * 2 && count >= 3 && part.tris.empty())
                    for (uint32_t i = 0; i < count / 3 * 3; i++)
                        part.tris.push_back(U16(data + 2 * i));
                else if (wide && size == count * wide && part.verts.empty())
                    for (uint32_t i = 0; i < count; i++)
                    {
                        const size_t v = data + wide * size_t(i), p = v + wide - 64;
                        part.verts.push_back({ F32(v), F32(v + 4), F32(p), F32(p + 4), F32(p + 8), F32(p + 12), F32(p + 16), F32(p + 20) });
                    }
            }
            for (uint16_t t : part.tris)
                if (t >= part.verts.size())
                    return false;
            return !part.verts.empty() && !part.tris.empty();
        }

        bool Meshes()
        {
            parts.clear();
            paintable = {};
            m_texture = 0;
            // The mask's own colours: not the head's other pieces, which every mask has.
            auto body = [](const std::string& n) {
                return n.rfind("rick_mask", 0) == 0 || n.rfind("rick_hair", 0) == 0 || n.rfind("rick_eye", 0) == 0;
            };
            for (uint32_t b = 0; b < m_blocks.size(); b++)
            {
                std::string name;
                uint32_t pixels = 0;
                if (m_types[m_blocks[b].type] != "NiMesh" || !Colours(b, name, pixels))
                    continue;
                Part part;
                if (!Shape(b, part))
                    continue;
                part.skin = Decode(pixels);
                if (!part.skin)
                    continue;   // the hair's strands and other see-through pieces
                if (!body(name) && part.skin.w == part.skin.h && part.skin.w >= 128 && (!paintable || pixels == m_texture))
                {
                    part.sheet = 0;
                    if (!paintable)
                        paintable = part.skin, m_texture = pixels;
                }
                parts.push_back(std::move(part));
            }
            return bool(paintable);
        }
    };

    // ---- A mask pack, as the DLC masks ----
    inline std::string Escaped(const std::string& s)
    {
        std::string out;
        for (char c : s)
            out += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : std::string(1, c);
        return out;
    }
    // Pack `number` (1 .. 99) in the game's DLC folder. name: as the menu shows it, UTF-8.
    inline std::string PackFolder(int number) { return std::string("CUSTOMMASK") + char('0' + number / 10) + char('0' + number % 10); }
    inline bool WritePack(const fs::path& contentDir, int number, const std::string& name, const std::u16string& wide, const Bytes& model,
                          const Picture& menu, std::string& error)
    {
        const std::string digits = PackFolder(number).substr(10), dir = "custom_mask_" + digits, key = "Custom Mask " + digits;
        const fs::path pack = contentDir / PackFolder(number), files = pack / dir;
        const Bytes dds = Dds(menu);
        const std::string picture = "frontend/" + dir + "/mask_custom_" + digits + ".dds";
        const std::string info =
            "<DownloadPackage>\r\n    \r\n    <TexturePack name=\"" + key + "\">\r\n"
            "        <BigBanner path=\"" + picture + "\" />\r\n"
            "        <SmallBanner path=\"" + picture + "\" />\r\n"
            "        <MaskGeo val=\"dlc_heads/dlc_" + dir + ".nif\" />\r\n"
            "        <FileDir path=\"" + dir + "\" />\r\n"
            "        <LocalizationDir path=\"Localization/dlc/" + dir + "\" />\r\n"
            "        <ShaderDir path=\"\" />\r\n    </TexturePack>\r\n\r\n</DownloadPackage>\r\n";
        const std::string text =
            "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<LanguageDef>\r\n  <FrontEnd>\r\n"
            "    <String key=\"" + key + "_DESCRIPTION\" val=\"Made in the mask maker.\"/>\r\n"
            "    <String key=\"" + key + "\" val=\"" + Escaped(name) + "\"/>\r\n  </FrontEnd>\r\n</LanguageDef>";
        bool ok = WriteFile(files / "dlc_heads" / "xbox360" / ("dlc_" + dir + ".nif"), model.data(), model.size()) &&
                  WriteFile(files / "swf" / "frontend" / dir / ("mask_custom_" + digits + ".dds"), dds.data(), dds.size());
        for (const char* language : { "english", "french", "german", "italian", "japanese", "spanish" })
            ok = ok && WriteFile(files / "localization" / "dlc" / dir / (std::string(language) + ".xml"), text.data(), text.size());
        Bytes shown;
        for (char16_t c : wide)
            shown.push_back(uint8_t(c & 0xFF)), shown.push_back(uint8_t(c >> 8));
        ok = ok && WriteFile(contentDir / (PackFolder(number) + ".name"), shown.data(), shown.size()) &&
             WriteFile(pack / "info.xml", info.data(), info.size());   // last: the game lists packs by it
        if (!ok)
            error = "the mask couldn't be written to the game's DLC folder";
        return ok;
    }
}
