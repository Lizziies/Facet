#include "SoundFile.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_NO_SIMD
#include <minimp3.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace soundfile {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

std::string extension(std::string_view name) {
    size_t dot = name.rfind('.');
    return dot == std::string_view::npos ? std::string() : lower(name.substr(dot));
}

uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// one mono sample from a frame of `channels` samples in the given format
float frameAt(const uint8_t* p, int channels, int format, int bits) {
    float sum = 0.f;
    int bytes = bits / 8;
    for (int c = 0; c < channels; c++, p += bytes) {
        float v = 0.f;
        if (format == 3 && bits == 32) {
            std::memcpy(&v, p, 4);
            if (!std::isfinite(v)) v = 0.f;
        } else if (bits == 8) {
            v = (float(p[0]) - 128.f) / 128.f;
        } else if (bits == 16) {
            v = float(int16_t(u16(p))) / 32768.f;
        } else if (bits == 24) {
            int32_t s = int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 24) >> 8;
            v = float(s) / 8388608.f;
        } else if (bits == 32) {
            v = float(int32_t(u32(p))) / 2147483648.f;
        }
        sum += v;
    }
    return std::clamp(sum / float(channels), -1.f, 1.f);
}

bool wav(std::span<const uint8_t> b, std::vector<float>& out, int& rate, std::string& error) {
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) {
        error = "Not a WAV, OGG or MP3 file";
        return false;
    }
    int format = 0, channels = 0, bits = 0, align = 0;
    for (size_t at = 12; at + 8 <= b.size();) {
        const uint8_t* chunk = b.data() + at;
        size_t size = u32(chunk + 4), body = at + 8;
        if (size > b.size() - body) size = b.size() - body;
        if (!std::memcmp(chunk, "fmt ", 4) && size >= 16) {
            format = u16(chunk + 8);
            channels = u16(chunk + 10);
            rate = int(u32(chunk + 12));
            align = u16(chunk + 20);
            bits = u16(chunk + 22);
            // WAVE_FORMAT_EXTENSIBLE keeps the real format in the first two bytes of its sub format
            if (format == 0xFFFE && size >= 40) format = u16(chunk + 32);
        } else if (!std::memcmp(chunk, "data", 4)) {
            bool known = (format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (format == 3 && bits == 32);
            if (!known || channels < 1 || channels > 8 || rate < 4000 || rate > 384000 || align != channels * bits / 8) {
                error = "This WAV format is not supported";
                return false;
            }
            size_t frames = std::min(size / size_t(align), size_t(maxSeconds * float(rate)) + 1);
            out.resize(frames);
            for (size_t i = 0; i < frames; i++) out[i] = frameAt(chunk + 8 + i * size_t(align), channels, format, bits);
            return true;
        }
        at = body + size + (size & 1);
    }
    error = "This WAV format is not supported";
    return false;
}

bool ogg(std::span<const uint8_t> b, std::vector<float>& out, int& rate, std::string& error) {
    int fault = 0;
    stb_vorbis* v = stb_vorbis_open_memory(b.data(), int(b.size()), &fault, nullptr);
    if (!v) {
        error = "The OGG file could not be read";
        return false;
    }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    rate = int(info.sample_rate);
    if (rate < 4000 || rate > 384000) {
        stb_vorbis_close(v);
        error = "The OGG file could not be read";
        return false;
    }
    int channels = std::clamp(info.channels, 1, 8);
    size_t limit = size_t(maxSeconds * float(std::max(rate, 1))) + 1;
    std::vector<float> chunk(size_t(4096 * channels));
    while (out.size() < limit) {
        int n = stb_vorbis_get_samples_float_interleaved(v, channels, chunk.data(), int(chunk.size()));
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            float sum = 0.f;
            for (int c = 0; c < channels; c++) sum += chunk[size_t(i * channels + c)];
            out.push_back(std::clamp(sum / float(channels), -1.f, 1.f));
        }
    }
    stb_vorbis_close(v);
    if (out.empty()) error = "The OGG file could not be read";
    return !out.empty();
}

bool mp3(std::span<const uint8_t> b, std::vector<float>& out, int& rate, std::string& error) {
    mp3dec_t dec;
    mp3dec_init(&dec);
    std::vector<float> pcm(MINIMP3_MAX_SAMPLES_PER_FRAME);
    size_t at = 0, limit = 0;
    rate = 0;
    while (at < b.size()) {
        mp3dec_frame_info_t info{};
        int n = mp3dec_decode_frame(&dec, b.data() + at, int(std::min<size_t>(b.size() - at, 1 << 24)), pcm.data(), &info);
        if (info.frame_bytes <= 0) break;
        at += size_t(info.frame_bytes);
        if (n <= 0 || info.channels < 1) continue;
        if (!rate) {
            rate = info.hz;
            limit = size_t(maxSeconds * float(std::max(rate, 1))) + 1;
        }
        for (int i = 0; i < n; i++) {
            float sum = 0.f;
            for (int c = 0; c < info.channels; c++) sum += pcm[size_t(i * info.channels + c)];
            out.push_back(std::clamp(sum / float(info.channels), -1.f, 1.f));
        }
        if (out.size() >= limit) break;
    }
    if (out.empty() || rate < 4000) {
        error = "The MP3 file could not be read";
        return false;
    }
    return true;
}

// linear interpolation; going down in rate a two-pole low pass first keeps the highs from folding back
std::vector<float> resample(std::vector<float> in, int from, int to) {
    if (from <= 0 || to <= 0) return {};
    if (from == to || in.empty()) return in;
    if (from > to) {
        float k = std::exp(-6.2831853f * 0.42f * float(to) / float(from));
        float a = 0.f, b = 0.f;
        for (float& v : in) {
            a = v + k * (a - v);
            b = a + k * (b - a);
            v = b;
        }
    }
    double step = double(from) / double(to);
    size_t n = size_t(double(in.size()) / step);
    std::vector<float> out(n);
    for (size_t i = 0; i < n; i++) {
        double pos = double(i) * step;
        size_t j = size_t(pos);
        float f = float(pos - double(j));
        float x0 = in[std::min(j, in.size() - 1)], x1 = in[std::min(j + 1, in.size() - 1)];
        out[i] = x0 + (x1 - x0) * f;
    }
    return out;
}

}

bool supported(std::string_view name) {
    std::string ext = extension(name);
    return ext == ".wav" || ext == ".ogg" || ext == ".mp3";
}

std::vector<float> decode(std::span<const uint8_t> bytes, std::string_view name, int rate, std::string& error) {
    error.clear();
    if (bytes.empty()) {
        error = "The file is empty";
        return {};
    }
    if (bytes.size() > maxBytes) {
        error = "Larger than 16 MB";
        return {};
    }
    std::string ext = extension(name);
    std::vector<float> s;
    int from = 0;
    bool ok = ext == ".wav" ? wav(bytes, s, from, error) : ext == ".ogg" ? ogg(bytes, s, from, error) : ext == ".mp3" ? mp3(bytes, s, from, error) : false;
    if (!ok) {
        if (error.empty()) error = "Not a WAV, OGG or MP3 file";
        return {};
    }
    s = resample(std::move(s), from, rate);
    size_t cap = size_t(maxSeconds * float(rate));
    if (s.size() > cap) {
        s.resize(cap);
        size_t fade = std::min(s.size(), size_t(rate / 30));
        for (size_t i = 0; i < fade; i++) s[s.size() - 1 - i] *= float(i) / float(fade);
    }
    if (s.empty()) error = "The file is empty";
    return s;
}

}
