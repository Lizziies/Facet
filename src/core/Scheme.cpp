#include "Scheme.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace scheme {

namespace {

const wchar_t* fileName = L"look.ini";

bool sameWord(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

std::string lowered(std::string_view s) {
    std::string out(s);
    for (auto& ch : out) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

unsigned hsv(float h, float s, float v) {
    h = (h - std::floor(h)) * 6.f;
    int sector = std::min(int(h), 5);
    float f = h - float(sector);
    float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
    float rgb[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    auto ch = [](float c) { return unsigned(std::lround(std::clamp(c, 0.f, 1.f) * 255.f)); };
    return ch(rgb[sector][0]) << 16 | ch(rgb[sector][1]) << 8 | ch(rgb[sector][2]);
}

// hue, saturation and value of 0xRRGGBB, each 0 to 1
void toHsv(unsigned rgb, float& h, float& s, float& v) {
    float r = float((rgb >> 16) & 0xFF) / 255.f, g = float((rgb >> 8) & 0xFF) / 255.f, b = float(rgb & 0xFF) / 255.f;
    float hi = std::max({r, g, b}), lo = std::min({r, g, b}), d = hi - lo;
    v = hi;
    s = hi > 0.f ? d / hi : 0.f;
    if (d <= 0.f) h = 0.f;
    else if (hi == r) h = std::fmod((g - b) / d + 6.f, 6.f) / 6.f;
    else if (hi == g) h = ((b - r) / d + 2.f) / 6.f;
    else h = ((r - g) / d + 4.f) / 6.f;
}

bool parseRgb(std::string_view v, unsigned& out) {
    if (!v.empty() && v.front() == '#') v.remove_prefix(1);
    if (v.size() != 6) return false;
    unsigned x = 0;
    for (char ch : v) {
        int d = std::isdigit(static_cast<unsigned char>(ch)) ? ch - '0' : std::isxdigit(static_cast<unsigned char>(ch)) ? std::tolower(ch) - 'a' + 10 : -1;
        if (d < 0) return false;
        x = x << 4 | unsigned(d);
    }
    out = x;
    return true;
}

}

unsigned tintOf(const Choice& c) {
    if (c.accent >= 0 && c.accent < count) return accents[c.accent].tint;
    // an own colour too dark to mark what is on is lifted, the way the eight are all light
    float h, s, v;
    toHsv(c.own, h, s, v);
    return v >= 0.45f ? c.own : hsv(h, s, 0.45f);
}

unsigned headerOf(const Choice& c) {
    if (c.accent >= 0 && c.accent < count) return accents[c.accent].header;
    // the eight headers are their tint about 1.4 times as saturated at about 0.72 of its value
    float h, s, v;
    toHsv(tintOf(c), h, s, v);
    return hsv(h, std::min(1.f, s * 1.4f + 0.05f), v * 0.72f);
}

std::optional<Choice> load(const fs::path& root) {
    std::ifstream in(root / fileName);
    if (!in) return std::nullopt;
    Choice c;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string_view k(line.data(), eq), v(line.data() + eq + 1, line.size() - eq - 1);
        if (k == "rainbow") c.rainbow = v == "1";
        else if (k == "motion") c.motion = v != "0";
        else if (k == "own") parseRgb(v, c.own);
        else if (k == "accent") {
            if (sameWord(v, "own")) c.accent = count;
            for (int i = 0; i < count; i++)
                if (sameWord(v, accents[i].name)) c.accent = i;
        }
    }
    return c;
}

bool save(const fs::path& root, Choice c) {
    std::error_code ec;
    fs::create_directories(root, ec);
    fs::path file = root / fileName, temp = file;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        char own[8];
        std::snprintf(own, sizeof(own), "%06X", c.own & 0xFFFFFF);
        out << "accent=" << (c.accent == count ? std::string("own") : lowered(accents[std::clamp(c.accent, 0, count - 1)].name))
            << "\nrainbow=" << (c.rainbow ? 1 : 0) << "\nmotion=" << (c.motion ? 1 : 0) << "\nown=" << own << "\n";
        if (!out) return false;
    }
    if (MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    fs::remove(temp, ec);
    return false;
}

float rainbowHue(double seconds) { return float(std::fmod(seconds / 12.0, 1.0)); }
unsigned rainbowTint(float hue) { return hsv(hue, 0.45f, 0.96f); }
unsigned rainbowHeader(float hue) { return hsv(hue, 0.62f, 0.70f); }

}
