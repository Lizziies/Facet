#include "TotemPop.hpp"
#include "ItemGlow.hpp"
#include "ItemIcons.hpp"
#include "PopMath.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <iterator>

namespace {

constexpr float ticks = 40.f;
constexpr float pi = 3.14159265f;

// The totem pop (Java's item activation, ported): rcx renderer, rdx ScreenContext, r9 the ItemStack, then on the
// stack the orthographic rect it builds its projection from (arg 8, four floats: left, right, bottom, top), the
// ticks left of 40 (arg 12) and a bool (arg 13) that picks which of the renderer's two item renderers draws it; a
// stray value there draws the totem soft. The elapsed time is (40 - ticks + partial) / 40, with the partial tick
// read from the context (1.26.65: +0x53C0000, partial at ctx + 0x120 + 4 * min(byte ctx[0x74], 3)). Every slot
// is passed on whole, and one more than the function reads.
using PopFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                            uintptr_t, uintptr_t, uintptr_t, uintptr_t);
PopFn original = nullptr;
bool installed = false;
TotemPop* self = nullptr;

uintptr_t partialAt(uintptr_t ctx) {
    int indexAt = sigs::offset("pop.partialIndex"), partialAt = sigs::offset("pop.partial");
    uint8_t index = 0;
    if (indexAt < 0 || partialAt < 0 || !mem::read(ctx + indexAt, index)) return 0;
    return ctx + partialAt + 4 * (index < 4 ? index : 0);
}

bool finite(const float* v, int n) {
    return std::all_of(v, v + n, [](float f) { return std::isfinite(f); });
}

uintptr_t render(uintptr_t a1, uintptr_t ctx, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t rect,
                 uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t left, uintptr_t a13, uintptr_t a14) {
    hook::Active active;
    if (!self || !self->enabled()) return original(a1, ctx, a3, a4, a5, a6, a7, rect, a9, a10, a11, left, a13, a14);
    TotemPop::Style st = self->style();
    if (st.hide) return 0;
    if (st.vanilla()) return original(a1, ctx, a3, a4, a5, a6, a7, rect, a9, a10, a11, left, a13, a14);

    bool skip = false, swapped = false;
    // the rect may carry more than the four sides (near and far, maybe more); the copy keeps a generous run of
    // whatever follows them, so the original never reads this frame's stack where it expected the game's values
    float shaped[16]{}, saved = 0.f;
    uintptr_t partial = 0, newLeft = left, useRect = rect;
    guard::call("totem pop", [&] {
        int remaining = int(uint32_t(left));
        if (remaining <= 0) return;
        if (std::fabs(st.duration - 1.f) >= 0.001f) {
            partial = partialAt(ctx);
            // the partial tick is a fraction; anything else means the offsets are off and nothing is changed
            if (!partial || !mem::read(partial, saved) || !(saved >= 0.f && saved <= 1.f)) return;
            float elapsed = pop::remap(ticks - float(remaining) + saved, st.duration);
            if (elapsed >= ticks) {
                skip = true;
                return;
            }
            float whole = std::floor(elapsed);
            if (mem::write(partial, elapsed - whole)) {
                swapped = true;
                newLeft = uintptr_t(uint32_t(int(ticks - whole)));
            }
        }
        float in[16]{};
        if (!mem::readBytes(rect, in, sizeof(in))) {
            if (!mem::readBytes(rect, in, 4 * sizeof(float))) return;
        }
        std::copy(std::begin(in), std::end(in), std::begin(shaped));
        pop::reshape(in, shaped, st.scale, st.x, st.y);
        if (finite(in, 4) && finite(shaped, 4)) useRect = reinterpret_cast<uintptr_t>(shaped);
    });
    if (skip) return 0;
    uintptr_t r = original(a1, ctx, a3, a4, a5, a6, a7, useRect, a9, a10, a11, newLeft, a13, a14);
    if (swapped) guard::call("totem pop restore", [&] { mem::write(partial, saved); });
    return r;
}


}

TotemPop::TotemPop()
    : Module("Totem Pop",
             "The pop when your totem goes off: smaller, shorter, moved aside or gone, so it doesn't cover the fight. "
             "Changes apply right away.") {
    present("Pop Animation", "Totem", "pop", "A smaller, shorter or hidden totem pop.");
    self = this;
    load();
    uintptr_t fn = sigs::address("ItemActivation::render");
    if (!fn) {
        logger::warn("totem pop: signature not found, the module stays grey");
        return;
    }
    installed = hook::install("ItemActivation::render", reinterpret_cast<void*>(fn), render, &original);
    if (installed) logger::info("totem pop hook installed");
}

bool TotemPop::available() const { return installed; }

bool TotemPop::Style::vanilla() const {
    auto same = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    return same(scale, 1.f) && same(duration, 1.f) && same(x, 0.f) && same(y, 0.f);
}

TotemPop::Style TotemPop::style() {
    std::scoped_lock g(lock_);
    return style_;
}

void TotemPop::load() {
    auto& s = settings();
    std::scoped_lock g(lock_);
    style_.hide = config::read(s, "hide", false);
    style_.scale = std::clamp(config::read(s, "scale", 1.f), 0.1f, 1.5f);
    style_.duration = std::clamp(config::read(s, "duration", 1.f), 0.2f, 1.f);
    style_.x = std::clamp(config::read(s, "x", 0.f), -1.f, 1.f);
    style_.y = std::clamp(config::read(s, "y", 0.f), -1.f, 1.f);
}

void TotemPop::store(const Style& st) {
    {
        std::scoped_lock g(lock_);
        style_ = st;
    }
    auto& s = settings();
    s["hide"] = st.hide;
    s["scale"] = st.scale;
    s["duration"] = st.duration;
    s["x"] = st.x;
    s["y"] = st.y;
    saved();
}

void TotemPop::preview(const Style& st) {
    float sc = ui::scale();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x, height = std::round(width * 0.42f);
    ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + width, a.y + height};
    ImGui::InvisibleButton("preview", {width, height});
    if (ImGui::IsItemClicked()) previewStart_ = ImGui::GetTime();
    d->AddRectFilled(a, b, theme::raised(1.f), 10.f * sc);
    d->AddRect(a, b, theme::line(1.f), 10.f * sc, 0, 1.f);
    ImVec2 mid{a.x + width * 0.5f, a.y + height * 0.5f};
    ImTextureID totem = icons::texture(ItemGlow::Totem);

    float scaled = float(ImGui::GetTime() - previewStart_) * 20.f / st.duration;
    if (st.hide || scaled >= ticks) {
        const char* label = i18n::tr(st.hide ? "Hidden" : "Click to preview");
        ImVec2 t = theme::regular()->CalcTextSizeA(13.f * sc, FLT_MAX, 0.f, label);
        d->AddText(theme::regular(), 13.f * sc, {a.x + (width - t.x) * 0.5f, b.y - t.y - 8.f * sc}, theme::muted(1.f), label);
        float side = std::round(height * 0.42f);
        if (totem && !st.hide) theme::pixelImage(d, totem, {mid.x - side * 0.5f, mid.y - side * 0.6f}, {mid.x + side * 0.5f, mid.y + side * 0.4f}, 0.9f);
        return;
    }
    float size = pop::curve(scaled / ticks);
    float spin = std::cos(720.f * std::fabs(std::sin(size * pi)) * pi / 180.f);
    float h = height * 0.85f * size * st.scale;
    float w = h * (totem ? 1.f : 0.62f) * std::max(0.08f, std::fabs(spin));
    ImVec2 c{a.x + width * 0.5f * (1.f + st.x), a.y + height * 0.5f * (1.f - st.y)};
    d->PushClipRect(a, b, true);
    ImVec2 p0{c.x - w * 0.5f, c.y - h * 0.5f}, p1{c.x + w * 0.5f, c.y + h * 0.5f};
    if (totem) {
        theme::pixelImage(d, totem, p0, p1);
        d->PopClipRect();
        return;
    }
    d->AddRectFilled(p0, p1, theme::amber(0.95f), w * 0.18f);
    d->AddRectFilled({p0.x + w * 0.2f, p0.y + h * 0.22f}, {p1.x - w * 0.2f, p0.y + h * 0.36f}, IM_COL32(40, 120, 60, 230), 2.f * sc);
    d->AddRectFilled({p0.x + w * 0.3f, p0.y + h * 0.5f}, {p1.x - w * 0.3f, p1.y - h * 0.12f}, IM_COL32(170, 110, 30, 230), 2.f * sc);
    d->PopClipRect();
}

void TotemPop::drawSettings() {
    float sc = ui::scale();
    Style st = style();
    bool changed = false;
    if (theme::toggleRow("Hide completely", st.hide)) {
        st.hide = !st.hide;
        changed = true;
    }
    if (!st.hide) {
        float seconds = st.duration * 2.f;
        changed |= theme::sliderf("Size", &st.scale, 0.1f, 1.5f, 0.01f, 1.f, "%.2fx");
        if (theme::sliderf("Duration", &seconds, 0.4f, 2.f, 0.05f, 2.f, "%.2f s")) {
            st.duration = seconds / 2.f;
            changed = true;
        }
        changed |= theme::sliderf("Left / Right", &st.x, -1.f, 1.f, 0.01f, 0.f, "%+.2f");
        changed |= theme::sliderf("Down / Up", &st.y, -1.f, 1.f, 0.01f, 0.f, "%+.2f");
    }
    ImGui::Dummy({0.f, 6.f * sc});
    preview(st);
    theme::hint("Double-click a slider to reset it; click the preview to play the pop.");
    if (!changed) return;
    store(st);
    previewStart_ = ImGui::GetTime();
}

static const i18n::Entry german[] = {
    {"A smaller, shorter or hidden totem pop.", "Ein kleinerer, kürzerer oder versteckter Totem-Pop."},
    {"The pop when your totem goes off: smaller, shorter, moved aside or gone, so it doesn't cover the fight. Changes apply right away.",
     "Der Pop, wenn dein Totem auslöst: kleiner, kürzer, zur Seite geschoben oder ganz weg, damit er den Kampf nicht verdeckt. "
     "Änderungen wirken sofort."},
    {"Hide completely", "Ganz ausblenden"},
    {"Size", "Größe"},
    {"Duration", "Dauer"},
    {"Left / Right", "Links / Rechts"},
    {"Down / Up", "Runter / Hoch"},
    {"Hidden", "Ausgeblendet"},
    {"Click to preview", "Klicken für Vorschau"},
    {"Double-click a slider to reset it; click the preview to play the pop.",
     "Doppelklick auf einen Regler setzt ihn zurück, ein Klick auf die Vorschau spielt den Pop ab."},
};
static const i18n::Table table(german);
