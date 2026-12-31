#include "TotemPop.hpp"
#include "Scene.hpp"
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
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <iterator>

namespace {

constexpr float ticks = 40.f;
constexpr float pi = 3.14159265f;

// The totem pop (Java's item activation, ported): rcx renderer, rdx ScreenContext, r9 the ItemStack, then on the
// stack the orthographic rect it builds its projection from (four floats: left, right, bottom, top), the ticks left
// of 40 and a bool that picks which of the renderer's two item renderers draws it; a stray value there draws the
// totem soft. 1.26.65 (+0x53C0000) takes 13 arguments with the rect as arg 8 and the ticks as arg 12; 1.26.70
// (+0x5D55950) dropped one pointer before them, so they are arg 7 and arg 11 (`pop.rectArg`, `pop.ticksArg`). The
// elapsed time is (40 - ticks + partial) / 40, with the partial tick read from the context (partial at
// ctx + 0x120 + 4 * min(byte ctx[0x74], 3)). Every slot is passed on whole, and at least one more than the function
// reads.
using PopFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                            uintptr_t, uintptr_t, uintptr_t, uintptr_t);
PopFn original = nullptr;
bool installed = false;
std::atomic<TotemPop*> self{nullptr};
int rectIndex = 7;
int ticksIndex = 11;
std::array<std::atomic<void (*)()>, 4> popListeners{};
// the ticks left in the last call; a pop starts when they go up, at the first call of its animation
std::atomic<int> lastLeft{0};

uintptr_t partialAt(uintptr_t ctx) {
    int indexAt = sigs::cachedOffset<struct PopPartialIdx>("pop.partialIndex"), partialAt = sigs::cachedOffset<struct PopPartialOff>("pop.partial");
    uint8_t index = 0;
    if (indexAt < 0 || partialAt < 0 || !mem::read(ctx + indexAt, index)) return 0;
    return ctx + partialAt + 4 * (index < 4 ? index : 0);
}

bool finite(const float* v, int n) {
    return std::all_of(v, v + n, [](float f) { return std::isfinite(f); });
}

uintptr_t call(const uintptr_t (&a)[14]) {
    return original(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]);
}

int argIndex(const char* name, int fallback) {
    int n = sigs::offset(name, fallback);
    return n >= 5 && n <= 13 ? n - 1 : fallback - 1;
}

void noticePop(uintptr_t ticksArg) {
    int left = int(uint32_t(ticksArg));
    if (left <= lastLeft.exchange(left, std::memory_order_relaxed)) return;
    guard::call("totem pop listeners", [] {
        for (auto& l : popListeners)
            if (auto fn = l.load(std::memory_order_acquire)) fn();
    });
}

uintptr_t render(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t a8,
                 uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t a12, uintptr_t a13, uintptr_t a14) {
    hook::Active active;
    uintptr_t a[14]{a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14};
    noticePop(a[ticksIndex]);
    TotemPop* cur = self.load(std::memory_order_acquire);
    if (!cur || !cur->enabled()) return call(a);
    TotemPop::Style st = cur->style();
    static std::atomic<bool> told{false};
    if (st.hide) {
        logger::once(told, "pop animation: first pop hidden");
        return 0;
    }
    if (st.vanilla()) return call(a);

    int rectAt = rectIndex, ticksAt = ticksIndex;
    uintptr_t ctx = a2, rect = a[rectAt], left = a[ticksAt];
    bool skip = false, swapped = false;
    // the rect may carry more than the four sides (near and far, maybe more); the copy keeps a generous run of
    // whatever follows them, so the original never reads this frame's stack where it expected the game's values
    float shaped[16]{}, saved = 0.f;
    uintptr_t partial = 0;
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
            if (mem::writeLive(partial, elapsed - whole)) {
                swapped = true;
                a[ticksAt] = uintptr_t(uint32_t(int(ticks - whole)));
            }
        }
        float in[16]{};
        if (!mem::readBytes(rect, in, sizeof(in))) {
            if (!mem::readBytes(rect, in, 4 * sizeof(float))) return;
        }
        std::copy(std::begin(in), std::end(in), std::begin(shaped));
        pop::reshape(in, shaped, st.scale, st.x, st.y);
        if (!finite(in, 4) || !finite(shaped, 4)) return;
        a[rectAt] = reinterpret_cast<uintptr_t>(shaped);
        logger::once(told, "pop animation: first pop changed");
    });
    if (skip) return 0;
    uintptr_t r = call(a);
    if (swapped) guard::call("totem pop restore", [&] { mem::writeLive(partial, saved); });
    return r;
}


}

TotemPop::TotemPop()
    : Module("Totem Pop",
             "The pop when your totem goes off: smaller, shorter, moved aside or gone, so it doesn't cover the fight.") {
    present("Pop Animation", "Totem", "pop", "A smaller or shorter totem pop.");
    self.store(this, std::memory_order_release);
    uintptr_t fn = sigs::address("ItemActivation::render");
    if (!fn) {
        logger::warn("totem pop: signature not found, the module stays grey");
        return;
    }
    rectIndex = argIndex("pop.rectArg", 8);
    ticksIndex = argIndex("pop.ticksArg", 12);
    installed = hook::install("ItemActivation::render", reinterpret_cast<void*>(fn), render, &original);
    if (installed) logger::info("totem pop hook installed");
}

TotemPop::~TotemPop() {
    TotemPop* expected = this;
    self.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

bool TotemPop::available() const { return installed; }

namespace totempop {

bool hooked() { return installed; }

void onPop(void (*listener)()) {
    for (auto& l : popListeners) {
        void (*none)() = nullptr;
        if (l.compare_exchange_strong(none, listener)) return;
    }
}

}

bool TotemPop::Style::same(const Style& o) const {
    auto close = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    return hide == o.hide && (hide || (close(scale, o.scale) && close(duration, o.duration) && close(x, o.x) && close(y, o.y)));
}

bool TotemPop::Style::vanilla() const { return same({}); }

TotemPop::Style TotemPop::style() {
    std::scoped_lock g(lock_);
    return style_;
}

void TotemPop::readSettings() {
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

void TotemPop::play(const Style& st) {
    // while a slider is held the pop plays over and over, so every change shows at once
    bool dragging = ImGui::IsAnyItemActive();
    const auto [d, a, b, sc, seen, held, clicked] = scene::canvas(0.36f);
    const float width = b.x - a.x, height = b.y - a.y;
    if (clicked) previewStart_ = ImGui::GetTime();
    if (!seen) return;
    scene::land(d, a, b);
    ImTextureID totem = icons::texture(ItemGlow::Totem);

    float scaled = float(ImGui::GetTime() - previewStart_) * 20.f / st.duration;
    if (dragging && !st.hide && scaled >= ticks) {
        previewStart_ = ImGui::GetTime();
        scaled = 0.f;
    }
    bool resting = st.hide || scaled >= ticks;
    if (resting) {
        if (st.hide) {
            const char* label = i18n::tr("Hidden");
            const ImVec2 t = theme::regular()->CalcTextSizeA(13.f * sc, FLT_MAX, 0.f, label);
            d->AddText(theme::regular(), 13.f * sc, {a.x + (width - t.x) * 0.5f, a.y + (height - t.y) * 0.5f}, theme::text(0.9f), label);
        }
        if (st.hide) return;
    }
    // at rest the totem waits where and as big as the pop peaks, so the sliders read without playing it
    float size = resting ? 1.f : pop::curve(scaled / ticks);
    float spin = resting ? 1.f : std::cos(720.f * std::fabs(std::sin(size * pi)) * pi / 180.f);
    float h = height * 0.85f * size * st.scale;
    float w = h * (totem ? 1.f : 0.62f) * std::max(0.08f, std::fabs(spin));
    float alpha = resting ? 0.8f : 1.f;
    ImVec2 c{a.x + width * 0.5f * (1.f + st.x), a.y + height * 0.5f * (1.f - st.y)};
    d->PushClipRect(a, b, true);
    ImVec2 p0{c.x - w * 0.5f, c.y - h * 0.5f}, p1{c.x + w * 0.5f, c.y + h * 0.5f};
    if (totem) {
        theme::pixelImage(d, totem, p0, p1, alpha);
        d->PopClipRect();
        return;
    }
    // no totem picture yet: an empty slot, never a drawn stand-in
    icons::draw(d, ItemGlow::Totem, {c.x - h * 0.5f, c.y - h * 0.5f}, h, alpha);
    d->PopClipRect();
}

void TotemPop::drawSettings() {
    struct Preset {
        const char* name;
        Style style;
    };
    static constexpr Preset presets[] = {
        {"Minecraft's own", {}},
        {"Small", {false, 0.4f, 0.6f, 0.f, 0.f}},
        {"In the corner", {false, 0.35f, 0.75f, 0.78f, -0.6f}},
        {"Short", {false, 0.7f, 0.3f, 0.f, 0.f}},
        {"Hidden", {true, 1.f, 1.f, 0.f, 0.f}},
    };
    theme::holdSolid();
    Style st = style();
    bool changed = false;
    play(st);
    theme::tooltip("Click to play the pop.");
    theme::gap(6.f);
    const char* names[std::size(presets)];
    int now = -1;
    for (size_t i = 0; i < std::size(presets); i++) {
        names[i] = presets[i].name;
        if (presets[i].style.same(st)) now = int(i);
    }
    if (theme::chips("preset", names, now)) {
        st = presets[size_t(now)].style;
        changed = true;
    }
    theme::gap();
    if (theme::toggleRow("Hide completely", st.hide)) {
        st.hide = !st.hide;
        changed = true;
    }
    if (!st.hide) {
        float seconds = st.duration * 2.f;
        changed |= theme::sliderf("Size", &st.scale, 0.1f, 1.5f, 0.01f, 1.f, "%.2fx");
        if (theme::sliderf("Duration", &seconds, 0.4f, 2.f, 0.05f, 2.f, i18n::tr("%.2f s"))) {
            st.duration = seconds / 2.f;
            changed = true;
        }
        changed |= theme::sliderf("Left / Right", &st.x, -1.f, 1.f, 0.01f, 0.f, "%+.2f");
        changed |= theme::sliderf("Down / Up", &st.y, -1.f, 1.f, 0.01f, 0.f, "%+.2f");
    }
    if (!changed) return;
    store(st);
    if (!ImGui::IsAnyItemActive()) previewStart_ = ImGui::GetTime();
}

static const i18n::Entry german[] = {
    {"A smaller or shorter totem pop.", "Totem-Pop kleiner oder kürzer."},
    {"Hide completely", "Ganz ausblenden"},
    {"%.2f s", "%.2f s"},
    {"Size", "Größe"},
    {"Duration", "Dauer"},
    {"Left / Right", "Links / Rechts"},
    {"Down / Up", "Runter / Hoch"},
    {"Hidden", "Ausgeblendet"},
    {"The pop when your totem goes off: smaller, shorter, moved aside or gone, so it doesn't cover the fight.",
     "Der Pop, wenn dein Totem auslöst: kleiner, kürzer, zur Seite geschoben oder ganz weg, damit er den Kampf nicht verdeckt."},
    {"Click to play the pop.", "Klicken spielt den Pop ab."},
    {"Minecraft's own", "Wie in Minecraft"},
    {"Small", "Klein"},
    {"In the corner", "In der Ecke"},
    {"Short", "Kurz"},
};
static const i18n::Table table(german);
