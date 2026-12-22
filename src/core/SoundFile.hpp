#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The player's own sound files: WAV (PCM 8 to 32 bit or float), OGG Vorbis and MP3, mixed down to mono and
// resampled to `rate`. Longer files are cut at `maxSeconds` with a short fade.
namespace soundfile {

constexpr float maxSeconds = 10.f;
constexpr size_t maxBytes = 16u << 20;

bool supported(std::string_view name);

// the samples, or empty with `error` set to an English reason
std::vector<float> decode(std::span<const uint8_t> bytes, std::string_view name, int rate, std::string& error);

}
