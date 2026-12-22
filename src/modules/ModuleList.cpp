#include "ModuleList.hpp"
#include "core/Lang.hpp"
#include "ui/Hud.hpp"
#include "ui/Logo.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace {

constexpr const char* orders[] = {"Longest first", "A to Z"};

struct Metrics {
    float rowH, text, padX, bar, markH, markGap;
};

Metrics metrics(float k, float mul) {
    float text = 14.f * k * mul;
    float rowH = std::max(std::round(19.f * k), std::ceil(text * 1.35f));
    return {rowH, text, std::round(8.f * k), std::max(1.f, std::round(2.f * k)), std::round(11.f * k), std::round(7.f * k)};
}

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

ImU32 blend(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

}

ModuleList::ModuleList()
    : Module("Module List",
             "Shows which Facet modules are on, as a list in a corner of the screen with the Facet wordmark on top. A "
             "module slides in when you turn it on and out when you turn it off. Drag the list anywhere; on the right "
             "half of the screen it lines up to the right.") {
    present("Module List", "HUD", "list", "Which Facet modules are on, at a glance.");
    hud::add({this, &place_, [this](float k) { return measure(k, rows(k)); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, false, rows(k)); }});
}

void ModuleList::readSettings() {
    mark_ = setting("wordmark", true);
    helpers_ = setting("helpers", false);
    order_ = std::clamp(setting("order", 0), 0, int(std::size(orders)) - 1);
    place_.load(settings());
}

// the helpers that start on (Server Lag Fix, Settings Guard) would sit in every list, so they stay out unless asked
bool ModuleList::listed(const Module* m) const { return m != this && (helpers_ || !m->startsEnabled()); }

// every module that can show up, in the chosen order; the box keeps room for all of them, so the list grows from its
// top edge instead of moving around
std::vector<ModuleList::Row> ModuleList::rows(float k) const {
    Metrics m = metrics(k, place_.textMul());
    std::vector<Row> out;
    for (auto* mod : modules::all()) {
        if (!listed(mod) || !mod->available()) continue;
        float w = theme::regular()->CalcTextSizeA(m.text, FLT_MAX, 0.f, mod->title().c_str()).x;
        out.push_back({mod, std::round(w + m.padX * 2.f + m.bar)});
    }
    if (order_ == 0) std::stable_sort(out.begin(), out.end(), [](const Row& a, const Row& b) { return a.width > b.width; });
    else std::stable_sort(out.begin(), out.end(), [](const Row& a, const Row& b) { return a.module->title() < b.module->title(); });
    return out;
}

// The box has room for what is on (or six rows of the preview), so a client with 46 modules reserves no full column.
int ModuleList::rowsShown(const std::vector<Row>& list) {
    const auto on = std::ranges::count_if(list, [](const Row& r) { return r.module->active(); });
    return std::clamp(int(on > 0 ? on : std::min<size_t>(list.size(), 6)), 1, 14);
}

ImVec2 ModuleList::measure(float k, const std::vector<Row>& list) const {
    Metrics m = metrics(k, place_.textMul());
    float w = mark_ ? std::round(logo::width(m.markH)) : 0.f;
    for (auto& r : list) w = std::max(w, r.width);
    float header = mark_ ? m.markH + m.markGap : 0.f;
    return {w, std::round(header + m.rowH * float(rowsShown(list)))};
}

ImVec2 ModuleList::spot(ImVec2 size) const {
    float margin = std::round(12.f * ui::scale());
    return {std::floor(ImGui::GetIO().DisplaySize.x - size.x - margin), margin};
}

void ModuleList::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool live, const std::vector<Row>& list) {
    Metrics m = metrics(k, place_.textMul());
    ImVec2 box = measure(k, list);
    auto& io = ImGui::GetIO();
    bool right = at.x + box.x * 0.5f > io.DisplaySize.x * 0.5f;
    bool up = at.y + box.y * 0.5f > io.DisplaySize.y * 0.5f;
    float edge = right ? at.x + box.x : at.x;

    float y = up ? at.y + box.y : at.y;
    if (mark_) {
        float w = logo::width(m.markH);
        float x = std::round(right ? edge - w : edge);
        float my = up ? y - m.markH : y;
        logo::draw(d, {x, std::round(my)}, m.markH, alpha, true);
        y += up ? -(m.markH + m.markGap) : m.markH + m.markGap;
    }

    auto& all = modules::all();
    const int room = rowsShown(list);
    const bool anyOn = std::ranges::any_of(list, [](const Row& r) { return r.module->active(); });
    int lit = 0;
    for (auto& r : list) {
        if (!live && lit >= room) break;
        if (!live && anyOn && !r.module->active()) continue;
        size_t index = size_t(std::find(all.begin(), all.end(), r.module) - all.begin());
        float t = live ? (index < shown_.size() ? shown_[index] : 0.f) : 1.f;
        if (t <= 0.f) continue;
        float e = t * t * (3.f - 2.f * t), a = alpha * e;
        float slide = std::round((1.f - e) * r.width * 0.6f);
        float x0 = right ? edge - r.width + slide : edge - slide, x1 = x0 + r.width;
        float top = std::round(up ? y - m.rowH : y);
        ImU32 accent = blend(theme::accent(a), theme::accent2(a), std::min(1.f, float(lit) / 6.f));
        d->AddRectFilled({x0, top}, {x1, top + m.rowH}, theme::panel(0.72f * a));
        if (right) d->AddRectFilled({x1 - m.bar, top}, {x1, top + m.rowH}, accent);
        else d->AddRectFilled({x0, top}, {x0 + m.bar, top + m.rowH}, accent);
        ImVec2 tt = theme::regular()->CalcTextSizeA(m.text, FLT_MAX, 0.f, r.module->title().c_str());
        float tx = right ? x1 - m.bar - m.padX - tt.x : x0 + m.bar + m.padX;
        d->AddText(theme::regular(), m.text, {std::round(tx), std::round(top + (m.rowH - tt.y) * 0.5f)}, theme::text(a), r.module->title().c_str());
        y += (up ? -m.rowH : m.rowH) * e;
        lit++;
    }
}

void ModuleList::onFrame(ImDrawList* draw) {
    if (!place_.visible()) return;
    auto& all = modules::all();
    shown_.resize(all.size(), 0.f);
    float step = ImGui::GetIO().DeltaTime / 0.16f;
    for (size_t i = 0; i < all.size(); i++) {
        bool on = all[i]->active() && listed(all[i]);
        shown_[i] = approach(shown_[i], on ? 1.f : 0.f, step);
    }
    float k = place_.scale();
    // the rows measure every title, so they are worked out once a frame
    const auto list = rows(k);
    ImVec2 size = measure(k, list);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, true, list);
    hud::dim(draw, from, place_.opacity);
}

void ModuleList::drawSettings() {
    hud::settings(place_);
    theme::heading("Order");
    int order = order_;
    if (theme::chips("order", orders, order)) {
        order_ = order;
        settings()["order"] = order;
        saved();
    }
    theme::heading("Look");
    bool mark = mark_;
    if (theme::toggleRow("Facet wordmark on top", mark)) {
        mark_ = !mark;
        settings()["wordmark"] = !mark;
        saved();
    }
    bool helpers = helpers_;
    if (theme::toggleRow("Also list Server Lag Fix and Settings Guard", helpers)) {
        helpers_ = !helpers;
        settings()["helpers"] = !helpers;
        saved();
    }
    theme::hint("Both are on from the start and work in the background, so the list leaves them out unless you want them.");
}

static const i18n::Entry german[] = {
    {"Which Facet modules are on, at a glance.", "Welche Facet-Module an sind, auf einen Blick."},
    {"Shows which Facet modules are on, as a list in a corner of the screen with the Facet wordmark on top. A "
     "module slides in when you turn it on and out when you turn it off. Drag the list anywhere; on the right "
     "half of the screen it lines up to the right.",
     "Zeigt als Liste in einer Bildschirmecke, welche Facet-Module an sind, mit dem Facet-Schriftzug oben. Ein Modul "
     "gleitet hinein, wenn du es anschaltest, und wieder hinaus, wenn du es ausschaltest. Du kannst die Liste überall "
     "hinziehen; auf der rechten Bildschirmhälfte richtet sie sich nach rechts aus."},
    {"Order", "Reihenfolge"},
    {"Look", "Aussehen"},
    {"Longest first", "Längste zuerst"},
    {"A to Z", "A bis Z"},
    {"Facet wordmark on top", "Facet-Schriftzug oben"},
    {"Also list Server Lag Fix and Settings Guard", "Auch Server Lag Fix und Settings Guard zeigen"},
    {"Both are on from the start and work in the background, so the list leaves them out unless you want them.",
     "Beide sind von Anfang an an und arbeiten im Hintergrund, deshalb lässt die Liste sie weg, außer du willst sie sehen."},
};
static const i18n::Table table(german);
