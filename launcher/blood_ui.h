// The launcher's window, painted like the F1 menu in the game (gore.h has the pictures
// and the layout): the sections down the left on cracked stone, the open one's name in
// wet, dripping paint over it, Rick above a dark slab with the options, the chosen one
// slashed with blood, sliders as the game's health bar, help on a strip of bone.
// Positions are in units of a 1920 x 1080 page; K() scales them to the window.
//
// Every option is one child control of the class below, so Tab, the arrow keys and
// the mouse work as in any window. A row answers the messages of the control it
// stands for: CB_* (a list), BM_*CHECK (on / off) and TBM_* (a slider).
#pragma once

#include "gore.h"
#include "theme.h"

#include <map>
#include <memory>
#include <tuple>
#include <windowsx.h>

namespace sh::ui
{
    enum class Kind { Tab, List, Check, Slider, Button, Foot, Play, Help, Note };

    constexpr wchar_t kClass[] = L"SplatterhouseRow";
    constexpr COLORREF kHot = RGB(255, 34, 20), kBone = RGB(232, 222, 200), kAsh = RGB(196, 186, 172), kPale = RGB(255, 246, 236),
                       kDried = RGB(118, 5, 5), kFresh = RGB(205, 8, 6), kInk = RGB(34, 10, 8), kAmber = RGB(255, 190, 70);

    inline float s_k = 0.5625f;   // pixels per unit of the 1920 x 1080 layout
    inline int K(float v) { return int(std::lround(v * s_k)); }

    // ---- A picture to paint on (top-down 32-bit DIB with its own DC) ----
    struct Canvas
    {
        int w, h;
        HDC dc;
        HBITMAP bmp;
        HGDIOBJ old;
        uint8_t* bits = nullptr;
        Canvas(int w_, int h_) : w(std::max(1, w_)), h(std::max(1, h_))
        {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            dc = CreateCompatibleDC(nullptr);
            void* p = nullptr;
            bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
            bits = static_cast<uint8_t*>(p);
            old = SelectObject(dc, bmp);
            SetBkMode(dc, TRANSPARENT);
        }
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;
        ~Canvas()
        {
            SelectObject(dc, old);
            DeleteObject(bmp);
            DeleteDC(dc);
        }
        void Blend(int x, int y, COLORREF c, float a)
        {
            if (x < 0 || y < 0 || x >= w || y >= h || a <= 0 || !bits)
                return;
            a = std::min(a, 1.0f);
            uint8_t* p = bits + (size_t(y) * w + x) * 4;
            p[0] = uint8_t(p[0] + (GetBValue(c) - p[0]) * a);
            p[1] = uint8_t(p[1] + (GetGValue(c) - p[1]) * a);
            p[2] = uint8_t(p[2] + (GetRValue(c) - p[2]) * a);
        }
        void Paint(const blood::Mask& m, int x, int y, COLORREF c, float strength = 1, int columns = 1 << 30)
        {
            GdiFlush();
            for (int j = 0; j < m.h; j++)
                for (int i = 0; i < std::min(m.w, columns); i++)
                    Blend(x + i, y + j, c, m.a[size_t(j) * m.w + i] * strength);
        }
        void Paint(const blood::Image& m, int x, int y, float strength = 1)
        {
            GdiFlush();
            for (int j = 0; j < m.h; j++)
                for (int i = 0; i < m.w; i++)
                {
                    const uint8_t* p = &m.rgba[(size_t(j) * m.w + i) * 4];
                    if (p[3])
                        Blend(x + i, y + j, RGB(p[0], p[1], p[2]), p[3] / 255.0f * strength);
                }
        }
        void Line(float x0, float y0, float x1, float y1, float width, COLORREF c, float alpha)
        {
            GdiFlush();
            const float dx = x1 - x0, dy = y1 - y0, len = std::max(0.001f, std::hypot(dx, dy)), r = width * 0.5f + 1;
            for (int y = int(std::min(y0, y1) - r); y <= int(std::max(y0, y1) + r); y++)
                for (int x = int(std::min(x0, x1) - r); x <= int(std::max(x0, x1) + r); x++)
                {
                    const float px = x + 0.5f - x0, py = y + 0.5f - y0, t = std::clamp((px * dx + py * dy) / (len * len), 0.0f, 1.0f);
                    Blend(x, y, c, blood::Clamp01(width * 0.5f + 0.5f - std::hypot(px - dx * t, py - dy * t)) * alpha);
                }
        }
        // The launcher's arrow heads, as the F1 menu's.
        void Arrow(float cx, float cy, float s, int dir, COLORREF c)
        {
            GdiFlush();
            for (int y = int(cy - s); y <= int(cy + s); y++)
                for (int x = int(cx - s); x <= int(cx + s); x++)
                {
                    const float v = std::abs(y + 0.5f - cy) / (s * 0.75f), u = (x + 0.5f - cx) * dir / s;   // u: -0.6 the tail .. 0.6 the tip
                    const float front = 0.6f - 1.2f * v, back = -0.25f - 0.35f * v;
                    Blend(x, y, c, blood::Clamp01((front - u) * s * 0.6f + 0.5f) * blood::Clamp01((u - back) * s * 0.8f + 0.5f));
                }
        }
    };

    // ---- Lettering ----
    // Heavy for names and headings, plain for values and help. Drawn four times the size
    // and shrunk (Windows' own small lettering is jagged), made once for each text and size.
    enum class Face { Heavy, Plain };
    struct Ink { blood::Mask mask; int width = 0, pad = 0, middle = 0; };   // middle: of the capitals, from the top
    inline RECT DrawInk(blood::Mask& big, const std::wstring& text, Face face, int px, int spacing, int x, int y)
    {
        static const wchar_t* const kHeavy[] = { L"Impact", L"Arial Black", L"Arial", nullptr };
        static const wchar_t* const kPlain[] = { L"Segoe UI", L"Arial", nullptr };
        return theme::detail::TextMask(big.a, big.w, big.h, text.c_str(), face == Face::Heavy ? kHeavy : kPlain, px,
                                       face == Face::Heavy ? FW_NORMAL : FW_SEMIBOLD, spacing, x, y, false);
    }
    // Where the capitals of a face start and end, in parts of its size from the top of its line.
    inline std::pair<float, float> Capitals(Face face)
    {
        static std::map<Face, std::pair<float, float>> cache;
        auto [it, fresh] = cache.try_emplace(face, 0.2f, 0.9f);
        if (fresh)
        {
            blood::Mask m(200, 260);
            DrawInk(m, L"H", face, 100, 0, 40, 40);
            int first = -1, last = -1;
            for (int y = 0; y < m.h; y++)
                for (int x = 0; x < m.w; x++)
                    if (m.At(x, y) > 0.5f)
                        first = first < 0 ? y : first, last = y;
            if (first >= 0)
                it->second = { (first - 40) / 100.0f, (last + 1 - 40) / 100.0f };
        }
        return it->second;
    }
    inline const Ink& Letters(const std::wstring& text, int px, Face face)
    {
        static std::map<std::tuple<std::wstring, int, Face>, Ink> cache;
        auto [it, fresh] = cache.try_emplace({ text, px, face });
        Ink& t = it->second;
        if (!fresh || text.empty())
            return t;
        constexpr int kMore = 4;
        t.pad = px / 3 + 2;
        const int h = px * 2, w = px * int(text.size() + 2);
        blood::Mask big(w * kMore, h * kMore);
        const RECT box = DrawInk(big, text, face, px * kMore, face == Face::Heavy ? px * kMore / 24 : 0, t.pad * kMore, px * kMore / 4);
        const auto caps = Capitals(face);
        t.width = int(box.right - box.left + kMore - 1) / kMore;
        t.middle = int(std::lround(px / 4 + px * (caps.first + caps.second) * 0.5f));
        t.mask = blood::Mask(std::min(w, t.width + t.pad * 2), h);
        for (int y = 0; y < t.mask.h; y++)
            for (int x = 0; x < t.mask.w; x++)
            {
                float sum = 0;
                for (int j = 0; j < kMore; j++)
                    for (int i = 0; i < kMore; i++)
                        sum += big.At(x * kMore + i, y * kMore + j);
                t.mask.At(x, y) = std::pow(sum / (kMore * kMore), 0.85f);   // light on dark: a little fuller
            }
        return t;
    }
    // y is the middle of the capitals; smaller if it is wider than `room`. Returns the width.
    inline int Text(Canvas& c, Face face, float size, int x, int y, int room, COLORREF col, const std::wstring& text, UINT align = TA_LEFT,
                    float shadow = 0.75f)
    {
        int px = std::max(8, K(size));
        while (px > 8 && Letters(text, px, face).width > room)
            px--;
        const Ink& t = Letters(text, px, face);
        const int left = (align == TA_CENTER ? x - t.width / 2 : align == TA_RIGHT ? x - t.width : x) - t.pad, top = y - t.middle;
        if (shadow > 0)
            for (int d = 1; d <= std::max(1, K(2)); d++)
                c.Paint(t.mask, left + d, top + d, RGB(0, 0, 0), shadow);
        c.Paint(t.mask, left, top, col);
        return t.width;
    }

    inline std::wstring Upper(std::wstring s)
    {
        for (auto& c : s)
            c = wchar_t(towupper(c));
        return s;
    }

    // Wet, dripping letters (`units` tall capitals); the picture and where its text sits in it.
    struct Wet { blood::Image image; int left = 0, middle = 0, width = 0; };
    inline const Wet& Painted(const std::wstring& text, float units, float drip, gore::Rgb wet = gore::kWet)
    {
        static std::map<std::tuple<std::wstring, int, int>, Wet> cache;
        const int cap = std::max(8, K(units));
        auto [it, fresh] = cache.try_emplace({ text, cap, int(wet.r) });
        Wet& t = it->second;
        if (!fresh)
            return t;
        const auto caps = Capitals(Face::Heavy);
        const int px = int(cap / std::max(0.3f, caps.second - caps.first)), pad = cap / 4;
        blood::Mask big((px * int(text.size() + 1) + pad * 2) * 2, int(cap * (1.5f + drip) + pad) * 2);
        const RECT box = DrawInk(big, text, Face::Heavy, px * 2, px / 16, pad * 2, pad * 2 - int(px * 2 * caps.first));
        t.width = int(box.right - box.left) / 2;
        blood::Mask m(std::min(big.w / 2, t.width + pad * 2), big.h / 2);
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++)
                m.At(x, y) = (big.At(x * 2, y * 2) + big.At(x * 2 + 1, y * 2) + big.At(x * 2, y * 2 + 1) + big.At(x * 2 + 1, y * 2 + 1)) * 0.25f;
        t.left = pad, t.middle = pad + cap / 2;
        t.image = gore::Painted(std::move(m), float(cap), pad + cap, 7 + uint32_t(text.size()) * 3, drip, true, wet);
        return t;
    }

    // ---- Pictures used again and again ----
    inline const blood::Image& Slash(int w, int h, uint32_t seed, gore::Rgb wet, float solid = 1.25f, int drips = 0)
    {
        static std::map<std::tuple<int, int, uint32_t, int>, blood::Image> cache;
        blood::Image& m = cache[{ w, h, seed, int(wet.r) }];
        if (!m.w)
            m = gore::Slash(std::max(8, w), std::max(8, h), s_k, seed, wet, solid, drips);
        return m;
    }

    // ---- The page behind it all ----
    inline std::unique_ptr<Canvas> s_page, s_wall;   // without / with the open section's name

    // The picture's place: the right of the page, all of its height.
    constexpr float kArtX = 690, kArtW = 1230, kArtH = 1080;
    // art: kArtW x kArtH units, or null.
    inline void PaintWall(HBITMAP art)
    {
        s_page = std::make_unique<Canvas>(K(1920), K(1080));
        s_wall = std::make_unique<Canvas>(K(1920), K(1080));
        if (!s_page->bits)
            return;
        gore::Art picture;
        DIBSECTION d{};
        if (art && GetObjectW(art, sizeof(d), &d) && d.dsBm.bmBits && d.dsBm.bmBitsPixel == 32)
            picture = { static_cast<const uint8_t*>(d.dsBm.bmBits), int(d.dsBm.bmWidth), int(d.dsBm.bmHeight), int(d.dsBm.bmWidthBytes), K(kArtX) };
        s_page->Paint(gore::Page(s_page->w, s_page->h, s_k, picture, false), 0, 0);
    }
    inline void PaintSection(const std::wstring& name)
    {
        if (!s_page || !s_wall)
            return;
        Canvas& c = *s_wall;
        BitBlt(c.dc, 0, 0, c.w, c.h, s_page->dc, 0, 0, SRCCOPY);
        Text(c, Face::Heavy, 30, K(gore::kHeadX + 4), K(52), K(700), kBone, L"SPLATTERHOUSE RECOMPILED");
        const std::wstring text = Upper(name);
        float size = gore::kHeadSize;   // smaller for long names
        const auto caps = Capitals(Face::Heavy);
        while (size > 60 && Letters(text, std::max(8, K(size / (caps.second - caps.first))), Face::Heavy).width > K(800))
            size -= 4;
        const Wet& t = Painted(text, size, 0.62f);
        c.Paint(t.image, K(gore::kHeadX) - t.left, K(gore::kHeadY) - t.middle);
    }

    // ---- Rows ----
    struct RowData
    {
        Kind kind = Kind::Button;
        std::wstring button, help, suffix;
        std::vector<std::wstring> items;
        int value = 0, lo = 0, hi = 100;
        bool on = false;   // a tab: its section is the open one
        bool dragging = false;
        long swatch = -1;               // a button that stands for a colour: shown instead of its word
        std::function<void()> changed;  // called when the player changes the value
    };
    inline RowData* Data(HWND h) { return reinterpret_cast<RowData*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

    inline HWND s_lit = nullptr, s_help = nullptr;   // the chosen row; where its help goes
    inline std::wstring s_sectionHelp;

    inline void Light(HWND row)
    {
        if (row == s_lit)
            return;
        HWND before = s_lit;
        s_lit = row;
        for (HWND h : { before, row })
            if (h && IsWindow(h))
                InvalidateRect(h, nullptr, FALSE);
        RowData* d = row ? Data(row) : nullptr;
        if (s_help)
            SetWindowTextW(s_help, d && !d->help.empty() ? d->help.c_str() : s_sectionHelp.c_str());
    }

    inline std::wstring TextOf(HWND h)
    {
        std::wstring s(size_t(GetWindowTextLengthW(h)) + 1, L'\0');
        s.resize(size_t(GetWindowTextW(h, s.data(), int(s.size()))));
        return s;
    }

    // Where a row's value starts and how wide it is; how long a slider's bar is.
    constexpr float kRowW = gore::kRowW, kRowH = gore::kRowH, kValueX = gore::kValueX, kValueW = gore::kValueW, kSmearW = gore::kBarW;

    inline const blood::Image& Eyes(int h, bool on)
    {
        static std::map<std::pair<int, bool>, blood::Image> cache;
        blood::Image& m = cache[{ h, on }];
        if (!m.w)
            m = gore::Eyes(std::max(6, h), on);
        return m;
    }
    // The game's health bar, filled as far as `part`.
    inline void PaintBar(Canvas& c, int x, int mid, float part, bool enabled)
    {
        const int w = K(gore::kBarW), h = std::max(8, K(gore::kBarH)), pad = K(10), top = mid - h / 2;
        static blood::Image trough, energy, notch, marker;
        if (!trough.w)
        {
            trough = gore::Trough(w, h, pad), energy = gore::Energy(w, h);
            notch = gore::Wedge(K(6) + int(h * gore::kBarLean), h, 5);
            marker = gore::Wedge(K(13) + int((h + K(12)) * gore::kBarLean), h + K(12), 8);
        }
        const float dim = enabled ? 1.0f : 0.4f;
        c.Paint(trough, x - pad, top - pad, dim);
        GdiFlush();
        for (int y = 0; y < h; y++)
        {
            const float end = gore::BarEnd(part, float(w), float(h), (y + 0.5f) / h);
            for (int i = 0; i < w && i < end; i++)
            {
                const uint8_t* p = &energy.rgba[(size_t(y) * w + i) * 4];
                c.Blend(x + i, top + y, RGB(p[0], p[1], p[2]), p[3] / 255.0f * dim * std::min(1.0f, end - i));
            }
        }
        for (int i = 1; i < 4; i++)
            c.Paint(notch, x + int((w - h * gore::kBarLean) * i / 4) - K(3), top, 0.85f * dim);
        const float lean = h * gore::kBarLean;
        c.Paint(marker, x + int((w - lean) * std::clamp(part, 0.0f, 1.0f) + lean / 2) - marker.w / 2, mid - marker.h / 2, dim);
    }

    inline void PaintRow(HWND hwnd, Canvas& c)
    {
        RowData& d = *Data(hwnd);
        RECT r;
        GetWindowRect(hwnd, &r);
        MapWindowPoints(nullptr, GetParent(hwnd), reinterpret_cast<POINT*>(&r), 2);
        if (s_wall)
            BitBlt(c.dc, 0, 0, c.w, c.h, s_wall->dc, r.left, r.top, SRCCOPY);
        const bool enabled = IsWindowEnabled(hwnd), lit = hwnd == s_lit && enabled;
        const int mid = c.h / 2;
        const std::wstring text = TextOf(hwnd);

        if (d.kind == Kind::Help)
        {
            // Dark on the strip of bone: one line, or two smaller ones.
            if (Letters(text, std::max(8, K(26)), Face::Plain).width <= c.w)
                Text(c, Face::Plain, 26, 0, mid, c.w, kInk, text, TA_LEFT, 0);
            else
            {
                size_t cut = text.rfind(L' ', text.size() / 2 + 6);
                cut = cut == std::wstring::npos ? text.size() : cut;
                const std::wstring one = text.substr(0, cut), two = cut < text.size() ? text.substr(cut + 1) : L"";
                const int wide = std::max(Letters(one, K(22), Face::Plain).width, Letters(two, K(22), Face::Plain).width);
                const float size = wide > c.w ? std::max(14.0f, 22.0f * c.w / wide) : 22.0f;
                Text(c, Face::Plain, size, 0, mid - K(12), c.w, kInk, one, TA_LEFT, 0);
                Text(c, Face::Plain, size, 0, mid + K(13), c.w, kInk, two, TA_LEFT, 0);
            }
            return;
        }
        if (d.kind == Kind::Note)
        {
            Text(c, Face::Plain, 21, 0, mid, c.w, kAsh, text);
            return;
        }
        if (d.kind == Kind::Tab)
        {
            const std::wstring name = Upper(text);
            if (d.on)
            {
                c.Paint(Slash(c.w - K(26), c.h - K(2), 71, lit ? gore::Rgb{ 232, 16, 12 } : gore::Rgb{ 176, 9, 8 }, 1.5f, 6), 0, K(1));
                const blood::Image& eyes = Eyes(K(30), true);
                c.Paint(eyes, K(40), mid - K(7) - eyes.h / 2);
                Text(c, Face::Heavy, 50, K(142), mid - K(7), c.w - K(170), kPale, name);
            }
            else
                Text(c, Face::Heavy, 42, K(62), mid - K(4), c.w - K(80), lit ? kHot : kBone, name);
            return;
        }
        if (d.kind == Kind::Foot)
        {
            c.Paint(Slash(c.w, c.h - K(4), 200, lit ? gore::Rgb{ 226, 14, 10 } : gore::kClot, 1.9f), 0, K(2));
            Text(c, Face::Heavy, 28, c.w / 2 - K(4), mid, c.w - K(50), enabled ? lit ? RGB(255, 255, 255) : kBone : theme::kDisabled, Upper(text), TA_CENTER);
            return;
        }
        if (d.kind == Kind::Play)
        {
            c.Paint(Slash(c.w, c.h, 18, !enabled ? gore::Rgb{ 62, 44, 42 } : lit ? gore::Rgb{ 236, 18, 12 } : gore::Rgb{ 178, 9, 8 }, 1.6f, 7), 0, 0);
            Text(c, Face::Heavy, 74, c.w / 2 - K(12), int(c.h * 0.41f), c.w - K(60), enabled ? kPale : theme::kDisabled, Upper(text), TA_CENTER, 0.9f);
            return;
        }

        // An option.
        const int valueX = K(kValueX), valueW = K(kValueW), centre = valueX + valueW / 2;
        if (lit)
            c.Paint(Slash(c.w, c.h, 18, { 200, 10, 8 }, 1.5f), 0, 0);
        Text(c, Face::Heavy, lit ? 33.0f : 30.0f, K(34), mid, valueX - K(44), !enabled ? theme::kDisabled : lit ? kPale : kBone, Upper(text));
        const COLORREF ink = lit ? RGB(255, 255, 255) : kAsh;
        if (d.kind == Kind::Slider)
        {
            PaintBar(c, valueX, mid, float(d.value - d.lo) / float(std::max(1, d.hi - d.lo)), enabled);
            Text(c, Face::Heavy, 29, valueX + valueW - K(16), mid, K(130), ink, std::to_wstring(d.value) + d.suffix, TA_RIGHT);
            return;
        }
        if (d.kind == Kind::Button)
        {
            if (d.swatch >= 0)
            {
                const int sw = K(190), sh = K(30);
                c.Line(float(centre - sw / 2), float(mid), float(centre + sw / 2), float(mid), float(sh + K(6)), lit ? kPale : kDried, 1);
                c.Line(float(centre - sw / 2), float(mid), float(centre + sw / 2), float(mid), float(sh), COLORREF(d.swatch), enabled ? 1.0f : 0.4f);
                return;
            }
            const std::wstring word = Upper(d.button);
            const int w = Letters(word, K(28), Face::Heavy).width + K(80);
            if (!lit)
                c.Paint(Slash(w, K(44), 200, gore::kClot, 1.9f), centre - w / 2 + K(4), mid - K(22));
            Text(c, Face::Heavy, 28, centre, mid, valueW, enabled ? lit ? RGB(255, 255, 255) : kBone : theme::kDisabled, word, TA_CENTER);
            return;
        }
        if (d.kind == Kind::Check)
        {
            const blood::Image& eyes = Eyes(K(38), d.value != 0);
            c.Paint(eyes, centre - eyes.w - K(4), mid - eyes.h / 2, enabled ? 1.0f : 0.4f);
            Text(c, Face::Plain, 28, centre + K(14), mid, valueW, !d.value ? (lit ? kPale : RGB(140, 126, 118)) : lit ? RGB(255, 255, 255) : kAmber,
                 d.value ? L"On" : L"Off");
        }
        else
            Text(c, Face::Plain, 28, centre, mid, valueW - K(110), ink, d.value >= 0 && size_t(d.value) < d.items.size() ? d.items[size_t(d.value)] : L"", TA_CENTER);
        const COLORREF arrows = lit ? kPale : RGB(150, 22, 18);
        c.Arrow(float(valueX + K(20)), float(mid), 14 * s_k, -1, arrows);
        c.Arrow(float(valueX + valueW - K(26)), float(mid), 14 * s_k, 1, arrows);
    }

    // ---- The list that opens from a row (an owner-drawn menu) ----
    struct MenuItem { int id; std::wstring text; bool current; };   // id 0: a line
    inline std::vector<MenuItem> s_menuItems;
    inline int PickFrom(HWND owner, const std::vector<MenuItem>& items, POINT at, UINT align)
    {
        s_menuItems = items;
        HMENU menu = CreatePopupMenu();
        MENUINFO mi{ sizeof(mi) };
        mi.fMask = MIM_BACKGROUND;
        mi.hbrBack = theme::Brush(RGB(14, 4, 4));
        SetMenuInfo(menu, &mi);
        for (size_t i = 0; i < s_menuItems.size(); i++)
            AppendMenuW(menu, MF_OWNERDRAW | (s_menuItems[i].id ? 0 : MF_DISABLED), UINT_PTR(s_menuItems[i].id), LPCWSTR(i));
        const int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_TOPALIGN | align, at.x, at.y, 0, owner, nullptr);
        DestroyMenu(menu);
        return pick;
    }
    inline POINT BelowValue(HWND row)
    {
        RECT r;
        GetWindowRect(row, &r);
        return { r.left + K(kValueX) + K(kValueW) / 2, r.bottom - K(8) };
    }
    // For the window's WM_MEASUREITEM / WM_DRAWITEM.
    inline bool MenuMessage(UINT msg, LPARAM lp)
    {
        if (msg == WM_MEASUREITEM)
        {
            auto& m = *reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (m.CtlType != ODT_MENU || m.itemData >= s_menuItems.size())
                return false;
            m.itemWidth = UINT(std::max(Letters(s_menuItems[m.itemData].text, K(28), Face::Plain).width + K(60), K(340)));
            m.itemHeight = UINT(s_menuItems[m.itemData].id ? K(48) : K(14));
            return true;
        }
        if (msg == WM_DRAWITEM)
        {
            auto& d = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (d.CtlType != ODT_MENU || d.itemData >= s_menuItems.size())
                return false;
            const MenuItem& item = s_menuItems[d.itemData];
            const int w = d.rcItem.right - d.rcItem.left, h = d.rcItem.bottom - d.rcItem.top;
            Canvas c(w, h);
            RECT all{ 0, 0, w, h };
            FillRect(c.dc, &all, theme::Brush(RGB(14, 4, 4)));
            const bool hot = item.id && (d.itemState & ODS_SELECTED);
            if (!item.id)
                c.Line(float(K(16)), h * 0.5f, float(w - K(16)), h * 0.5f, 1, kDried, 1);
            else
            {
                if (hot)
                    c.Paint(Slash(w, h - 2, 18, { 200, 10, 8 }, 1.8f), 0, 1);
                Text(c, Face::Plain, 28, K(28), h / 2, w - K(40), hot ? RGB(255, 255, 255) : item.current ? kAmber : kAsh, item.text);
            }
            BitBlt(d.hDC, d.rcItem.left, d.rcItem.top, w, h, c.dc, 0, 0, SRCCOPY);
            return true;
        }
        return false;
    }

    inline void Clicked(HWND h) { SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), BN_CLICKED), LPARAM(h)); }

    inline void Change(HWND h, int by)
    {
        RowData& d = *Data(h);
        if (d.kind == Kind::Check)
            d.value = !d.value;
        else if (d.kind == Kind::List && !d.items.empty())
            d.value = (d.value + by + int(d.items.size())) % int(d.items.size());
        else if (d.kind == Kind::Slider)
            d.value = std::clamp(d.value + by * std::max(1, (d.hi - d.lo) / 100), d.lo, d.hi);
        InvalidateRect(h, nullptr, FALSE);
        if (d.changed)
            d.changed();
    }
    inline void Press(HWND h)
    {
        RowData& d = *Data(h);
        if (d.kind == Kind::Check)
            Change(h, 1);
        else if (d.kind == Kind::List)
        {
            std::vector<MenuItem> items;
            for (size_t i = 0; i < d.items.size(); i++)
                items.push_back({ int(i) + 1, d.items[i], int(i) == d.value });
            const int pick = PickFrom(GetParent(h), items, BelowValue(h), TPM_CENTERALIGN);
            if (pick)
                d.value = pick - 1;
            InvalidateRect(h, nullptr, FALSE);
            if (pick && d.changed)
                d.changed();
        }
        else if (d.kind != Kind::Slider)
            Clicked(h);
    }

    // From the sections to the first option, and back to the open section.
    inline void FocusOptions(HWND from)
    {
        HWND next = from;
        do
            next = GetNextDlgTabItem(GetParent(from), next, FALSE);
        while (next && next != from && Data(next) && Data(next)->kind == Kind::Tab);
        if (next)
            SetFocus(next);
    }
    inline void FocusSections(HWND from)
    {
        for (HWND w = GetWindow(GetParent(from), GW_CHILD); w; w = GetWindow(w, GW_HWNDNEXT))
            if (Data(w) && Data(w)->kind == Kind::Tab && Data(w)->on && IsWindowVisible(w))
                SetFocus(w);
    }

    inline LRESULT CALLBACK RowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        RowData* d = Data(h);
        if (!d)
            return DefWindowProcW(h, msg, wp, lp);
        const bool still = d->kind == Kind::Help || d->kind == Kind::Note;
        auto drag = [&](int x) {
            const float lean = K(gore::kBarH) * gore::kBarLean, t = std::clamp((x - K(kValueX) - lean / 2) / (K(kSmearW) - lean), 0.0f, 1.0f);
            d->value = d->lo + int(std::lround(t * float(d->hi - d->lo)));
            InvalidateRect(h, nullptr, FALSE);
            if (d->changed)
                d->changed();
        };
        switch (msg)
        {
        case WM_NCDESTROY:
            if (s_lit == h) s_lit = nullptr;
            if (s_help == h) s_help = nullptr;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            delete d;
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            Canvas c(r.right, r.bottom);
            PaintRow(h, c);
            BitBlt(dc, 0, 0, r.right, r.bottom, c.dc, 0, 0, SRCCOPY);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_SETTEXT:
        case WM_ENABLE:
            InvalidateRect(h, nullptr, FALSE);
            break;
        case WM_NCHITTEST: return still ? HTTRANSPARENT : HTCLIENT;
        case WM_GETDLGCODE:
        {
            LRESULT code = DLGC_WANTARROWS;
            if (lp && reinterpret_cast<MSG*>(lp)->message == WM_KEYDOWN && wp == VK_RETURN)
                code |= DLGC_WANTMESSAGE;
            return code;
        }
        case WM_SETFOCUS:
            Light(h);
            return 0;
        case WM_MOUSEMOVE:
        {
            // Only when the mouse really moved: a list closing over a row must not choose it.
            static POINT last{ -1, -1 };
            POINT now;
            GetCursorPos(&now);
            if (now.x != last.x || now.y != last.y)
                Light(h);
            last = now;
            if (d->dragging)
                drag(GET_X_LPARAM(lp));
            return 0;
        }
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONDOWN:
        {
            SetFocus(h);
            const int x = GET_X_LPARAM(lp), left = K(kValueX), w = K(kValueW);
            if (d->kind == Kind::Slider)
            {
                if (x >= left - K(16) && x <= left + K(kSmearW) + K(16))
                {
                    d->dragging = true;
                    SetCapture(h);
                    drag(x);
                }
            }
            else if (d->kind == Kind::List && x < left + K(45) && x > left - K(20))
                Change(h, -1);
            else if (d->kind == Kind::List && x > left + w - K(45))
                Change(h, 1);
            else
                Press(h);
            return 0;
        }
        case WM_LBUTTONUP:
            if (d->dragging)
                ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            d->dragging = false;
            return 0;
        case WM_KEYDOWN:
            switch (wp)
            {
            case VK_LEFT:
            case VK_RIGHT:
                if (d->kind == Kind::Tab)
                {
                    if (wp == VK_RIGHT)
                        FocusOptions(h);
                }
                else if (d->kind == Kind::Foot || d->kind == Kind::Play)
                    SetFocus(GetNextDlgTabItem(GetParent(h), h, wp == VK_LEFT));
                else if (d->kind != Kind::Button)
                    Change(h, wp == VK_LEFT ? -1 : 1);
                else if (wp == VK_LEFT)
                    FocusSections(h);
                return 0;
            case VK_UP:
            case VK_DOWN:
            {
                HWND next = GetNextDlgTabItem(GetParent(h), h, wp == VK_UP);
                RowData* n = next ? Data(next) : nullptr;
                if (d->kind == Kind::Tab)   // along the list, showing each section
                {
                    if (n && n->kind == Kind::Tab)
                    {
                        SetFocus(next);
                        Clicked(next);
                    }
                }
                else if (n && n->kind == Kind::Tab)   // up from the first option
                    FocusSections(h);
                else if (n)
                    SetFocus(next);
                return 0;
            }
            case VK_RETURN:
            case VK_SPACE:
                if (d->kind == Kind::Tab)
                    FocusOptions(h);
                else
                    Press(h);
                return 0;
            }
            break;
        // What the rows stand for.
        case CB_ADDSTRING:
            d->items.push_back(reinterpret_cast<const wchar_t*>(lp));
            return LRESULT(d->items.size()) - 1;
        case CB_GETCURSEL:
        case BM_GETCHECK:
        case TBM_GETPOS: return d->value;
        case CB_SETCURSEL:
        case BM_SETCHECK:
            d->value = int(wp);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case TBM_SETRANGE:
            d->lo = short(LOWORD(lp)), d->hi = short(HIWORD(lp));
            return 0;
        case TBM_SETPOS:
            d->value = std::clamp(int(lp), d->lo, d->hi);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    inline void Register(HINSTANCE instance)
    {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = RowProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
    }

    // x, y, w, h: units of the 1920 x 1080 layout.
    inline HWND Make(HWND parent, Kind kind, int id, const wchar_t* text, float x, float y, float w, float h, const wchar_t* help = L"")
    {
        const bool still = kind == Kind::Help || kind == Kind::Note;
        HWND c = CreateWindowExW(0, kClass, text, WS_CHILD | WS_VISIBLE | (still ? 0 : WS_TABSTOP), K(x), K(y), K(x + w) - K(x), K(y + h) - K(y), parent,
                                 reinterpret_cast<HMENU>(intptr_t(id)), GetModuleHandleW(nullptr), nullptr);
        auto* d = new RowData;
        d->kind = kind;
        d->help = help;
        SetWindowLongPtrW(c, GWLP_USERDATA, LONG_PTR(d));
        if (kind == Kind::Help)
            s_help = c;
        return c;
    }
}
