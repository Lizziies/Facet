#include "CrosshairShape.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace xhair {

namespace {

constexpr float pi = 3.14159265f;
constexpr float none = 1e6f;

struct V {
    float x, y;
};

V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
V operator*(V a, float k) { return {a.x * k, a.y * k}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y; }
float len(V a) { return std::sqrt(dot(a, a)); }

V turn(V p, float a) {
    float c = std::cos(a), s = std::sin(a);
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

float box(V p, float hx, float hy) {
    float dx = std::fabs(p.x) - hx, dy = std::fabs(p.y) - hy;
    return len({std::max(dx, 0.f), std::max(dy, 0.f)}) + std::min(std::max(dx, dy), 0.f);
}

float roundBox(V p, float hx, float hy, float r) {
    r = std::clamp(r, 0.f, std::min(hx, hy));
    return box(p, hx - r, hy - r) - r;
}

float segment(V p, V a, V b) {
    V pa = p - a, ba = b - a;
    float h = std::clamp(dot(pa, ba) / dot(ba, ba), 0.f, 1.f);
    return len(pa - ba * h);
}

// folds the plane into the slice of 2pi/n around straight up, so a pattern repeated n times needs one copy
V fold(V p, int n) {
    float slice = 2.f * pi / float(n);
    float a = std::atan2(p.x, -p.y);
    a -= slice * std::round(a / slice);
    float r = len(p);
    return {r * std::sin(a), -r * std::cos(a)};
}

// a regular polygon with radius r to its corners, one corner straight up
float polygon(V p, float r, int n) {
    float an = pi / float(n);
    V q = fold(turn(p, an), n);
    float apothem = r * std::cos(an), half = r * std::sin(an);
    V edge{std::clamp(q.x, -half, half), -apothem};
    float d = len(q - edge);
    return -q.y > apothem ? d : -std::min(d, apothem + q.y);
}

// any simple polygon (Inigo Quilez's)
float polygon(V p, const V* v, int n) {
    float d = dot(p - v[0], p - v[0]), s = 1.f;
    for (int i = 0, j = n - 1; i < n; j = i, i++) {
        V e = v[j] - v[i], w = p - v[i];
        V b = w - e * std::clamp(dot(w, e) / dot(e, e), 0.f, 1.f);
        d = std::min(d, dot(b, b));
        bool c1 = p.y >= v[i].y, c2 = p.y < v[j].y, c3 = e.x * w.y > e.y * w.x;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
    }
    return s * std::sqrt(d);
}

// a star with n points, radius r, one point straight up; m from 2 (a polygon) to n (needle thin)
float star(V p, float r, int n, float m) {
    p.y = -p.y;
    float an = pi / float(n), en = pi / m;
    V acs{std::cos(an), std::sin(an)}, ecs{std::cos(en), std::sin(en)};
    float a = std::atan2(p.x, p.y);
    float bn = a - 2.f * an * std::floor(a / (2.f * an)) - an;
    p = V{std::cos(bn), std::fabs(std::sin(bn))} * len(p);
    p = p - acs * r;
    p = p + ecs * std::clamp(-dot(p, ecs), 0.f, r * acs.y / ecs.y);
    return len(p) * (p.x < 0.f ? -1.f : 1.f);
}

// the heart of two circles and two lines, its tip at the origin and its lobes reaching y = 1.104 (y up)
float heart(V p) {
    p.x = std::fabs(p.x);
    if (p.y + p.x > 1.f) return len(p - V{0.25f, 0.75f}) - 0.35355339f;
    V a = p - V{0.f, 1.f};
    float k = 0.5f * std::max(p.x + p.y, 0.f);
    V b = p - V{k, k};
    return std::sqrt(std::min(dot(a, a), dot(b, b))) * (p.x - p.y < 0.f ? -1.f : 1.f);
}

// arms of thickness t: the sideways ones from `fromX` for `lx`, the upright ones from `fromY` for `ly`
float arms(V p, int mask, float t, float fromX, float lx, float fromY, float ly, float r) {
    float h = t * 0.5f, d = none;
    if (lx > 0.f) {
        if (mask & 2) d = std::min(d, roundBox({p.x - fromX - lx * 0.5f, p.y}, lx * 0.5f, h, r));
        if (mask & 8) d = std::min(d, roundBox({p.x + fromX + lx * 0.5f, p.y}, lx * 0.5f, h, r));
    }
    if (ly > 0.f) {
        if (mask & 4) d = std::min(d, roundBox({p.x, p.y - fromY - ly * 0.5f}, h, ly * 0.5f, r));
        if (mask & 1) d = std::min(d, roundBox({p.x, p.y + fromY + ly * 0.5f}, h, ly * 0.5f, r));
    }
    return d;
}

float stroke(float d, float t) { return std::fabs(d + t * 0.5f) - t * 0.5f; }

// v moved to the same fraction of a pixel as ref, so lengths measured from a snapped size end on whole pixels too
float like(float v, float ref) {
    float frac = ref - std::floor(ref);
    return std::round(v - frac) + frac;
}

float dotShape(V p, float diameter, bool square) {
    float r = diameter * 0.5f;
    // a few pixels across, a round dot is only a blurred square
    if (square || diameter <= 3.5f) return box(p, r, r);
    return len(p) - r;
}

// a sector's arc of radius r and thickness t around straight up, open by `gap` pixels between neighbours
float arcs(V p, int n, float r, float t, float gap) {
    V q = fold(p, n);
    float half = std::max(0.05f, pi / float(n) - (gap + t) / std::max(r, 1.f) * 0.5f);
    float a = std::atan2(q.x, -q.y);
    if (std::fabs(a) <= half) return std::fabs(len(q) - r) - t * 0.5f;
    V end{r * std::sin(half) * (a < 0.f ? -1.f : 1.f), -r * std::cos(half)};
    return len(q - end) - t * 0.5f;
}

struct Fields {
    float fill = none, outer = none, dot = none;
};

struct Shaper {
    const Geometry& g;
    float h, r, sharp, starM;

    explicit Shaper(const Geometry& geo) : g(geo) {
        h = g.thick * 0.5f;
        r = g.round * h;
        sharp = std::clamp(g.sharp, 0.f, 1.f);
        int n = std::clamp(g.count, 3, 8);
        starM = 2.f + float(n - 2) * (0.12f + 0.55f * sharp);
    }

    float closedShape(V p) const {
        float s = g.size, round = g.round;
        switch (g.shape) {
        case Circle:
            return len(p) - s;
        case Square: {
            float c = round * s * 0.6f;
            return roundBox(p, s, s, c);
        }
        case Diamond: {
            float a = s * 0.70710678f, c = round * a * 0.6f;
            return roundBox(turn(p, pi * 0.25f), a, a, c);
        }
        case Triangle: {
            float big = s * 1.12f, c = round * big * 0.25f;
            // corner up, so the box's middle sits a quarter of the radius below the triangle's centre
            V q = p - V{0.f, big * 0.25f};
            return polygon(q, big - c / std::cos(pi / 3.f), 3) - c;
        }
        case Hexagon: {
            float c = round * s * 0.3f;
            return polygon(p, s - c / std::cos(pi / 6.f), 6) - c;
        }
        case Heart: {
            float k = s / 0.6036f;
            V q{p.x / k, -p.y / k + 0.5518f};
            return heart(q) * k;
        }
        case Star: {
            int n = std::clamp(g.count, 3, 8);
            float c = round * s * 0.15f;
            float lift = n % 2 ? s * (1.f - std::cos(pi / float(n))) * 0.5f : 0.f;
            return star(p - V{0.f, lift}, s - c * 2.f, n, starM) - c;
        }
        case Sparkle: {
            float m = 2.f + 2.f * (0.4f + 0.45f * sharp), c = round * s * 0.08f;
            float big = star(p, s - c * 2.f, 4, m) - c;
            float small = star(turn(p, pi * 0.25f), s * 0.55f, 4, m);
            return std::min(big, small);
        }
        case Flower: {
            int n = std::clamp(g.count, 3, 8);
            float a = s * 0.52f, b = s * 0.48f;
            float lift = n % 2 ? a * (1.f - std::cos(pi / float(n))) * 0.5f : 0.f;
            V q = p - V{0.f, lift};
            return std::min(len(fold(q, n) - V{0.f, -a}) - b, len(q) - s * 0.56f);
        }
        case Crystal: {
            const std::array<V, 5> v{V{-0.95f * s, -0.34f * s}, V{-0.52f * s, -0.9f * s}, V{0.52f * s, -0.9f * s},
                                     V{0.95f * s, -0.34f * s}, V{0.f, 0.9f * s}};
            return polygon(p, v.data(), int(v.size()));
        }
        case Moon: {
            // the crescent's box runs from -s to the horns at 0.533 s, whose last pixel is too thin to show; moved
            // right by the middle of what shows
            V q = p - V{0.2333f * s - 0.5f, 0.f};
            return std::max(len(q) - s, -(len(q - V{0.45f * s, 0.f}) - 0.85f * s));
        }
        case Bow: {
            V q{std::fabs(p.x), p.y};
            float c = (0.1f + round * 0.12f) * s;
            const std::array<V, 3> wing{V{0.14f * s, 0.f}, V{s - c, -0.6f * s + c}, V{s - c, 0.6f * s - c}};
            float d = polygon(q, wing.data(), int(wing.size())) - c;
            return std::min(d, roundBox(p, 0.2f * s, 0.27f * s, 0.09f * s));
        }
        }
        return none;
    }

    Fields at(V p) const {
        Fields f;
        if (g.angle != 0.f) p = turn(p, -g.angle);
        if (g.dot > 0.f && g.shape != Dot) f.dot = dotShape(p, g.dot, g.squareDot);
        float t = g.thick;
        switch (g.shape) {
        case Cross:
        case CrossDot:
        case Tee:
        case Ex:
        case Scope: {
            V q = g.shape == Ex ? turn(p, pi * 0.25f) : p;
            int mask = g.shape == Tee ? 14 : g.arms;
            float in = h + g.gap;
            f.fill = arms(q, mask, t, in, g.length, in, g.lengthY, r);
            if (g.gap <= 0.f) f.fill = std::min(f.fill, box(q, h, h));
            if (g.shape == Scope) f.fill = std::min(f.fill, std::fabs(len(p) - (g.size - h)) - h);
            if (g.outerThick > 0.f && g.outerLength > 0.f) {
                float ro = g.round * g.outerThick * 0.5f;
                f.outer = arms(q, mask, g.outerThick, in + g.length + g.outerGap, g.outerLength, in + g.lengthY + g.outerGap,
                               g.outerLength, ro);
            }
            return f;
        }
        case Dot:
            f.fill = dotShape(p, std::max(1.f, g.dot), g.squareDot);
            return f;
        case Chevron: {
            // a ^ whose tip is the aim point, `gap` below the middle, cut straight across at the bottom
            constexpr float c = 0.70710678f;
            V tip{0.f, g.gap}, inner{0.f, g.gap + t / c};
            auto wedge = [&](V a) { return std::max(dot(p - a, V{-c, -c}), dot(p - a, V{c, -c})); };
            f.fill = std::max({wedge(tip), -wedge(inner), p.y - (g.gap + g.size)});
            return f;
        }
        case Brackets: {
            V q{std::fabs(p.x), std::fabs(p.y)};
            float tall = like(std::max(g.size * 0.8f, t * 2.f), g.size), tick = std::round(std::max(t * 2.f, g.size * 0.45f));
            float bar = roundBox(q - V{g.size - h, 0.f}, h, tall, r);
            float top = roundBox(q - V{g.size - tick * 0.5f, tall - h}, tick * 0.5f, h, r);
            f.fill = std::min(bar, top);
            return f;
        }
        case Corners: {
            V q{std::fabs(p.x), std::fabs(p.y)};
            float c = std::round(std::max(t * 2.5f, g.size * 0.5f));
            float across = roundBox(q - V{g.size - c * 0.5f, g.size - h}, c * 0.5f, h, r);
            float down = roundBox(q - V{g.size - h, g.size - c * 0.5f}, h, c * 0.5f, r);
            f.fill = std::min(across, down);
            return f;
        }
        case Arcs:
            f.fill = arcs(turn(p, pi * 0.5f), std::clamp(g.count, 2, 8), g.size - h, t, g.gap);
            return f;
        case Dots: {
            V q = fold(p, std::clamp(g.count, 2, 8));
            f.fill = dotShape(q - V{0.f, -(g.size - h)}, t, false);
            return f;
        }
        default:
            break;
        }
        float d = closedShape(p);
        if (g.shape == Crystal) {
            float girdle = segment(p, {-0.95f * g.size, -0.34f * g.size}, {0.95f * g.size, -0.34f * g.size});
            if (g.filled) d = std::max(d, -(girdle - std::max(0.5f, t * 0.3f)));
            else d = std::min(stroke(d, t), std::max(girdle - h, d));
        } else if (!g.filled) {
            d = stroke(d, t);
        }
        f.fill = d;
        return f;
    }

    // half the width of a square that holds the whole shape, the edge and the glow
    float reach() const {
        float e = 0.f;
        if (armed(g.shape)) {
            float l = std::max(g.length, g.lengthY);
            e = h + g.gap + l;
            if (g.outerThick > 0.f) e += g.outerGap + g.outerLength;
            if (g.shape == Ex) e *= 1.42f;
            if (g.shape == Scope) e = std::max(e, g.size);
        } else if (g.shape == Dot) {
            e = g.dot * 0.5f;
        } else if (g.shape == Chevron) {
            e = std::fabs(g.gap) + g.size + g.thick * 2.f;
        } else {
            e = g.size * 1.3f + g.thick;
        }
        e = std::max(e, g.dot * 0.5f);
        if (g.angle != 0.f) e *= 1.42f;
        return e + g.edge + g.glow + 2.f;
    }
};

struct Coverage {
    bool smooth;

    float operator()(float d) const {
        if (smooth) return std::clamp(0.5f - d, 0.f, 1.f);
        return d < 0.f ? 1.f : 0.f;
    }

    // how much further a distance can change before its coverage does
    float room(float d) const { return std::fabs(d) - (smooth ? 0.5f : 1e-3f); }
};

uint8_t byte(float a) { return uint8_t(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f); }

// joins each row's runs to the same runs of the row above
struct Merger {
    std::array<std::vector<Run>, LayerCount> done, open, next;

    void row(int layer, const uint8_t* values, int from, int width, int y) {
        auto& was = open[size_t(layer)];
        auto& now = next[size_t(layer)];
        now.clear();
        size_t k = 0;
        for (int x = 0; x < width;) {
            uint8_t v = values[x];
            int end = x + 1;
            while (end < width && values[end] == v) end++;
            if (v) {
                Run run{int16_t(from + x), int16_t(from + end), int16_t(y), int16_t(y + 1), uint8_t(layer), v};
                while (k < was.size() && was[k].x0 < run.x0) done[size_t(layer)].push_back(was[k++]);
                if (k < was.size() && was[k].x0 == run.x0 && was[k].x1 == run.x1 && was[k].alpha == v) {
                    run.y0 = was[k++].y0;
                }
                now.push_back(run);
            }
            x = end;
        }
        while (k < was.size()) done[size_t(layer)].push_back(was[k++]);
        std::swap(was, now);
    }

    std::vector<Run> finish() {
        std::vector<Run> out;
        for (int l = 0; l < LayerCount; l++) {
            auto& d = done[size_t(l)];
            d.insert(d.end(), open[size_t(l)].begin(), open[size_t(l)].end());
            out.insert(out.end(), d.begin(), d.end());
        }
        return out;
    }
};

bool pointy(int shape) {
    switch (shape) {
    case Heart:
    case Diamond:
    case Triangle:
    case Star:
    case Sparkle:
    case Hexagon:
    case Crystal:
    case Chevron:
    case Ex:
    case Bow:
        return true;
    }
    return false;
}

float whole(float v) { return std::max(0.f, std::round(v)); }
float quarter(float v) { return std::round(v * 4.f) * 0.25f; }

}

bool closed(int shape) {
    switch (shape) {
    case Circle:
    case Heart:
    case Square:
    case Diamond:
    case Triangle:
    case Star:
    case Sparkle:
    case Flower:
    case Hexagon:
    case Crystal:
    case Moon:
    case Bow:
        return true;
    }
    return false;
}

bool armed(int shape) { return shape == Cross || shape == CrossDot || shape == Tee || shape == Ex || shape == Scope; }

Geometry snap(Geometry g) {
    g.thick = std::max(1.f, std::round(g.thick));
    if (g.dot > 0.f) g.dot = std::max(1.f, std::round(g.dot));
    g.edge = g.edge > 0.f ? std::max(1.f, std::round(g.edge)) : 0.f;
    g.glow = quarter(g.glow);
    g.round = quarter(g.round);
    g.sharp = std::round(g.sharp * 50.f) / 50.f;
    if (armed(g.shape)) {
        g.length = whole(g.length);
        g.lengthY = whole(g.lengthY);
        g.gap = whole(g.gap);
        g.outerThick = g.outerThick > 0.f ? std::max(1.f, std::round(g.outerThick)) : 0.f;
        g.outerLength = whole(g.outerLength);
        g.outerGap = whole(g.outerGap);
        g.size = quarter(g.size);
    } else if (g.shape == Square || g.shape == Brackets || g.shape == Corners) {
        // both outer edges on whole pixels, the same way odd or even as the line, so the inner ones are too
        int w = std::max(int(g.thick) * 2 + 1, int(std::round(g.size * 2.f)));
        if ((w - int(g.thick)) % 2) w++;
        g.size = float(w) * 0.5f;
    } else if (g.shape == Dots) {
        g.size = std::round(g.size - g.thick * 0.5f) + g.thick * 0.5f;
        g.gap = whole(g.gap);
    } else {
        g.size = quarter(g.size);
        g.gap = quarter(g.gap);
    }
    if (g.angle != 0.f) g.angle = std::round(g.angle * 1800.f / pi) * pi / 1800.f;
    bool odd = oddMiddle(g);
    if (g.dot > 0.f && g.shape != Dot && (int(g.dot) % 2 == 1) != odd) g.dot += 1.f;
    return g;
}

bool oddMiddle(const Geometry& g) {
    if (g.shape == Dot) return int(std::max(1.f, g.dot)) % 2 == 1;
    if (pointy(g.shape)) return true;
    return int(g.thick) % 2 == 1;
}

float pivot(float centre, bool odd) { return odd ? std::floor(centre - 0.5f) + 0.5f : std::floor(centre + 0.5f); }

std::vector<Run> raster(const Geometry& g, float fx, float fy) {
    Shaper shaper(g);
    Coverage cover{g.smooth};
    int e = int(std::ceil(shaper.reach()));
    int from = -e, width = 2 * e + 1;
    std::array<std::vector<uint8_t>, LayerCount> row;
    for (auto& r : row) r.assign(size_t(width), 0);
    bool edge = g.edge > 0.f, glow = g.glow > 0.f && g.glowStrength > 0.f;
    Merger merger;
    for (int y = from; y < from + width; y++) {
        float py = float(y) + 0.5f - fy;
        for (int x = 0; x < width;) {
            Fields f = shaper.at({float(from + x) + 0.5f - fx, py});
            float u = std::min({f.fill, f.outer, f.dot});
            float cf = cover(f.fill), co = cover(f.outer), cd = cover(f.dot), cu = std::max({cf, co, cd});
            std::array<uint8_t, LayerCount> a{};
            a[DotLayer] = byte(cd);
            a[OuterLayer] = byte(co * (1.f - cd));
            a[FillLayer] = byte(cf * (1.f - std::max(co, cd)));
            float room = std::min({cover.room(f.fill), cover.room(f.outer), cover.room(f.dot)});
            float ce = cu;
            if (edge) {
                ce = cover(u - g.edge);
                a[EdgeLayer] = byte(ce - cu);
                room = std::min(room, cover.room(u - g.edge));
            }
            if (glow) {
                float v = u - g.edge, fall = v <= 0.f ? 1.f : std::max(0.f, 1.f - v / g.glow);
                // in steps of 3, so the soft rows still join into longer runs
                a[GlowLayer] = uint8_t(byte(g.glowStrength * fall * fall * (1.f - ce)) / 3 * 3);
                room = std::min(room, v > g.glow + 0.5f ? v - g.glow - 0.5f : v < -0.5f ? -0.5f - v : 0.f);
            }
            int n = 1 + int(std::floor(std::clamp(room, 0.f, float(width))));
            n = std::min(n, width - x);
            for (int l = 0; l < LayerCount; l++) std::fill_n(row[size_t(l)].begin() + x, n, a[size_t(l)]);
            x += n;
        }
        for (int l = 0; l < LayerCount; l++) merger.row(l, row[size_t(l)].data(), from, width, y);
    }
    return merger.finish();
}

}
