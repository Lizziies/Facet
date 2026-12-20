#include "Synth.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <tuple>

namespace synth {

namespace {

constexpr float pi = 3.14159265f;
constexpr float tau = 2.f * pi;

constexpr Sound list[] = {
    {"pop", "Pop"},         {"chime", "Chime"},   {"bell", "Bell"},       {"click", "Click"},     {"bass", "Bass"},
    {"crystal", "Crystal"}, {"sparkle", "Sparkle"}, {"ding", "Ding"},     {"harp", "Harp"},       {"bubble", "Bubble"},
    {"boop", "Boop"},       {"arcade", "Arcade"}, {"zap", "Zap"},         {"shatter", "Shatter"}, {"thump", "Thump"},
    {"boom", "Boom"},       {"fanfare", "Fanfare"}, {"whoosh", "Whoosh"},
};

struct Buf {
    std::vector<float> s;

    explicit Buf(float seconds) : s(size_t(seconds * float(rate)), 0.f) {}
    int at(float seconds) const { return int(seconds * float(rate)); }
    void add(int i, float v) {
        if (i >= 0 && i < int(s.size())) s[size_t(i)] += v;
    }
};

// the same sound on every start, so a preview sounds like the real thing
struct Noise {
    uint32_t x;
    explicit Noise(uint32_t seed) : x(seed ? seed : 0x9E3779B9u) {}
    float next() {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return float(int32_t(x)) / 2147483648.f;
    }
    float range(float a, float b) { return a + (b - a) * (next() * 0.5f + 0.5f); }
};

// RBJ biquads
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;

    static Biquad make(int kind, float hz, float q) {
        float w = tau * std::clamp(hz, 20.f, float(rate) * 0.45f) / float(rate), c = std::cos(w), al = std::sin(w) / (2.f * q);
        float a0 = 1.f + al;
        Biquad f;
        if (kind == 0) {
            f.b0 = (1.f - c) * 0.5f, f.b1 = 1.f - c, f.b2 = (1.f - c) * 0.5f;
        } else if (kind == 1) {
            f.b0 = (1.f + c) * 0.5f, f.b1 = -(1.f + c), f.b2 = (1.f + c) * 0.5f;
        } else {
            f.b0 = al, f.b1 = 0.f, f.b2 = -al;
        }
        f.a1 = -2.f * c;
        f.a2 = 1.f - al;
        f.b0 /= a0, f.b1 /= a0, f.b2 /= a0, f.a1 /= a0, f.a2 /= a0;
        return f;
    }
    static Biquad low(float hz, float q = 0.707f) { return make(0, hz, q); }
    static Biquad high(float hz, float q = 0.707f) { return make(1, hz, q); }
    static Biquad band(float hz, float q) { return make(2, hz, q); }

    // a filter swept per sample keeps its state
    void retune(const Biquad& o) { b0 = o.b0, b1 = o.b1, b2 = o.b2, a1 = o.a1, a2 = o.a2; }
    float run(float x) {
        float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        return y;
    }
};

float attack(float t, float rise) { return rise <= 0.f ? 1.f : std::min(1.f, t / rise); }

// the last few milliseconds of a part go to zero, so a part that stops mid-wave doesn't click
float release(float t, float len, float fall = 0.006f) { return std::clamp((len - t) / fall, 0.f, 1.f); }

struct Partial {
    float ratio, amp, decay;
};

// a struck bar or glass: inharmonic partials, each fading on its own, a soft 2 ms strike and a little beating from
// a second copy a few hertz off
void bell(Buf& b, float start, float hz, float amp, std::initializer_list<Partial> parts, float beat = 0.f) {
    int i0 = b.at(start);
    for (const Partial& p : parts) {
        float f = hz * p.ratio;
        if (f > float(rate) * 0.45f) continue;
        float len = std::min(p.decay * 7.f, float(b.s.size() - size_t(std::max(0, i0))) / float(rate));
        int n = int(len * float(rate));
        for (int i = 0; i < n; i++) {
            float t = float(i) / float(rate);
            float env = attack(t, 0.002f) * std::exp(-t / p.decay);
            float v = std::sin(tau * f * t);
            if (beat > 0.f) v = (v + 0.6f * std::sin(tau * (f + beat) * t)) / 1.6f;
            b.add(i0 + i, amp * p.amp * env * v);
        }
    }
}

// a short sine whose pitch glides exponentially from f0 to f1 over `glide` seconds
void chirp(Buf& b, float start, float len, float f0, float f1, float glide, float amp, float rise, float decay) {
    int i0 = b.at(start), n = int(len * float(rate));
    float phase = 0.f;
    for (int i = 0; i < n; i++) {
        float t = float(i) / float(rate);
        float f = f0 * std::pow(f1 / f0, std::min(1.f, t / glide));
        phase += tau * f / float(rate);
        b.add(i0 + i, amp * attack(t, rise) * std::exp(-t / decay) * release(t, len) * std::sin(phase));
    }
}

void click(Buf& b, float start, float len, float hz, float amp, uint32_t seed) {
    Noise n(seed);
    Biquad f = Biquad::band(hz, 0.9f);
    int i0 = b.at(start), count = int(len * float(rate));
    for (int i = 0; i < count; i++) {
        float t = float(i) / float(rate);
        b.add(i0 + i, amp * std::exp(-t / (len * 0.3f)) * release(t, len, len * 0.3f) * f.run(n.next()));
    }
}

float note(int semitonesFromA4) { return 440.f * std::pow(2.f, float(semitonesFromA4) / 12.f); }

// Karplus-Strong: a burst of noise ringing in a delay line that loses a little high end on every pass
void pluck(Buf& b, float start, float hz, float amp, float len, uint32_t seed) {
    Noise n(seed);
    int period = std::max(2, int(float(rate) / hz + 0.5f));
    std::vector<float> line(static_cast<size_t>(period));
    Biquad soft = Biquad::low(hz * 6.f);
    for (auto& v : line) v = soft.run(n.next());
    int i0 = b.at(start), count = int(len * float(rate));
    for (int i = 0; i < count; i++) {
        size_t k = size_t(i % period), next = size_t((i + 1) % period);
        float v = line[k];
        line[k] = 0.4985f * (v + line[next]);
        float t = float(i) / float(rate);
        b.add(i0 + i, amp * v * attack(t, 0.001f) * release(t, len, 0.08f));
    }
}

// a band-limited square or saw from its harmonics, so high notes don't fold back into noise
float harmonics(float phase, float hz, bool square) {
    float v = 0.f;
    for (int k = 1; k < 24; k++) {
        if (square && k % 2 == 0) continue;
        if (hz * float(k) > 9000.f) break;
        v += std::sin(phase * float(k)) / float(k);
    }
    return v * (square ? 1.1f : 0.6f);
}

void tone(Buf& b, float start, float len, float hz, float amp, bool square, float rise, float decay, float vibrato = 0.f) {
    int i0 = b.at(start), n = int(len * float(rate));
    float phase = 0.f;
    for (int i = 0; i < n; i++) {
        float t = float(i) / float(rate);
        float f = hz * (1.f + vibrato * std::sin(tau * 5.5f * t) * std::min(1.f, t / 0.15f));
        phase += tau * f / float(rate);
        b.add(i0 + i, amp * attack(t, rise) * std::exp(-t / decay) * release(t, len, 0.02f) * harmonics(phase, f, square));
    }
}

// The first five are Pop Sound's tones as they were first released, kept sample for sample: a sine whose pitch
// glides from `from` to `to` and dies away over `decay` seconds, and a high-passed tick of noise.
void glide(std::vector<float>& v, float start, float from, float to, float decay, float level) {
    float phase = 0.f;
    for (size_t i = size_t(start * rate); i < v.size(); i++) {
        float t = float(i) / rate - start;
        float f = to + (from - to) * std::exp(-t / (decay * 0.5f));
        phase += 2.f * pi * f / rate;
        v[i] += std::sin(phase) * level * std::exp(-t / decay);
    }
}

void noise(std::vector<float>& v, float length, float level) {
    uint32_t x = 0x9E3779B9u;
    float low = 0.f;
    for (size_t i = 0; i < v.size() && float(i) / rate < length; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        float n = float(x) / 4294967295.f * 2.f - 1.f;
        float high = n - low;
        low += (n - low) * 0.2f;
        v[i] += high * level * (1.f - float(i) / (length * rate));
    }
}

// peak 0.8 with 2 ms fades at both ends, the way the first five were finished
void plain(std::vector<float>& v) {
    float peak = 0.f;
    for (float s : v) peak = std::max(peak, std::fabs(s));
    float gain = peak > 0.f ? 0.8f / peak : 0.f;
    size_t fade = std::min<size_t>(rate / 500, v.size() / 2);
    for (size_t i = 0; i < v.size(); i++) {
        float f = 1.f;
        if (i < fade) f = float(i) / float(fade);
        if (v.size() - i <= fade) f = std::min(f, float(v.size() - i - 1) / float(fade));
        v[i] = std::clamp(v[i] * gain * f, -1.f, 1.f);
    }
}

std::vector<float> first(std::string_view id) {
    std::vector<float> v;
    if (id == "pop") {
        v.assign(size_t(0.16f * rate), 0.f);
        glide(v, 0.f, 1100.f, 320.f, 0.045f, 1.f);
        noise(v, 0.006f, 0.35f);
    } else if (id == "chime") {
        v.assign(size_t(0.7f * rate), 0.f);
        glide(v, 0.f, 1318.5f, 1318.5f, 0.22f, 0.8f);
        glide(v, 0.07f, 1975.5f, 1975.5f, 0.28f, 0.7f);
    } else if (id == "bell") {
        v.assign(size_t(1.1f * rate), 0.f);
        for (auto [ratio, level, decay] : {std::tuple{1.f, 1.f, 0.42f}, {2.76f, 0.5f, 0.22f}, {5.4f, 0.25f, 0.12f}, {8.93f, 0.12f, 0.07f}})
            glide(v, 0.f, 660.f * ratio, 660.f * ratio, decay, level);
    } else if (id == "click") {
        v.assign(size_t(0.05f * rate), 0.f);
        noise(v, 0.008f, 1.f);
        glide(v, 0.f, 4200.f, 3600.f, 0.008f, 0.5f);
    } else if (id == "bass") {
        v.assign(size_t(0.45f * rate), 0.f);
        glide(v, 0.f, 140.f, 52.f, 0.14f, 1.f);
        // a little saturation, so the thump carries on small speakers
        for (float& s : v) s = std::tanh(s * 2.2f);
    } else {
        return v;
    }
    plain(v);
    return v;
}

void crystal(Buf& b) {
    std::initializer_list<Partial> glass = {{1.f, 1.f, 0.55f}, {2.32f, 0.38f, 0.26f}, {4.25f, 0.2f, 0.12f}, {6.63f, 0.09f, 0.07f}};
    bell(b, 0.f, note(22), 0.8f, glass, 2.5f);
    bell(b, 0.07f, note(29), 0.6f, glass, 3.f);
    click(b, 0.f, 0.006f, 7000.f, 0.5f, 11);
}


void bubble(Buf& b) {
    chirp(b, 0.f, 0.12f, 420.f, 1100.f, 0.07f, 1.f, 0.008f, 0.04f);
    chirp(b, 0.085f, 0.13f, 620.f, 1600.f, 0.07f, 0.8f, 0.008f, 0.045f);
}

void sparkle(Buf& b) {
    const int steps[] = {19, 23, 26, 31, 35};
    for (int i = 0; i < 5; i++)
        bell(b, 0.042f * float(i), note(steps[i]), 0.75f - 0.08f * float(i), {{1.f, 1.f, 0.32f}, {2.f, 0.22f, 0.14f}, {3.f, 0.08f, 0.07f}});
}

void ding(Buf& b) { bell(b, 0.f, note(24), 0.9f, {{1.f, 1.f, 0.7f}, {2.f, 0.3f, 0.32f}, {3.f, 0.12f, 0.16f}, {4.07f, 0.06f, 0.08f}}, 1.8f); }

void boop(Buf& b) {
    for (int i = 0; i < 2; i++) {
        float f = note(i ? 17 : 12), start = 0.1f * float(i);
        chirp(b, start, 0.13f, f * 0.94f, f, 0.02f, 0.85f, 0.006f, 0.07f);
        chirp(b, start, 0.13f, f * 1.88f, f * 2.f, 0.02f, 0.18f, 0.006f, 0.05f);
    }
}

void harp(Buf& b) {
    const int steps[] = {3, 7, 10, 15};
    for (int i = 0; i < 4; i++) pluck(b, 0.055f * float(i), note(steps[i]), 0.7f, 1.1f, uint32_t(101 + i));
}

void shatter(Buf& b) {
    Noise n(77);
    Biquad crack = Biquad::band(3200.f, 0.7f);
    for (int i = 0; i < b.at(0.03f); i++) {
        float t = float(i) / float(rate);
        b.add(i, 0.9f * std::exp(-t / 0.012f) * release(t, 0.03f, 0.01f) * crack.run(n.next()));
    }
    Biquad hiss = Biquad::high(3500.f);
    for (int i = 0; i < b.at(0.5f); i++) {
        float t = float(i) / float(rate);
        b.add(i, 0.25f * attack(t, 0.01f) * std::exp(-t / 0.12f) * release(t, 0.5f, 0.1f) * hiss.run(n.next()));
    }
    for (int k = 0; k < 16; k++) {
        float start = n.range(0.f, 0.22f) * (0.4f + 0.6f * float(k) / 16.f);
        bell(b, start, n.range(2400.f, 7200.f), n.range(0.12f, 0.32f), {{1.f, 1.f, n.range(0.04f, 0.12f)}, {1.71f, 0.4f, 0.04f}});
    }
}

void zap(Buf& b) {
    int n = b.at(0.28f);
    float phase = 0.f;
    Biquad soft = Biquad::low(5000.f);
    for (int i = 0; i < n; i++) {
        float t = float(i) / float(rate);
        float f = 2400.f * std::pow(180.f / 2400.f, std::min(1.f, t / 0.2f));
        phase += tau * f / float(rate);
        b.add(i, 0.7f * attack(t, 0.001f) * std::exp(-t / 0.09f) * release(t, 0.28f, 0.03f) * soft.run(harmonics(phase, f, false)));
    }
}

void arcade(Buf& b) {
    tone(b, 0.f, 0.075f, note(10), 0.45f, true, 0.002f, 1.f);
    tone(b, 0.075f, 0.28f, note(17), 0.45f, true, 0.002f, 0.12f);
}


void thump(Buf& b) {
    int n = b.at(0.38f);
    float phase = 0.f;
    for (int i = 0; i < n; i++) {
        float t = float(i) / float(rate);
        float f = 125.f * std::pow(42.f / 125.f, std::min(1.f, t / 0.14f));
        phase += tau * f / float(rate);
        b.add(i, std::tanh(1.8f * attack(t, 0.002f) * std::exp(-t / 0.11f) * release(t, 0.38f, 0.05f) * std::sin(phase)));
    }
    click(b, 0.f, 0.002f, 2500.f, 0.35f, 9);
}

void boom(Buf& b) {
    Noise n(31);
    Biquad rumble = Biquad::low(900.f);
    int count = b.at(1.f);
    float phase = 0.f;
    for (int i = 0; i < count; i++) {
        float t = float(i) / float(rate);
        rumble.retune(Biquad::low(900.f * std::pow(180.f / 900.f, std::min(1.f, t / 0.6f))));
        float f = 75.f * std::pow(34.f / 75.f, std::min(1.f, t / 0.3f));
        phase += tau * f / float(rate);
        float env = attack(t, 0.003f) * std::exp(-t / 0.28f) * release(t, 1.f, 0.1f);
        b.add(i, std::tanh(1.6f * env * (0.8f * std::sin(phase) + 1.4f * rumble.run(n.next()))));
    }
}

void fanfare(Buf& b) {
    const int run[] = {3, 7, 10};
    for (int i = 0; i < 3; i++) tone(b, 0.09f * float(i), 0.1f, note(run[i]), 0.32f, false, 0.008f, 1.f);
    for (int s : {15, 10, 7}) tone(b, 0.27f, 0.6f, note(s), s == 15 ? 0.34f : 0.18f, false, 0.01f, 0.5f, 0.005f);
    std::vector<float>& s = b.s;
    Biquad soft = Biquad::low(3200.f);
    for (float& v : s) v = soft.run(v);
}

void whoosh(Buf& b) {
    Noise n(57);
    Biquad f = Biquad::band(400.f, 1.2f);
    int count = b.at(0.36f);
    for (int i = 0; i < count; i++) {
        float t = float(i) / float(rate);
        f.retune(Biquad::band(400.f * std::pow(3500.f / 400.f, std::min(1.f, t / 0.3f)), 1.2f));
        float env = (t < 0.12f ? t / 0.12f : std::exp(-(t - 0.12f) / 0.07f)) * release(t, 0.36f, 0.04f);
        b.add(i, 1.4f * env * f.run(n.next()));
    }
}

// The tail fades out over its last 15 ms. Every sound is brought to the same loudness over its loudest 50 ms, so a
// square wave is not twice as loud as a harp at the same volume, and no sample goes past 0.9.
void finish(std::vector<float>& s) {
    while (s.size() > 64 && std::fabs(s.back()) < 1e-4f) s.pop_back();
    size_t fade = std::min(s.size(), size_t(rate * 0.015f));
    for (size_t i = 0; i < fade; i++) s[s.size() - 1 - i] *= float(i) / float(fade);
    float peak = 0.f;
    for (float v : s) peak = std::max(peak, std::fabs(v));
    if (peak <= 0.f) return;
    size_t window = std::min(s.size(), size_t(rate / 20));
    double sum = 0.0, loudest = 0.0;
    for (size_t i = 0; i < s.size(); i++) {
        sum += double(s[i]) * s[i];
        if (i >= window) sum -= double(s[i - window]) * s[i - window];
        if (i + 1 >= window) loudest = std::max(loudest, sum / double(window));
    }
    float rms = float(std::sqrt(std::max(loudest, 1e-12)));
    float gain = std::min(0.9f / peak, 0.3f / rms);
    for (float& v : s) v *= gain;
}

}

std::span<const Sound> builtins() { return list; }

const Sound* find(std::string_view id) {
    for (const auto& s : list)
        if (id == s.id) return &s;
    return nullptr;
}

std::vector<float> make(std::string_view id) {
    struct Maker {
        const char* id;
        float seconds;
        void (*fn)(Buf&);
    };
    static constexpr Maker makers[] = {
        {"crystal", 1.4f, crystal}, {"sparkle", 0.9f, sparkle}, {"ding", 1.6f, ding},     {"harp", 1.4f, harp},
        {"bubble", 0.25f, bubble},  {"boop", 0.3f, boop},       {"arcade", 0.4f, arcade}, {"zap", 0.3f, zap},
        {"shatter", 0.6f, shatter}, {"thump", 0.4f, thump},     {"boom", 1.1f, boom},     {"fanfare", 0.95f, fanfare},
        {"whoosh", 0.4f, whoosh},
    };
    if (auto v = first(id); !v.empty()) return v;
    for (const auto& m : makers) {
        if (id != m.id) continue;
        Buf b(m.seconds);
        m.fn(b);
        finish(b.s);
        return std::move(b.s);
    }
    return {};
}

}
