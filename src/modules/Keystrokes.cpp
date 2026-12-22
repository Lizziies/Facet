#include "Keystrokes.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>

namespace {
constexpr const char* ksStyles[] = {"Facet glass", "Minimal"};

ImU32 blendCol(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}
}

Keystrokes::Keystrokes()
    : Module("Keystrokes",
             "Shows your WASD keys, jump bar and left/right mouse buttons with live CPS on screen. "
             "Reads the live input stream directly without polling the kernel, adding zero input latency.") {
    present("Keystrokes", "HUD", "keys", "WASD, mouse buttons, jump bar and live CPS.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
}

void Keystrokes::readSettings() {
    keyFade_ = std::clamp(setting("keyFadeMs", 160), 40, 1000);
    clickFade_ = std::clamp(setting("clickFadeMs", 300), 40, 1000);
    mouse_ = setting("mouse", true);
    cps_ = setting("cps", true);
    space_ = setting("space", true);
    style_ = std::clamp(setting("style", 0), 0, int(std::size(ksStyles)) - 1);
    place_.load(settings());
}

void Keystrokes::onEnable() {
    input::countClicks(true);
    lastPress_ = {input::clicksSoFar(0), input::clicksSoFar(1)};
}

void Keystrokes::onDisable() {
    input::countClicks(false);
    lit_.fill(0.f);
}

ImVec2 Keystrokes::measure(float k) const {
    float s = std::max(place_.textMul(), place_.numberMul());
    float key = std::round(36.f * k * s), gap = std::round(4.f * k * s);
    float w = key * 3.f + gap * 2.f;
    float h = key * 2.f + gap;
    if (mouse_) h += gap + std::round(30.f * k * s);
    if (space_) h += gap + std::round(20.f * k * s);
    return {w, h};
}

ImVec2 Keystrokes::spot(ImVec2) const {
    float sc = ui::scale();
    return {std::round(12.f * sc), std::round(118.f * sc)};
}

void Keystrokes::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) {
    float s = std::max(place_.textMul(), place_.numberMul());
    float key = std::round(36.f * k * s), gap = std::round(4.f * k * s);
    float w = key * 3.f + gap * 2.f;
    bool minimal = style_.load() == 1;
    auto drawKey = [&](ImVec2 a, ImVec2 b, const char* top, const char* sub, float f) {
        ImU32 bg = minimal ? blendCol(IM_COL32(0, 0, 0, int(65 * alpha)), theme::accent(0.55f * alpha), f)
                           : blendCol(theme::panel(0.76f * alpha), theme::accent(0.85f * alpha), f);
        d->AddRectFilled(a, b, bg);
        if (!minimal) {
            d->AddRect(a, b, f > 0.2f ? theme::accent(alpha) : theme::line(0.9f * alpha));
            if (f > 0.05f) d->AddRectFilled({a.x, b.y - std::max(1.f, std::round(2.f * k))}, b, theme::accent2(alpha * f));
        }
        ImU32 ink = f > 0.55f && !minimal ? IM_COL32(20, 14, 18, int(255 * alpha)) : theme::text(alpha);
        float ts = (sub && *sub ? 12.f : 14.f) * place_.textFactor();
        ImVec2 sz = theme::bold()->CalcTextSizeA(ts, FLT_MAX, 0.f, top);
        if (sub && *sub) {
            float ss = 10.f * place_.numberFactor();
            ImVec2 ssz = theme::mono()->CalcTextSizeA(ss, FLT_MAX, 0.f, sub);
            float totalH = sz.y + ssz.y + std::round(1.f * k);
            float y0 = std::round(a.y + (b.y - a.y - totalH) * 0.5f);
            d->AddText(theme::bold(), ts, {std::round(a.x + (b.x - a.x - sz.x) * 0.5f), y0}, ink, top);
            d->AddText(theme::mono(), ss, {std::round(a.x + (b.x - a.x - ssz.x) * 0.5f), y0 + sz.y + std::round(1.f * k)},
                       f > 0.55f && !minimal ? ink : theme::muted(alpha), sub);
        } else {
            d->AddText(theme::bold(), ts,
                       {std::round(a.x + (b.x - a.x - sz.x) * 0.5f), std::round(a.y + (b.y - a.y - sz.y) * 0.5f)}, ink, top);
        }
    };

    float v[7];
    if (sample) {
        v[0] = 0.85f; v[1] = 0.f; v[2] = 0.f; v[3] = 0.f; v[4] = 0.6f; v[5] = 0.f; v[6] = 0.f;
    } else {
        for (int i = 0; i < 7; i++) v[i] = lit_[size_t(i)];
    }

    float y = at.y;
    drawKey({at.x + key + gap, y}, {at.x + key * 2.f + gap, y + key}, "W", nullptr, v[0]);
    y += key + gap;
    drawKey({at.x, y}, {at.x + key, y + key}, "A", nullptr, v[1]);
    drawKey({at.x + key + gap, y}, {at.x + key * 2.f + gap, y + key}, "S", nullptr, v[2]);
    drawKey({at.x + (key + gap) * 2.f, y}, {at.x + w, y + key}, "D", nullptr, v[3]);
    y += key + gap;

    if (mouse_) {
        float mh = std::round(30.f * k * s);
        float mw = std::floor((w - gap) * 0.5f);
        std::string lc = cps_ ? std::to_string(sample ? 14 : input::clicksPerSecond(0)) + " CPS" : "";
        std::string rc = cps_ ? std::to_string(sample ? 11 : input::clicksPerSecond(1)) + " CPS" : "";
        drawKey({at.x, y}, {at.x + mw, y + mh}, "LMB", lc.c_str(), v[4]);
        drawKey({at.x + w - mw, y}, {at.x + w, y + mh}, "RMB", rc.c_str(), v[5]);
        y += mh + gap;
    }
    if (space_) {
        float sh = std::round(20.f * k * s);
        ImVec2 sa{at.x, y}, sb{at.x + w, y + sh};
        drawKey(sa, sb, "", nullptr, v[6]);
        float bw = std::round(w * 0.42f), bh = std::max(2.f, std::round(2.f * k));
        ImVec2 ba{std::round(sa.x + (w - bw) * 0.5f), std::round(sa.y + (sh - bh) * 0.5f)};
        ImU32 lineCol = v[6] > 0.55f && !minimal ? IM_COL32(20, 14, 18, int(255 * alpha)) : theme::text(alpha);
        d->AddRectFilled(ba, {ba.x + bw, ba.y + bh}, lineCol);
    }
}

void Keystrokes::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        lit_.fill(0.f);
        return;
    }
    bool playing = input::gameMouse() && !ui::capturing();
    bool down[7] = {
        playing && input::liveKey('W'),
        playing && input::liveKey('A'),
        playing && input::liveKey('S'),
        playing && input::liveKey('D'),
        playing && input::liveMouse(0),
        playing && input::liveMouse(1),
        playing && input::liveKey(VK_SPACE),
    };
    for (int b = 0; b < 2; ++b) {
        auto n = input::clicksSoFar(b);
        if (playing && n != lastPress_[b]) down[4 + b] = true;
        lastPress_[b] = n;
    }
    float ms = ImGui::GetIO().DeltaTime * 1000.f;
    for (int i = 0; i < 7; i++) {
        float& f = lit_[size_t(i)];
        int duration = (i == 4 || i == 5) ? clickFade_.load() : keyFade_.load();
        f = down[i] ? 1.f : std::max(0.f, f - ms / float(duration));
    }
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void Keystrokes::drawSettings() {
    hud::settings(place_);
    theme::heading("Look");
    int st = style_;
    if (theme::chips("ksStyle", ksStyles, st)) {
        style_ = st;
        settings()["style"] = st;
        saved();
    }
    auto flag = [&](const char* label, std::atomic<bool>& v, const char* key) {
        bool on = v;
        if (!theme::toggleRow(label, on)) return;
        v = !on;
        settings()[key] = !on;
        saved();
    };
    flag("Show mouse buttons (LMB / RMB)", mouse_, "mouse");
    if (mouse_) flag("Show live CPS on mouse buttons", cps_, "cps");
    flag("Show space bar", space_, "space");
    int keyMs = keyFade_, mouseMs = clickFade_;
    if (theme::slider("Key fade", &keyMs, 40, 1000, "%d ms")) {
        keyFade_ = keyMs;
        settings()["keyFadeMs"] = keyMs;
        saved();
    }
    if (mouse_ && theme::slider("Mouse button fade", &mouseMs, 40, 1000, "%d ms")) {
        clickFade_ = mouseMs;
        settings()["clickFadeMs"] = mouseMs;
        saved();
    }
}

static const i18n::Entry german[] = {
    {"Key fade", "Nachleuchten der Tasten"},
    {"Mouse button fade", "Nachleuchten der Maustasten"},
    {"WASD, mouse buttons, jump bar and live CPS.", "WASD, Maustasten, Leertaste und Live-CPS."},
    {"Shows your WASD keys, jump bar and left/right mouse buttons with live CPS on screen. "
     "Reads the live input stream directly without polling the kernel, adding zero input latency.",
     "Zeigt WASD, Leertaste sowie Links- und Rechtsklick samt Live-CPS an. "
     "Liest den Eingabestrom direkt ohne extra Systemaufrufe und ohne Input-Lag."},
    {"Facet glass", "Facet-Glas"},
    {"Minimal", "Minimal"},
    {"Show mouse buttons (LMB / RMB)", "Maustasten (LMB / RMB) zeigen"},
    {"Show live CPS on mouse buttons", "Live-CPS auf Maustasten zeigen"},
    {"Show space bar", "Leertaste zeigen"},
};
static const i18n::Table table(german);
