#include "IconPixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace icons::px {

// Spread of the outer ring of pixels. A slot in the inventory has a flat background, one in the hotbar shows the
// world behind it; the flat ones give clean icons.
float borderNoise(const std::vector<uint8_t>& px, int w, int h) {
    double sum[3]{}, sq[3]{};
    int n = 0;
    auto add = [&](int x, int y) {
        const uint8_t* p = &px[(size_t(y) * w + x) * 4];
        for (int i = 0; i < 3; i++) sum[i] += p[i], sq[i] += double(p[i]) * p[i];
        n++;
    };
    for (int x = 0; x < w; x++) add(x, 0), add(x, h - 1);
    for (int y = 1; y < h - 1; y++) add(0, y), add(w - 1, y);
    double var = 0;
    for (int i = 0; i < 3; i++) var += sq[i] / n - (sum[i] / n) * (sum[i] / n);
    return float(std::sqrt(std::max(0.0, var / 3)));
}

namespace {

// Clears everything reachable from the seed pixels that stays close to `bg`.
void clearFrom(std::vector<uint8_t>& px, int w, int h, const std::vector<int>& seeds, const int bg[3]) {
    auto close = [&](size_t i) {
        return std::abs(px[i * 4] - bg[0]) + std::abs(px[i * 4 + 1] - bg[1]) + std::abs(px[i * 4 + 2] - bg[2]) < 48;
    };
    std::vector<int> todo;
    auto push = [&](int x, int y) {
        size_t i = size_t(y) * w + x;
        if (px[i * 4 + 3] && close(i)) {
            px[i * 4 + 3] = 0;
            todo.push_back(int(i));
        }
    };
    for (int i : seeds) push(i % w, i / w);
    while (!todo.empty()) {
        int i = todo.back();
        todo.pop_back();
        int x = i % w, y = i / w;
        if (x > 0) push(x - 1, y);
        if (x < w - 1) push(x + 1, y);
        if (y > 0) push(x, y - 1);
        if (y < h - 1) push(x, y + 1);
    }
}

}

// Clears the slot background: everything reachable from the edge that stays close to the edge colour.
void keyOut(std::vector<uint8_t>& px, int w, int h) {
    int bg[3] = {px[0], px[1], px[2]};
    std::vector<int> seeds;
    for (int x = 0; x < w; x++) seeds.push_back(x), seeds.push_back((h - 1) * w + x);
    for (int y = 1; y < h - 1; y++) seeds.push_back(y * w), seeds.push_back(y * w + w - 1);
    clearFrom(px, w, h, seeds, bg);
}

namespace {

struct Box {
    int left, top, right, bottom;
    bool empty() const { return right < left; }
};

Box opaque(const std::vector<uint8_t>& px, int w, int h) {
    Box b{w, h, -1, -1};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (px[(size_t(y) * w + x) * 4 + 3] >= 128) {
                b.left = std::min(b.left, x), b.right = std::max(b.right, x);
                b.top = std::min(b.top, y), b.bottom = std::max(b.bottom, y);
            }
    return b;
}

}

namespace {

std::vector<int> ringOf(const Box& b, int w) {
    std::vector<int> ring;
    for (int x = b.left; x <= b.right; x++) ring.push_back(b.top * w + x), ring.push_back(b.bottom * w + x);
    for (int y = b.top + 1; y < b.bottom; y++) ring.push_back(y * w + b.left), ring.push_back(y * w + b.right);
    return ring;
}

bool closed(const std::vector<uint8_t>& px, const std::vector<int>& ring) {
    for (int i : ring)
        if (px[size_t(i) * 4 + 3] < 128) return false;
    return true;
}

}

// Some packs draw a second backdrop inside the slot: a ring that runs all the way round, nearly all in one colour (an
// item's tip may touch it), is cleared from there, up to three times. A block or an item never closes a ring.
void peel(std::vector<uint8_t>& px, int w, int h) {
    for (int round = 0; round < 3; round++) {
        Box b = opaque(px, w, h);
        if (b.empty() || (b.right - b.left + 1) * 4 < w * 3 || (b.bottom - b.top + 1) * 4 < h * 3) return;
        std::vector<int> ring = ringOf(b, w);
        if (!closed(px, ring)) return;
        std::vector<int> sorted[3];
        for (int c = 0; c < 3; c++) {
            for (int i : ring) sorted[c].push_back(px[size_t(i) * 4 + c]);
            std::nth_element(sorted[c].begin(), sorted[c].begin() + sorted[c].size() / 2, sorted[c].end());
        }
        int bg[3] = {sorted[0][sorted[0].size() / 2], sorted[1][sorted[1].size() / 2], sorted[2][sorted[2].size() / 2]};
        std::vector<int> seeds;
        for (int i : ring) {
            const uint8_t* p = &px[size_t(i) * 4];
            if (std::abs(p[0] - bg[0]) + std::abs(p[1] - bg[1]) + std::abs(p[2] - bg[2]) < 48) seeds.push_back(i);
        }
        if (seeds.size() * 100 < ring.size() * 85) return;
        clearFrom(px, w, h, seeds, bg);
    }
}

// A copy is kept only when it shows the whole item and nothing else: opaque, not cut off by the screen edge or a
// scrolling list (then it sits off centre or is thin), no frame left round it (a hovered slot), and without the white
// stack count in the lower right.
bool whole(const std::vector<uint8_t>& px, int w, int h) {
    if (w < 8 || h < 8 || px.size() != size_t(w) * h * 4) return false;
    Box b = opaque(px, w, h);
    if (b.empty()) return false;
    int solid = 0, white = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t* p = &px[(size_t(y) * w + x) * 4];
            if (p[3] < 128) continue;
            solid++;
            if (x >= w / 2 && y >= h / 2 && p[0] >= 245 && p[1] >= 245 && p[2] >= 245) white++;
        }
    int bw = b.right - b.left + 1, bh = b.bottom - b.top + 1;
    if (solid * 12 < w * h || solid * 100 > w * h * 96) return false;
    if (bw * 3 < w || bh * 3 < h) return false;
    if (std::abs(b.left - (w - 1 - b.right)) * 4 > w || std::abs(b.top - (h - 1 - b.bottom)) * 4 > h) return false;
    if (bw * 8 >= w * 7 && bh * 8 >= h * 7 && closed(px, ringOf(b, w))) return false;
    return white * 64 < w * h;
}

// A block in a slot, the way the game draws it: a cube 28 px wide and 31 px high in a 32 px square, its top a 2:1
// diamond at full light, the left side at 78 % and the right side at 56 % (measured on copies of the game's own slots).
Picture cube(const Picture& top, const Picture& side) {
    constexpr int n = 32;
    Picture out{std::vector<uint8_t>(size_t(n) * n * 4, 0), n, n};
    auto put = [&](int x, int y, const Picture& t, float u, float v, float light) {
        int tx = std::clamp(int(u * float(t.w)), 0, t.w - 1), ty = std::clamp(int(v * float(t.h)), 0, t.h - 1);
        const uint8_t* src = &t.rgba[(size_t(ty) * t.w + tx) * 4];
        if (src[3] < 8) return;
        uint8_t* o = &out.rgba[(size_t(y) * n + x) * 4];
        for (int c = 0; c < 3; c++) o[c] = uint8_t(float(src[c]) * light + 0.5f);
        o[3] = src[3];
    };
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            float px = float(x) + 0.5f, py = float(y) + 0.5f, dx = px - 16.f, dy = py - 1.f;
            float s = (dy / 7.f - dx / 14.f) * 0.5f, t = (dy / 7.f + dx / 14.f) * 0.5f;
            if (s >= 0.f && s < 1.f && t >= 0.f && t < 1.f) {
                put(x, y, top, t, s, 1.f);
            } else if (px >= 2.f && px < 16.f) {
                float v = (py - (8.f + (px - 2.f) * 0.5f)) / 17.f;
                if (v >= 0.f && v < 1.f) put(x, y, side, (px - 2.f) / 14.f, v, 0.78f);
            } else if (px >= 16.f && px < 30.f) {
                float v = (py - (15.f - (px - 16.f) * 0.5f)) / 17.f;
                if (v >= 0.f && v < 1.f) put(x, y, side, (px - 16.f) / 14.f, v, 0.56f);
            }
        }
    }
    return out;
}

}
