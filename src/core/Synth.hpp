#pragma once

#include <span>
#include <string_view>
#include <vector>

// Facet's own sounds, made from plain waves and noise when they are first played, so there are no sound files to
// license or ship. Mono at `rate`, peaking at 0.8 to 0.9.
namespace synth {

constexpr int rate = 44100;

struct Sound {
    // the config value, never changed once released
    const char* id;
    // English, translated where it is shown
    const char* name;
};

std::span<const Sound> builtins();
const Sound* find(std::string_view id);

// empty for an unknown id
std::vector<float> make(std::string_view id);

}
