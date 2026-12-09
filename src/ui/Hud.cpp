#include "Hud.hpp"
#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace hud {

namespace {

// filled while the modules are built, before the overlay draws its first frame
std::vector<Pill> pills;
std::atomic<bool> open{false};
bool wasOpen = false;
int dragging = -1;
ImVec2 grab{};
float shown = 0.f;

ImVec2 keepOnScreen(ImVec2 p, ImVec2 size) {
    auto& io = ImGui::GetIO();
    return {std::floor(std::clamp(p.x, 0.f, std::max(0.f, io.DisplaySize.x - size.x))),
            std::floor(std::clamp(p.y, 0.f, std::max(0.f, io.DisplaySize.y - size.y)))};
}

bool inside(ImVec2 m, ImVec2 a, ImVec2 b) { return m.x >= a.x && m.y >= a.y && m.x <= b.x && m.y <= b.y; }

struct Box {
    ImVec2 at, size;
    float k;
};

Box boxOf(const Pill& p) {
    float k = p.scale();
    ImVec2 size = p.size(k);
    return {p.place->at(size, p.fallback(size)), size, k};
}

// the bar at the top: what to do, and the way back to the menu
bool toolbar(float alpha, ImVec2& doneA, ImVec2& doneB) {
    float sc = ui::scale();
    const char* text = i18n::tr("Drag the displays where you want them. Right-click puts one back.");
    const char* done = "Done";
    ImVec2 t = theme::regular()->CalcTextSizeA(13.5f * sc, FLT_MAX, 0.f, text);
    ImVec2 button = theme::buttonSize(i18n::tr(done));
    ImVec2 pad{16.f * sc, 10.f * sc};
    float w = std::round(pad.x + t.x + 14.f * sc + button.x + pad.x), h = std::round(button.y + pad.y * 2.f);
    ImVec2 a{std::floor((ImGui::GetIO().DisplaySize.x - w) * 0.5f), std::floor(24.f * sc)};
    ImVec2 b{a.x + w, a.y + h};
    doneA = {b.x - pad.x - button.x, a.y + pad.y};
    doneB = {doneA.x + button.x, doneA.y + button.y};
    ImGui::SetNextWindowPos(a);
    ImGui::SetNextWindowSize({w, h});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing;
    bool pressed = false;
    if (ImGui::Begin("##hud", nullptr, flags)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(a, b, theme::panel(0.96f), 10.f * sc);
        d->AddRect(a, b, theme::line(1.f), 10.f * sc, 0, 1.f);
        d->AddText(theme::regular(), 13.5f * sc, {a.x + pad.x, std::round(a.y + (h - t.y) * 0.5f)}, theme::text(0.9f), text);
        ImGui::SetCursorScreenPos(doneA);
        pressed = theme::button(done);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    return pressed;
}

}

void Place::load(const nlohmann::json& s) {
    float px = config::read(s, "hudX", -1.f), py = config::read(s, "hudY", -1.f);
    bool ok = px >= 0.f && px <= 1.f && py >= 0.f && py <= 1.f;
    x = ok ? px : -1.f;
    y = ok ? py : -1.f;
    opacity = std::clamp(config::read(s, "opacity", 1.f), 0.2f, 1.f);
}

void Place::store(nlohmann::json& s) const {
    s["hudX"] = x.load();
    s["hudY"] = y.load();
    s["opacity"] = opacity.load();
}

ImVec2 Place::at(ImVec2 size, ImVec2 fallback) const {
    if (!moved()) return keepOnScreen(fallback, size);
    auto& io = ImGui::GetIO();
    return keepOnScreen({x * io.DisplaySize.x - size.x * 0.5f, y * io.DisplaySize.y - size.y * 0.5f}, size);
}

void add(Pill pill) { pills.push_back(std::move(pill)); }

bool editing() { return open; }

void edit(bool on) { open = on; }

void frame() {
    bool now = open;
    if (now != wasOpen) {
        if (!now && dragging >= 0 && dragging < int(pills.size())) pills[size_t(dragging)].saved();
        wasOpen = now;
        dragging = -1;
    }
    if (!now) {
        shown = 0.f;
        return;
    }
    auto& io = ImGui::GetIO();
    ImVec2 screen = io.DisplaySize;
    if (screen.x <= 0.f || screen.y <= 0.f) return;
    float sc = ui::scale();
    shown = std::min(1.f, shown + io.DeltaTime / 0.15f);
    float alpha = shown * shown * (3.f - 2.f * shown);
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    ImVec2 mid{std::floor(screen.x * 0.5f), std::floor(screen.y * 0.5f)};
    d->AddRectFilled({0.f, 0.f}, screen, IM_COL32(0, 0, 0, int(60.f * alpha)));
    d->AddRectFilled({mid.x, 0.f}, {mid.x + 1.f, screen.y}, theme::line(0.8f * alpha));
    d->AddRectFilled({0.f, mid.y}, {screen.x, mid.y + 1.f}, theme::line(0.8f * alpha));

    ImVec2 doneA, doneB;
    bool closeRequested = toolbar(alpha, doneA, doneB);
    ImVec2 m = io.MousePos;
    // only the Done button blocks pill clicks so a pill placed near the top centre can never get trapped
    bool overDone = inside(m, doneA, doneB);
    float grow = 5.f * sc, snapAt = 8.f * sc;

    int hovered = -1;
    for (int i = int(pills.size()) - 1; i >= 0 && !overDone && !closeRequested; i--) {
        if (!pills[size_t(i)].usable()) continue;
        Box box = boxOf(pills[size_t(i)]);
        if (inside(m, {box.at.x - grow, box.at.y - grow}, {box.at.x + box.size.x + grow, box.at.y + box.size.y + grow})) {
            hovered = i;
            break;
        }
    }
    if (!closeRequested && dragging < 0 && hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging = hovered;
        Box box = boxOf(pills[size_t(hovered)]);
        grab = {m.x - box.at.x, m.y - box.at.y};
    }
    if (!closeRequested && dragging < 0 && hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        Pill& p = pills[size_t(hovered)];
        p.place->x = -1.f;
        p.place->y = -1.f;
        p.saved();
    }

    bool snapX = false, snapY = false;
    if (dragging >= 0) {
        Pill& p = pills[size_t(dragging)];
        Box box = boxOf(p);
        ImVec2 centre{m.x - grab.x + box.size.x * 0.5f, m.y - grab.y + box.size.y * 0.5f};
        if (std::fabs(centre.x - mid.x) < snapAt) {
            centre.x = mid.x;
            snapX = true;
        }
        if (std::fabs(centre.y - mid.y) < snapAt) {
            centre.y = mid.y;
            snapY = true;
        }
        ImVec2 at = keepOnScreen({centre.x - box.size.x * 0.5f, centre.y - box.size.y * 0.5f}, box.size);
        p.place->x = (at.x + box.size.x * 0.5f) / screen.x;
        p.place->y = (at.y + box.size.y * 0.5f) / screen.y;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || closeRequested) {
            dragging = -1;
            p.saved();
        }
    }
    if (snapX) d->AddRectFilled({mid.x, 0.f}, {mid.x + 1.f, screen.y}, theme::accent(alpha));
    if (snapY) d->AddRectFilled({0.f, mid.y}, {screen.x, mid.y + 1.f}, theme::accent(alpha));

    for (int i = 0; i < int(pills.size()); i++) {
        Pill& p = pills[size_t(i)];
        if (!p.usable()) continue;
        Box box = boxOf(p);
        bool on = p.on(), hot = i == hovered || i == dragging;
        ImVec2 a{box.at.x - grow, box.at.y - grow}, b{box.at.x + box.size.x + grow, box.at.y + box.size.y + grow};
        float h = b.y - a.y, r = h < 48.f * sc ? std::floor(h * 0.5f) : 10.f * sc + grow;
        if (hot) d->AddRectFilled(a, b, theme::accent(0.08f * alpha), r);
        d->AddRect(a, b, hot ? theme::accent((i == dragging ? 1.f : 0.75f) * alpha) : theme::line(alpha), r, 0, hot ? 1.5f * sc : 1.f);
        int from = d->VtxBuffer.Size;
        p.paint(d, box.at, box.k, alpha);
        dim(d, from, (on ? 1.f : 0.45f) * p.place->opacity);
        std::string label = on ? std::string(i18n::tr(p.name)) : i18n::fmt("{} (off)", i18n::tr(p.name));
        float size = 12.5f * sc;
        ImVec2 t = theme::regular()->CalcTextSizeA(size, FLT_MAX, 0.f, label.c_str());
        float lx = std::clamp((a.x + b.x - t.x) * 0.5f, 4.f * sc, std::max(4.f * sc, screen.x - t.x - 4.f * sc));
        float ly = a.y - t.y - 4.f * sc < 0.f ? b.y + 4.f * sc : a.y - t.y - 4.f * sc;
        d->AddText(theme::regular(), size, {std::round(lx), std::round(ly)}, hot ? theme::text(alpha) : theme::muted(alpha), label.c_str());
    }
    if (closeRequested) open = false;
}

void dim(ImDrawList* d, int from, float opacity) {
    if (opacity >= 0.999f) return;
    for (int i = from; i < d->VtxBuffer.Size; i++) {
        ImU32& c = d->VtxBuffer[i].col;
        uint32_t a = (c >> IM_COL32_A_SHIFT) & 0xFF;
        c = (c & ~IM_COL32_A_MASK) | (ImU32(float(a) * std::clamp(opacity, 0.f, 1.f) + 0.5f) << IM_COL32_A_SHIFT);
    }
}

bool settings(Place& place) {
    float sc = ui::scale();
    bool changed = false;
    int percent = int(std::round(place.opacity * 100.f));
    if (theme::slider("Opacity", &percent, 20, 100, "%d %%")) {
        place.opacity = float(percent) / 100.f;
        changed = true;
    }
    const char* move = "Move on screen";
    const char* back = "Reset";
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 mb = theme::buttonSize(i18n::tr(move)), rb = theme::buttonSize(i18n::tr(back));
    theme::rowLabel("Position", mb.y);
    float x = p.x + width - mb.x;
    if (place.moved()) {
        ImGui::SetCursorScreenPos({x - rb.x - std::round(6.f * sc), p.y});
        if (theme::button(back)) {
            place.x = -1.f;
            place.y = -1.f;
            changed = true;
        }
    }
    ImGui::SetCursorScreenPos({x, p.y});
    if (theme::button(move)) edit(true);
    return changed;
}

}

static const i18n::Entry german[] = {
    {"Drag the displays where you want them. Right-click puts one back.",
     "Zieh die Anzeigen dahin, wo du sie haben willst. Rechtsklick setzt eine zurück."},
    {"Done", "Fertig"},
    {"{} (off)", "{} (aus)"},
    {"Opacity", "Deckkraft"},
    {"Move on screen", "Verschieben"},
    {"Reset", "Zurücksetzen"},
    {"Position", "Position"},
};
static const i18n::Table table(german);
