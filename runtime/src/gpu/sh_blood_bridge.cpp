// Splatterhouse: blood colour (blood_colour option).
//
// Blood is drawn by three of the game's own Gamebryo materials (BloodWallMaterial
// for wall decals, BloodSurfaceMaterial for ground decals, BloodAirMaterial for
// the particles in the air); there's no blood colour in the code, the red comes
// from their textures and particle colours. Their pixel shaders come from
// data\shaders\generated\Blood*Material_ps_3_0_Xenon.cache. So:
//
//  1. When the game opens one of those files (kernel/fs.cpp), the file is read
//     here too and unpacked (LZX behind a 16-byte 0FF512ED header, like every
//     packed data file on the disc).
//  2. For every pixel shader a draw uses, the GPU emulation asks (once per shader,
//     then from a cache) whether its microcode is inside one of those files.
//  3. Those shaders get their colour output multiplied by a colour matrix
//     (xenia/gpu/sh_recolour.h): a preset, or for rainbow a hue that moves on
//     every 150 ms.
// Built with Xenia's settings (it is part of the renderer).
#include "game.h"
#include "gpu/renderer.h"
#include "log.h"
#include "options.h"

#if GAME_SH
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "xenia/gpu/sh_recolour.h"

#include "third_party/mspack/lzx.h"
#include "third_party/mspack/mspack.h"

namespace
{
    // ---- XMemCompress (LZX "native" format) ----
    struct MemFile
    {
        mspack_system sys;   // unused, keeps the layout mspack expects
        uint8_t* data;
        size_t size;
        size_t offset;
    };

    int MemRead(mspack_file* f, void* buf, int n)
    {
        auto* m = reinterpret_cast<MemFile*>(f);
        size_t take = std::min(size_t(n), m->size - m->offset);
        std::memcpy(buf, m->data + m->offset, take);
        m->offset += take;
        return int(take);
    }

    int MemWrite(mspack_file* f, void* buf, int n)
    {
        auto* m = reinterpret_cast<MemFile*>(f);
        size_t take = std::min(size_t(n), m->size - m->offset);
        std::memcpy(m->data + m->offset, buf, take);
        m->offset += take;
        return int(take);
    }

    void* MemAlloc(mspack_system*, size_t n) { return std::calloc(n, 1); }
    void MemFree(void* p) { std::free(p); }
    void MemCopy(void* src, void* dst, size_t n) { std::memcpy(dst, src, n); }

    uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    uint32_t Be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }

    // One LZX stream. The output length isn't known, so it decodes until the
    // input runs out; the frame being decoded then is in the window (32 KB, one
    // frame) and is kept too - a little garbage at the end doesn't matter here.
    size_t Lzx(const uint8_t* in, size_t inLen, size_t cap, uint32_t windowBits, std::vector<uint8_t>& out, int& err)
    {
        mspack_system sys{};
        sys.read = MemRead;
        sys.write = MemWrite;
        sys.alloc = MemAlloc;
        sys.free = MemFree;
        sys.copy = MemCopy;
        out.assign(cap, 0);
        MemFile src{ {}, const_cast<uint8_t*>(in), inLen, 0 };
        MemFile dst{ {}, out.data(), cap, 0 };
        lzxd_stream* lzx = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&src), reinterpret_cast<mspack_file*>(&dst),
                                     int(windowBits), 0, 0x8000, off_t(cap), 0);
        if (!lzx)
        {
            err = -1;
            out.clear();
            return 0;
        }
        err = lzxd_decompress(lzx, off_t(cap));
        size_t got = dst.offset;
        if (err != MSPACK_ERR_OK && lzx->window && lzx->window_size)
        {
            size_t tail = std::min<size_t>(lzx->window_size, cap - got);
            std::memcpy(out.data() + got, lzx->window + lzx->frame_posn % lzx->window_size,
                        std::min<size_t>(tail, lzx->window_size - lzx->frame_posn % lzx->window_size));
            got += tail;
        }
        lzxd_free(lzx);
        out.resize(got);
        return got;
    }

    // The game's packed files: a 16-byte header (magic 0FF512ED, version 1, a
    // checksum, flags: 0x02 stored, 0x40 compressed; the LZX window is
    // 0x8000 << ((flags >> 4) & 3)), then the data. Compressed data is tried as
    // LZX chunks with 16-bit sizes (as in XEX files) when the sizes add up to the
    // end of the file exactly, else as one plain LZX stream.
    bool Unpack(const std::vector<uint8_t>& file, std::vector<uint8_t>& out, std::string& why)
    {
        if (file.size() < 16 || Be32(file.data()) != 0x0FF512EDu)
        {
            out = file;   // not packed
            return true;
        }
        uint32_t flags = Be32(file.data() + 12);
        const uint8_t* data = file.data() + 16;
        size_t len = file.size() - 16;
        if (!(flags & 0x40))
        {
            out.assign(data, data + len);
            return true;
        }
        uint32_t bits = 15 + ((flags >> 4) & 3);
        size_t cap = std::min<size_t>(len * 24 + 0x10000, 16u << 20);
        // Chunked?
        std::vector<uint8_t> stream;
        size_t p = 0;
        bool chunked = true;
        while (p < len)
        {
            if (p + 2 > len) { chunked = false; break; }
            uint32_t csize;
            if (data[p] == 0xFF)
            {
                if (p + 5 > len) { chunked = false; break; }
                csize = Be16(data + p + 3);
                p += 5;
            }
            else
            {
                csize = Be16(data + p);
                p += 2;
            }
            if (csize == 0)
                break;
            if (p + csize > len) { chunked = false; break; }
            stream.insert(stream.end(), data + p, data + p + csize);
            p += csize;
        }
        int err = 0;
        size_t got = 0;
        if (chunked && !stream.empty())
            got = Lzx(stream.data(), stream.size(), cap, bits, out, err);
        if (got == 0)
        {
            chunked = false;
            got = Lzx(data, len, cap, bits, out, err);
        }
        char b[160];
        std::snprintf(b, sizeof(b), "%s LZX, window %u, flags %08X, mspack %d, starts %02X%02X%02X%02X%02X%02X%02X%02X",
                      chunked ? "chunked" : "plain", 1u << bits, flags, err, got > 0 ? out[0] : 0, got > 1 ? out[1] : 0,
                      got > 2 ? out[2] : 0, got > 3 ? out[3] : 0, got > 4 ? out[4] : 0, got > 5 ? out[5] : 0,
                      got > 6 ? out[6] : 0, got > 7 ? out[7] : 0);
        why = b;
        return got > 0;
    }

    // ---- Blood shaders ----
    std::mutex s_lock;
    std::vector<std::vector<uint8_t>> s_files;           // unpacked Blood*Material_ps caches
    std::vector<std::string> s_seen;                     // their paths
    std::unordered_map<uint64_t, bool> s_isBlood;        // ucode hash -> blood?
    int s_bloodFound = 0;

    bool Contains(const std::vector<uint8_t>& file, const uint8_t* pat, size_t n)
    {
        if (n == 0 || file.size() < n)
            return false;
        return std::search(file.begin(), file.end(), pat, pat + n) != file.end();
    }

    bool Lookup(const uint32_t* ucode, size_t dwords, uint64_t hash)
    {
        std::lock_guard lock(s_lock);
        auto it = s_isBlood.find(hash);
        if (it != s_isBlood.end())
            return it->second;
        // The microcode as it is in guest memory (and in the file): big-endian.
        std::vector<uint8_t> be(dwords * 4);
        for (size_t i = 0; i < dwords; i++)
        {
            uint32_t v = ucode[i];
            be[i * 4] = uint8_t(v >> 24);
            be[i * 4 + 1] = uint8_t(v >> 16);
            be[i * 4 + 2] = uint8_t(v >> 8);
            be[i * 4 + 3] = uint8_t(v);
        }
        bool blood = false;
        for (auto& f : s_files)
            if (Contains(f, be.data(), be.size()))
            {
                blood = true;
                break;
            }
        s_isBlood[hash] = blood;
        if (blood && s_bloodFound++ < 24)
            sh::Log("Blood colour: pixel shader %016llX (%zu words) is a blood shader", (unsigned long long)hash, dwords);
        return blood;
    }

    uint32_t Recolour(const uint32_t* ucode, size_t dwords, uint64_t hash)
    {
        int colour = sh::options::BloodColour();
        if (colour <= 0 || !ucode || dwords == 0 || !Lookup(ucode, dwords, hash))
            return 0;
        if (colour < 7)
            return uint32_t(colour);
        // Rainbow: a new hue every 150 ms (each hue is its own pipeline, built once).
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count();
        return xe::gpu::kShRecolourHueFirst + uint32_t((ms / 150) % xe::gpu::kShRecolourHueCount);
    }
}

namespace sh::renderer
{
    void NoteBloodShaderFile(const std::string& hostPath)
    {
        {
            std::lock_guard lock(s_lock);
            if (std::find(s_seen.begin(), s_seen.end(), hostPath) != s_seen.end())
                return;
            s_seen.push_back(hostPath);
        }
        std::vector<uint8_t> file;
        if (FILE* f = std::fopen(hostPath.c_str(), "rb"))
        {
            uint8_t buf[65536];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
                file.insert(file.end(), buf, buf + n);
            std::fclose(f);
        }
        std::vector<uint8_t> out;
        std::string why;
        bool ok = Unpack(file, out, why);
        std::string name = hostPath.substr(hostPath.find_last_of("/\\") + 1);
        sh::Log("Blood colour: %s, %zu bytes -> %zu unpacked%s - %s", name.c_str(), file.size(), out.size(),
                ok ? "" : " (failed)", why.c_str());
        if (out.empty())
            return;
        std::lock_guard lock(s_lock);
        s_files.push_back(std::move(out));
        s_isBlood.clear();   // look at every shader again
        xe::gpu::sh_pixel_recolour.store(&Recolour);
    }
}
#endif
