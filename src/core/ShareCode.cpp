#include "ShareCode.hpp"

#include <miniz.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace sharecode {

namespace {

// Version 1's dictionary: every module at its 0.3.13 defaults, in the profile format. It only makes codes short; what a
// code says never depends on it. Codes made with it must stay readable forever, so once released it never changes, and
// a new dictionary gets a new prefix.
constexpr std::string_view dictionary =
    R"d({"hud":{"Anchor Charge":{"hudX":-1.0,"hudY":-1.0},"CPS":{"hudX":-1.0,"hudY":-1.0},"FPS":{"hudX":-1.0,"hudY":-1.0},)d"
    R"d("Item Counter":{"hudX":-1.0,"hudY":-1.0},"Module List":{"hudX":-1.0,"hudY":-1.0},"Ping":{"hudX":-1.0,"hudY":-1.0}},)d"
    R"d("look":{"accent":"pink","dim":30,"frost":true,"glass":45,"hints":true,"motion":true,"rainbow":false,"snap":true},)d"
    R"d("mods":{"Anchor Charge":{"on":false,"set":{"blast":6,"gap":34,"glowstoneGuard":false,"opacity":1.0,"size":100,"warn":true}},)d"
    R"d("CPS":{"on":false,"set":{"best":false,"buttons":1,"color":0,"flash":true,"label":true,"opacity":1.0,"size":100,"style":0}},)d"
    R"d("Crystal Optimizer":{"on":false,"set":{"wait":400}},)d"
    R"d("Custom Crosshair":{"on":false,"set":{"cell":2,"centerDot":false,"clickColor":true,"clickSpread":2,"color":0,"dot":2,"dynamic":false,"gap":3,"grid":"000000000000000000000000000000000000010000000000000010000000000000010000000000000010000000000000000000000001111000111100000000000000000000000010000000000000010000000000000010000000000000010000000000000000000000000000000000000","image":"","imageScale":1.0,"invert":false,"jumpSpread":4,"length":7,"moveSpread":3,"offsetX":0,"offsetY":0,"opacity":100,"outline":true,"outlineColor":9,"outlineWidth":1,"pulse":true,"rainbow":false,"rainbowSpeed":1.0,"rotation":0,"second":6,"shape":0,"sneakShrink":2,"spin":false,"spinSpeed":90,"target":false,"targetColor":4,"thickness":2,"tint":false}},)d"
    R"d("FPS":{"on":false,"set":{"color":0,"frameTime":false,"graph":false,"label":true,"lows":false,"opacity":1.0,"pace":1,"size":100,"style":0,"target":144}},)d"
    R"d("Fight Stats":{"on":false,"set":{"cps":true,"crystals":true,"hits":true,"items":true,"ping":true,"place":0,"pops":true,"quiet":8,"shortest":5,"size":100,"stay":10}},)d"
    R"d("Instant Switch":{"on":false,"set":{"mainHand":true,"offhand":true}},"Item Counter":{"on":false,"set":{"anchor":{"on":true,"warn":2},)d"
    R"d("animate":true,"arrow":{"on":false,"warn":16},"color":0,"crystal":{"on":true,"warn":16},"deltas":false,"egapple":{"on":false,"warn":1},)d"
    R"d("gapple":{"on":true,"warn":2},"glowstone":{"on":true,"warn":8},)d"
    R"d("hideEmpty":false,"hideScreens":false,"layout":1,"names":false,"obsidian":{"on":true,"warn":16},)d"
    R"d("opacity":1.0,"order":["crystal","anchor","glowstone","obsidian","pearl","gapple","egapple","xp","arrow","rocket","wind","web"],"pearl":{"on":true,"warn":2},)d"
    R"d("pulse":true,"rocket":{"on":false,"warn":8},"show":0,"size":100,"spacing":10,"stay":15,"style":0,"warn":true,"web":{"on":false,"warn":4},)d"
    R"d("wind":{"on":false,"warn":4},"xp":{"on":true,"warn":16}}},)d"
    R"d("Module List":{"on":false,"set":{"helpers":false,"opacity":1.0,"order":0,"size":100,"wordmark":true}},)d"
    R"d("Ping":{"on":false,"set":{"always":false,"color":2,"good":60,"label":true,"opacity":1.0,"size":100,"style":0}},)d"
    R"d("Pop Sound":{"on":false,"set":{"pitch":100,"sound":"pop","volume":70}},"Smooth FOV":{"on":false,"set":{"degrees":2,"smoothMs":90,"turning":false}},)d"
    R"d("Totem Highlight":{"on":false,"set":{"anchor":{"color":6,"on":false},"arrow":{"color":0,"on":false},"crystal":{"color":2,"on":false},)d"
    R"d("egapple":{"color":0,"on":false},"gapple":{"color":0,"on":false},"glowstone":{"color":3,"on":false},"obsidian":{"color":5,"on":false},)d"
    R"d("pearl":{"color":0,"on":false},"pulse":true,"rocket":{"color":0,"on":false},"sparkle":false,"strength":80,"style":0,"totem":{"color":0,"on":true},)d"
    R"d("web":{"color":0,"on":false},"wind":{"color":0,"on":false},"xp":{"color":0,"on":false}}},"Totem Lock":{"on":false,"set":{"flash":true}},)d"
    R"d("Totem Pop":{"on":false,"set":{"duration":1.0,"hide":false,"scale":1.0,"x":0.0,"y":0.0}}},"v":1})d";

constexpr size_t mostCode = 8192, mostJson = 32768;
constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int sextet(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

std::string toBase64(const std::vector<uint8_t>& bytes) {
    std::string out;
    out.reserve((bytes.size() * 4 + 2) / 3);
    uint32_t acc = 0;
    int bits = 0;
    for (uint8_t b : bytes) {
        acc = acc << 8 | b;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += alphabet[(acc >> bits) & 63];
        }
    }
    if (bits) out += alphabet[(acc << (6 - bits)) & 63];
    return out;
}

bool fromBase64(std::string_view text, std::vector<uint8_t>& out) {
    if (text.size() % 4 == 1) return false;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : text) {
        int v = sextet(c);
        if (v < 0) return false;
        acc = acc << 6 | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t(acc >> bits));
        }
    }
    return true;
}

bool codeChar(char c) { return sextet(c) >= 0; }

}

std::string encode(std::string_view json) {
    auto c = std::make_unique<tdefl_compressor>();
    mz_uint flags = tdefl_create_comp_flags_from_zip_params(MZ_BEST_COMPRESSION, -MZ_DEFAULT_WINDOW_BITS, MZ_DEFAULT_STRATEGY);
    if (tdefl_init(c.get(), nullptr, nullptr, int(flags)) != TDEFL_STATUS_OKAY) return {};
    // the dictionary goes through first and ends on a byte boundary; only what follows is the code, and its matches
    // reach back into the dictionary the way a decoder primed with it reads them
    std::vector<uint8_t> out(dictionary.size() + json.size() * 2 + 1024);
    size_t in = dictionary.size(), made = out.size();
    if (tdefl_compress(c.get(), dictionary.data(), &in, out.data(), &made, TDEFL_SYNC_FLUSH) != TDEFL_STATUS_OKAY || in != dictionary.size())
        return {};
    in = json.size();
    made = out.size();
    if (tdefl_compress(c.get(), json.data(), &in, out.data(), &made, TDEFL_FINISH) != TDEFL_STATUS_DONE || in != json.size()) return {};
    out.resize(made);
    return std::string(prefix) + toBase64(out);
}

Decoded decode(std::string_view text) {
    size_t at = text.find(prefix);
    if (at == std::string_view::npos) {
        // "FACET2-" and later come from a newer Facet
        for (size_t p = text.find("FACET"); p != std::string_view::npos; p = text.find("FACET", p + 1)) {
            size_t d = p + 5;
            while (d < text.size() && text[d] >= '0' && text[d] <= '9') d++;
            if (d > p + 5 && d < text.size() && text[d] == '-') return {Read::newer, {}};
        }
        return {};
    }
    size_t from = at + prefix.size(), to = from;
    while (to < text.size() && codeChar(text[to])) to++;
    if (to == from || to - from > mostCode) return {Read::broken, {}};
    std::vector<uint8_t> packed;
    if (!fromBase64(text.substr(from, to - from), packed)) return {Read::broken, {}};

    // the test builds before this format packed the same prefix with plain zlib, whose checksum tells them apart
    if (packed.size() > 2 && packed[0] == 0x78 && (packed[0] * 256 + packed[1]) % 31 == 0) {
        std::vector<uint8_t> raw(mostJson);
        mz_ulong size = mz_ulong(raw.size());
        if (mz_uncompress(raw.data(), &size, packed.data(), mz_ulong(packed.size())) == MZ_OK)
            return {Read::ok, std::string(reinterpret_cast<const char*>(raw.data()), size), true};
    }

    std::vector<uint8_t> buf(dictionary.size() + mostJson);
    std::copy(dictionary.begin(), dictionary.end(), buf.begin());
    auto inflater = std::make_unique<tinfl_decompressor>();
    tinfl_init(inflater.get());
    size_t in = packed.size(), made = buf.size() - dictionary.size();
    tinfl_status st = tinfl_decompress(inflater.get(), packed.data(), &in, buf.data(), buf.data() + dictionary.size(), &made,
                                       TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE) return {Read::broken, {}};
    return {Read::ok, std::string(reinterpret_cast<const char*>(buf.data() + dictionary.size()), made)};
}

}
