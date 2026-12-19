// The blood the F1 menu and the launcher are painted with: dry brush strokes,
// splatter, torn lettering and the scratched frame, in the manner of the game's
// own menus. Everything is computed here - nothing comes from the game's files.
// Plain C++17 with no platform code (the game's renderer bridge uses it too).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sh::blood
{
    struct Rng
    {
        uint32_t s;
        explicit Rng(uint32_t seed) : s(seed * 2654435761u ^ 0x5A17B10Du) { if (!s) s = 1; for (int i = 0; i < 4; i++) Next(); }
        float Next()   // 0..1
        {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            return float(s >> 8) / 16777216.0f;
        }
        float In(float lo, float hi) { return lo + (hi - lo) * Next(); }
    };

    inline float Noise(float x, float y, uint32_t seed)
    {
        const int xi = int(std::floor(x)), yi = int(std::floor(y));
        const float fx = x - xi, fy = y - yi, sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
        auto v = [&](int a, int b) {
            uint32_t h = uint32_t(xi + a) * 374761393u + uint32_t(yi + b) * 668265263u + seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return float((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
        };
        const float top = v(0, 0) + (v(1, 0) - v(0, 0)) * sx, low = v(0, 1) + (v(1, 1) - v(0, 1)) * sx;
        return top + (low - top) * sy;
    }
    inline float Fbm(float x, float y, uint32_t seed, int octaves = 4)
    {
        float sum = 0, amp = 1, total = 0;
        for (int o = 0; o < octaves; o++)
        {
            sum += Noise(x, y, seed + uint32_t(o) * 17) * amp;
            total += amp;
            x *= 2.17f, y *= 2.17f, amp *= 0.55f;
        }
        return sum / total;
    }
    inline float Clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

    // A greyscale picture, 0..1.
    struct Mask
    {
        int w = 0, h = 0;
        std::vector<float> a;
        Mask() = default;
        Mask(int w_, int h_) : w(w_), h(h_), a(size_t(w_) * h_) {}
        float& At(int x, int y) { return a[size_t(y) * w + x]; }
        float Get(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : a[size_t(y) * w + x]; }
    };
    struct Image
    {
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;   // straight alpha
    };

    // Box blur run three times (about a Gaussian).
    inline void Blur(Mask& m, int radius)
    {
        if (radius < 1 || !m.w || !m.h)
            return;
        std::vector<float> tmp(m.a.size());
        const float k = 1.0f / float(2 * radius + 1);
        for (int pass = 0; pass < 3; pass++)
        {
            for (int y = 0; y < m.h; y++)
            {
                float sum = 0;
                for (int x = -radius; x <= radius; x++)
                    sum += m.Get(x, y);
                for (int x = 0; x < m.w; x++)
                {
                    tmp[size_t(y) * m.w + x] = sum * k;
                    sum += m.Get(x + radius + 1, y) - m.Get(x - radius, y);
                }
            }
            m.a.swap(tmp);
            for (int x = 0; x < m.w; x++)
            {
                float sum = 0;
                for (int y = -radius; y <= radius; y++)
                    sum += m.Get(x, y);
                for (int y = 0; y < m.h; y++)
                {
                    tmp[size_t(y) * m.w + x] = sum * k;
                    sum += m.Get(x, y + radius + 1) - m.Get(x, y - radius);
                }
            }
            m.a.swap(tmp);
        }
    }

    // A dry brush stroke: solid at the left, breaking up into bristles to the right.
    // solid: how far along it stays whole (1 = about half way).
    inline Mask Brush(int w, int h, uint32_t seed, float solid = 1.0f)
    {
        Mask m(w, h);
        const float k = h / 80.0f;
        for (int y = 0; y < h; y++)
        {
            const float v = std::abs((y + 0.5f) / h - 0.5f) * 2;
            const float bristle = Noise(0.5f, y / (2.3f * k), seed), start = Noise(0.5f, y / (4.5f * k), seed + 1) * 46 * k;
            const float reach = 1 - 0.16f * Noise(0.5f, y / (3.0f * k), seed + 2);
            for (int x = 0; x < w; x++)
            {
                const float u = float(x) / w;
                const float grain = Noise(x / (3.0f * k), y / (3.0f * k), seed + 3) * 0.22f +
                                    Noise(u * 7, y / (2.0f * k), seed + 4) * 0.5f;
                const float body = (bristle + grain) * 1.25f * solid - std::pow(u, 1.6f) * 0.95f;
                const float edge = Clamp01((1 - v - 0.13f * Fbm(x / (16 * k), y / (16 * k), seed + 5, 3)) * 7);
                m.At(x, y) = Clamp01(Clamp01(body) * 3.2f - 0.55f) * edge * Clamp01((x - start) / (9 * k)) *
                             Clamp01((reach - u) * 14);
            }
        }
        return m;
    }

    // A stroke's soft light: the same stroke, blurred, with `pad` more pixels on every side.
    inline Mask Glow(const Mask& stroke, int pad)
    {
        Mask m(stroke.w + pad * 2, stroke.h + pad * 2);
        for (int y = 0; y < stroke.h; y++)
            for (int x = 0; x < stroke.w; x++)
                m.At(x + pad, y + pad) = stroke.Get(x, y);
        Blur(m, std::max(1, pad / 3));
        return m;
    }

    inline void Disc(Mask& m, float cx, float cy, float r, float stretch = 1, float angle = 0)
    {
        const float c = std::cos(angle), s = std::sin(angle), reach = r * std::max(1.0f, stretch) + 2;
        for (int y = std::max(0, int(cy - reach)); y <= std::min(m.h - 1, int(cy + reach)); y++)
            for (int x = std::max(0, int(cx - reach)); x <= std::min(m.w - 1, int(cx + reach)); x++)
            {
                const float dx = x - cx, dy = y - cy, a = (dx * c + dy * s) / stretch, b = -dx * s + dy * c;
                m.At(x, y) = std::max(m.At(x, y), Clamp01(r + 0.5f - std::hypot(a, b)));
            }
    }

    // Thrown blood, about 5 radii across: a torn pool, threads flung from it, drops at their ends.
    inline Image Splat(int radius, uint32_t seed)
    {
        Rng rng(seed);
        const float r = float(radius);
        const int size = radius * 5;
        const float c = size * 0.5f;
        Mask m(size, size);
        // The pool: a ragged outline, longer where it was thrown to.
        for (int y = int(c - r * 1.6f); y < int(c + r * 1.6f); y++)
            for (int x = int(c - r * 1.6f); x < int(c + r * 1.6f); x++)
            {
                const float dx = (x - c) / 1.18f, dy = (y - c) / 0.9f, d = std::hypot(dx, dy) / r;
                const float nx = d > 0 ? dx / (d * r) : 0, ny = d > 0 ? dy / (d * r) : 0;
                const float lobes = Noise(nx * 1.6f + 9, ny * 1.6f + 9, seed + 20), spikes = Noise(nx * 7 + 40, ny * 7 + 40, seed + 21);
                const float edge = 0.34f + lobes * 0.5f + spikes * spikes * 0.42f;
                m.At(x, y) = Clamp01((edge - d) * r * 0.6f);
            }
        for (int i = 0; i < 58; i++)
        {
            const bool thread = i < 34 && radius > 30;   // the rest are loose drops
            const float a = rng.In(0, 6.2832f), flung = r * (0.95f + std::pow(rng.Next(), 2.0f) * 1.35f), bend = rng.In(-0.10f, 0.10f);
            const float thick = rng.In(0.4f, 1.0f) * r * 0.028f;
            for (float t = r * 0.45f; thread && t < flung; t += 0.7f)
            {
                const float q = t / flung, way = a + bend * q * q;
                Disc(m, c + std::cos(way) * t * 1.12f, c + std::sin(way) * t * 0.9f, thick * (1.15f - q) + 0.3f);
            }
            const float drop = std::pow(rng.Next(), 3.0f) * r * 0.075f + r * 0.012f;
            Disc(m, c + std::cos(a + bend) * flung * 1.12f, c + std::sin(a + bend) * flung * 0.9f, drop, rng.In(1.0f, 1.9f), a + bend);
        }
        // Thin places where the wall shows through.
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (float& a = m.At(x, y); a > 0)
                    a *= Clamp01((Fbm(x / (r * 0.42f), y / (r * 0.42f), seed + 30, 4) - 0.27f) * 11);
        // Lit as a wet surface: thick in the middle, thin at the rim, folds across it.
        Mask height = m, broad = m;
        Blur(height, std::max(1, radius / 45));
        Blur(broad, std::max(2, radius / 12));
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (broad.At(x, y) > 0.002f)
                    height.At(x, y) = height.At(x, y) * 0.35f + broad.At(x, y) * 0.8f +
                                      Fbm(x / (r * 0.30f), y / (r * 0.22f), seed + 31, 2) * 0.75f * broad.At(x, y);
        Image out;
        out.w = out.h = size;
        out.rgba.resize(size_t(size) * size * 4);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
            {
                const float a = m.At(x, y);
                if (a <= 0)
                    continue;
                const float gx = (height.Get(x + 1, y) - height.Get(x - 1, y)) * r * 0.16f;
                const float gy = (height.Get(x, y + 1) - height.Get(x, y - 1)) * r * 0.16f;
                const float nz = 1 / std::sqrt(gx * gx + gy * gy + 1);
                const float facing = (gx * 0.5f + gy * 0.65f + 0.57f) * nz;   // light from the upper left
                const float shine = std::pow(Clamp01((gx * 0.36f + gy * 0.48f + 0.80f) * nz), 42.0f);
                const float thick = Clamp01(broad.At(x, y)), tone = 0.30f + 0.75f * Clamp01(facing) - 0.22f * thick;
                uint8_t* p = &out.rgba[(size_t(y) * size + x) * 4];
                p[0] = uint8_t(std::min(255.0f, 176 * tone + 120 * shine * thick));
                p[1] = uint8_t(std::min(255.0f, 5 * tone + 62 * shine * thick));
                p[2] = uint8_t(std::min(255.0f, 5 * tone + 58 * shine * thick));
                p[3] = uint8_t(a * 255);
            }
        return out;
    }

    // Tears lettering drawn at `size` pixels: its outline pushed about, bits bitten out.
    // Works on a w x h part of a greyscale picture (stride in pixels).
    template <class T>
    void Tear(T* pixels, int stride, int w, int h, float size, uint32_t seed, float full)
    {
        std::vector<float> from(size_t(w) * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                from[size_t(y) * w + x] = float(pixels[size_t(y) * stride + x]) / full;
        const float cell = size * 0.20f, push = size * 0.085f;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const float sx = x + (Fbm(x / cell, y / cell, seed, 3) - 0.5f) * 2 * push;
                const float sy = y + (Fbm(x / cell, y / cell, seed + 50, 3) - 0.5f) * 2 * push;
                const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
                const float fx = sx - x0, fy = sy - y0;
                auto at = [&](int a, int b) { return a < 0 || b < 0 || a >= w || b >= h ? 0.0f : from[size_t(b) * w + a]; };
                float v = (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) +
                          (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
                v *= Clamp01((Fbm(x / (size * 0.13f), y / (size * 0.13f), seed + 90, 4) - 0.27f) * 12);
                pixels[size_t(y) * stride + x] = T(v * full);
            }
    }

    // The scratched frame: each side drawn several times by an unsteady hand. k: scale (1 at 1080p).
    struct Scratch { float x0, y0, x1, y1, width, alpha; };
    inline std::vector<Scratch> Frame(float x0, float y0, float x1, float y1, float k, uint32_t seed)
    {
        std::vector<Scratch> out;
        Rng rng(seed);
        auto j = [&] { return (rng.Next() + rng.Next() - 1) * 8 * k; };
        const float cx[5] = { x0, x1, x1, x0, x0 }, cy[5] = { y0, y0, y1, y1, y0 };
        for (int pass = 0; pass < 9; pass++)
            for (int s = 0; s < 4; s++)
            {
                const float dx = float((cx[s + 1] > cx[s]) - (cx[s + 1] < cx[s])), dy = float((cy[s + 1] > cy[s]) - (cy[s + 1] < cy[s]));
                const float a = rng.Next() * 16 * k, b = rng.Next() * 16 * k;
                out.push_back({ cx[s] - dx * a + j(), cy[s] - dy * a + j(), cx[s + 1] + dx * b + j(), cy[s + 1] + dy * b + j(),
                                std::max(1.0f, rng.In(1.0f, 3.2f) * k), rng.In(0.35f, 1.0f) });
            }
        return out;
    }
}
