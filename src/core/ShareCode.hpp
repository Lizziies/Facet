#pragma once

#include <string>
#include <string_view>

// Share codes carry a setup as text: "FACET1-" and the setup's JSON, deflated against a dictionary of Facet's
// defaults and written in base64url. A setup close to the defaults turns into a few dozen characters, because every
// unchanged stretch is a short reference into the dictionary. Standard library and miniz only.
namespace sharecode {

inline constexpr std::string_view prefix = "FACET1-";

std::string encode(std::string_view json);

enum class Read { ok, none, newer, broken };

struct Decoded {
    Read status = Read::none;
    std::string json;
    // a code from the 0.3.13 test builds: zlib without the dictionary, in the profile format of those builds
    bool legacy = false;
};

// finds the code anywhere in the text, so a whole video description can be pasted
Decoded decode(std::string_view text);

}
