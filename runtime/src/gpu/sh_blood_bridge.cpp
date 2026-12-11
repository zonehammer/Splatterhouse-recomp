// Splatterhouse: blood colour (blood_colour option).
//
// Blood is drawn by three of the game's own Gamebryo materials (BloodWallMaterial
// for wall decals, BloodSurfaceMaterial for ground decals, BloodAirMaterial for
// the particles in the air); there's no blood colour in the code, the red comes
// from their textures and particle colours. Their pixel shaders come from
// data\shaders\generated\Blood*Material_ps_3_0_Xenon.cache. So:
//
//  1. When the game opens one of those files (kernel/fs.cpp), the file is read
//     here too and unpacked (XMemCompress LZX, magic 0FF512ED, like every data
//     file on the disc).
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

    // One LZX stream (chunks already stripped of their size headers).
    bool Lzx(std::vector<uint8_t>& in, size_t outLen, uint32_t windowBits, std::vector<uint8_t>& out)
    {
        mspack_system sys{};
        sys.read = MemRead;
        sys.write = MemWrite;
        sys.alloc = MemAlloc;
        sys.free = MemFree;
        sys.copy = MemCopy;
        size_t base = out.size();
        out.resize(base + outLen);
        MemFile src{ {}, in.data(), in.size(), 0 };
        MemFile dst{ {}, out.data() + base, outLen, 0 };
        lzxd_stream* lzx = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&src), reinterpret_cast<mspack_file*>(&dst),
                                     int(windowBits), 0, 0x8000, off_t(outLen), 0);
        if (!lzx)
            return false;
        int r = lzxd_decompress(lzx, off_t(outLen));
        lzxd_free(lzx);
        return r == MSPACK_ERR_OK;
    }

    // XMemCompress native file: 48-byte header (magic 0FF512ED, ..., window size
    // at +16, uncompressed size at +24 (64-bit), uncompressed block size at +40),
    // then blocks: a 32-bit compressed size, then LZX chunks, each with a 16-bit
    // compressed size (or FF, 16-bit uncompressed size, 16-bit compressed size).
    bool Unpack(const std::vector<uint8_t>& file, std::vector<uint8_t>& out, std::string& why)
    {
        if (file.size() < 48 || Be32(file.data()) != 0x0FF512EDu)
        {
            out = file;   // not compressed
            return true;
        }
        const uint8_t* h = file.data();
        uint32_t window = Be32(h + 16);
        uint64_t total = uint64_t(Be32(h + 24)) << 32 | Be32(h + 28);
        uint32_t blockOut = Be32(h + 40);
        uint32_t bits = 0;
        while (bits < 32 && (1u << bits) < window)
            bits++;
        if (window < 0x8000 || window > 0x200000 || (1u << bits) != window || total == 0 || total > 64u << 20 ||
            blockOut == 0)
        {
            char b[128];
            std::snprintf(b, sizeof(b), "unexpected header (window %X, size %llu, block %X)", window,
                          (unsigned long long)total, blockOut);
            why = b;
            return false;
        }
        size_t pos = 48;
        while (pos + 4 <= file.size() && out.size() < total)
        {
            size_t blockSize = Be32(file.data() + pos);
            pos += 4;
            size_t end = std::min(file.size(), pos + blockSize);
            std::vector<uint8_t> stream;
            size_t want = 0;
            size_t p = pos;
            while (p + 2 <= end)
            {
                uint32_t csize, usize = 0x8000;
                if (file[p] == 0xFF)
                {
                    if (p + 5 > end)
                        break;
                    usize = Be16(&file[p + 1]);
                    csize = Be16(&file[p + 3]);
                    p += 5;
                }
                else
                {
                    csize = Be16(&file[p]);
                    p += 2;
                }
                if (csize == 0 || p + csize > end)
                    break;
                stream.insert(stream.end(), file.begin() + p, file.begin() + p + csize);
                p += csize;
                want += usize;
            }
            want = std::min<size_t>(want, total - out.size());
            if (!Lzx(stream, want, bits, out))
            {
                why = "LZX error in block at " + std::to_string(pos - 4);
                return !out.empty();
            }
            pos = end;
        }
        return true;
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
        sh::Log("Blood colour: %s, %zu bytes -> %zu unpacked%s%s", name.c_str(), file.size(), out.size(),
                ok ? "" : " - ", why.c_str());
        if (out.empty())
            return;
        std::lock_guard lock(s_lock);
        s_files.push_back(std::move(out));
        s_isBlood.clear();   // look at every shader again
        xe::gpu::sh_pixel_recolour.store(&Recolour);
    }
}
#endif
