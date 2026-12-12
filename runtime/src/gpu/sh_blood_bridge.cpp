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
#include <thread>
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

    // The game's packed files start with magic 0FF512ED; the layout after it is
    // not known for sure (a 16-byte header guess didn't decode). Diagnostic: try
    // every plausible start offset, byte order, window and chunking, and keep
    // whatever decodes; the GPU side then checks real shaders against each one,
    // so a wrong guess can't recolour anything (it just never matches).
    struct Variant
    {
        std::string tag;
        std::vector<uint8_t> data;
    };

    bool Dechunk(const uint8_t* data, size_t len, std::vector<uint8_t>& stream)
    {
        size_t p = 0;
        stream.clear();
        while (p < len)
        {
            if (p + 2 > len)
                return false;
            uint32_t csize;
            if (data[p] == 0xFF)
            {
                if (p + 5 > len)
                    return false;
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
            if (p + csize > len)
                return false;
            stream.insert(stream.end(), data + p, data + p + csize);
            p += csize;
        }
        return !stream.empty();
    }

    void UnpackAll(const std::string& name, const std::vector<uint8_t>& file, std::vector<Variant>& keep)
    {
                if (file.size() < 48 || Be32(file.data()) != 0x0FF512EDu)
            return;
        int tried = 0, kept = 0;
        for (size_t off = 8; off <= 40; off += 2)
            for (int swap = 0; swap < 2; swap++)
            {
                std::vector<uint8_t> in(file.begin() + off, file.end());
                if (swap)
                    for (size_t i = 0; i + 1 < in.size(); i += 2)
                        std::swap(in[i], in[i + 1]);
                for (int chunked = 0; chunked < 2; chunked++)
                {
                    std::vector<uint8_t> stream;
                    if (chunked && !Dechunk(in.data(), in.size(), stream))
                        continue;
                    const std::vector<uint8_t>& src = chunked ? stream : in;
                    for (uint32_t bits = 15; bits <= 17; bits++)
                    {
                        tried++;
                        std::vector<uint8_t> out;
                        int err = 0;
                        size_t cap = std::min<size_t>(src.size() * 24 + 0x10000, 4u << 20);
                        size_t got = Lzx(src.data(), src.size(), cap, bits, out, err);
                        // Only decodes that came out as Gamebryo shader caches
                        // ("NiGPUProgram..."), as the diagnostic run showed.
                        if (got < 4096 || std::memcmp(out.data(), "NiGPUPro", 8) != 0)
                            continue;
                        char tag[96];
                        std::snprintf(tag, sizeof(tag), "off %zu%s%s window %u err %d -> %zu", off,
                                      swap ? " swapped" : "", chunked ? " chunked" : "", 1u << bits, err, got);
                        sh::Log("Blood diag: %s: kept %s, starts %02X%02X%02X%02X%02X%02X%02X%02X", name.c_str(), tag,
                                out[0], out[1], out[2], out[3], out[4], out[5], out[6], out[7]);
                        if (++kept <= 24)
                            keep.push_back({ name + " " + tag, std::move(out) });
                    }
                }
            }
        sh::Log("Blood diag: %s: %d decodes tried, %d kept", name.c_str(), tried, kept);
    }

    // ---- Blood shaders ----
    std::mutex s_lock;
    std::vector<std::vector<uint8_t>> s_files;           // unpacked Blood*Material_ps caches
    std::vector<std::string> s_tags;                     // which file / decode each is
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
        // Whole-shader match first; else count 16-byte pieces found in any
        // decode, in the GPU's byte order and swapped (the game may patch a
        // few words at load, so a whole match can miss).
        bool blood = false;
        size_t which = 0;
        for (size_t i = 0; i < s_files.size(); i++)
            if (Contains(s_files[i], be.data(), be.size()))
            {
                blood = true;
                which = i;
                break;
            }
        if (!blood && dwords >= 16)
        {
            std::vector<uint8_t> le(be.size());
            for (size_t i = 0; i < dwords; i++)
                for (int b = 0; b < 4; b++)
                    le[i * 4 + b] = be[i * 4 + 3 - b];
            size_t pieces = be.size() / 16, hitBe = 0, hitLe = 0;
            for (size_t p = 0; p < pieces; p++)
                for (size_t i = 0; i < s_files.size(); i++)
                {
                    bool a = Contains(s_files[i], be.data() + p * 16, 16);
                    bool b = !a && Contains(s_files[i], le.data() + p * 16, 16);
                    if (a || b)
                    {
                        (a ? hitBe : hitLe)++;
                        which = i;
                        break;
                    }
                }
            static int s_partialLogged = 0;
            if ((hitBe || hitLe) && s_partialLogged++ < 40)
                sh::Log("Blood diag: pixel shader %016llX (%zu words): %zu/%zu pieces as is, %zu swapped",
                        (unsigned long long)hash, dwords, hitBe, pieces, hitLe);
            blood = (hitBe + hitLe) * 2 >= pieces;
        }
        s_isBlood[hash] = blood;
        if (blood && s_bloodFound++ < 24)
            sh::Log("Blood colour: pixel shader %016llX (%zu words) is a blood shader, found in %s",
                    (unsigned long long)hash, dwords, s_tags[which].c_str());
        size_t n = s_isBlood.size();
        if (n == 50 || n == 100 || n == 150 || n == 200 || n == 300 || n == 500 || n == 1000)
            sh::Log("Blood diag: %zu pixel shaders checked, %d blood, against %zu decodes", n, s_bloodFound,
                    s_files.size());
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
        std::string name = hostPath.substr(hostPath.find_last_of("/\\") + 1);
        // Off the loading thread: a few hundred trial decodes.
        std::thread([name, file = std::move(file)] {
            std::vector<Variant> keep;
            UnpackAll(name, file, keep);
            std::lock_guard lock(s_lock);
            for (auto& v : keep)
            {
                s_files.push_back(std::move(v.data));
                s_tags.push_back(v.tag == "raw" ? name + " raw" : v.tag);
            }
            s_isBlood.clear();   // look at every shader again
            xe::gpu::sh_pixel_recolour.store(&Recolour);
        }).detach();
    }
}
#endif
