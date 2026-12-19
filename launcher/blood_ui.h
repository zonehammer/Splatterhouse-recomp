// The launcher's window, painted like the F1 menu in the game (blood.h): sections
// along the top, a plain list of options with the chosen one slashed with blood,
// help in a scratched frame. Positions are the F1 menu's, at 1920 x 1080; K()
// scales them to the window.
//
// Every option is one child control of the class below, so Tab, the arrow keys and
// the mouse work as in any window. A row answers the messages of the control it
// stands for: CB_* (a list), BM_*CHECK (on / off) and TBM_* (a slider).
#pragma once

#include "blood.h"
#include "theme.h"

#include <map>
#include <windowsx.h>

namespace sh::ui
{
    enum class Kind { Tab, List, Check, Slider, Button, Foot, Play, Help, Note };

    constexpr wchar_t kClass[] = L"SplatterhouseRow";
    constexpr COLORREF kRed = RGB(214, 14, 10), kHot = RGB(255, 22, 12), kBone = RGB(236, 228, 222), kAsh = RGB(178, 170, 168),
                       kPale = RGB(255, 242, 234), kDried = RGB(118, 5, 5), kFresh = RGB(205, 8, 6);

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

    inline HFONT Font(float size, int weight = FW_NORMAL, bool italic = false, int tenths = 0)
    {
        static std::map<std::tuple<int, int, bool, int>, HFONT> cache;
        HFONT& f = cache[{ K(size), weight, italic, tenths }];
        if (!f)
            f = CreateFontW(-K(size), 0, tenths, tenths, weight, italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0, ANTIALIASED_QUALITY, 0, L"Arial");
        return f;
    }
    inline int Width(HDC dc, HFONT font, const std::wstring& text)
    {
        HGDIOBJ old = SelectObject(dc, font);
        SIZE s{};
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &s);
        SelectObject(dc, old);
        return s.cx;
    }
    // Plain lettering, made once for each text, size and slant. Drawn four times the size
    // and shrunk: Windows' own small slanted text is jagged.
    struct PlainText { blood::Mask ink; int width = 0, pad = 0; };
    inline const PlainText& Letters(const std::wstring& text, int px, int tenths)
    {
        static std::map<std::tuple<std::wstring, int, int>, PlainText> cache;
        auto [it, fresh] = cache.try_emplace({ text, px, tenths });
        PlainText& t = it->second;
        if (!fresh || text.empty())
            return t;
        static const wchar_t* const kFaces[] = { L"Arial", nullptr };
        constexpr int kMore = 4;
        t.pad = px / 2;
        const int h = px * 2, w = px * int(text.size() + 2);
        blood::Mask big(w * kMore, h * kMore);
        const RECT box = theme::detail::TextMask(big.a, big.w, big.h, text.c_str(), kFaces, px * kMore, FW_NORMAL, 0, t.pad * kMore,
                                                 int(px * kMore * (1 + 0.35f - 0.905f)), false);
        t.width = int(box.right - box.left + kMore - 1) / kMore;
        t.ink = blood::Mask(std::min(w, t.width + t.pad * 2), h);
        const float turn = -tenths * 0.1f * 3.14159265f / 180, co = std::cos(turn), si = std::sin(turn), cx = float(t.pad), cy = h * 0.5f;
        for (int y = 0; y < t.ink.h; y++)
            for (int x = 0; x < t.ink.w; x++)
            {
                float sum = 0;
                for (int j = 0; j < kMore; j++)
                    for (int i = 0; i < kMore; i++)
                    {
                        const float dx = x + (i + 0.5f) / kMore - cx, dy = y + (j + 0.5f) / kMore - cy;
                        sum += big.Get(int((cx + dx * co + dy * si) * kMore), int((cy - dx * si + dy * co) * kMore));
                    }
                t.ink.At(x, y) = std::pow(sum / (kMore * kMore), 0.8f);   // light on dark: a little fuller
            }
        return t;
    }
    // y is its middle; smaller if it is wider than `room`.
    inline void Plain(Canvas& c, float size, int x, int y, int room, COLORREF col, const std::wstring& text, UINT align, int tenths = 0)
    {
        int px = std::max(9, K(size));
        while (px > 9 && Width(c.dc, Font(px / s_k), text) > room)
            px--;
        const PlainText& t = Letters(text, px, tenths);
        const int left = align == TA_CENTER ? x - t.width / 2 : align == TA_RIGHT ? x - t.width : x;
        c.Paint(t.ink, left - t.pad, y - t.ink.h / 2, col);
    }

    inline std::wstring Lower(std::wstring s)
    {
        for (auto& c : s)
            c = wchar_t(towlower(c));
        return s;
    }

    // Torn lettering, made once for each text and size. The text's box is inset by `pad`.
    struct TornText
    {
        blood::Mask ink, rim;
        int pad = 0, width = 0;
    };
    inline const TornText& Torn(const std::wstring& text, float size)
    {
        static std::map<std::pair<std::wstring, int>, TornText> cache;
        const int px = std::max(6, K(size));
        auto [it, fresh] = cache.try_emplace({ text, px });
        TornText& t = it->second;
        if (!fresh)
            return t;
        static const wchar_t* const kFaces[] = { L"Impact", L"Arial Black", L"Arial", nullptr };
        t.pad = px / 2;
        const int h = px * 2, w = px * int(text.size() + 2);
        // Drawn twice the size and halved, so that the tears stay crisp.
        blood::Mask big(w * 2, h * 2);
        const RECT box = theme::detail::TextMask(big.a, big.w, big.h, text.c_str(), kFaces, px * 2, FW_NORMAL, std::max(1, px / 8), t.pad * 2,
                                                 px * 2 - int(px * 1.24f), false);
        blood::Tear(big.a.data(), big.w, big.w, big.h, px * 2.0f, 7 + uint32_t(text.size()), 1.0f);
        t.width = (box.right - box.left) / 2;
        t.ink = blood::Mask(std::min(w, t.width + t.pad * 2), h);
        for (int y = 0; y < t.ink.h; y++)
            for (int x = 0; x < t.ink.w; x++)
                t.ink.At(x, y) = (big.At(x * 2, y * 2) + big.At(x * 2 + 1, y * 2) + big.At(x * 2, y * 2 + 1) + big.At(x * 2 + 1, y * 2 + 1)) * 0.25f;
        t.rim = t.ink;
        blood::Blur(t.rim, std::max(1, px / 18));
        for (float& a : t.rim.a)
            a = blood::Clamp01(a * 2.6f);
        return t;
    }
    inline void PaintTorn(Canvas& c, const std::wstring& text, float size, int x, int y, COLORREF col, float rim)
    {
        const TornText& t = Torn(text, size);
        if (rim > 0)
            c.Paint(t.rim, x - t.pad, y - t.ink.h / 2, RGB(36, 0, 0), rim);
        c.Paint(t.ink, x - t.pad, y - t.ink.h / 2, col);
    }

    inline const blood::Mask& Stroke(int w, int h, uint32_t seed, float solid = 1)
    {
        static std::map<std::tuple<int, int, uint32_t>, blood::Mask> cache;
        blood::Mask& m = cache[{ w, h, seed }];
        if (!m.w)
            m = blood::Brush(std::max(8, w), std::max(6, h), seed, solid);
        return m;
    }

    // ---- The wall behind it all ----
    inline std::unique_ptr<Canvas> s_wall;

    // art: a picture for the right-hand side (kArtW x kArtH units), or null for more blood.
    constexpr float kArtX = 1170, kArtY = 112, kArtW = 750, kArtH = 420;
    inline void PaintWall(HBITMAP art)
    {
        s_wall = std::make_unique<Canvas>(K(1920), K(1080));
        Canvas& c = *s_wall;
        if (!c.bits)
            return;
        for (int y = 0; y < c.h; y++)
            for (int x = 0; x < c.w; x++)
            {
                const float u = float(x) / c.w, v = float(y) / c.h, n = blood::Fbm(x / (170 * s_k), y / (170 * s_k), 7);
                const float glow = std::max(0.0f, 1 - std::hypot((u - 0.72f) * 1.3f, v - 0.35f) * 1.35f);
                uint8_t* p = c.bits + (size_t(y) * c.w + x) * 4;
                p[0] = p[1] = uint8_t(2 + n * 3);
                p[2] = uint8_t(6 + n * 9 + glow * 24);
                p[3] = 255;
            }
        auto splat = [&](int radius, uint32_t seed, float x, float y, float alpha) {
            const blood::Image m = blood::Splat(std::max(4, K(float(radius))), seed);
            c.Paint(m, K(x) - m.w / 2, K(y) - m.h / 2, alpha);
        };
        DIBSECTION d{};
        if (art && GetObjectW(art, sizeof(d), &d) && d.dsBm.bmBits && d.dsBm.bmBitsPixel == 32)
        {
            // Faded into the wall at its edges, unevenly.
            const uint8_t* from = static_cast<const uint8_t*>(d.dsBm.bmBits);
            const int w = d.dsBm.bmWidth, h = d.dsBm.bmHeight, x0 = K(kArtX), y0 = K(kArtY);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    const float u = float(x) / w, v = float(y) / h, n = (blood::Fbm(x / (60 * s_k), y / (60 * s_k), 12) - 0.5f) * 0.5f;
                    const float a = blood::Clamp01((u + n * 0.4f) / 0.28f) * blood::Clamp01((1 - v + n * 0.5f) / 0.34f) *
                                    blood::Clamp01((v + n * 0.12f) / 0.17f);
                    const uint8_t* p = from + size_t(y) * d.dsBm.bmWidthBytes + size_t(x) * 4;
                    c.Blend(x0 + x, y0 + y, RGB(p[2], p[1], p[0]), a * a * (3 - 2 * a));
                }
            splat(60, 9, 1825, 290, 0.9f);
        }
        else
            splat(140, 4, 1540, 320, 1);
        splat(110, 9, 1800, 830, 0.9f);
        splat(80, 12, 10, 1065, 0.85f);
        splat(58, 12, 1150, 1080, 0.7f);
        splat(50, 9, 0, 330, 0.7f);
        static constexpr float kSpecks[][3] = { { 1190, 190, 9 }, { 1200, 500, 11 }, { 1150, 655, 9 }, { 1240, 905, 9 },
                                                { 70, 640, 8 },   { 40, 820, 7 },    { 90, 175, 7 } };
        for (auto& s : kSpecks)
            splat(int(s[2]), 3, s[0], s[1], 0.8f);
        // The title, over the foot of the picture.
        const TornText& t = Torn(L"splatterhouse", 98);
        const int x = K(1512) - t.width / 2, y = K(492);
        blood::Mask light = t.ink;
        blood::Blur(light, std::max(1, K(10)));
        c.Paint(light, x - t.pad, y - t.ink.h / 2, RGB(255, 0, 0), 0.8f);
        PaintTorn(c, L"splatterhouse", 98, x, y, kHot, 0.8f);
        // The frame for the help.
        for (int yy = K(560); yy < K(770); yy++)
            for (int xx = K(1225); xx < K(1800); xx++)
                c.Blend(xx, yy, RGB(8, 2, 2), 0.75f);
        for (const auto& s : blood::Frame(1225 * s_k, 560 * s_k, 1800 * s_k, 770 * s_k, s_k, 8))
            c.Line(s.x0, s.y0, s.x1, s.y1, s.width, RGB(190, 12, 10), s.alpha);
        const float in = 5 * s_k;
        const float fx[5] = { 1225 * s_k + in, 1800 * s_k - in, 1800 * s_k - in, 1225 * s_k + in, 1225 * s_k + in };
        const float fy[5] = { 560 * s_k + in, 560 * s_k + in, 770 * s_k - in, 770 * s_k - in, 560 * s_k + in };
        for (int i = 0; i < 4; i++)
            c.Line(fx[i], fy[i], fx[i + 1], fy[i + 1], 1, RGB(176, 140, 136), 0.75f);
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

    // Where a row's value starts and how wide it is.
    constexpr float kRowW = 1010, kRowH = 69, kValueX = 540, kValueW = 440, kSmearW = 264;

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

        if (d.kind == Kind::Help || d.kind == Kind::Note)
        {
            const bool help = d.kind == Kind::Help;
            RECT box{ 0, 0, c.w, c.h };
            float size = help ? 27.0f : 22.0f;
            const UINT flags = DT_NOPREFIX | (help ? DT_WORDBREAK : DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_VCENTER);
            HGDIOBJ old = SelectObject(c.dc, Font(size));
            for (RECT need = box; help && size > 14 && DrawTextW(c.dc, text.c_str(), -1, &need, flags | DT_CALCRECT) > c.h; need = box)
                SelectObject(c.dc, Font(size -= 1));
            SetTextColor(c.dc, help ? kBone : RGB(150, 134, 132));
            DrawTextW(c.dc, text.c_str(), -1, &box, flags);
            SelectObject(c.dc, old);
            return;
        }
        if (d.kind == Kind::Tab)
        {
            if (d.on)
            {
                c.Paint(Stroke(c.w, K(92), 71), 0, mid - K(46), lit ? kFresh : kDried, 0.95f);
                PaintTorn(c, Lower(text), 58, K(48), mid, lit ? kPale : kHot, 0.7f);
            }
            else
                Plain(c, 30, K(14), mid, c.w, lit ? kBone : kRed, Lower(text), TA_LEFT, (GetDlgCtrlID(hwnd) & 1) ? 12 : -12);
            return;
        }
        if (d.kind == Kind::Foot)
        {
            c.Paint(Stroke(c.w, K(54), 200, 1.1f), 0, mid - K(27), lit ? kHot : kDried, lit ? 0.9f : 0.92f);
            Plain(c, 28, c.w / 2 - K(4), mid, c.w - K(40), enabled ? lit ? RGB(255, 255, 255) : kBone : theme::kDisabled, Lower(text), TA_CENTER);
            return;
        }
        if (d.kind == Kind::Play)
        {
            const blood::Mask& stroke = Stroke(c.w - K(40), c.h - K(36), 18, 1.15f);
            if (enabled)
            {
                static blood::Mask glow;
                if (!glow.w)
                    glow = blood::Glow(stroke, K(20));
                c.Paint(glow, 0, K(-2), RGB(255, 0, 0), lit ? 0.9f : 0.4f);
            }
            c.Paint(stroke, K(20), K(18), !enabled ? RGB(52, 30, 30) : lit ? RGB(236, 14, 8) : RGB(176, 8, 6));
            const TornText& t = Torn(Lower(text), 84);
            PaintTorn(c, Lower(text), 84, (c.w - t.width) / 2 - K(10), mid, enabled ? kPale : theme::kDisabled, 0.7f);
            return;
        }

        // An option.
        const std::wstring name = Lower(text);
        const int valueX = K(kValueX), valueW = K(kValueW), centre = valueX + valueW / 2;
        if (lit)
        {
            c.Paint(Stroke(c.w, c.h - 2, 18), 0, 1, kFresh);
            float size = 42;
            while (size > 24 && Torn(name, size).width > valueX - K(60))
                size -= 2;
            PaintTorn(c, name, size, K(46), mid, kPale, 0.75f);
        }
        else
            Plain(c, 31, K(52), mid, valueX - K(60), enabled ? kRed : theme::kDisabled, name, TA_LEFT, name.size() % 3 == 0 ? 7 : name.size() % 3 == 1 ? -6 : 3);
        const COLORREF ink = lit ? RGB(255, 255, 255) : kAsh;
        if (d.kind == Kind::Slider)
        {
            const blood::Mask& smear = Stroke(K(kSmearW), K(24), 50, 1.8f);
            const float part = 0.06f + 0.94f * float(d.value - d.lo) / float(std::max(1, d.hi - d.lo));
            c.Paint(smear, valueX, mid - K(12), lit ? RGB(60, 0, 0) : RGB(110, 84, 82), lit ? 0.7f : 0.35f);
            c.Paint(smear, valueX, mid - K(12), lit ? kBone : kHot, 1, int(smear.w * part));
            Plain(c, 28, valueX + valueW - K(12), mid, K(150), ink, std::to_wstring(d.value) + d.suffix, TA_RIGHT);
            return;
        }
        if (d.kind == Kind::Button)
        {
            const std::wstring& word = d.button;
            const int w = Width(c.dc, Font(28), word) + K(66);
            if (!lit)
                c.Paint(Stroke(w, K(48), 200, 1.1f), centre - w / 2 + K(4), mid - K(24), kDried, 0.92f);
            Plain(c, 28, centre, mid, valueW, enabled ? lit ? RGB(255, 255, 255) : kBone : theme::kDisabled, word, TA_CENTER);
            return;
        }
        const std::wstring value = d.kind == Kind::Check ? (d.value ? L"On" : L"Off")
                                   : d.value >= 0 && size_t(d.value) < d.items.size() ? d.items[size_t(d.value)] : L"";
        Plain(c, 28, centre, mid, valueW - K(90), ink, value, TA_CENTER);
        if (lit)
        {
            c.Arrow(float(valueX + K(20)), float(mid), 14 * s_k, -1, kBone);
            c.Arrow(float(valueX + valueW - K(20)), float(mid), 14 * s_k, 1, kBone);
        }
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
            HDC dc = GetDC(nullptr);
            m.itemWidth = UINT(std::max(Width(dc, Font(28), s_menuItems[m.itemData].text) + K(30), K(300)));
            m.itemHeight = UINT(s_menuItems[m.itemData].id ? K(48) : K(14));
            ReleaseDC(nullptr, dc);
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
                    c.Paint(Stroke(w, h - 2, 18, 1.2f), 0, 1, kFresh);
                Plain(c, 28, K(22), h / 2, w - K(30), hot ? RGB(255, 255, 255) : item.current ? kHot : kAsh, item.text, TA_LEFT);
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
            if (int pick = PickFrom(GetParent(h), items, BelowValue(h), TPM_CENTERALIGN))
                d.value = pick - 1;
            InvalidateRect(h, nullptr, FALSE);
        }
        else if (d.kind != Kind::Slider)
            Clicked(h);
    }

    inline LRESULT CALLBACK RowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        RowData* d = Data(h);
        if (!d)
            return DefWindowProcW(h, msg, wp, lp);
        const bool still = d->kind == Kind::Help || d->kind == Kind::Note;
        auto drag = [&](int x) {
            const float w = float(K(kSmearW)), t = std::clamp((x - K(kValueX)) / w, 0.0f, 1.0f);
            d->value = d->lo + int(std::lround(t * float(d->hi - d->lo)));
            InvalidateRect(h, nullptr, FALSE);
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
                if (d->kind == Kind::Tab || d->kind == Kind::Foot || d->kind == Kind::Play)
                {
                    HWND next = GetNextDlgTabItem(GetParent(h), h, wp == VK_LEFT);
                    SetFocus(next);
                    if (RowData* n = Data(next); d->kind == Kind::Tab && n && n->kind == Kind::Tab)
                        Clicked(next);
                }
                else if (d->kind != Kind::Button)
                    Change(h, wp == VK_LEFT ? -1 : 1);
                return 0;
            case VK_UP:
            case VK_DOWN:
            {
                HWND next = h;   // from the sections straight to the first option, and back to the open one
                do
                    next = GetNextDlgTabItem(GetParent(h), next, wp == VK_UP);
                while (next && next != h && Data(next) && Data(next)->kind == Kind::Tab && (d->kind == Kind::Tab || !Data(next)->on));
                if (next)
                    SetFocus(next);
                return 0;
            }
            case VK_RETURN:
            case VK_SPACE: Press(h); return 0;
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
