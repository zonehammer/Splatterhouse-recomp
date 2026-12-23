// Splatterhouse: Rick as the player painted him in the launcher (Customise Game > Rick's look).
//
// The launcher keeps the paint in <hdd>\rick\rick.paint. When the game opens one of Rick's
// models (himself, his torn off arm, the pieces he bursts into, or the head that comes with
// a mask), it gets a copy with those colours in (launcher/rickfile.h). The copies are kept
// in <hdd>\rick\game and made anew when the paint or the file changes. The disc's files
// and the DLC stay as they are, and nothing runs while playing.
#include "game.h"

#if GAME_SH
#include "../../launcher/rickfile.h"
#include "log.h"

#include <cstdio>
#include <map>
#include <mutex>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    constexpr char kMade[] = "1";   // of these copies: change it when rickfile.h colours differently

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(tolower(c)); });
        return s;
    }

    bool IsRick(const fs::path& host)
    {
        const std::string name = Lower(host.filename().string());
        if (name.size() < 5 || name.compare(name.size() - 4, 4, ".nif"))
            return false;
        return name == "rick.nif" || name == "weapon_rick_arm_left.nif" || name == "rick_gorebody.nif" ||
               Lower(host.parent_path().parent_path().filename().string()) == "dlc_heads";
    }

    // Changes when the file does.
    std::string Stamp(const fs::path& file)
    {
        std::error_code ec;
        const auto size = fs::file_size(file, ec);
        if (ec)
            return {};
        const auto time = fs::last_write_time(file, ec).time_since_epoch().count();   // 128 bits wide in some libraries
        return std::to_string(size) + "." + std::to_string(static_cast<long long>(time));
    }
}

namespace sh::ricklook
{
    // The file to open for `host`: the painted copy of a model of Rick, else `host`.
    fs::path Substitute(const fs::path& host, const fs::path& hddDir)
    {
        if (!IsRick(host))
            return host;
        static std::mutex lock;
        static std::map<fs::path, fs::path> known;   // this run's
        std::lock_guard hold(lock);
        if (auto it = known.find(host); it != known.end())
            return it->second;

        const fs::path paintFile = rick::PaintFile(hddDir);
        const std::string paintStamp = Stamp(paintFile), hostStamp = Stamp(host);
        if (hostStamp.empty())
            return host;
        fs::path& use = known[host] = host;
        if (paintStamp.empty())
            return use;   // Rick as he was

        // <name>-<which file>.nif, and beside it what it was made from.
        uint64_t which = 0xcbf29ce484222325ull;
        for (char c : Lower(host.generic_string()))
            which = (which ^ uint8_t(c)) * 0x100000001b3ull;
        char number[20];
        std::snprintf(number, sizeof(number), "-%016llx", static_cast<unsigned long long>(which));
        const std::string name = Lower(host.stem().string());
        const fs::path copy = hddDir / "rick" / "game" / (name + number + ".nif"), note = fs::path(copy).replace_extension(".txt");
        const std::string from = std::string(kMade) + " " + paintStamp + " " + hostStamp;
        const mask::Bytes noted = mask::ReadFile(note);
        std::error_code ec;
        if (std::string(noted.begin(), noted.end()) == from + " " + Stamp(copy))
        {
            Log("Rick's look: %s from %s", name.c_str(), copy.filename().string().c_str());
            return use = copy;
        }

        static rick::Paint paint;
        static bool read = false, good = false;
        if (!read)
            read = true, good = paint.Load(paintFile);
        if (!good)
        {
            Log("Rick's look: rick.paint can't be read, %s left as it is", name.c_str());
            return use;
        }
        rick::Rick model;
        mask::Bytes painted;
        fs::remove(note, ec);
        if (!model.Repaint(mask::ReadFile(host), paint, painted))
            Log("Rick's look: nothing to change in %s", name.c_str());
        else if (!mask::WriteFile(copy, painted.data(), painted.size()))
        {
            Log("Rick's look: can't write %s, left as it is", copy.string().c_str());
            fs::remove(copy, ec);
        }
        else
        {
            const std::string all = from + " " + Stamp(copy);
            mask::WriteFile(note, all.data(), all.size());
            Log("Rick's look: made %s for %s", copy.filename().string().c_str(), name.c_str());
            use = copy;
        }
        return use;
    }
}
#endif
