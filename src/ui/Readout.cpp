#include "Readout.hpp"
#include "Theme.hpp"

#include "Ui.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/PerThread.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>

namespace readout {

namespace {

ImFont* fontOf(const Part& p) { return p.number ? theme::mono() : theme::regular(); }

float sizeOf(const Part& p, const Metrics& m) { return p.number ? m.value : m.label; }

float widthOf(const Part& p, const Metrics& m) {
    const std::string& t = p.widest.empty() ? p.text : p.widest;
    return std::ceil(fontOf(p)->CalcTextSizeA(sizeOf(p, m), FLT_MAX, 0.f, t.c_str()).x);
}

ImU32 withAlpha(ImU32 c, float alpha) {
    unsigned a = (c >> IM_COL32_A_SHIFT) & 0xFF;
    return (c & ~IM_COL32_A_MASK) | (ImU32(float(a) * std::clamp(alpha, 0.f, 1.f) + 0.5f) << IM_COL32_A_SHIFT);
}

float share(int align) { return align == Left ? 0.f : align == Right ? 1.f : 0.5f; }

bool stacked(const Layout& l) { return l.labelAt == Above || l.labelAt == Below; }

// the room between the name on its own line and the numbers, and the height that line adds to the box
float stackGap(float k) { return std::round(3.f * k); }
float stackHeight(const Metrics& m, float k) { return std::round(m.label * 0.72f) + stackGap(k); }

// the parts of the row in drawing order, the name beside the first group when it goes before or after the numbers
struct Laid {
    std::vector<Part> parts;
    // the index of each group's first part, and one past the last
    std::vector<size_t> starts;
    std::string own;
};

const Laid& lay(const Layout& l, const std::string& name, const std::vector<Part>& parts) {
    Laid& out = perThread<Laid, struct LaidOut>();
    out.parts.clear();
    out.starts.clear();
    out.own.clear();
    size_t first = 0;
    while (first < parts.size() && (!first || !parts[first].split)) first++;
    bool side = !name.empty() && !stacked(l);
    if (side && l.labelAt == Before) out.parts.push_back({name, "", false});
    out.parts.insert(out.parts.end(), parts.begin(), parts.begin() + std::ptrdiff_t(first));
    if (side && l.labelAt == After) out.parts.push_back({name, "", false});
    out.parts.insert(out.parts.end(), parts.begin() + std::ptrdiff_t(first), parts.end());
    for (size_t i = 0; i < out.parts.size(); i++)
        if (!i || out.parts[i].split) out.starts.push_back(i);
    out.starts.push_back(out.parts.size());
    if (!side) out.own = name;
    return out;
}

float textWidth(const Part& p, const Metrics& m) {
    return std::ceil(fontOf(p)->CalcTextSizeA(sizeOf(p, m), FLT_MAX, 0.f, p.text.c_str()).x);
}

float nameWidth(const std::string& name, const Metrics& m) {
    return name.empty() ? 0.f : std::ceil(theme::regular()->CalcTextSizeA(m.label, FLT_MAX, 0.f, name.c_str()).x);
}

// a group's room from its widest texts, or what it shows now
float groupWidth(const Laid& l, size_t g, const Metrics& m, bool widest) {
    float w = 0.f;
    for (size_t i = l.starts[g]; i < l.starts[g + 1]; i++)
        w += (widest ? widthOf(l.parts[i], m) : textWidth(l.parts[i], m)) + (i > l.starts[g] ? m.gap : 0.f);
    if (!g) w = std::max(w, nameWidth(l.own, m));
    return w;
}

float contentWidth(const Laid& l, const Metrics& m) {
    float w = 0.f;
    for (size_t g = 0; g + 1 < l.starts.size(); g++) w += groupWidth(l, g, m, true) + (g ? m.gap * 3.f : 0.f);
    return w;
}

void shadowed(ImDrawList* d, ImFont* f, float size, ImVec2 pos, ImU32 c, const char* text, float k, float alpha, Style style) {
    // without a bar under it, the text keeps the game's own hard shadow so it reads over any world
    if (style == Plain) {
        float o = std::max(1.f, std::round(k));
        d->AddText(f, size, {pos.x + o, pos.y + o}, IM_COL32(0, 0, 0, int(160.f * alpha)), text);
    }
    d->AddText(f, size, pos, c, text);
}

}

void Layout::load(const nlohmann::json& settings) {
    align = std::clamp(config::read(settings, "align", int(Centre)), 0, 2);
    labelAt = std::clamp(config::read(settings, "labelAt", fallback), 0, 3);
    height = std::clamp(config::read(settings, "labelHeight", int(Middle)), 0, 2);
}

bool Layout::settings(nlohmann::json& settings, bool name, bool sideLabels) {
    float sc = ui::scale();
    bool changed = false;
    auto pick = [&](const char* label, const char* id, std::span<const char* const> labels, std::atomic<int>& v, const char* key) {
        ImVec2 row = ImGui::GetCursorScreenPos();
        theme::rowLabel(label, 18.f * sc);
        ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
        int picked = v;
        if (theme::chips(id, labels, picked)) {
            v = picked;
            settings[key] = picked;
            changed = true;
        }
        ImGui::Dummy({0.f, 4.f * sc});
    };
    pick("Text in the box", "align", aligns, align, "align");
    if (name) pick("Name", "labelAt", labelSpots, labelAt, "labelAt");
    if (sideLabels || (name && !stacked(*this))) pick("Labels beside a number", "labelHeight", heights, height, "labelHeight");
    theme::hint("Like a cell in a spreadsheet: the text sits left, in the middle or right of its box, and the box keeps "
                "its size while the numbers change.");
    return changed;
}

Metrics metrics(float k, float numMul, float textMul) {
    float value = 15.f * k * numMul, label = 11.5f * k * textMul;
    float rowH = std::max(std::round(22.f * k), std::ceil(std::max(value, label) * 1.35f));
    return {rowH, value, label, std::round(8.f * k), std::max(1.f, std::round(2.f * k)), std::round(4.f * k)};
}

std::vector<Part>& beginParts(std::initializer_list<Part> initial) {
    auto& parts = perThread<std::vector<Part>, struct RowParts>();
    parts.assign(initial);
    return parts;
}

ImVec2 rowSize(float k, const Layout& layout, const std::string& name, const std::vector<Part>& parts, float numMul,
               float textMul) {
    Metrics m = metrics(k, numMul, textMul);
    const Laid& l = lay(layout, name, parts);
    float h = m.rowH + (l.own.empty() ? 0.f : stackHeight(m, k));
    return {std::round(contentWidth(l, m) + m.padX * 2.f + m.edge), h};
}

void back(ImDrawList* d, ImVec2 a, ImVec2 b, float k, float alpha, Style style, bool right, float flash, float numMul,
          float textMul) {
    if (style == Plain) {
        if (flash > 0.f)
            d->AddRectFilled({a.x, b.y - std::max(1.f, std::round(2.f * k))}, b, theme::accent2(alpha * flash));
        return;
    }
    Metrics m = metrics(k, numMul, textMul);
    d->AddRectFilled(a, b, theme::panel(0.72f * alpha));
    ImU32 edge = flash > 0.f ? theme::accent2(alpha) : theme::accent(alpha);
    float w = m.edge + std::round(flash * 2.f * k);
    if (right) d->AddRectFilled({b.x - w, a.y}, b, edge);
    else d->AddRectFilled(a, {a.x + w, b.y}, edge);
}

void row(ImDrawList* d, ImVec2 at, float width, float k, float alpha, Style style, bool right, const Layout& layout,
         const std::string& name, const std::vector<Part>& parts, float numMul, float textMul) {
    Metrics m = metrics(k, numMul, textMul);
    const Laid& l = lay(layout, name, parts);
    float f = share(layout.align);
    // plain text sits where it would on the bar, so switching the style moves nothing
    float x0 = at.x + m.padX + (right ? 0.f : m.edge), x1 = at.x + width - m.padX - (right ? m.edge : 0.f);
    float x = std::round(x0 + std::max(0.f, x1 - x0 - contentWidth(l, m)) * f);
    bool above = !l.own.empty() && layout.labelAt == Above;
    float top = at.y + (above ? stackHeight(m, k) : 0.f);

    // labels sit on the digits by their glyphs, not their line boxes: cap top, middle or baseline on the number's
    ImFontBaked* digits = theme::mono()->GetFontBaked(m.value);
    ImFontBaked* letters = theme::regular()->GetFontBaked(m.label);
    const ImFontGlyph* zero = digits ? digits->FindGlyph('0') : nullptr;
    const ImFontGlyph* cap = letters ? letters->FindGlyph('H') : nullptr;
    float lineH = theme::mono()->CalcTextSizeA(m.value, FLT_MAX, 0.f, "0").y;
    float numY = std::round(top + (m.rowH - lineH) * 0.5f);
    float digitTop = numY + (zero ? zero->Y0 : lineH * 0.2f), digitBase = numY + (zero ? zero->Y1 : lineH * 0.8f);
    float capTop = cap ? cap->Y0 : m.label * 0.3f, capBase = cap ? cap->Y1 : m.label;

    for (size_t g = 0; g + 1 < l.starts.size(); g++) {
        if (g) x += m.gap * 3.f;
        float room = groupWidth(l, g, m, true), now = groupWidth(l, g, m, false);
        float gx = std::round(x + (room - now) * f);
        if (!g && !l.own.empty()) {
            float w = nameWidth(l.own, m);
            float y = layout.labelAt == Above ? digitTop - stackGap(k) - capBase : digitBase + stackGap(k) - capTop;
            shadowed(d, theme::regular(), m.label, {std::round(x + (room - w) * f), std::round(y)}, withAlpha(theme::muted(1.f), alpha),
                     l.own.c_str(), k, alpha, style);
            // the numbers under or over the name line up with it
            float row = 0.f;
            for (size_t i = l.starts[g]; i < l.starts[g + 1]; i++) row += textWidth(l.parts[i], m) + (i > l.starts[g] ? m.gap : 0.f);
            gx = std::round(x + (room - row) * f);
        }
        for (size_t i = l.starts[g]; i < l.starts[g + 1]; i++) {
            const Part& p = l.parts[i];
            if (i > l.starts[g]) gx += m.gap;
            ImFont* font = fontOf(p);
            float size = sizeOf(p, m);
            ImVec2 t = font->CalcTextSizeA(size, FLT_MAX, 0.f, p.text.c_str());
            float y = numY;
            if (p.mark) y = top + (m.rowH - t.y) * 0.5f;
            else if (!p.number)
                y = layout.height == Top      ? digitTop - capTop
                    : layout.height == Bottom ? digitBase - capBase
                                              : (digitTop + digitBase) * 0.5f - (capTop + capBase) * 0.5f;
            ImU32 c = withAlpha(p.color ? p.color : p.number ? theme::text(1.f) : theme::muted(1.f), alpha);
            shadowed(d, font, size, {std::round(gx), std::round(y)}, c, p.text.c_str(), k, alpha, style);
            gx += std::ceil(t.x);
        }
        x += room;
    }
}

bool onRight(ImVec2 at, ImVec2 size) { return at.x + size.x * 0.5f > ImGui::GetIO().DisplaySize.x * 0.5f; }

namespace {

std::array<float, SlotCount> slotHeights{};

}

ImVec2 corner(Slot slot) {
    float sc = ui::scale(), margin = std::floor(12.f * sc), y = margin;
    for (int i = 0; i < slot; i++)
        if (slotHeights[size_t(i)] > 0.f) y += slotHeights[size_t(i)] + std::floor(6.f * sc);
    return {margin, y};
}

void took(Slot slot, float height) { slotHeights[size_t(slot)] = height; }

}

static const i18n::Entry german[] = {
    {"Text in the box", "Text in der Box"},
    {"Name", "Name"},
    {"Labels beside a number", "Beschriftung neben einer Zahl"},
    {"Left", "Links"},
    {"Centre", "Mitte"},
    {"Right", "Rechts"},
    {"Before", "Davor"},
    {"After", "Dahinter"},
    {"Above", "Darüber"},
    {"Below", "Darunter"},
    {"Top", "Oben"},
    {"Middle", "Mitte"},
    {"Bottom", "Unten"},
    {"Like a cell in a spreadsheet: the text sits left, in the middle or right of its box, and the box keeps "
     "its size while the numbers change.",
     "Wie eine Zelle in Excel: Der Text sitzt links, mittig oder rechts in seiner Box, und die Box behält ihre Größe, "
     "während sich die Zahlen ändern."},
};
static const i18n::Table table(german);
