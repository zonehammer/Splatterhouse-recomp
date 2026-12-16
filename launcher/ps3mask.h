// The PS3 version's exclusive mask, taken from the player's own PS3 copy and
// added as a mask pack (like the DLC masks) by the launcher's Add DLC.
//
// Input: a decrypted PS3 disc image (.iso; ISO 9660) or the disc's
// PS3_GAME/USRDIR/DATA/ARCHIVE.PSARC. The game's data is one PSARC archive
// (zlib, 64 KB blocks; the first entry is the list of names). Two files are
// used: dlc_heads/ps3/dlc_ps3_mask.nif (the mask model) and
// swf/frontend/mask_unlockable/ps3/mask_ps3.dds (its picture in the mask menu).
//
// The model is a Gamebryo 20.5 NIF exported for the PS3 (big endian). The 360
// game loads it as it is, except its textures: on the PS3 they are
// NiPersistentSrcTextureRendererData blocks (platform 2), which the 360 can't
// use. Their DXT data is byte for byte what the 360's own NIFs hold in
// NiPixelData (rick_mask_base and the others are identical), so each becomes
// an NiPixelData with the same pixels, without the PS3-only fields (an id
// before the mipmap list, Pad Num Pixels, Platform), and each NiSourceTexture's
// last byte (Persist Render Data) is cleared - left set, the 360 loader looked
// for the PS3 data and crashed.
//
// The pack: <content>\PS3MASK\info.xml, ps3_mask\dlc_heads\xbox360\dlc_ps3_mask.nif,
// ps3_mask\swf\frontend\ps3_mask\mask_ps3.dds, ps3_mask\localization\dlc\ps3_mask\<language>.xml,
// and PS3MASK.name (UTF-16) beside the folder.
#pragma once
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace sh::ps3mask
{
    namespace fs = std::filesystem;

    inline uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
    inline uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
    inline uint32_t Le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | p[2] << 16 | p[1] << 8 | p[0]; }
    inline uint64_t Be40(const uint8_t* p) { return uint64_t(p[0]) << 32 | Be32(p + 1); }
    inline void PutBe32(std::vector<uint8_t>& v, uint32_t x)
    {
        v.push_back(uint8_t(x >> 24)); v.push_back(uint8_t(x >> 16)); v.push_back(uint8_t(x >> 8)); v.push_back(uint8_t(x));
    }

    class Source
    {
    public:
        explicit Source(const fs::path& p) : m_in(p, std::ios::binary) {}
        bool Read(uint64_t off, void* to, size_t n)
        {
            m_in.clear();
            m_in.seekg(std::streamoff(off));
            return bool(m_in.read(static_cast<char*>(to), std::streamsize(n)));
        }
        explicit operator bool() const { return bool(m_in); }
    private:
        std::ifstream m_in;
    };

    // Where ARCHIVE.PSARC starts in an ISO 9660 image (its extents follow each other).
    inline bool FindPsarcInIso(Source& in, uint64_t& at, std::string& error)
    {
        uint8_t pvd[2048];
        if (!in.Read(16 * 2048, pvd, sizeof pvd) || std::memcmp(pvd + 1, "CD001", 5))
        {
            error = "it isn't a disc image (no ISO 9660 volume)";
            return false;
        }
        uint32_t lba = Le32(pvd + 156 + 2), size = Le32(pvd + 156 + 10);
        const char* path[] = { "PS3_GAME", "USRDIR", "DATA", "ARCHIVE.PSARC" };
        for (int depth = 0; depth < 4; depth++)
        {
            if (size > (16u << 20))
                break;
            std::vector<uint8_t> dir(size);
            if (!in.Read(uint64_t(lba) * 2048, dir.data(), size))
                break;
            bool found = false;
            for (uint32_t i = 0; i < size;)
            {
                uint8_t len = dir[i];
                if (!len)
                {
                    i = (i / 2048 + 1) * 2048;
                    continue;
                }
                if (i + len > size || len < 34)
                    break;
                std::string name(reinterpret_cast<const char*>(&dir[i + 33]), dir[i + 32]);
                if (auto semi = name.find(';'); semi != std::string::npos)
                    name.resize(semi);
                if (_stricmp(name.c_str(), path[depth]) == 0)
                {
                    lba = Le32(&dir[i + 2]);
                    size = Le32(&dir[i + 10]);
                    found = true;
                    break;
                }
                i += len;
            }
            if (!found)
            {
                error = "it isn't a Splatterhouse PS3 disc (no PS3_GAME\\USRDIR\\DATA\\ARCHIVE.PSARC)";
                return false;
            }
        }
        at = uint64_t(lba) * 2048;
        return true;
    }

    class Psarc
    {
    public:
        Psarc(Source& in, uint64_t base) : m_in(in), m_base(base) {}

        bool Open(std::string& error)
        {
            uint8_t h[32];
            if (!m_in.Read(m_base, h, sizeof h) || std::memcmp(h, "PSAR", 4))
            {
                error = "its game archive can't be read - a disc image straight from a PS3 dump is encrypted: "
                        "use the decrypted image (.dec.iso) or ARCHIVE.PSARC from the game's files";
                return false;
            }
            if (std::memcmp(h + 8, "zlib", 4))
            {
                error = "its game archive isn't zlib-compressed (not the Splatterhouse PS3 archive)";
                return false;
            }
            uint32_t tocLen = Be32(h + 12), entSize = Be32(h + 16), count = Be32(h + 20);
            m_block = Be32(h + 24);
            if (tocLen > (64u << 20) || entSize < 30 || !count || m_block < 1024 || m_block > (1u << 24))
            {
                error = "its game archive has an unexpected layout";
                return false;
            }
            m_toc.resize(tocLen);
            if (!m_in.Read(m_base, m_toc.data(), tocLen))
            {
                error = "its game archive is cut short";
                return false;
            }
            m_entries.resize(count);
            for (uint32_t i = 0; i < count; i++)
            {
                const uint8_t* e = &m_toc[32 + size_t(i) * entSize];
                m_entries[i] = { Be32(e + 16), Be40(e + 20), Be40(e + 25) };
            }
            size_t zstart = 32 + size_t(count) * entSize;
            m_width = m_block <= 0x10000 ? 2 : m_block <= 0x1000000 ? 3 : 4;
            for (size_t o = zstart; o + m_width <= tocLen; o += m_width)
            {
                uint32_t z = 0;
                for (int k = 0; k < m_width; k++)
                    z = z << 8 | m_toc[o + k];
                m_zsizes.push_back(z);
            }
            std::vector<uint8_t> names;
            if (!Entry(0, names))
            {
                error = "its game archive's file list can't be read";
                return false;
            }
            std::string all(names.begin(), names.end()), line;
            for (char c : all)
            {
                if (c == '\n')
                {
                    m_names.push_back(line);
                    line.clear();
                }
                else if (c != '\r')
                    line += c;
            }
            if (!line.empty())
                m_names.push_back(line);
            return true;
        }

        // A file by its name in the archive (e.g. "/dlc_heads/ps3/dlc_ps3_mask.nif"), case-insensitively.
        bool File(const char* name, std::vector<uint8_t>& out)
        {
            for (size_t i = 0; i < m_names.size() && i + 1 < m_entries.size(); i++)
                if (_stricmp(m_names[i].c_str(), name) == 0)
                    return Entry(uint32_t(i + 1), out);
            return false;
        }

    private:
        struct EntryInfo
        {
            uint32_t zindex;
            uint64_t size, offset;
        };

        bool Entry(uint32_t i, std::vector<uint8_t>& out)
        {
            const EntryInfo& e = m_entries[i];
            if (e.size > (256u << 20))
                return false;
            out.clear();
            out.reserve(size_t(e.size));
            uint64_t at = m_base + e.offset;
            std::vector<uint8_t> packed, block(m_block);
            for (uint32_t z = e.zindex; out.size() < e.size; z++)
            {
                if (z >= m_zsizes.size())
                    return false;
                uint32_t want = uint32_t(std::min<uint64_t>(m_block, e.size - out.size()));
                uint32_t stored = m_zsizes[z] ? m_zsizes[z] : m_block;
                packed.resize(stored);
                if (!m_in.Read(at, packed.data(), stored))
                    return false;
                at += stored;
                bool zlib = stored < want && packed.size() >= 2 && packed[0] == 0x78;
                if (zlib)
                {
                    int got = stbi_zlib_decode_buffer(reinterpret_cast<char*>(block.data()), int(m_block),
                                                      reinterpret_cast<const char*>(packed.data()), int(stored));
                    if (got != int(want))
                        return false;
                    out.insert(out.end(), block.begin(), block.begin() + want);
                }
                else
                    out.insert(out.end(), packed.begin(), packed.begin() + std::min<size_t>(want, packed.size()));
            }
            return true;
        }

        Source& m_in;
        uint64_t m_base;
        uint32_t m_block = 0;
        int m_width = 2;
        std::vector<uint8_t> m_toc;
        std::vector<EntryInfo> m_entries;
        std::vector<uint32_t> m_zsizes;
        std::vector<std::string> m_names;
    };

    // The PS3 mask NIF -> the same with NiPixelData textures (see the top of this file).
    inline bool ConvertNif(const std::vector<uint8_t>& d, std::vector<uint8_t>& o, std::string& error)
    {
        error = "the PS3 mask model isn't in the expected format";
        size_t nl = std::find(d.begin(), d.end(), uint8_t('\n')) - d.begin();
        size_t i = nl + 1;
        if (nl >= 128 || i + 13 > d.size() || d[i + 4] != 0)   // big endian only
            return false;
        i += 5;
        uint32_t blocks = d[i + 4] | d[i + 5] << 8 | d[i + 6] << 16 | uint32_t(d[i + 7]) << 24;   // little endian here
        i += 8;
        size_t typesAt = i;
        if (i + 2 > d.size() || blocks > 100000)
            return false;
        uint16_t ntypes = Be16(&d[i]);
        i += 2;
        std::vector<std::string> types;
        for (uint16_t t = 0; t < ntypes; t++)
        {
            if (i + 4 > d.size())
                return false;
            uint32_t len = Be32(&d[i]);
            i += 4;
            if (i + len > d.size() || len > 256)
                return false;
            types.emplace_back(reinterpret_cast<const char*>(&d[i]), len);
            i += len;
        }
        size_t idxAt = i;
        i += 2 * size_t(blocks);
        size_t sizesAt = i;
        i += 4 * size_t(blocks);
        if (i + 8 > d.size())
            return false;
        uint32_t nstr = Be32(&d[i]);
        i += 8;
        for (uint32_t s = 0; s < nstr; s++)
        {
            if (i + 4 > d.size())
                return false;
            i += 4 + Be32(&d[i]);
        }
        if (i + 4 > d.size())
            return false;
        i += 4 + 4 * size_t(Be32(&d[i]));   // groups
        size_t headerEnd = i;
        std::vector<std::vector<uint8_t>> out(blocks);
        int textures = 0;
        for (uint32_t b = 0; b < blocks; b++)
        {
            uint16_t type = Be16(&d[idxAt + 2 * b]) & 0x7FFF;
            uint32_t size = Be32(&d[sizesAt + 4 * b]);
            if (type >= ntypes || i + size > d.size())
                return false;
            const uint8_t* blk = &d[i];
            std::vector<uint8_t>& w = out[b];
            if (types[type] == "NiPersistentSrcTextureRendererData")
            {
                // Pixel format: 4 + 1 + 4 + 4 + 1 + 4 + 1 + 4 channels * 10 = 59 bytes.
                const size_t pf = 59;
                if (size < pf + 16)
                    return false;
                size_t o2 = pf;
                uint32_t palette = Be32(blk + o2), mips = Be32(blk + o2 + 4), bpp = Be32(blk + o2 + 8);
                o2 += 16;   // palette, mipmap count, bytes per pixel, the PS3 id
                if (mips > 16 || o2 + 12 * mips + 16 > size)
                    return false;
                size_t mipAt = o2;
                o2 += 12 * mips;
                uint32_t pixels = Be32(blk + o2), pad = Be32(blk + o2 + 4), faces = Be32(blk + o2 + 8);
                o2 += 16;   // pixels, pad pixels, faces, platform
                if (faces != 1 || pad < pixels || o2 + uint64_t(pad) * faces != size)
                    return false;
                w.assign(blk, blk + pf);
                PutBe32(w, palette);
                PutBe32(w, mips);
                PutBe32(w, bpp);
                w.insert(w.end(), blk + mipAt, blk + mipAt + 12 * mips);
                PutBe32(w, pixels);
                PutBe32(w, faces);
                w.insert(w.end(), blk + o2, blk + o2 + pixels);
                textures++;
            }
            else
            {
                w.assign(blk, blk + size);
                if (types[type] == "NiSourceTexture" && !w.empty())
                    w.back() = 0;   // Persist Render Data off: the textures are NiPixelData now
            }
            i += size;
        }
        if (!textures)
            return false;
        o.assign(d.begin(), d.begin() + typesAt);
        o.push_back(uint8_t(ntypes >> 8));
        o.push_back(uint8_t(ntypes));
        for (std::string t : types)
        {
            if (t == "NiPersistentSrcTextureRendererData")
                t = "NiPixelData";
            PutBe32(o, uint32_t(t.size()));
            o.insert(o.end(), t.begin(), t.end());
        }
        o.insert(o.end(), d.begin() + idxAt, d.begin() + sizesAt);
        for (auto& w : out)
            PutBe32(o, uint32_t(w.size()));
        o.insert(o.end(), d.begin() + sizesAt + 4 * size_t(blocks), d.begin() + headerEnd);
        for (auto& w : out)
            o.insert(o.end(), w.begin(), w.end());
        o.insert(o.end(), d.begin() + i, d.end());
        error.clear();
        return true;
    }

    // Is this a file the PS3 mask can come from (a disc image or the game archive)?
    inline bool IsPs3Source(const fs::path& p)
    {
        std::wstring ext = p.extension().wstring();
        for (auto& c : ext)
            c = wchar_t(towlower(c));
        return ext == L".iso" || ext == L".psarc";
    }

    inline bool WriteFile(const fs::path& p, const void* data, size_t n)
    {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        return f.write(static_cast<const char*>(data), std::streamsize(n)) && f.flush();
    }

    // Reads the mask from `source` and writes the pack into `contentDir` (the game's DLC folder).
    inline bool Import(const fs::path& source, const fs::path& contentDir, std::string& error)
    {
        Source in(source);
        if (!in)
        {
            error = "it couldn't be opened";
            return false;
        }
        uint64_t base = 0;
        std::wstring ext = source.extension().wstring();
        if (_wcsicmp(ext.c_str(), L".iso") == 0 && !FindPsarcInIso(in, base, error))
            return false;
        Psarc archive(in, base);
        if (!archive.Open(error))
            return false;
        std::vector<uint8_t> nif, dds, converted;
        if (!archive.File("/dlc_heads/ps3/dlc_ps3_mask.nif", nif) ||
            !archive.File("/swf/frontend/mask_unlockable/ps3/mask_ps3.dds", dds))
        {
            error = "the PS3 mask isn't in it (is it the Splatterhouse PS3 disc?)";
            return false;
        }
        if (!ConvertNif(nif, converted, error))
            return false;
        fs::path pack = contentDir / L"PS3MASK";
        std::error_code ec;
        fs::remove_all(pack, ec);
        const char* info =
            "<DownloadPackage>\r\n    \r\n    <TexturePack name=\"PS3 Mask\">\r\n"
            "        <BigBanner path=\"frontend/ps3_mask/mask_ps3.dds\" />\r\n"
            "        <SmallBanner path=\"frontend/ps3_mask/mask_ps3.dds\" />\r\n"
            "        <MaskGeo val=\"dlc_heads/dlc_ps3_mask.nif\" />\r\n"
            "        <FileDir path=\"ps3_mask\" />\r\n"
            "        <LocalizationDir path=\"Localization/dlc/ps3_mask\" />\r\n"
            "        <ShaderDir path=\"\" />\r\n    </TexturePack>\r\n\r\n</DownloadPackage>\r\n";
        const char* text =
            "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<LanguageDef>\r\n  <FrontEnd>\r\n"
            "    <String key=\"PS3 Mask_DESCRIPTION\" val=\"The PlayStation 3 version's exclusive mask, from your own PS3 copy.\"/>\r\n"
            "    <String key=\"PS3 Mask\" val=\"The PlayStation 3 Mask\"/>\r\n  </FrontEnd>\r\n</LanguageDef>";
        bool ok = WriteFile(pack / L"info.xml", info, std::strlen(info)) &&
                  WriteFile(pack / L"ps3_mask" / L"dlc_heads" / L"xbox360" / L"dlc_ps3_mask.nif", converted.data(), converted.size()) &&
                  WriteFile(pack / L"ps3_mask" / L"swf" / L"frontend" / L"ps3_mask" / L"mask_ps3.dds", dds.data(), dds.size());
        for (const wchar_t* lang : { L"english", L"french", L"german", L"italian", L"japanese", L"spanish" })
            ok = ok && WriteFile(pack / L"ps3_mask" / L"localization" / L"dlc" / L"ps3_mask" / (std::wstring(lang) + L".xml"),
                                 text, std::strlen(text));
        std::u16string shown = u"The PlayStation 3 Mask";
        std::vector<uint8_t> name;
        for (char16_t c : shown)
        {
            name.push_back(uint8_t(c & 0xFF));
            name.push_back(uint8_t(c >> 8));
        }
        ok = ok && WriteFile(contentDir / L"PS3MASK.name", name.data(), name.size());
        if (!ok)
        {
            error = "the mask couldn't be written to the game's DLC folder";
            fs::remove_all(pack, ec);
            return false;
        }
        return true;
    }
}
