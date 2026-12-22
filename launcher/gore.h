// The pictures both menus are made of, painted here from nothing (blood.h's noise and
// brush strokes): cracked stone and wet, dripping letters after the project's icon,
// bone spikes and the glowing segmented bar after the game's own health bar, the
// mask's burning eyes. The launcher (blood_ui.h) and the F1 menu (xenia_bridge.cpp)
// use the same pictures and the same layout. Plain C++17, no platform code.
#pragma once

#include "blood.h"

#include <array>
#include <functional>
#include <thread>

namespace sh::gore
{
    using blood::Clamp01;
    using blood::Fbm;
    using blood::Image;
    using blood::Mask;
    using blood::Noise;

    // ---- The layout, in units of a 1920 x 1080 page ----
    constexpr float kListX = 0, kListY = 392, kListW = 640, kListPitch = 78;          // the sections, down the left
    constexpr float kPanelX = 708, kPanelY = 396, kPanelW = 1182, kPanelH = 552;      // the options' slab
    constexpr float kRowX = 738, kRowY = 402, kRowW = 1122, kRowH = 54;               // an option
    constexpr float kValueX = 480, kValueW = 622, kBarW = 470, kBarH = 24;            // its value, from the row's left
    constexpr float kHelpX = 880, kHelpY = 318, kHelpW = 1010, kHelpH = 62;           // the help, on a strip of bone
    constexpr float kHelpIn = 44, kHelpText = 820;                                    // its words: from the strip's left, how wide
    constexpr float kHeadX = 52, kHeadY = 176, kHeadSize = 168;                       // the open section's name: left, middle
    constexpr float kFootY = 1012;                                                    // the buttons' middle

    struct Rgb { float r, g, b; };
    constexpr Rgb kWet{ 214, 12, 10 }, kClot{ 120, 7, 7 }, kBoneInk{ 226, 214, 190 };

    inline float Smooth(float a, float b, float v)
    {
        const float t = Clamp01((v - a) / (b - a));
        return t * t * (3 - 2 * t);
    }
    inline float Mix(float a, float b, float t) { return a + (b - a) * t; }
    inline Rgb Mix(Rgb a, Rgb b, float t) { return { Mix(a.r, b.r, t), Mix(a.g, b.g, t), Mix(a.b, b.b, t) }; }

    inline Image Blank(int w, int h)
    {
        Image m;
        m.w = std::max(1, w), m.h = std::max(1, h);
        m.rgba.resize(size_t(m.w) * m.h * 4);
        return m;
    }
    // Paints over a pixel, which may be see-through itself.
    inline void Over(Image& m, int x, int y, Rgb c, float a)
    {
        if (x < 0 || y < 0 || x >= m.w || y >= m.h || a <= 0.002f)
            return;
        a = std::min(a, 1.0f);
        uint8_t* p = &m.rgba[(size_t(y) * m.w + x) * 4];
        const float under = p[3] / 255.0f * (1 - a), all = a + under;
        auto mix = [&](float from, uint8_t to) { return uint8_t(std::clamp((from * a + to * under) / all, 0.0f, 255.0f)); };
        p[0] = mix(c.r, p[0]), p[1] = mix(c.g, p[1]), p[2] = mix(c.b, p[2]);
        p[3] = uint8_t(all * 255 + 0.5f);
    }
    inline void Over(Image& m, const Image& from, int x, int y, float alpha = 1)
    {
        for (int j = std::max(0, -y); j < std::min(from.h, m.h - y); j++)
            for (int i = std::max(0, -x); i < std::min(from.w, m.w - x); i++)
            {
                const uint8_t* p = &from.rgba[(size_t(j) * from.w + i) * 4];
                if (p[3])
                    Over(m, x + i, y + j, { float(p[0]), float(p[1]), float(p[2]) }, p[3] / 255.0f * alpha);
            }
    }
    inline void Over(Image& m, const Mask& from, int x, int y, Rgb c, float alpha = 1)
    {
        for (int j = std::max(0, -y); j < std::min(from.h, m.h - y); j++)
            for (int i = std::max(0, -x); i < std::min(from.w, m.w - x); i++)
                Over(m, x + i, y + j, c, from.a[size_t(j) * from.w + i] * alpha);
    }
    // Rows shared out between the processor's cores.
    inline void Rows(int h, const std::function<void(int)>& row)
    {
        const int n = std::clamp(int(std::thread::hardware_concurrency()), 1, 8);
        std::vector<std::thread> all;
        for (int t = 0; t < n; t++)
            all.emplace_back([&, t] {
                for (int y = t; y < h; y += n)
                    row(y);
            });
        for (auto& t : all)
            t.join();
    }

    // ---- Wet blood in the shape of a mask: thick in the middle, shining at its upper edges ----
    // k: pixels per unit. deep / wet: the colour in shade and in the light.
    inline Image Wet(const Mask& m, float k, Rgb wet = kWet, float shine = 1, float round = 5)
    {
        Mask height = m;
        blood::Blur(height, std::max(1, int(round * k * 0.5f)));
        Image out = Blank(m.w, m.h);
        const float push = round * k * 1.5f;
        Rows(m.h, [&](int y) {
            for (int x = 0; x < m.w; x++)
            {
                const float a = m.Get(x, y);
                if (a <= 0.004f)
                    continue;
                const float streak = Fbm(x / (26 * k), y / (5 * k), 41, 3) - 0.5f;
                const float gx = (height.Get(x + 1, y) - height.Get(x - 1, y)) * push;
                const float gy = (height.Get(x, y + 1) - height.Get(x, y - 1)) * push + streak * 0.25f;
                const float nz = 1 / std::sqrt(gx * gx + gy * gy + 1);
                const float facing = (gx * 0.42f + gy * 0.62f + 0.66f) * nz;   // light from the upper left
                const float spec = std::pow(Clamp01((gx * 0.36f + gy * 0.62f + 0.70f) * nz), 26.0f) * shine;
                const float tone = 0.34f + 0.80f * Clamp01(facing) + streak * 0.22f;
                const Rgb c{ wet.r * tone + 165 * spec, wet.g * tone + 120 * spec, wet.b * tone + 112 * spec };
                Over(out, x, y, c, a);
            }
        });
        return out;
    }

    // One drip: down from (x, y), narrowing, with a heavy drop at its end.
    inline void Drip(Mask& m, float x, float y, float length, float thick)
    {
        for (float t = 0; t <= length; t += 0.6f)
        {
            const float q = t / length;
            const float r = thick * (0.42f + 1.5f * std::pow(1 - q, 9.0f) + 0.62f * std::exp(-std::pow((q - 0.97f) * length / (thick * 1.7f), 2.0f)));
            blood::Disc(m, x + std::sin(t * 0.03f + x) * thick * 0.15f, y + t, std::max(0.35f, r));
        }
    }
    // Drips from the lower edges of what is painted between rows y0 and y1.
    inline void Drips(Mask& m, int y0, int y1, int count, float longest, float thick, uint32_t seed, int x0 = 0, int x1 = 1 << 30)
    {
        blood::Rng rng(seed);
        const Mask from = m;
        x1 = std::min(x1, m.w);
        std::vector<float> used;
        for (int i = 0, tries = 0; i < count && tries < count * 14; tries++)
        {
            const float x = rng.In(float(x0), float(x1));
            const float width = thick * rng.In(0.55f, 1.15f), length = longest * (0.16f + 0.84f * std::pow(rng.Next(), 1.9f));
            bool close = false;
            for (float u : used)
                close |= std::abs(u - x) < thick * 3.4f;
            int y = std::min(y1, m.h - 1);
            while (y > y0 && from.Get(int(x), y) < 0.6f)
                y--;
            if (close || y <= y0 || from.Get(int(x) - int(width), y - 1) < 0.5f || from.Get(int(x) + int(width), y - 1) < 0.5f)
                continue;
            used.push_back(x);
            Drip(m, x, y - width, std::min(length, m.h - y - width * 2.2f), width);
            i++;
        }
    }

    // The edges of lettering `size` pixels tall as a dry brush leaves them, with a few hairs missing inside.
    inline void Fray(Mask& m, float size, uint32_t seed)
    {
        const Mask from = m;
        const float fine = size * 0.030f, broad = size * 0.16f;
        Rows(m.h, [&](int y) {
            for (int x = 0; x < m.w; x++)
            {
                const float push = (Fbm(x / broad, y / broad, seed, 2) - 0.5f) * size * 0.045f;
                const float hair = (Noise(x / (fine * 5), y / fine, seed + 7) - 0.5f) * size * 0.032f;
                const float down = (Noise(x / fine, y / (fine * 5), seed + 8) - 0.5f) * size * 0.030f;
                const float sx = x + push + hair, sy = y + push * 0.6f + down;
                const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
                const float fx = sx - x0, fy = sy - y0;
                const float v = (from.Get(x0, y0) * (1 - fx) + from.Get(x0 + 1, y0) * fx) * (1 - fy) +
                                (from.Get(x0, y0 + 1) * (1 - fx) + from.Get(x0 + 1, y0 + 1) * fx) * fy;
                const float gap = Clamp01((Fbm(x / (size * 0.035f), y / (size * 0.22f), seed + 9, 3) - 0.27f) * 14);
                m.At(x, y) = v * (0.6f + 0.4f * gap);
            }
        });
    }

    // Letters (a mask of clean lettering `size` pixels tall, with room below) as fresh paint:
    // frayed, dripping, lit, with a dark shadow and a red light behind.
    inline Image Painted(Mask letters, float size, int foot, uint32_t seed, float longest = 0.55f, bool light = true, Rgb wet = kWet)
    {
        Fray(letters, size, seed);
        const int count = std::max(3, int(letters.w / (size * 0.17f)));
        Drips(letters, foot - int(size * 0.42f), foot + int(size * 0.05f), count, size * longest, size * 0.026f, seed);
        const float k = size / 150;
        Image out = Blank(letters.w, letters.h);
        if (light)
        {
            Mask glow = letters;
            blood::Blur(glow, std::max(2, int(size * 0.085f)));
            Over(out, glow, 0, 0, { 210, 0, 0 }, 0.50f);
        }
        Mask shade = letters;
        blood::Blur(shade, std::max(1, int(size * 0.022f)));
        for (float& a : shade.a)
            a = Clamp01(a * 2.2f);
        Over(out, shade, int(size * 0.022f), int(size * 0.035f), { 6, 0, 0 }, 0.92f);
        Over(out, Wet(letters, k, wet, 1, 6), 0, 0);
        return out;
    }

    // ---- The slash behind what is chosen: a wet brush stroke, w x h pixels ----
    inline Image Slash(int w, int h, float k, uint32_t seed, Rgb wet, float solid = 1.25f, int drips = 0)
    {
        const int body = drips ? int(h * 0.80f) : h;
        Mask stroke = blood::Brush(w, body, seed, solid), m(w, h);
        for (int y = 0; y < body; y++)
            for (int x = 0; x < w; x++)
                m.At(x, y) = stroke.At(x, y);
        if (drips)
            Drips(m, body / 2, body, drips, (h - body) * 1.7f, 3.6f * k, seed + 5, int(w * 0.04f), int(w * 0.6f));
        return Wet(m, k, wet, 0.55f, 6);
    }

    // ---- Bone ----
    // A spike from (x, y), `length` pixels long towards `angle`, bent a little.
    inline void Spike(Image& m, float x, float y, float angle, float length, float thick, float bend, uint32_t seed)
    {
        const float co = std::cos(angle), si = std::sin(angle), reach = length + thick * 2;
        const int x0 = int(std::floor(x - reach)), x1 = int(x + reach), y0 = int(std::floor(y - reach)), y1 = int(y + reach);
        for (int j = std::max(0, y0); j <= std::min(m.h - 1, y1); j++)
            for (int i = std::max(0, x0); i <= std::min(m.w - 1, x1); i++)
            {
                const float dx = i + 0.5f - x, dy = j + 0.5f - y, t = (dx * co + dy * si) / length;
                if (t < -0.12f || t > 1.02f)
                    continue;
                const float side = -dx * si + dy * co - bend * length * t * t;
                const float r = thick * std::pow(Clamp01(1 - t), 0.72f) * (1 + 0.10f * (Noise(t * 9, 0.5f, seed) - 0.5f));
                const float edge = Clamp01(r + 0.6f - std::abs(side)) * Clamp01((t + 0.12f) * length * 0.5f);
                // An outline of shadow, so that it stands off whatever is behind it.
                Over(m, i, j, { 8, 1, 1 }, Clamp01(r + thick * 0.16f + 1 - std::abs(side)) * 0.85f * Clamp01((t + 0.12f) * length * 0.5f));
                if (edge <= 0)
                    continue;
                const float v = std::clamp(side / std::max(r, 0.5f), -1.0f, 1.0f);          // across it
                const float ny = v * co, nx = -v * si, nz = std::sqrt(std::max(0.0f, 1 - v * v));
                const float lit = Clamp01(-nx * 0.45f - ny * 0.6f + nz * 0.62f), grain = Fbm(t * 5, v * 3.5f, seed + 3, 3);
                const float tone = 0.20f + 0.92f * lit * (0.72f + grain * 0.5f) + 0.30f * std::pow(lit, 18.0f);
                const Rgb root{ 104, 22, 14 }, tip{ 233, 214, 172 };
                const Rgb c = Mix(root, tip, Clamp01(t * 2.1f + grain * 0.7f - 0.30f));
                Over(m, i, j, { c.r * tone, c.g * tone, c.b * tone }, edge);
            }
    }

    // ---- The bar of a slider: the game's health bar ----
    constexpr float kBarLean = 0.55f;   // how far its ends lean, in heights
    // The empty trough, in a red haze, with `pad` pixels around it.
    inline Image Trough(int w, int h, int pad)
    {
        Image out = Blank(w + pad * 2, h + pad * 2);
        Mask m(out.w, out.h);
        const float lean = h * kBarLean;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const float left = lean * (1 - (y + 0.5f) / h), right = w - lean * (y + 0.5f) / h;
                m.At(x + pad, y + pad) = Clamp01(x + 1 - left) * Clamp01(right - x);
            }
        Mask haze = m;
        blood::Blur(haze, std::max(1, pad / 3));
        Over(out, haze, 0, 0, { 200, 0, 8 }, 0.75f);
        for (int y = 0; y < out.h; y++)
            for (int x = 0; x < out.w; x++)
            {
                const float v = float(y - pad) / h, n = Fbm(x / (h * 1.4f), y / (h * 0.5f), 77, 3);
                Over(out, x, y, { 46 + 46 * n * (1 - v), 3, 8 }, m.At(x, y));
            }
        return out;
    }
    // What fills it: pale violet fire, white at its heart. Clip it to its value (BarEnd).
    inline Image Energy(int w, int h)
    {
        Image out = Blank(w, h);
        const float lean = h * kBarLean;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const float left = lean * (1 - (y + 0.5f) / h), right = w - lean * (y + 0.5f) / h, v = std::abs((y + 0.5f) / h - 0.5f) * 2;
                const float wisp = Fbm(x / (h * 1.7f) + y * 0.04f, y / (h * 0.45f), 23, 4);
                const float heart = Clamp01((1 - v * v) * 0.72f + (wisp - 0.46f) * 1.9f);
                Rgb c = Mix({ 92, 58, 168 }, { 176, 156, 242 }, Clamp01(heart * 1.6f));
                c = Mix(c, { 252, 250, 255 }, Clamp01(heart * 1.7f - 0.75f));
                const float rim = Smooth(0.72f, 1.0f, v);
                Over(out, x, y, Mix(c, { 70, 34, 130 }, rim * 0.8f), Clamp01(x + 1 - left) * Clamp01(right - x));
            }
        return out;
    }
    // Where a bar at `part` ends on its row v (0 top .. 1 foot), in pixels.
    inline float BarEnd(float part, float w, float h, float v)
    {
        const float lean = h * kBarLean;
        return lean + (w - lean) * Clamp01(part) - lean * v;
    }
    // The bone wedges: thin ones that split the bar (and, thicker, the one that marks the value).
    inline Image Wedge(int w, int h, uint32_t seed)
    {
        Image out = Blank(w, h);
        const float lean = h * kBarLean, thick = w - lean;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const float v = (y + 0.5f) / h, from = lean * (1 - v), u = (x + 0.5f - from) / thick;
                const float pinch = 0.16f * (1 - std::abs(v - 0.5f) * 2) + 0.05f * Noise(v * 6, 0.5f, seed);
                const float a = Clamp01((u - pinch) * thick + 0.5f) * Clamp01((1 - pinch - u) * thick + 0.5f);
                const float tone = 1.08f - 0.62f * Clamp01(u) + 0.18f * (Noise(x * 0.7f, y * 0.4f, seed + 1) - 0.5f);
                const bool rim = u < pinch + 1.2f / thick || u > 1 - pinch - 1.2f / thick || y == 0 || y == h - 1;
                Over(out, x, y, rim ? Rgb{ 44, 20, 12 } : Rgb{ 236 * tone, 220 * tone, 184 * tone }, a);
            }
        return out;
    }

    // ---- The mask's eyes: burning for On, hollow for Off. About 2.6 h wide ----
    inline Image Eyes(int h, bool on)
    {
        const int w = int(h * 2.6f);
        Image out = Blank(w, h);
        Mask m(w, h), core(w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int e = 0; e < 2; e++)
                {
                    const float side = e ? 1.0f : -1.0f, cx = w * 0.5f + side * h * 0.56f, cy = h * 0.52f;
                    // Slanted down towards the nose; flat above, round below.
                    float dx = (x + 0.5f - cx) / (h * 0.40f), dy = (y + 0.5f - cy) / (h * 0.40f) + side * dx * 0.42f;
                    const float top = -0.30f * (1 - dx * dx), low = 0.42f * (1 - dx * dx);
                    if (dx < -1 || dx > 1)
                        continue;
                    const float a = Clamp01((dy - top) * h * 0.40f + 0.5f) * Clamp01((low - dy) * h * 0.40f + 0.5f);
                    m.At(x, y) = std::max(m.At(x, y), a);
                    core.At(x, y) = std::max(core.At(x, y), a * Clamp01(1.25f - std::hypot(dx, dy * 1.4f) * 1.25f));
                }
        if (on)
        {
            Mask glow = m;
            blood::Blur(glow, std::max(1, h / 9));
            Over(out, glow, 0, 0, { 255, 120, 0 }, 0.95f);
        }
        else
        {
            Mask rim = m;
            blood::Blur(rim, 1);
            Over(out, rim, 0, 0, { 128, 112, 104 }, 0.85f);
        }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (on)
                    Over(out, x, y, Mix({ 246, 150, 8 }, { 255, 250, 196 }, core.At(x, y)), m.At(x, y));
                else
                    Over(out, x, y, { 14, 6, 6 }, m.At(x, y));
        return out;
    }

    // ---- The strip of bone the help is written on ----
    inline Image Strip(int w, int h, float k)
    {
        Image out = Blank(w, h);
        Mask m = blood::Brush(w, h, 63, 2.6f);
        for (int y = int(h * 0.08f); y < int(h * 0.92f); y++)   // whole where the words go, frayed past them
            for (int x = int(w * 0.03f); x < w; x++)
                m.At(x, y) = std::max(m.At(x, y), 1 - Smooth(0.86f, 0.93f, float(x) / w + 0.05f * (Noise(0.5f, y / (2.5f * k), 64) - 0.5f)));
        Mask shade = m;
        blood::Blur(shade, std::max(1, int(3 * k)));
        Over(out, shade, 0, int(2 * k), { 0, 0, 0 }, 0.8f);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const float n = Fbm(x / (60 * k), y / (18 * k), 91, 4), stain = Smooth(0.60f, 0.74f, Fbm(x / (90 * k), y / (60 * k), 17, 3));
                const float tone = 0.74f + n * 0.36f;
                const Rgb c = Mix({ kBoneInk.r * tone, kBoneInk.g * tone, kBoneInk.b * tone }, { 150, 40, 28 }, stain * 0.35f);
                Over(out, x, y, c, m.Get(x, y));
            }
        return out;
    }

    // ---- The page: cracked stone, the picture, the options' slab with its spikes ----
    // Distance to the nearest crack between stones about `cell` across, and the stone's own number.
    inline float Cracks(float x, float y, float cell, uint32_t seed, float& stone)
    {
        x /= cell, y /= cell;
        const int xi = int(std::floor(x)), yi = int(std::floor(y));
        float best = 9, next = 9;
        for (int j = -1; j <= 1; j++)
            for (int i = -1; i <= 1; i++)
            {
                uint32_t h = uint32_t(xi + i) * 374761393u + uint32_t(yi + j) * 668265263u + seed * 2246822519u;
                h = (h ^ (h >> 13)) * 1274126177u;
                h ^= h >> 16;
                const float px = xi + i + 0.1f + 0.8f * float(h & 0xFFF) / 4095.0f, py = yi + j + 0.1f + 0.8f * float((h >> 12) & 0xFFF) / 4095.0f;
                const float d = std::hypot(px - x, py - y);
                if (d < best)
                    next = best, best = d, stone = float(h >> 24) / 255.0f;
                else
                    next = std::min(next, d);
            }
        return (next - best) * cell;
    }

    // art: the picture, w x h pixels of BGRA (stride in bytes) at artX pixels, or null.
    // through: the F1 menu, where the game shows instead of a picture.
    struct Art { const uint8_t* bits = nullptr; int w = 0, h = 0, stride = 0, x = 0; };
    inline Image Page(int w, int h, float k, const Art& art, bool through)
    {
        Image page = Blank(w, h);
        // The stone: its height first, then lit from the fire at the right.
        Mask height(w, h);
        std::vector<float> depth(size_t(w) * h);
        const float reach = through ? 900.0f : 1920.0f;   // no stone is seen past this
        Rows(h, [&](int y) {
            for (int x = 0; x < std::min(w, int(reach * k)); x++)
            {
                const float u = x / k, v = y / k;
                const float wx = u + (Fbm(u / 70, v / 70, 3) - 0.5f) * 90, wy = v + (Fbm(u / 70, v / 70, 4) - 0.5f) * 90;
                float big = 0, small = 0;
                const float d = Cracks(wx, wy, 250, 11, big), e = Cracks(wx + 40, wy, 88, 12, small);
                const float wide = 3 + 9 * Fbm(u / 120, v / 120, 5, 2), hair = Smooth(0.52f, 0.66f, Fbm(u / 160, v / 160, 6, 2));
                const float open = 1 - Smooth(wide * 0.35f, wide * 1.9f, d), thin = (1 - Smooth(0.6f, 3.2f, e)) * hair;
                depth[size_t(y) * w + x] = std::max(open, thin * 0.6f);
                height.At(x, y) = Fbm(u / 34, v / 34, 8, 5) * 9 + Fbm(u / 5, v / 5, 9, 2) * 1.5f + big * 6 + Smooth(0, 26, d) * 7 +
                                  hair * Smooth(0, 9, e) * 2.5f - open * 13 - thin * 4;
            }
        });
        Rows(h, [&](int y) {
            for (int x = 0; x < std::min(w, int(reach * k)); x++)
            {
                const float u = x / k, v = y / k;
                const float gx = (height.Get(std::min(x + 1, w - 1), y) - height.Get(std::max(x - 1, 0), y)) * k * 0.55f;
                const float gy = (height.Get(x, std::min(y + 1, h - 1)) - height.Get(x, std::max(y - 1, 0))) * k * 0.55f;
                const float nz = 1 / std::sqrt(gx * gx + gy * gy + 1), in = depth[size_t(y) * w + x];
                const float cold = Clamp01((gx * 0.45f + gy * 0.60f + 0.60f) * nz), hot = Clamp01((-gx * 0.85f + gy * 0.15f + 0.22f) * nz);
                const float away = std::hypot((u - 900) / 900, (v - 420) / 760), fire = Clamp01(1.15f - away);
                const float edge = 1 - 0.55f * Smooth(0.55f, 1.35f, std::hypot((u - 620) / 1000, (v - 520) / 700));
                const float grey = (9 + 52 * cold * cold) * edge * (1 - in * 0.88f);
                const float ember = in * Smooth(0.45f, 0.75f, Fbm(u / 210, v / 210, 14, 2)) * (0.35f + fire);
                const Rgb c{ grey * 1.02f + 150 * hot * fire * fire * (1 - in) + 150 * ember, grey * 0.96f + 14 * hot * fire * fire + 12 * ember,
                             grey * 0.95f + 10 * hot * fire * fire + 6 * ember };
                float a = 1;
                if (through)   // a broken edge, the game past it
                    a = 0.96f * (1 - Smooth(610, 640, u - (Fbm(u / 60, v / 60, 21) - 0.5f) * 90));
                Over(page, x, y, c, a);
            }
        });
        // Rick, out of the dark at the left.
        if (art.bits)
            Rows(art.h, [&](int y) {
                for (int x = 0; x < art.w; x++)
                {
                    const float n = (Fbm(x / (70 * k), y / (70 * k), 12) - 0.5f) * 0.5f;
                    const float a = Smooth(0.0f, 0.30f, float(x) / art.w + n * 0.5f) * (1 - 0.75f * Smooth(0.30f, 0.62f, float(y) / art.h));
                    const uint8_t* p = art.bits + size_t(y) * art.stride + size_t(x) * 4;
                    Over(page, art.x + x, y, { float(p[2]), float(p[1]), float(p[0]) }, a);
                }
            });
        // Blood thrown on the stone, under everything else.
        for (const auto& s : { std::array<float, 4>{ 70, 12, 28, 1010 }, { 62, 9, 566, 230 }, { 34, 4, 330, 960 }, { 20, 9, 610, 660 } })
        {
            const Image splat = blood::Splat(std::max(4, int(s[0] * k)), uint32_t(s[1]));
            Over(page, splat, int(s[2] * k) - splat.w / 2, int(s[3] * k) - splat.h / 2, 0.85f);
        }

        // The slab: a red haze, spikes behind it, then its dark face with chipped edges.
        const float px = kPanelX * k, py = kPanelY * k, pw = kPanelW * k, ph = kPanelH * k;
        auto inside = [&](int x, int y) {   // how far inside the chipped edge, in pixels
            const float chip = (Fbm(x / (15 * k), y / (15 * k), 31, 3) - 0.35f) * 15 * k;
            return std::min({ x - px, y - py, px + pw - x, py + ph - y }) - chip * 0.7f;
        };
        const int pad = int(60 * k);
        {
            Mask haze(int(pw) + pad * 2, int(ph) + pad * 2);
            for (int y = pad; y < haze.h - pad; y++)
                for (int x = pad; x < haze.w - pad; x++)
                    haze.At(x, y) = 1;
            blood::Blur(haze, pad / 4);
            Over(page, haze, int(px) - pad, int(py) - pad, { 170, 0, 6 }, 0.62f);
        }
        const struct { float x, y, turn, length, thick, bend; } spikes[] = {
            // The corner by the sections, as around the brain in the game's health bar.
            { 716, 470, 3.02f, 62, 11, 0.10f }, { 714, 430, 3.36f, 84, 14, -0.12f }, { 722, 408, 3.90f, 104, 16, 0.12f },
            { 752, 404, 4.36f, 82, 13, -0.10f }, { 796, 404, 4.62f, 58, 11, 0.12f }, { 838, 406, 4.86f, 40, 9, 0.10f },
            // Down the left.
            { 716, 590, 3.24f, 46, 10, 0.12f }, { 716, 716, 3.00f, 56, 11, -0.10f }, { 716, 846, 3.26f, 42, 9, 0.10f },
            { 720, 922, 2.66f, 74, 13, 0.12f }, { 742, 938, 2.16f, 56, 11, -0.12f },
            // The right corners.
            { 1884, 420, 5.62f, 60, 13, 0.10f }, { 1886, 640, 0.10f, 44, 11, 0.10f }, { 1882, 930, 0.72f, 62, 13, -0.10f },
        };
        uint32_t seed = 100;
        for (const auto& s : spikes)
            Spike(page, s.x * k, s.y * k, s.turn, s.length * 1.12f * k, s.thick * 1.45f * k, s.bend, seed++);
        for (int y = std::max(0, int(py)); y < std::min(h, int(py + ph) + 1); y++)
            for (int x = std::max(0, int(px)); x < std::min(w, int(px + pw) + 1); x++)
            {
                const float in = inside(x, y), a = Clamp01(in);
                if (a <= 0)
                    continue;
                const float v = (y - py) / ph, u = (x - px) / pw, n = Fbm(x / (120 * k), y / (40 * k), 33);
                const float rim = 1 - Smooth(0, 5 * k, in), warm = (1 - v) * (1 - v);
                Rgb c{ 13 + 24 * warm + 9 * n, 7 + 3 * warm + 3 * n, 8 + 4 * warm + 4 * n };
                c = Mix(c, { 118, 92, 78 }, rim * (0.45f + 0.4f * n) * (y - py < ph * 0.5f ? 1.0f : 0.6f));
                Over(page, x, y, c, a * (through ? 0.93f : Mix(0.90f, 0.95f, u)));
            }
        // Blood run along its foot.
        {
            const int bw = int(pw * 0.97f), bh = int(86 * k), lip = int(20 * k);
            Mask m(bw, bh);
            for (int x = 0; x < bw; x++)
            {
                const float swell = Fbm(x / (90 * k), 0.5f, 51, 3), ends = Smooth(0, 60 * k, float(x)) * Smooth(0, 60 * k, float(bw - x));
                const float top = lip * (0.95f - 0.75f * swell * ends), low = lip * (0.95f + 0.55f * swell * ends);
                for (int y = 0; y < lip * 2; y++)
                    m.At(x, y) = Clamp01(y + 1 - top) * Clamp01(low - y);
            }
            Drips(m, 0, lip * 2, 24, 60 * k, 4.6f * k, 9);
            const int bx = int(px + pw * 0.015f), by = int(py + ph) - int(lip * 0.7f);
            Mask shade = m;
            blood::Blur(shade, std::max(1, int(3 * k)));
            Over(page, shade, bx + int(2 * k), by + int(4 * k), { 0, 0, 0 }, 0.8f);
            Over(page, Wet(m, k, { 176, 9, 8 }, 0.9f, 5), bx, by);
        }
        // The strip for the help.
        Over(page, Strip(int(kHelpW * k), int(kHelpH * k), k), int(kHelpX * k), int(kHelpY * k));
        return page;
    }
}
