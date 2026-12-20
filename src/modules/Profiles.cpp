#include "Profiles.hpp"
#include "Crosshair.hpp"
#include "Module.hpp"
#include "SoundChoice.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/Scheme.hpp"
#include "hook/Input.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <utility>

namespace profiles {

namespace {

using json = nlohmann::json;

constexpr std::string_view crosshairName = "Custom Crosshair";
// where a display sits; its size and opacity are part of the module's own look
constexpr const char* spotKeys[] = {"hudX", "hudY"};
constexpr size_t mostKeys = 160, mostText = 512, mostList = 64;

std::vector<Saved> list;
std::string current;
unsigned share = All;
// the setup before the last load and the profile that was active then
std::optional<std::pair<json, std::string>> before;

std::mutex writeLock;
std::string pending;
bool dirty = false;

std::filesystem::path file() { return paths::root() / L"profiles.json"; }

const json* field(const json& j, std::string_view key) {
    if (!j.is_object()) return nullptr;
    auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

Part partOf(const Module* m) { return m->name() == crosshairName ? Crosshair : Modules; }

Module* named(std::string_view name) {
    for (Module* m : modules::all())
        if (m->inProfiles() && m->name() == name) return m;
    return nullptr;
}

bool hasSpot(const Module* m) { return hud::has(m); }

// a module's entry in config.json, without adding one
const json* stored(const std::string& name) {
    const json* all = field(config::root(), "modules");
    const json* m = all ? field(*all, name) : nullptr;
    return m && m->is_object() ? m : nullptr;
}

// floats keep four places, so a slider value saved as a float reads 0.85 and not 0.8500000238418579
json rounded(const json& v) {
    if (v.is_number_float()) return std::round(v.get<double>() * 10000.0) / 10000.0;
    if (v.is_array()) {
        json out = json::array();
        for (auto& x : v) out.push_back(rounded(x));
        return out;
    }
    if (!v.is_object()) return v;
    json out = json::object();
    for (auto& [k, x] : v.items()) out[k] = rounded(x);
    return out;
}

bool keyOk(std::string_view k) {
    return !k.empty() && k.size() <= 32 && std::ranges::all_of(k, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

bool scalar(const json& v) {
    if (v.is_boolean() || v.is_number_integer()) return true;
    if (v.is_number_float()) return std::isfinite(v.get<double>());
    return v.is_string() && v.get_ref<const std::string&>().size() <= mostText;
}

// what a module's settings may hold: plain values, lists of them, and objects of them one level deep
json plain(const json& obj, int depth) {
    json out = json::object();
    if (!obj.is_object()) return out;
    for (auto& [k, v] : obj.items()) {
        if (out.size() >= mostKeys) break;
        if (!keyOk(k)) continue;
        if (scalar(v)) out[k] = v;
        else if (v.is_array() && v.size() <= mostList && std::ranges::all_of(v, scalar)) out[k] = v;
        else if (v.is_object() && depth > 0) out[k] = plain(v, depth - 1);
    }
    return out;
}

json withoutSpot(const json& set) {
    json out = set;
    for (const char* k : spotKeys) out.erase(k);
    return out;
}

// the parts of a setup, the display spots out of the module settings
json pick(const json& setup, unsigned parts) {
    json out = json::object();
    if (const json* mods = field(setup, "mods"); mods && mods->is_object())
        for (auto& [name, e] : mods->items()) {
            Module* m = named(name);
            if (!(parts & (name == crosshairName ? Crosshair : Modules))) continue;
            json entry = e;
            if (const json* set = field(e, "set"); set && m && hasSpot(m)) entry["set"] = withoutSpot(*set);
            out["mods"][name] = entry;
        }
    if (parts & Look)
        if (const json* look = field(setup, "look")) out["look"] = *look;
    if (parts & Hud)
        if (const json* spots = field(setup, "hud")) out["hud"] = *spots;
    return out;
}

// a key from a saved profile goes back only where it switches nothing else; the menu key or a main client's may have
// changed since
bool freeKey(int vk, const std::vector<Module*>& taking) {
    if (vk < 0x08 || vk >= 0xFF || vk == VK_END || vk == input::menuKey() || theme::keyConflict(vk)) return false;
    for (Module* m : modules::all())
        if (m->bind() == vk && std::ranges::find(taking, m) == taking.end()) return false;
    return true;
}

// profiles and codes of the 0.3.13 test builds: {"v":1,"modules":{name:{"enabled","settings","bind"}}}
json fromLegacy(const json& j) {
    json out = {{"v", 1}};
    const json* mods = field(j, "modules");
    if (!mods || !mods->is_object()) return out;
    for (auto& [name, e] : mods->items()) {
        Module* m = named(name);
        if (!m || !e.is_object()) continue;
        json set = json::object();
        if (const json* s = field(e, "settings"); s && s->is_object()) set = *s;
        out["mods"][name] = {{"on", config::read(e, "enabled", m->startsEnabled())}, {"set", hasSpot(m) ? withoutSpot(set) : set}};
        if (hasSpot(m)) {
            json spot = json::object();
            for (const char* k : spotKeys)
                if (const json* v = field(set, k); v && v->is_number()) spot[k] = *v;
            if (!spot.empty()) out["hud"][name] = spot;
        }
        if (int vk = config::read(e, "bind", 0)) out["keys"][name] = vk;
    }
    return out;
}

bool writeFile(const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(paths::root(), ec);
    auto temp = file();
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) return false;
    }
    if (MoveFileExW(temp.c_str(), file().c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    std::filesystem::remove(temp, ec);
    return false;
}

// the test builds kept one file per profile in profiles\; they come over once, and the files stay
void importFolder() {
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(paths::root() / L"profiles", ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        if (int(list.size()) >= mostSaved) break;
        if (!it->is_regular_file(ec) || it->path().extension() != L".json") continue;
        std::string name = tidyName(logger::narrow(it->path().stem().wstring()));
        if (name.empty() || std::ranges::any_of(list, [&](const Saved& s) { return s.name == name; })) continue;
        std::ifstream in(it->path(), std::ios::binary);
        json j = json::parse(in, nullptr, false);
        json setup = clean(fromLegacy(j));
        if (partsOf(setup)) list.push_back({name, std::move(setup)});
    }
    if (!list.empty()) {
        logger::info("profiles: {} taken over from the profiles folder", list.size());
        store();
    }
}

}

json capture(unsigned parts, bool keys) {
    json out = {{"v", 1}};
    json mods = json::object(), spots = json::object(), binds = json::object();
    for (Module* m : modules::all()) {
        if (!m->inProfiles()) continue;
        const json* entry = stored(m->name());
        json set = json::object();
        if (const json* s = entry ? field(*entry, "settings") : nullptr; s && s->is_object()) set = rounded(*s);
        bool spot = hasSpot(m);
        if (parts & partOf(m)) {
            bool on = entry ? config::read(*entry, "enabled", m->startsEnabled()) : m->startsEnabled();
            mods[m->name()] = {{"on", on}, {"set", spot ? withoutSpot(set) : set}};
            if (keys && m->bind()) binds[m->name()] = m->bind();
        }
        if (!(parts & Hud) || !spot) continue;
        json place = json::object();
        for (const char* k : spotKeys)
            if (const json* v = field(set, k); v && v->is_number()) place[k] = *v;
        if (!place.empty()) spots[m->name()] = place;
    }
    if (!mods.empty()) out["mods"] = mods;
    if (!spots.empty()) out["hud"] = spots;
    if (!binds.empty()) out["keys"] = binds;
    if (parts & Look) out["look"] = theme::lookState();
    return out;
}

json clean(const json& in) {
    json out = {{"v", 1}};
    if (!in.is_object()) return out;
    if (const json* name = field(in, "name"); name && name->is_string()) {
        std::string tidy = tidyName(name->get<std::string>());
        if (!tidy.empty()) out["name"] = tidy;
    }
    if (const json* look = field(in, "look"); look && look->is_object()) {
        json l = json::object();
        if (const json* a = field(*look, "accent"); a && a->is_string() && a->get_ref<const std::string&>().size() <= 16) l["accent"] = *a;
        for (const char* k : {"rainbow", "motion", "frost", "snap", "hints"})
            if (const json* v = field(*look, k); v && v->is_boolean()) l[k] = *v;
        for (const char* k : {"glass", "dim"})
            if (const json* v = field(*look, k); v && v->is_number()) l[k] = std::clamp(config::read(*look, k, 0), 0, 100);
        if (!l.empty()) out["look"] = l;
    }
    if (const json* mods = field(in, "mods"); mods && mods->is_object())
        for (auto& [name, e] : mods->items()) {
            Module* m = named(name);
            if (!m || !e.is_object()) continue;
            json entry = json::object();
            if (const json* on = field(e, "on"); on && on->is_boolean()) entry["on"] = *on;
            if (const json* set = field(e, "set"); set && set->is_object()) entry["set"] = hasSpot(m) ? withoutSpot(plain(*set, 1)) : plain(*set, 1);
            if (!entry.empty()) out["mods"][m->name()] = entry;
        }
    if (const json* spots = field(in, "hud"); spots && spots->is_object())
        for (auto& [name, e] : spots->items()) {
            Module* m = named(name);
            if (!m || !hasSpot(m)) continue;
            json place = json::object();
            for (const char* k : spotKeys)
                if (const json* v = field(e, k); v && v->is_number() && std::isfinite(v->get<double>())) place[k] = *v;
            if (!place.empty()) out["hud"][m->name()] = place;
        }
    if (const json* keys = field(in, "keys"); keys && keys->is_object())
        for (auto& [name, vk] : keys->items()) {
            Module* m = named(name);
            int key = vk.is_number_integer() ? vk.get<int>() : 0;
            if (m && key >= 0x08 && key < 0xFF) out["keys"][m->name()] = key;
        }
    return out;
}

unsigned partsOf(const json& setup) {
    unsigned parts = 0;
    if (const json* mods = field(setup, "mods"); mods && mods->is_object())
        for (auto& [name, e] : mods->items()) parts |= name == crosshairName ? Crosshair : Modules;
    if (const json* look = field(setup, "look"); look && look->is_object() && !look->empty()) parts |= Look;
    if (const json* spots = field(setup, "hud"); spots && spots->is_object() && !spots->empty()) parts |= Hud;
    return parts;
}

void apply(const json& setup, unsigned parts) {
    const json* mods = field(setup, "mods");
    const json* spots = field(setup, "hud");
    const json* keys = field(setup, "keys");
    std::vector<Module*> taking;
    for (Module* m : modules::all()) {
        if (!m->inProfiles()) continue;
        bool spot = hasSpot(m);
        const json* entry = parts & partOf(m) && mods ? field(*mods, m->name()) : nullptr;
        const json* place = parts & Hud && spots && spot ? field(*spots, m->name()) : nullptr;
        if (!entry && !place) continue;
        json& module = config::module(m->name());
        json& set = module["settings"];
        if (!set.is_object()) set = json::object();
        json next = set;
        std::optional<bool> on;
        if (entry) {
            taking.push_back(m);
            const json* s = field(*entry, "set");
            next = s && s->is_object() ? *s : json::object();
            // the display stays where this PC has it unless the HUD part comes along
            if (spot)
                for (const char* k : spotKeys) {
                    next.erase(k);
                    if (const json* v = field(set, k)) next[k] = *v;
                }
            if (const json* o = field(*entry, "on"); o && o->is_boolean()) on = o->get<bool>();
        }
        if (place)
            for (const char* k : spotKeys)
                if (const json* v = field(*place, k); v && v->is_number()) next[k] = *v;
        set = std::move(next);
        m->dropUndo();
        m->readSettings();
        if (on) {
            m->setEnabled(*on && m->available());
            module["enabled"] = *on;
        }
    }
    // a saved profile brings its keys; a code never has any
    if (keys && keys->is_object()) {
        for (Module* m : taking) m->setBind(0);
        for (Module* m : taking) {
            int vk = config::read(*keys, m->name().c_str(), 0);
            if (vk && freeKey(vk, taking)) m->setBind(vk);
        }
    }
    if (parts & Look)
        if (const json* look = field(setup, "look"); look && look->is_object() && !look->empty()) theme::setLook(*look);
    config::touch();
}

bool same(const json& a, const json& b, unsigned parts) { return pick(a, parts) == pick(b, parts); }

json only(const json& setup, unsigned parts) {
    json out = pick(setup, parts);
    out["v"] = 1;
    if (const json* name = field(setup, "name"); name && name->is_string()) out["name"] = *name;
    return out;
}

std::string code(const json& setup) {
    json shared = setup;
    shared.erase("keys");
    // Compact share codes: strip empty "set":{} objects (clean()/apply() treat missing "set" as empty)
    if (auto it = shared.find("mods"); it != shared.end() && it->is_object()) {
        for (auto& [name, e] : it->items()) {
            if (auto s = e.find("set"); s != e.end() && s->is_object() && s->empty()) e.erase(s);
        }
    }
    return sharecode::encode(shared.dump(-1, ' ', false, json::error_handler_t::replace));
}

Pasted read(std::string_view text) {
    auto d = sharecode::decode(text);
    if (d.status != sharecode::Read::ok) return {d.status, {}};
    // the parser keeps its own stack, but a setup is never deeper than this
    int depth = 0, deepest = 0;
    bool inString = false, escaped = false;
    for (char c : d.json) {
        if (inString) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') deepest = std::max(deepest, ++depth);
        else if (c == '}' || c == ']') depth--;
    }
    if (deepest > 6) return {sharecode::Read::broken, {}};
    json j = json::parse(d.json, nullptr, false);
    if (!j.is_object()) return {sharecode::Read::broken, {}};
    json setup = clean(d.legacy ? fromLegacy(j) : j);
    setup.erase("keys");
    return {sharecode::Read::ok, std::move(setup)};
}

Change compare(const json& setup, unsigned parts) {
    Change c;
    json now = capture(All);
    const json* mods = field(setup, "mods");
    const json* nowMods = field(now, "mods");
    for (Module* m : modules::all()) {
        if (!m->inProfiles() || !(parts & partOf(m)) || !mods || !nowMods) continue;
        const json* entry = field(*mods, m->name());
        const json* was = field(*nowMods, m->name());
        if (!entry || !was) continue;
        bool before = config::read(*was, "on", false);
        bool after = config::read(*entry, "on", before);
        const json* set = field(*entry, "set");
        json next = set && set->is_object() ? withoutSpot(*set) : json::object();
        const json* old = field(*was, "set");
        if (after && !before) c.on.push_back(m->title());
        else if (!after && before) c.off.push_back(m->title());
        else if (after && (!old || withoutSpot(*old) != next)) c.tuned.push_back(m->title());
        if (after && !before && !m->warning().empty()) c.warnings.push_back(m->title() + ": " + i18n::tr(m->warning().c_str()));
        if (!after) continue;
        std::string missing = m->name() == crosshairName ? ::Crosshair::missingPicture(next) : SoundChoice::missing(next);
        if (missing.empty()) continue;
        if (m->name() == crosshairName)
            c.warnings.push_back(i18n::fmt("The crosshair is the picture {}, which this PC doesn't have. Until it is in the crosshairs folder, the crosshair stays empty.", missing));
        else
            c.warnings.push_back(i18n::fmt("{} plays {}, which this PC doesn't have. Nothing plays for it until the file is in the sounds folder.", m->title(), missing));
    }
    if (parts & Look)
        if (const json* look = field(setup, "look"); look && look->is_object() && !look->empty()) {
            const json* nowLook = field(now, "look");
            for (auto& [k, v] : look->items())
                if (!nowLook || !field(*nowLook, k) || *field(*nowLook, k) != v) c.look = true;
        }
    if (parts & Hud)
        if (const json* spots = field(setup, "hud"); spots && spots->is_object()) {
            json nowSpots = capture(Hud).value("hud", json::object());
            for (auto& [name, place] : spots->items())
                if (!nowSpots.contains(name) || nowSpots[name] != place) c.hud = true;
        }
    return c;
}

std::optional<unsigned> accentOf(const json& setup, bool& rainbow) {
    rainbow = false;
    const json* look = field(setup, "look");
    if (!look || !look->is_object() || look->empty()) return std::nullopt;
    rainbow = config::read(*look, "rainbow", false);
    std::string name = config::read(*look, "accent", std::string("pink"));
    if (name == "own") {
        std::string hex = config::read(*look, "own", std::string());
        if (hex.size() == 7 && hex[0] == '#') {
            char* end = nullptr;
            unsigned long v = std::strtoul(hex.c_str() + 1, &end, 16);
            if (end && !*end) return scheme::tintOf({.accent = scheme::count, .own = unsigned(v)});
        }
    }
    for (const auto& a : scheme::accents) {
        std::string_view n = a.name;
        if (std::ranges::equal(n, name, [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); }))
            return a.tint;
    }
    return scheme::accents[0].tint;
}

int modulesOn(const json& setup) {
    int on = 0;
    if (const json* mods = field(setup, "mods"); mods && mods->is_object())
        for (auto& [name, e] : mods->items()) on += config::read(e, "on", false);
    return on;
}

std::vector<Saved>& saved() { return list; }
std::string& active() { return current; }
unsigned& shareParts() { return share; }

std::string tidyName(std::string_view name) {
    std::string out;
    int chars = 0;
    for (char ch : name) {
        auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F) continue;
        bool starts = (c & 0xC0) != 0x80;
        if (starts && chars == nameChars) break;
        chars += starts;
        out += ch;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    size_t lead = out.find_first_not_of(' ');
    return lead == std::string::npos ? std::string() : out.substr(lead);
}

void store() {
    json all = json::array();
    for (auto& p : list) all.push_back({{"name", p.name}, {"setup", p.setup}});
    json j = {{"active", current}, {"share", share}, {"list", all}};
    std::string text = j.dump(1, '\t', false, json::error_handler_t::replace);
    std::scoped_lock g(writeLock);
    pending = std::move(text);
    dirty = true;
}

bool canUndo() { return before.has_value(); }

void undo() {
    if (!before) return;
    auto [setup, name] = std::move(*before);
    before.reset();
    profiles::apply(setup, All);
    current = std::ranges::any_of(list, [&](const Saved& p) { return p.name == name; }) ? name : std::string();
    store();
}

void load(const json& setup, unsigned parts) {
    before = {capture(All, true), current};
    apply(setup, parts);
}

void init() {
    std::ifstream in(file(), std::ios::binary);
    if (!in) {
        importFolder();
        return;
    }
    json j = json::parse(in, nullptr, false);
    if (!j.is_object()) {
        logger::warn("profiles: profiles.json is broken, starting without profiles");
        return;
    }
    if (const json* all = field(j, "list"); all && all->is_array())
        for (const json& p : *all) {
            if (int(list.size()) >= mostSaved) break;
            std::string name = tidyName(config::read(p, "name", std::string()));
            const json* setup = field(p, "setup");
            if (name.empty() || !setup || std::ranges::any_of(list, [&](const Saved& s) { return s.name == name; })) continue;
            list.push_back({name, clean(*setup)});
        }
    current = config::read(j, "active", std::string());
    if (std::ranges::none_of(list, [&](const Saved& s) { return s.name == current; })) current.clear();
    share = config::read(j, "share", unsigned(All)) & All;
    if (!share) share = All;
    logger::info("profiles: {} saved", list.size());
}

void tick() {
    std::string text;
    {
        std::scoped_lock g(writeLock);
        if (!dirty) return;
        text = pending;
    }
    bool ok = writeFile(text);
    std::scoped_lock g(writeLock);
    if (ok && pending == text) dirty = false;
    if (!ok) {
        static bool told = false;
        if (!std::exchange(told, true)) logger::warn("profiles: profiles.json could not be written");
    }
}

}

static const i18n::Entry german[] = {
    {"The crosshair is the picture {}, which this PC doesn't have. Until it is in the crosshairs folder, the crosshair stays empty.",
     "Das Fadenkreuz ist das Bild {}, das auf diesem PC fehlt. Bis es im Fadenkreuz-Ordner liegt, bleibt das Fadenkreuz leer."},
    {"{} plays {}, which this PC doesn't have. Nothing plays for it until the file is in the sounds folder.",
     "{} spielt {}, das auf diesem PC fehlt. Bis die Datei im Ordner sounds liegt, ist dafür nichts zu hören."},
};
static const i18n::Table table(german);
