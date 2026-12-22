#include "Bind.hpp"
#include "Theme.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"

#include <imgui.h>
#include <windows.h>

#include <atomic>
#include <string>

namespace bind {

namespace {

// the picked key arrives on Facet's input thread; the menu takes it on its next frame
std::atomic<int> picked{-1};
enum class Use { toggle, hold };
struct Slot {
    Module* module = nullptr;
    Use use = Use::toggle;
    bool operator==(const Slot&) const = default;
};
Slot waiting, told;
std::string message;
int drawnFrame = -1;

void onKey(int vk) { picked = vk; }

void stop() {
    if (!waiting.module) return;
    input::stopCapture(onKey);
    picked = -1;
    waiting = {};
}

const Module* userOf(int vk, const Slot& but) {
    for (auto* m : modules::all()) {
        if (m->bind() == vk && !(but == Slot{m, Use::toggle})) return m;
        if (m->holdKey() == vk && !(but == Slot{m, Use::hold})) return m;
    }
    return nullptr;
}

// why the key can't be used here, or empty
std::string problem(const Slot& at, int vk) {
    // keyConflict refuses End for the menu key; the same reason holds here
    if (vk == VK_END) return i18n::tr("Ctrl+End unloads Facet, so End can't switch a module.");
    if (const char* conflict = theme::keyConflict(vk)) return i18n::tr(conflict);
    if (vk == input::menuKey()) return i18n::tr("This key opens the Facet menu.");
    if (const Module* other = userOf(vk, at)) return i18n::fmt("{} already uses this key.", other->title());
    return {};
}

// the row itself: its button waits for the next key; returns that key, 0 for Esc, or -1
int pickRow(const Slot& at, const char* label, const std::string& now, const char* hint) {
    drawnFrame = ImGui::GetFrameCount();
    if (waiting.module && waiting.module != at.module) stop();
    if (told.module != at.module) message.clear();
    int got = -1;
    if (waiting == at) {
        int vk = picked.exchange(-1);
        if (vk >= 0) {
            waiting = {};
            told = at;
            message = vk ? problem(at, vk) : std::string();
            if (message.empty()) got = vk;
        } else if (!input::capturingKey()) {
            // the menu key picker on the Info page or a closing menu ended the wait
            waiting = {};
        }
    }

    const bool listening = waiting == at;
    const std::string shown = listening ? i18n::tr("Press a key …") : now;
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = theme::buttonSize(shown.c_str());
    theme::rowLabel(label, box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x, p.y});
    ImGui::PushID(at.use == Use::toggle ? "bind" : "hold");
    if (theme::button(shown.c_str()) && !listening) {
        message.clear();
        picked = -1;
        waiting = at;
        input::captureKey(onKey);
    }
    ImGui::PopID();
    if (listening && hint) theme::hint(hint);
    else if (told == at && !message.empty()) theme::warning(message.c_str());
    return got;
}

std::string named(int vk) { return vk ? theme::keyName(vk) : i18n::tr("None"); }

}

void row(Module* m) {
    int vk = pickRow({m, Use::toggle}, "Toggle key", named(m->bind()),
                     "Press the key that turns this module on and off while you play. Esc removes the key.");
    if (vk >= 0) m->setBind(vk);
}

int holdRow(Module* m, const char* label) {
    int vk = pickRow({m, Use::hold}, label, named(m->holdKey()), nullptr);
    return vk > 0 ? vk : -1;
}

std::string takenBy(int vk) {
    const Module* m = userOf(vk, {});
    return m ? i18n::fmt("{} already uses this key.", m->title()) : std::string();
}

void endFrame() {
    if (waiting.module && drawnFrame != ImGui::GetFrameCount()) stop();
}

}

static const i18n::Entry german[] = {
    {"Toggle key", "Taste zum Umschalten"},
    {"None", "Keine"},
    {"Press a key …", "Taste drücken …"},
    {"Press the key that turns this module on and off while you play. Esc removes the key.",
     "Drück die Taste, die dieses Modul beim Spielen an- und ausschalten soll. Esc entfernt die Taste."},
    {"Ctrl+End unloads Facet, so End can't switch a module.", "Strg+Ende entlädt Facet, deshalb kann Ende kein Modul umschalten."},
    {"This key opens the Facet menu.", "Diese Taste öffnet das Facet-Menü."},
    {"{} already uses this key.", "{} nutzt diese Taste schon."},
};
static const i18n::Table table(german);
