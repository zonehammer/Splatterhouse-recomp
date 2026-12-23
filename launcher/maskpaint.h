// Painting on a mask in 3D (maskfile.h loads it): recolouring, a brush, pictures, and the
// view of it. Drawn by the processor, no graphics API. Plain C++17, no platform code.
//
// rickfile.h and the Rick page use it too, for the whole of Rick: he wears several pictures (sheets).
//
// The paint is a layer of its own over the mask's colours, so either can change without the
// other. The brush is a ball in the model's space: paint runs on over seams in the texture.
// Pictures are thrown on from where you look, onto what you can see.
#pragma once

#include "maskfile.h"

namespace sh::mask
{
    struct Colour { uint8_t r = 0, g = 0, b = 0; };
    struct Look   // of the whole mask
    {
        Colour tint{ 200, 20, 16 };
        int strength = 0;       // of the tint, percent
        int brightness = 100;   // percent
    };

    // The mask's colours with the look and the paint on them. weight: how much each pixel takes
    // of the look, 0 to 255; empty is all of it. Only the pixels of `area` when that isn't empty.
    struct Area { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    inline void Mix(const Picture& base, const Picture& paint, const Bytes& weight, const Look& look, float white, Picture& out, Area area = {})
    {
        if (out.w != base.w || out.h != base.h)
            out = Picture(base.w, base.h), area = {};
        if (area.x1 <= area.x0)
            area = { 0, 0, base.w, base.h };
        const float strength = look.strength / 100.0f, brightness = look.brightness / 100.0f;
        const float c[3] = { float(look.tint.r), float(look.tint.g), float(look.tint.b) };
        for (int y = area.y0; y < area.y1; y++)
        for (int x = area.x0; x < area.x1; x++)
        {
            const size_t i = (size_t(y) * base.w + x) * 4;
            const uint8_t *b = &base.rgba[i], *p = &paint.rgba[i];
            const float takes = weight.empty() ? 1 : weight[i / 4] / 255.0f, tint = strength * takes, bright = 1 + (brightness - 1) * takes;
            const float light = std::min(1.25f, (b[0] * 0.30f + b[1] * 0.59f + b[2] * 0.11f) / white);
            const float a = p[3] / 255.0f, worn = 0.35f + 0.65f * light;   // paint keeps the mask's cracks and shadows
            for (int k = 0; k < 3; k++)
            {
                // The tint: its dark, itself, and towards white where the mask shines.
                const float dyed = light < 1 ? c[k] * light : c[k] + (255 - c[k]) * (light - 1);
                const float v = (b[k] + (dyed - b[k]) * tint) * bright;
                out.rgba[i + k] = uint8_t(std::clamp(v + (p[k] * worn - v) * a, 0.0f, 255.0f));
            }
            out.rgba[i + 3] = 255;
        }
    }
    // How light the mask is at its lightest (all but the top 5%).
    inline float White(const Picture& m)
    {
        std::array<size_t, 256> count{};
        for (size_t i = 0; i < m.rgba.size(); i += 4)
            count[size_t(m.rgba[i] * 0.30f + m.rgba[i + 1] * 0.59f + m.rgba[i + 2] * 0.11f)]++;
        size_t left = m.rgba.size() / 4 / 20;
        for (int v = 255; v > 24; v--)
        {
            if (count[size_t(v)] > left)
                return float(v);
            left -= count[size_t(v)];
        }
        return 24;
    }

    struct Vec { float x = 0, y = 0, z = 0; };
    inline float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

    // Where the mask is seen from. The screen: x right, y down, z towards the eye.
    struct Camera
    {
        float yaw = -0.45f, pitch = 0.08f, zoom = 1;
        Vec centre;
        float size = 1;   // of the model
        int w = 0, h = 0;

        float Scale() const { return std::min(w, h) * 0.86f / size * zoom; }
        Vec Turn(Vec p) const   // model to view directions (y up)
        {
            const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
            const Vec a{ p.y * cy + p.x * sy, p.z, -p.y * sy + p.x * cy };
            return { a.x, a.y * cp - a.z * sp, a.y * sp + a.z * cp };
        }
        Vec Project(Vec p) const
        {
            const Vec t = Turn({ p.x - centre.x, p.y - centre.y, p.z - centre.z });
            return { w * 0.5f + t.x * Scale(), h * 0.5f - t.y * Scale(), t.z };
        }
        Vec Unproject(Vec s) const
        {
            const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
            const float x = (s.x - w * 0.5f) / Scale(), y = (h * 0.5f - s.y) / Scale();
            const float up = y * cp + s.z * sp, out = -y * sp + s.z * cp;
            return { x * sy + out * cy + centre.x, x * cy - out * sy + centre.y, up + centre.z };
        }
    };

    // A picture the model wears, and what is painted on it.
    struct Sheet
    {
        Picture base, paint, colours;   // as it came; the layer; what it looks like now
        Bytes weight;                   // where the look goes (Mix)
        float white = 255;
        int look = 0;                   // which of the easel's looks it takes
    };

    class Easel
    {
    public:
        std::vector<Part> parts;
        std::vector<Sheet> sheets;
        std::array<Look, 3> looks;
        Camera camera;

        // A mask, with its one picture.
        void Show(const Model& model)
        {
            Sheet s;
            s.base = model.paintable, s.white = White(s.base);
            std::vector<Sheet> all;
            all.push_back(std::move(s));
            Show(model.parts, std::move(all));
        }
        void Show(std::vector<Part> newParts, std::vector<Sheet> newSheets)
        {
            parts = std::move(newParts), sheets = std::move(newSheets);
            for (Sheet& s : sheets)
                s.paint = Picture(s.base.w, s.base.h);
            m_undo.clear();
            m_dirty.assign(sheets.size(), {});
            Vec lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
            for (const Part& p : parts)
                for (const Vertex& v : p.verts)
                {
                    lo = { std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z) };
                    hi = { std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z) };
                }
            camera.centre = { (lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2 };
            camera.size = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 0.001f });
            m_middle = camera.centre.y;
            Spread();
            Refresh();
        }
        // The mask's colours as they were, when the model holds an already repainted mask.
        void SetBase(Picture p)
        {
            if (p.w == sheets[0].base.w && p.h == sheets[0].base.h)
                sheets[0].base = std::move(p), sheets[0].white = White(sheets[0].base);
            Refresh();
        }
        void Refresh()
        {
            for (Sheet& s : sheets)
                Mix(s.base, s.paint, s.weight, looks[size_t(s.look)], s.white, s.colours);
            m_dirty.assign(sheets.size(), {});
        }
        void RefreshPainted()   // only what was painted on since
        {
            for (size_t i = 0; i < sheets.size(); i++)
                if (m_dirty[i].x1 > m_dirty[i].x0)
                {
                    Sheet& s = sheets[i];
                    Mix(s.base, s.paint, s.weight, looks[size_t(s.look)], s.white, s.colours, m_dirty[i]);
                    m_dirty[i] = {};
                }
        }

        // ---- Undo: the paint before each stroke ----
        void Begin()
        {
            std::vector<Bytes> now;
            size_t size = 1;
            for (const Sheet& s : sheets)
                now.push_back(s.paint.rgba), size += s.paint.rgba.size();
            m_undo.push_back(std::move(now));
            if (m_undo.size() > std::clamp<size_t>((size_t(120) << 20) / size, 4, 24))
                m_undo.erase(m_undo.begin());
        }
        bool CanUndo() const { return !m_undo.empty(); }
        void Undo()
        {
            if (m_undo.empty())
                return;
            for (size_t i = 0; i < sheets.size(); i++)
                sheets[i].paint.rgba = std::move(m_undo.back()[i]);
            m_undo.pop_back();
            Refresh();
        }
        void ClearPaint()
        {
            for (Sheet& s : sheets)
                std::fill(s.paint.rgba.begin(), s.paint.rgba.end(), uint8_t(0));
        }

        // ---- The view ----
        // out: camera.w x camera.h, see-through where there is no mask.
        void Draw(Picture& out)
        {
            const int w = camera.w, h = camera.h;
            if (out.w != w || out.h != h)
                out = Picture(w, h);
            std::fill(out.rgba.begin(), out.rgba.end(), uint8_t(0));
            m_depth.assign(size_t(w) * h, -1e9f);
            m_drawn = camera;
            for (const Part& p : parts)
            {
                const Picture& skin = p.sheet >= 0 ? sheets[size_t(p.sheet)].colours : p.skin;
                std::vector<Vec> at(p.verts.size()), n(p.verts.size());
                for (size_t i = 0; i < at.size(); i++)
                {
                    const Vertex& v = p.verts[i];
                    at[i] = camera.Project({ v.x, v.y, v.z }), n[i] = camera.Turn({ v.nx, v.ny, v.nz });
                }
                for (size_t t = 0; t + 2 < p.tris.size(); t += 3)
                {
                    const uint16_t i[3] = { p.tris[t], p.tris[t + 1], p.tris[t + 2] };
                    const Vec a = at[i[0]], b = at[i[1]], c = at[i[2]];
                    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                    if (std::abs(area) < 1e-6f)
                        continue;
                    const int x0 = std::max(0, int(std::min({ a.x, b.x, c.x }))), x1 = std::min(w - 1, int(std::max({ a.x, b.x, c.x })) + 1);
                    const int y0 = std::max(0, int(std::min({ a.y, b.y, c.y }))), y1 = std::min(h - 1, int(std::max({ a.y, b.y, c.y })) + 1);
                    for (int y = y0; y <= y1; y++)
                        for (int x = x0; x <= x1; x++)
                        {
                            const float px = x + 0.5f - a.x, py = y + 0.5f - a.y;
                            const float v = (px * (c.y - a.y) - (c.x - a.x) * py) / area, u = ((b.x - a.x) * py - px * (b.y - a.y)) / area, s = 1 - u - v;
                            if (u < -1e-4f || v < -1e-4f || s < -1e-4f)
                                continue;
                            const float z = a.z * s + b.z * v + c.z * u;
                            float& deep = m_depth[size_t(y) * w + x];
                            if (z <= deep)
                                continue;
                            deep = z;
                            const Vertex &va = p.verts[i[0]], &vb = p.verts[i[1]], &vc = p.verts[i[2]];
                            float col[3];
                            Sample(skin, va.u * s + vb.u * v + vc.u * u, va.v * s + vb.v * v + vc.v * u, col);
                            Vec m{ n[i[0]].x * s + n[i[1]].x * v + n[i[2]].x * u, n[i[0]].y * s + n[i[1]].y * v + n[i[2]].y * u,
                                   n[i[0]].z * s + n[i[1]].z * v + n[i[2]].z * u };
                            const float len = std::max(1e-6f, std::sqrt(Dot(m, m)));
                            m = { m.x / len, m.y / len, m.z / len };
                            if (m.z < 0)
                                m = { -m.x, -m.y, -m.z };   // the inside of the mask
                            const float key = std::max(0.0f, Dot(m, { -0.42f, 0.50f, 0.757f })), rim = std::pow(1 - m.z, 3.0f);
                            const float shine = std::pow(std::max(0.0f, Dot(m, { -0.224f, 0.267f, 0.937f })), 40.0f) * 26;
                            uint8_t* to = out.At(x, y);
                            to[0] = uint8_t(std::min(255.0f, col[0] * (0.42f + 0.88f * key) + shine + 70 * rim));
                            to[1] = uint8_t(std::min(255.0f, col[1] * (0.40f + 0.88f * key) + shine + 10 * rim));
                            to[2] = uint8_t(std::min(255.0f, col[2] * (0.40f + 0.88f * key) + shine + 8 * rim));
                            to[3] = 255;
                        }
                }
            }
        }
        // Is there mask at this pixel of the last picture drawn? Where, in the model's space?
        bool Hit(float x, float y, Vec& at) const
        {
            const int ix = int(std::floor(x)), iy = int(std::floor(y));
            if (ix < 0 || iy < 0 || ix >= m_drawn.w || iy >= m_drawn.h || m_depth.empty() || m_depth[size_t(iy) * m_drawn.w + ix] < -1e8f)
                return false;
            at = m_drawn.Unproject({ x, y, m_depth[size_t(iy) * m_drawn.w + ix] });
            return true;
        }

        // ---- Painting ----
        // A ball of paint; radius in the model's size. rub: takes paint away instead.
        void Dab(Vec at, float radius, Colour c, bool rub, bool both)
        {
            const float r = radius * camera.size, hard = r * 0.72f;
            const Vec eye = Eye();
            for (int side = 0; side < (both ? 2 : 1); side++)
            {
                const float y = side ? m_middle * 2 - at.y : at.y, ey = side ? -eye.y : eye.y;
                for (const Run& run : m_runs)
                {
                    if (at.x + r < run.lo.x || at.x - r > run.hi.x || y + r < run.lo.y || y - r > run.hi.y || at.z + r < run.lo.z || at.z - r > run.hi.z)
                        continue;
                    for (size_t i = run.first; i < run.last; i++)
                    {
                        const Spot& s = m_spots[i];
                        const float dx = s.at.x - at.x, dy = s.at.y - y, dz = s.at.z - at.z, d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 >= r * r || Dot(s.n, { eye.x, ey, eye.z }) < -0.25f)   // not through to the other side
                            continue;
                        const float d = std::sqrt(d2);
                        Lay(run.sheet, s.texel, c, d < hard ? 1 : (r - d) / (r - hard), rub);
                    }
                }
            }
        }
        // From the last dab to this one, without gaps.
        void Stroke(float x0, float y0, float x1, float y1, float radius, Colour c, bool rub, bool both)
        {
            const float step = std::max(1.0f, radius * camera.size * m_drawn.Scale() * 0.3f), along = std::hypot(x1 - x0, y1 - y0);
            const int n = std::max(1, int(along / step));
            for (int i = 1; i <= n; i++)
            {
                Vec at;
                if (Hit(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, at))
                    Dab(at, radius, c, rub, both);
            }
        }
        // A picture on what is seen, its middle at (x, y), `wide` pixels across.
        void Throw(const Picture& pic, float x, float y, float wide, bool both)
        {
            if (!pic || m_depth.empty())
                return;
            const float k = pic.w / std::max(1.0f, wide), slack = camera.size * 0.012f;
            const Vec eye = Eye();
            for (int side = 0; side < (both ? 2 : 1); side++)
                for (const Run& run : m_runs)
                for (size_t i = run.first; i < run.last; i++)
                {
                    const Spot& s = m_spots[i];
                    const Vec at = side ? Vec{ s.at.x, m_middle * 2 - s.at.y, s.at.z } : s.at, n = side ? Vec{ s.n.x, -s.n.y, s.n.z } : s.n;
                    if (Dot(n, eye) < 0.05f)
                        continue;
                    const Vec p = m_drawn.Project(at);
                    const float u = (p.x - x) * k + pic.w * 0.5f, v = (p.y - y) * k + pic.h * 0.5f;
                    if (u < 0 || v < 0 || u >= pic.w || v >= pic.h)
                        continue;
                    const int ix = int(p.x), iy = int(p.y);
                    if (ix < 0 || iy < 0 || ix >= m_drawn.w || iy >= m_drawn.h || p.z < m_depth[size_t(iy) * m_drawn.w + ix] - slack * (side ? 3 : 1))
                        continue;   // behind something
                    const uint8_t* c = pic.At(int(u), int(v));
                    Lay(run.sheet, s.texel, { c[0], c[1], c[2] }, c[3] / 255.0f, false);
                }
        }

        // The round picture for the game's mask menu.
        Picture Portrait()
        {
            constexpr int kSize = 256, kMore = 3;
            const Camera before = camera;
            camera.yaw = -0.45f, camera.pitch = 0.06f, camera.zoom = 1, camera.w = camera.h = kSize * kMore;
            Picture big, out(kSize, kSize);
            Draw(big);
            camera = before;
            m_depth.clear();   // of another view: nothing to paint on until the next Draw
            for (int y = 0; y < kSize; y++)
                for (int x = 0; x < kSize; x++)
                {
                    const float d = std::hypot(x - 127.5f, y - 127.5f), back = 1 - 0.65f * d / 128;
                    const float wall[3] = { 74 * back, 60 * back, 52 * back };
                    float sum[3] = {};
                    for (int j = 0; j < kMore; j++)
                        for (int i = 0; i < kMore; i++)
                        {
                            const uint8_t* p = big.At(x * kMore + i, y * kMore + j);
                            for (int c = 0; c < 3; c++)
                                sum[c] += p[3] ? p[c] : wall[c];
                        }
                    uint8_t* to = out.At(x, y);
                    for (int c = 0; c < 3; c++)
                        to[c] = uint8_t(sum[c] / (kMore * kMore));
                    to[3] = uint8_t(std::clamp(127.5f - d, 0.0f, 1.0f) * 255);
                }
            return out;
        }

    private:
        struct Spot { uint32_t texel; Vec at, n; };   // where a texel is on the mask
        struct Run { size_t first, last, sheet; Vec lo, hi; };   // of spots, and the box they are in
        std::vector<Spot> m_spots;
        std::vector<Run> m_runs;
        std::vector<Area> m_dirty;   // of each sheet
        std::vector<std::vector<Bytes>> m_undo;
        std::vector<float> m_depth;
        Camera m_drawn;   // of the last picture drawn: m_depth is its
        float m_middle = 0;

        Vec Eye() const   // towards the eye, in the model's space
        {
            const Vec a = m_drawn.Unproject({ 0, 0, 0 }), b = m_drawn.Unproject({ 0, 0, 1 });
            return { b.x - a.x, b.y - a.y, b.z - a.z };
        }
        static void Sample(const Picture& m, float u, float v, float (&to)[3])
        {
            u = (u - std::floor(u)) * m.w - 0.5f, v = (v - std::floor(v)) * m.h - 0.5f;
            const int x = int(std::floor(u)), y = int(std::floor(v));
            const float fx = u - x, fy = v - y;
            auto at = [&](int i, int j) { return m.At((i + m.w) % m.w, (j + m.h) % m.h); };
            const uint8_t *a = at(x, y), *b = at(x + 1, y), *c = at(x, y + 1), *d = at(x + 1, y + 1);
            for (int i = 0; i < 3; i++)
                to[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
        }
        void Lay(size_t sheet, uint32_t texel, Colour c, float a, bool rub)
        {
            Picture& paint = sheets[sheet].paint;
            const int x = int(texel % uint32_t(paint.w)), y = int(texel / uint32_t(paint.w));
            Area& d = m_dirty[sheet];
            d = d.x1 > d.x0 ? Area{ std::min(d.x0, x), std::min(d.y0, y), std::max(d.x1, x + 1), std::max(d.y1, y + 1) } : Area{ x, y, x + 1, y + 1 };
            uint8_t* p = &paint.rgba[size_t(texel) * 4];
            if (rub)
            {
                p[3] = uint8_t(std::min(float(p[3]), 255 * (1 - a)));
                return;
            }
            const float under = p[3] / 255.0f * (1 - a), all = a + under;
            if (all <= 0.002f)
                return;
            p[0] = uint8_t((c.r * a + p[0] * under) / all + 0.5f), p[1] = uint8_t((c.g * a + p[1] * under) / all + 0.5f);
            p[2] = uint8_t((c.b * a + p[2] * under) / all + 0.5f), p[3] = uint8_t(all * 255 + 0.5f);
        }
        // Finds where each texel is on the mask, and a rim of two past each piece's edge, so
        // that no old colour shines through at the seams.
        void Spread()
        {
            m_spots.clear();
            m_runs.clear();
            for (size_t sheet = 0; sheet < sheets.size(); sheet++)
            {
                const size_t first = m_spots.size();
                Spread(int(sheet), sheets[sheet].base.w, sheets[sheet].base.h);
                for (size_t i = first; i < m_spots.size(); i += 512)
                {
                    Run run{ i, std::min(i + 512, m_spots.size()), sheet, m_spots[i].at, m_spots[i].at };
                    for (size_t k = i; k < run.last; k++)
                    {
                        const Vec& v = m_spots[k].at;
                        run.lo = { std::min(run.lo.x, v.x), std::min(run.lo.y, v.y), std::min(run.lo.z, v.z) };
                        run.hi = { std::max(run.hi.x, v.x), std::max(run.hi.y, v.y), std::max(run.hi.z, v.z) };
                    }
                    m_runs.push_back(run);
                }
            }
        }
        void Spread(int sheet, int w, int h)
        {
            std::vector<uint8_t> have(size_t(w) * h);
            for (int pass = 0; pass < 2; pass++)
                for (const Part& p : parts)
                    for (size_t t = 0; p.sheet == sheet && t + 2 < p.tris.size(); t += 3)
                    {
                        const Vertex &a = p.verts[p.tris[t]], &b = p.verts[p.tris[t + 1]], &c = p.verts[p.tris[t + 2]];
                        const float ax = a.u * w, ay = a.v * h, bx = b.u * w, by = b.v * h, cx = c.u * w, cy = c.v * h;
                        const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
                        const float x0 = std::min({ ax, bx, cx }) - 2, x1 = std::max({ ax, bx, cx }) + 2, y0 = std::min({ ay, by, cy }) - 2, y1 = std::max({ ay, by, cy }) + 2;
                        if (std::abs(area) < 1e-4f || !(x1 - x0 < 2 * w) || !(y1 - y0 < 2 * h) || std::abs(x0) > 1e5f || std::abs(y0) > 1e5f)
                            continue;
                        for (int y = int(std::floor(y0)); y <= int(y1); y++)
                            for (int x = int(std::floor(x0)); x <= int(x1); x++)
                            {
                                const float px = x + 0.5f - ax, py = y + 0.5f - ay;
                                float v = (px * (cy - ay) - (cx - ax) * py) / area, u = ((bx - ax) * py - px * (by - ay)) / area, s = 1 - u - v;
                                const bool in = u >= 0 && v >= 0 && s >= 0;
                                const uint32_t texel = uint32_t(((y % h + h) % h) * w + (x % w + w) % w);
                                if (pass ? in || have[texel] == 1 : !in)
                                    continue;
                                if (pass)
                                {
                                    u = std::max(u, 0.0f), v = std::max(v, 0.0f), s = std::max(s, 0.0f);
                                    const float all = u + v + s;
                                    u /= all, v /= all, s /= all;
                                    if (std::hypot(ax * s + bx * v + cx * u - x - 0.5f, ay * s + by * v + cy * u - y - 0.5f) > 2)
                                        continue;
                                }
                                else
                                    have[texel] = 1;
                                m_spots.push_back({ texel, { a.x * s + b.x * v + c.x * u, a.y * s + b.y * v + c.y * u, a.z * s + b.z * v + c.z * u },
                                                    { a.nx * s + b.nx * v + c.nx * u, a.ny * s + b.ny * v + c.ny * u, a.nz * s + b.nz * v + c.nz * u } });
                            }
                    }
        }
    };
}
