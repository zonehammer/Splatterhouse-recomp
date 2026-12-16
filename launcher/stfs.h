// Xbox 360 content packages (STFS: "LIVE", "PIRS" and "CON " files), read-only:
// the header's title ID, content type and display name, and the files inside,
// unpacked to a folder. Used by the launcher's Add DLC.
//
// Layout (as Xenia's stfs_container_device and the community's STFS notes):
// the header (its size at 0x340) is followed by 4 KB blocks. Every 170 data
// blocks there is a level-0 hash table (one block, or two copies for packages
// whose volume descriptor's block separation bit 0 is clear), every 170*170 a
// level-1 table, and so on. A hash entry (0x18 bytes: SHA-1, status, the next
// block as 24-bit big endian) chains a file's blocks. The file table (0x40-byte
// entries) lists files and folders, each entry's parent as an index.
#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace sh::stfs
{
    namespace fs = std::filesystem;

    struct Package
    {
        uint32_t titleId = 0, contentType = 0;
        std::u16string displayName;
        std::string error;   // why it couldn't be read, if it couldn't
    };

    class Reader
    {
    public:
        explicit Reader(const fs::path& file) : m_in(file, std::ios::binary)
        {
            if (!m_in)
            {
                m_info.error = "it couldn't be opened";
                return;
            }
            m_in.seekg(0, std::ios::end);
            m_size = uint64_t(m_in.tellg());
            uint8_t h[0x1000] = {};
            if (m_size < 0xA000 || !Read(0, h, sizeof h))
            {
                m_info.error = "it's too small to be a content package";
                return;
            }
            if (std::memcmp(h, "LIVE", 4) && std::memcmp(h, "PIRS", 4) && std::memcmp(h, "CON ", 4))
            {
                m_info.error = "it isn't an Xbox 360 content package (LIVE, PIRS or CON)";
                return;
            }
            m_info.contentType = Be32(h + 0x344);
            m_info.titleId = Be32(h + 0x360);
            for (int i = 0; i < 0x40; i++)
            {
                char16_t c = char16_t(h[0x411 + i * 2] << 8 | h[0x412 + i * 2]);
                if (!c)
                    break;
                m_info.displayName.push_back(c);
            }
            if (Be32(h + 0x3A9) != 0)
            {
                m_info.error = "it's an SVOD package (a large game or video), not STFS";
                return;
            }
            const uint8_t* vd = h + 0x379;
            m_sex = (~vd[2]) & 1;   // 1: two copies of each hash table
            m_separation = vd[2];
            m_tableBlocks = uint32_t(vd[3] | vd[4] << 8);
            m_tableStart = uint32_t(vd[5] | vd[6] << 8 | vd[7] << 16);
            m_allocated = Be32(vd + 0x1C);
            m_firstHash = (uint64_t(Be32(h + 0x340)) + 0xFFF) & ~uint64_t(0xFFF);
            m_topLevel = m_allocated <= 0xAA ? 0 : m_allocated <= 0x70E4 ? 1 : 2;
            m_ok = true;
        }

        bool Ok() const { return m_ok; }
        const Package& Info() const { return m_info; }

        // Unpacks every file into `to` (made as needed). False with Info().error set if it can't.
        bool ExtractTo(const fs::path& to)
        {
            if (!m_ok)
                return false;
            struct Entry { std::string name; bool dir; uint32_t start, blocks, size; uint16_t parent; bool contiguous; };
            std::vector<Entry> entries;
            uint32_t block = m_tableStart;
            for (uint32_t t = 0; t < m_tableBlocks && t < 0x1000; t++)
            {
                uint8_t b[0x1000];
                if (!ReadBlock(block, b))
                    return Fail("its file table can't be read");
                for (int i = 0; i < 0x40; i++)
                {
                    const uint8_t* e = b + i * 0x40;
                    if (!e[0])
                        break;
                    Entry x;
                    x.name.assign(reinterpret_cast<const char*>(e), std::min<size_t>(e[0x28] & 0x3F, 0x28));
                    x.dir = (e[0x28] & 0x80) != 0;
                    x.contiguous = (e[0x28] & 0x40) != 0;
                    x.blocks = uint32_t(e[0x29] | e[0x2A] << 8 | e[0x2B] << 16);
                    x.start = uint32_t(e[0x2F] | e[0x30] << 8 | e[0x31] << 16);
                    x.parent = uint16_t(e[0x32] << 8 | e[0x33]);
                    x.size = Be32(e + 0x34);
                    entries.push_back(x);
                }
                uint32_t next;
                if (!NextBlock(block, next))
                    return Fail("its file table can't be read");
                block = next;
            }
            if (entries.empty())
                return Fail("it has no files");
            // Paths: each entry's parent is an index in the table (0xFFFF = the top).
            std::vector<fs::path> paths(entries.size());
            for (size_t i = 0; i < entries.size(); i++)
            {
                fs::path p = Safe(entries[i].name);
                if (p.empty())
                    return Fail("it has a file with an unusable name");
                uint16_t parent = entries[i].parent;
                for (int depth = 0; parent != 0xFFFF; depth++)
                {
                    if (parent >= entries.size() || depth > 64)
                        return Fail("its folder list is damaged");
                    fs::path up = Safe(entries[parent].name);
                    if (up.empty())
                        return Fail("it has a folder with an unusable name");
                    p = up / p;
                    parent = entries[parent].parent;
                }
                paths[i] = to / p;
            }
            std::error_code ec;
            fs::create_directories(to, ec);
            for (size_t i = 0; i < entries.size(); i++)
            {
                const Entry& e = entries[i];
                if (e.dir)
                {
                    fs::create_directories(paths[i], ec);
                    continue;
                }
                fs::create_directories(paths[i].parent_path(), ec);
                std::ofstream out(paths[i], std::ios::binary | std::ios::trunc);
                if (!out)
                    return Fail("a file couldn't be written: " + paths[i].filename().string());
                uint32_t left = e.size, b = e.start;
                uint8_t data[0x1000];
                for (uint32_t n = 0; left; n++)
                {
                    if (n > 0x1000000 || !ReadBlock(b, data))
                        return Fail("the data of " + e.name + " can't be read");
                    uint32_t take = std::min<uint32_t>(left, 0x1000);
                    out.write(reinterpret_cast<const char*>(data), take);
                    left -= take;
                    if (!left)
                        break;
                    if (e.contiguous)
                        b++;
                    else if (!NextBlock(b, b))
                        return Fail("the data of " + e.name + " can't be read");
                }
                if (!out)
                    return Fail("a file couldn't be written: " + paths[i].filename().string());
            }
            return true;
        }

    private:
        static uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

        static fs::path Safe(const std::string& n)
        {
            if (n.empty() || n == "." || n == ".." || n.find_first_of("/\\:*?\"<>|") != std::string::npos)
                return {};
            for (unsigned char c : n)
                if (c < 0x20)
                    return {};
            return fs::path(n);   // (ASCII in practice)
        }

        bool Fail(const std::string& why)
        {
            m_info.error = why;
            return false;
        }

        bool Read(uint64_t at, void* to, size_t n)
        {
            if (at + n > m_size)
                return false;
            m_in.clear();
            m_in.seekg(std::streamoff(at));
            m_in.read(reinterpret_cast<char*>(to), std::streamsize(n));
            return bool(m_in);
        }

        // Data block -> its block in the file, past the hash tables before it.
        uint64_t Backing(uint32_t b) const
        {
            uint64_t r = (uint64_t((b + 0xAA) / 0xAA) << m_sex) + b;
            if (b < 0xAA)
                return r;
            if (b < 0x70E4)
                return r + (uint64_t((b + 0x70E4) / 0x70E4) << m_sex);
            return (uint64_t(1) << m_sex) + r + (uint64_t((b + 0x70E4) / 0x70E4) << m_sex);
        }

        bool ReadBlock(uint32_t b, uint8_t* to)
        {
            if (b >= 0xFFFFFF)
                return false;
            return Read(m_firstHash + (Backing(b) << 12), to, 0x1000);
        }

        // The level-0 hash table holding block b's entry.
        uint64_t Level0Table(uint32_t b) const
        {
            if (b < 0xAA)
                return 0;
            uint64_t step0 = m_sex ? 0xAC : 0xAB;
            uint64_t n = (b / 0xAA) * step0 + (uint64_t(b / 0x70E4 + 1) << m_sex);
            if (b < 0x70E4)
                return n;
            return n + (uint64_t(1) << m_sex);
        }

        uint64_t Level1Table(uint32_t b) const
        {
            if (b < 0x70E4)
                return m_sex ? 0xAC : 0xAB;
            uint64_t step1 = m_sex ? 0x723A : 0x718F;
            return (uint64_t(1) << m_sex) + (b / 0x70E4) * step1;
        }

        // The next block of a chain, from block b's hash entry (the active copy
        // of its table, in packages that keep two).
        bool NextBlock(uint32_t b, uint32_t& next)
        {
            uint64_t at = m_firstHash + (Level0Table(b) << 12) + (b % 0xAA) * 0x18;
            if (m_sex)
            {
                if (m_topLevel == 0)
                    at += uint64_t(m_separation & 2) << 11;
                else
                {
                    // Which copy is active is in the level-1 entry's status.
                    uint64_t l1 = m_firstHash + (Level1Table(b) << 12) + ((b / 0xAA) % 0xAA) * 0x18;
                    if (m_topLevel == 1)
                        l1 += uint64_t(m_separation & 2) << 11;
                    uint8_t status;
                    if (!Read(l1 + 0x14, &status, 1))
                        return false;
                    at += uint64_t(status & 0x40) << 6;
                }
            }
            uint8_t e[0x18];
            if (!Read(at, e, sizeof e))
                return false;
            next = uint32_t(e[0x15]) << 16 | uint32_t(e[0x16]) << 8 | e[0x17];
            return true;
        }

        std::ifstream m_in;
        uint64_t m_size = 0, m_firstHash = 0;
        uint32_t m_sex = 0, m_tableBlocks = 0, m_tableStart = 0, m_allocated = 0;
        uint8_t m_separation = 0;
        int m_topLevel = 0;
        bool m_ok = false;
        Package m_info;
    };
}
