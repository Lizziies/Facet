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
Module* waiting = nullptr;
Module* told = nullptr;
std::string message;
int drawnFrame = -1;

void onKey(int vk) { picked = vk; }

void stop() {
    if (!waiting) return;
    input::stopCapture(onKey);
    picked = -1;
    waiting = nullptr;
}

// why this key can't switch the module, or empty
std::string problem(const Module* m, int vk) {
    // keyConflict refuses End for the menu key; the same reason holds here
    if (vk == VK_END) return i18n::tr("Ctrl+End unloads Facet, so End can't switch a module.");
    if (const char* conflict = theme::keyConflict(vk)) return i18n::tr(conflict);
    if (vk == input::menuKey()) return i18n::tr("This key opens the Facet menu.");
    for (auto* other : modules::all())
        if (other != m && other->bind() == vk) return i18n::fmt("{} already uses this key.", other->title());
    return {};
}

void take(Module* m, int vk) {
    waiting = nullptr;
    told = m;
    message = vk ? problem(m, vk) : std::string();
    if (message.empty()) m->setBind(vk);
}

}

void row(Module* m) {
    drawnFrame = ImGui::GetFrameCount();
    if (waiting && waiting != m) stop();
    if (told != m) message.clear();
    if (waiting == m) {
        int vk = picked.exchange(-1);
        // the menu key picker on the Info page or a closing menu ended the wait
        if (vk >= 0) take(m, vk);
        else if (!input::capturingKey()) waiting = nullptr;
    }

    bool listening = waiting == m;
    std::string shown = listening ? i18n::tr("Press a key …") : m->bind() ? theme::keyName(m->bind()) : i18n::tr("None");
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = theme::buttonSize(shown.c_str());
    theme::rowLabel("Toggle key", box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x, p.y});
    ImGui::PushID("bind");
    if (theme::button(shown.c_str()) && !listening) {
        message.clear();
        picked = -1;
        waiting = m;
        input::captureKey(onKey);
    }
    ImGui::PopID();
    if (listening) theme::hint("Press the key that turns this module on and off while you play. Esc removes the key.");
    else if (!message.empty()) theme::warning(message.c_str());
}

void endFrame() {
    if (waiting && drawnFrame != ImGui::GetFrameCount()) stop();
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
