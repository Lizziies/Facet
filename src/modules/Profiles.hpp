#pragma once

#include "core/ShareCode.hpp"

#include <json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Setups saved by name and shared as codes. A setup holds which modules are on and their settings, the crosshair, the
// menu's look and where the displays sit; a saved profile also keeps the module keys, a code never does. Server Lag
// Fix and Settings Guard stay as they are, so no profile can make the game slower or drop its safety net; the language
// and the video settings stay too. Everything runs on the render thread from the menu, except init (boot) and tick
// (Facet's worker), which only read and write profiles.json.
//
// {"v":1, "name":..., "mods":{<config name>:{"on":bool,"set":{settings}}}, "hud":{<config name>:{"hudX","hudY"}},
//  "look":{"accent","rainbow","motion","glass","dim","frost","snap","hints"}, "keys":{<config name>:vk}}
namespace profiles {

enum Part : unsigned { Modules = 1, Crosshair = 2, Look = 4, Hud = 8, All = 15 };

// the running setup; `keys` adds the module keys, for a saved profile
nlohmann::json capture(unsigned parts, bool keys = false);
// only what Facet reads: known modules, plain values of a sane size; never throws
nlohmann::json clean(const nlohmann::json& setup);
unsigned partsOf(const nlohmann::json& setup);
// the parts become the running setup at once; modules read their settings again, keys come back where they are free
void apply(const nlohmann::json& setup, unsigned parts);
// the same parts of two setups, compared; keys don't count
bool same(const nlohmann::json& a, const nlohmann::json& b, unsigned parts);
// those parts of a setup and its name, as a code carries them
nlohmann::json only(const nlohmann::json& setup, unsigned parts);

std::string code(const nlohmann::json& setup);

struct Pasted {
    sharecode::Read status = sharecode::Read::none;
    nlohmann::json setup;
};
// a code, or any text with a code in it
Pasted read(std::string_view text);

// what applying a setup would change, against the running one
struct Change {
    std::vector<std::string> on, off, tuned;
    // shown in amber: modules some servers count as an advantage, a picture or sound this PC lacks
    std::vector<std::string> warnings;
    bool look = false, hud = false;
};
Change compare(const nlohmann::json& setup, unsigned parts);

// the setup's accent as RGB for its swatch, none when it carries no look; rainbow is true for a running rainbow
std::optional<unsigned> accentOf(const nlohmann::json& setup, bool& rainbow);
int modulesOn(const nlohmann::json& setup);

struct Saved {
    std::string name;
    nlohmann::json setup;
};
inline constexpr int mostSaved = 24, nameChars = 24;
std::vector<Saved>& saved();
// the profile last loaded or saved, "" for none
std::string& active();
// the parts a copied code carries
unsigned& shareParts();
// a name without control characters, cut to nameChars
std::string tidyName(std::string_view name);
// writes profiles.json soon, on Facet's worker
void store();

// the setup and the active profile before the last load, for Undo
bool canUndo();
void undo();
// apply() with Undo kept
void load(const nlohmann::json& setup, unsigned parts);

void init();
void tick();

}
