#pragma once

#include <filesystem>
#include <optional>

// The client Facet is an add-on to. With one, Facet takes none of its keys, waits for it before loading and leaves
// VSync, improved input response and the field of view to it, unless the player wants Facet's own. The loader owns
// the choice (client.ini in %LOCALAPPDATA%\Facet); the dll only reads it. Standard library and Windows only.
namespace mainclient {

enum class Kind { none, oderso, flarial };

struct Choice {
    Kind main = Kind::none;
    // Facet's own VSync, input response and field of view although a main client is set
    bool own = false;
    bool operator==(const Choice&) const = default;
};

// root is %LOCALAPPDATA%\Facet; without client.ini the player never chose
std::optional<Choice> load(const std::filesystem::path& root);
bool save(const std::filesystem::path& root, Choice c);

// for a first start: the client installed on this PC, OderSo before Flarial
Choice guess();

// "OderSo" or "Flarial", empty for none
const char* name(Kind k);
const char* key(Kind k);
// Facet sets VSync, input response and the field of view itself
bool facetFeel(Choice c);
// English: what to leave alone in the main client while Facet sets VSync, empty for none
const char* vsyncNote(Kind k);

}
