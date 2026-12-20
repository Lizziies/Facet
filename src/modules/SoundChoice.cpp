#include "SoundChoice.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "core/Sound.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <imgui.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {

std::atomic<uint32_t> seed{0x2545F491u};

// -1 to 1, enough to keep two pops in a row from sounding the same
float wobble() {
    uint32_t x = seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    return float(x >> 8) / float(1u << 23) - 1.f;
}

int builtinIndex(const std::string& id) {
    auto list = sound::builtins();
    for (size_t i = 0; i < list.size(); i++)
        if (id == list[i].id) return int(i);
    return -1;
}

// every picker on screen shares one listing of the folder a second and a half, made on the sound thread
std::vector<std::string> folderFiles() {
    static ULONGLONG asked = 0;
    ULONGLONG now = GetTickCount64();
    if (!asked || now - asked > 1500) {
        asked = now;
        sound::rescan();
    }
    return sound::files();
}

bool fileRow(const std::string& name, bool on) {
    float sc = ui::scale(), width = std::floor(ImGui::GetContentRegionAvail().x), height = std::round(30.f * sc);
    float r = theme::corner();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    p = {std::floor(p.x), std::floor(p.y)};
    ImVec2 q{p.x + width, p.y + height};
    ImGui::SetCursorScreenPos(p);
    ImGui::PushID(name.c_str());
    bool pressed = ImGui::InvisibleButton("file", {width, height});
    bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    d->AddRectFilled(p, q, on ? theme::accent(0.12f) : hover ? theme::raised(1.f) : theme::panel(0.f), r);
    if (on) d->AddRect(p, q, theme::accent(1.f), r, 0, 1.f);
    float fs = std::round(14.f * sc);
    const char* tag = i18n::tr(on ? "in use" : "use");
    ImVec2 ts = theme::regular()->CalcTextSizeA(fs, FLT_MAX, 0.f, tag);
    float y = std::floor(p.y + (height - fs) * 0.5f);
    // file names run up to 120 characters; a long one stops short of the tag
    d->PushClipRect(p, {std::floor(q.x - ts.x - 20.f * sc), q.y}, true);
    d->AddText(theme::regular(), fs, {std::floor(p.x + 10.f * sc), y}, theme::text(0.9f), name.c_str());
    d->PopClipRect();
    d->AddText(theme::regular(), fs, {std::floor(q.x - ts.x - 12.f * sc), y}, on ? theme::accent(1.f) : theme::muted(hover ? 1.f : 0.7f), tag);
    ImGui::Dummy({0.f, 2.f * sc});
    return pressed;
}

}

SoundChoice::SoundChoice(std::string prefix, std::string sound, int volume, int pitch, int vary)
    : prefix_(std::move(prefix)), fallback_{std::move(sound), volume, pitch, vary}, choice_(fallback_) {}

std::string SoundChoice::missing(const nlohmann::json& settings) {
    if (!settings.is_object()) return {};
    for (const auto& [k, v] : settings.items()) {
        if (!v.is_string() || (k != "sound" && !k.ends_with("Sound"))) continue;
        std::string name = v.get<std::string>();
        if (!sound::isFile(name)) continue;
        std::error_code ec;
        if (!std::filesystem::exists(sound::folder() / logger::widen(name), ec)) return name;
    }
    return {};
}

std::string SoundChoice::key(const char* name) const {
    if (prefix_.empty()) return name;
    std::string k = prefix_ + name;
    k[prefix_.size()] = char(std::toupper(static_cast<unsigned char>(k[prefix_.size()])));
    return k;
}

SoundChoice::Choice SoundChoice::get() {
    std::scoped_lock g(lock_);
    return choice_;
}

// a file that is gone keeps the setting, so it plays again once the file is back
void SoundChoice::read(const nlohmann::json& s) {
    Choice c;
    c.sound = config::read(s, key("sound").c_str(), fallback_.sound);
    if (builtinIndex(c.sound) < 0 && !sound::isFile(c.sound)) c.sound = fallback_.sound;
    c.volume = std::clamp(config::read(s, key("volume").c_str(), fallback_.volume), 0, 100);
    c.pitch = std::clamp(config::read(s, key("pitch").c_str(), fallback_.pitch), 50, 200);
    c.vary = std::clamp(config::read(s, key("vary").c_str(), fallback_.vary), 0, 25);
    std::scoped_lock g(lock_);
    choice_ = std::move(c);
}

void SoundChoice::play(float climb) {
    Choice c = get();
    float pitch = c.pitch / 100.f * climb * (1.f + c.vary / 100.f * wobble());
    sound::play(c.sound, c.volume / 100.f, pitch);
}

void SoundChoice::prepare() { sound::prepare(get().sound); }

bool SoundChoice::draw(nlohmann::json& settings) {
    static const std::vector<const char*> names = [] {
        std::vector<const char*> out;
        for (const auto& b : sound::builtins()) out.push_back(b.name);
        return out;
    }();
    static constexpr const char* folderNames[] = {"Open sounds folder"};
    Choice c = get();
    bool picked = false, tuned = false;
    ImGui::PushID(prefix_.c_str());

    theme::heading("Sound");
    int builtin = builtinIndex(c.sound);
    if (theme::chips("builtin", names, builtin)) {
        c.sound = sound::builtins()[size_t(builtin)].id;
        picked = true;
    }

    theme::heading("Your own sounds");
    auto files = folderFiles();
    if (files.empty()) theme::hint("None yet. Put .wav, .mp3 or .ogg files of up to 10 seconds into the sounds folder, and they show up here.");
    for (const auto& name : files)
        // a click on the one in use plays it again
        if (fileRow(name, c.sound == name)) {
            c.sound = name;
            picked = true;
        }
    ImGui::Dummy({0.f, 2.f * ui::scale()});
    int none = -1;
    if (theme::chips("folder", folderNames, none)) sound::openFolder();
    if (sound::isFile(c.sound)) {
        if (std::find(files.begin(), files.end(), c.sound) == files.end())
            theme::warning(i18n::fmt("{} is no longer in the sounds folder, nothing plays until it is back.", c.sound).c_str());
        else if (auto why = sound::problem(c.sound); !why.empty())
            theme::warning(i18n::fmt("{}: {}", c.sound, i18n::tr(why.c_str())).c_str());
    }

    theme::heading("Tune");
    if (theme::slider("Volume", &c.volume, 0, 100, "%d %%")) tuned = true;
    if (theme::slider("Pitch", &c.pitch, 50, 200, "%d %%")) tuned = true;
    if (theme::slider("Variation", &c.vary, 0, 25, c.vary ? "± %d %%" : i18n::tr("Off"))) tuned = true;
    float rowWidth = ImGui::GetContentRegionAvail().x;
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImVec2 box = theme::buttonSize(i18n::tr("Play"));
    theme::rowLabel("Hear it", box.y);
    ImGui::SetCursorScreenPos({at.x + rowWidth - box.x - 1.f, at.y});
    bool hear = theme::button("Play");
    ImGui::PopID();

    if (picked || tuned) {
        settings[key("sound")] = c.sound;
        settings[key("volume")] = c.volume;
        settings[key("pitch")] = c.pitch;
        settings[key("vary")] = c.vary;
        std::scoped_lock g(lock_);
        choice_ = c;
    }
    tuned_ |= tuned;
    // a moved slider plays the sound once it is let go, so it is heard as it sounds now
    if (tuned_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        tuned_ = false;
        hear = true;
    }
    if (picked || hear) play();
    return picked || tuned;
}

static const i18n::Entry german[] = {
    {"Sound", "Ton"},
    {"Pop", "Pop"},
    {"Chime", "Glöckchen"},
    {"Bell", "Glocke"},
    {"Click", "Klick"},
    {"Bass", "Bass"},
    {"Sparkle", "Funkeln"},
    {"Ding", "Ding"},
    {"Harp", "Harfe"},
    {"Bubble", "Blubb"},
    {"Boop", "Boop"},
    {"Arcade", "Arcade"},
    {"Zap", "Zap"},
    {"Shatter", "Splittern"},
    {"Thump", "Wumms"},
    {"Boom", "Bumm"},
    {"Fanfare", "Fanfare"},
    {"Whoosh", "Wusch"},
    {"Your own sounds", "Eigene Töne"},
    {"None yet. Put .wav, .mp3 or .ogg files of up to 10 seconds into the sounds folder, and they show up here.",
     "Noch keine. Lege .wav-, .mp3- oder .ogg-Dateien bis 10 Sekunden in den Ordner sounds, dann erscheinen sie hier."},
    {"in use", "aktiv"},
    {"use", "nutzen"},
    {"Open sounds folder", "Ordner sounds öffnen"},
    {"{} is no longer in the sounds folder, nothing plays until it is back.",
     "{} liegt nicht mehr im Ordner sounds, bis sie zurück ist, spielt nichts."},
    {"Tune", "Feinschliff"},
    {"Volume", "Lautstärke"},
    {"Pitch", "Tonhöhe"},
    {"Variation", "Abwechslung"},
    {"Off", "Aus"},
    {"Hear it", "Anhören"},
    {"Play", "Abspielen"},
    {"Not a WAV, OGG or MP3 file", "Keine WAV-, OGG- oder MP3-Datei"},
    {"This WAV format is not supported", "Dieses WAV-Format wird nicht unterstützt"},
    {"The OGG file could not be read", "Die OGG-Datei ließ sich nicht lesen"},
    {"The MP3 file could not be read", "Die MP3-Datei ließ sich nicht lesen"},
    {"The file is empty", "Die Datei ist leer"},
    {"Larger than 16 MB", "Größer als 16 MB"},
    {"The file is not in the sounds folder any more", "Die Datei liegt nicht mehr im Ordner sounds"},
    {"The file could not be opened", "Die Datei ließ sich nicht öffnen"},
    {"The file could not be read", "Die Datei ließ sich nicht lesen"},
    {"The file holds no sound", "In der Datei ist kein Ton"},
};
static const i18n::Table table(german);
