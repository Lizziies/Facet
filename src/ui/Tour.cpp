#include "Tour.hpp"
#include "Logo.hpp"
#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace tour {

namespace {

// config.json keeps the edition last seen under menu.tour; a higher one shows the tour once more to everyone
constexpr int edition = 2;

enum class Kind { intro, facet, category, window, outro };

struct Step {
    Kind kind;
    // what the spotlight sits on (a key for theme::panelRect), nullptr for a card in the middle
    const char* panel;
};

std::vector<Step> steps;
int current = 0;
// drawn; ending fades it out without taking input
bool running = false, ending = false, checked = false;
int move = 0;
std::atomic<bool> busy{false}, skipAsked{false}, startAsked{false};

// the spotlight and the card ease towards their step
ImVec2 holeA, holeB, aimA, aimB, cardAt;
float holeOpen = 0.f, cardH = 0.f, cardIn = 0.f, contentIn = 0.f;
bool holeSet = false, cardSet = false, aimed = false;

constexpr unsigned black = 0x000000, white = 0xFFFFFF, ground = 0x131116, outline = 0x050406, chip = 0x262229,
                   chipHover = 0x302B34, onTint = 0x1A0E14, soft = 0xCFC9D2;
constexpr float cardW = 368.f, pad = 18.f, shade = 0.68f;

float sc() { return ui::scale(); }

ImVec2 snap(ImVec2 v) { return {std::floor(v.x), std::floor(v.y)}; }

ImVec2 measure(ImFont* f, float size, std::string_view t) { return f->CalcTextSizeA(size, FLT_MAX, 0.f, t.data(), t.data() + t.size()); }

bool motion() { return client::schemeChoice().motion; }

// how far an eased value moves this frame
float follow(float rate) { return motion() ? 1.f - std::exp(-ImGui::GetIO().DeltaTime * rate) : 1.f; }

float hover(ImGuiID id, bool on) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, 0.f);
    float step = ImGui::GetIO().DeltaTime / 0.12f;
    *t = on ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    return *t;
}

ImU32 mix(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

// running text wrapped to a width; draws only with a draw list and returns the height either way
float wrapped(ImDrawList* d, ImFont* f, float size, ImVec2 p, float width, std::string_view t, ImU32 c) {
    float lineH = std::round(size * 1.3f), y = p.y;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* cut = f->CalcWordWrapPosition(size, at, end, width);
        if (d) d->AddText(f, size, snap({p.x, y + (lineH - size) * 0.5f}), c, at, cut);
        y += lineH;
        const char* next = cut;
        while (next < end && *next == ' ') next++;
        if (next < end && *next == '\n') next++;
        if (next == at) break;
        at = next;
    }
    return y - p.y;
}

// small upper-case labels with a little air between the letters
float tracked(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t, float spacing) {
    float x = p.x;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* next = at + 1;
        while (next < end && (static_cast<unsigned char>(*next) & 0xC0) == 0x80) next++;
        if (d) d->AddText(f, size, {std::floor(x), p.y}, c, at, next);
        x += f->CalcTextSizeA(size, FLT_MAX, 0.f, at, next).x + (next < end ? spacing : 0.f);
        at = next;
    }
    return x - p.x;
}

// a key as the hint bar draws it; returns its width
float keycap(ImDrawList* d, ImVec2 p, std::string_view key) {
    float s = sc(), size = 10.5f * s, inset = std::round(6.f * s);
    ImVec2 t = measure(theme::mono(), size, key);
    ImVec2 a = snap(p), b{a.x + std::round(t.x) + inset * 2.f, a.y + std::round(18.f * s)};
    if (d) {
        d->AddRectFilled(a, b, theme::rgba(chip, 1.f));
        d->AddRectFilled({a.x, b.y - 2.f}, b, theme::rgba(black, 0.4f));
        d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(outline, 1.f));
        d->AddText(theme::mono(), size, snap({a.x + inset, a.y + (b.y - a.y - t.y) * 0.5f - 1.f}), theme::text(0.9f), key.data(), key.data() + key.size());
    }
    return b.x - a.x;
}

float keyHint(ImDrawList* d, ImVec2 p, const char* key, const char* what) {
    float s = sc(), x = p.x + keycap(d, p, i18n::tr(key)) + std::round(6.f * s), size = 12.5f * s;
    const char* shown = i18n::tr(what);
    if (d) d->AddText(theme::regular(), size, snap({x, p.y + (18.f * s - size) * 0.5f - 1.f * s}), theme::rgba(soft, 0.85f), shown);
    return x + measure(theme::regular(), size, shown).x - p.x;
}

Module* firstModule() {
    for (const char* c : theme::categoryNames())
        for (auto* m : modules::all())
            if (m->category() == c) return m;
    return nullptr;
}

int countIn(std::string_view category) {
    return int(std::ranges::count_if(modules::all(), [&](Module* m) { return m->category() == category; }));
}

void build() {
    steps.clear();
    steps.push_back({Kind::intro, nullptr});
    steps.push_back({Kind::facet, "Facet"});
    for (const char* c : theme::categoryNames())
        if (countIn(c)) steps.push_back({Kind::category, c});
    if (firstModule()) steps.push_back({Kind::window, "Window"});
    steps.push_back({Kind::outro, nullptr});
}

const char* lead(std::string_view category) {
    if (category == "Crystal") return "Faster crystals, and anchors you can read at a glance.";
    if (category == "Totem") return "Find your totems at a glance, keep them where they belong and tone down the pop.";
    if (category == "Combat") return "Camera, hitboxes, sensitivity and movement tools built for PvP.";
    if (category == "Visual") return "How the game looks, feels and renders while you play.";
    if (category == "HUD") return "Clean on-screen displays you can drag anywhere in the HUD editor.";
    if (category == "Utility") return "Helpful tools and quiet background fixes.";
    return "";
}

void remember() {
    auto& menu = config::root()["menu"];
    if (!menu.is_object()) menu = nlohmann::json::object();
    if (config::read(menu, "tour", 0) >= edition) return;
    menu["tour"] = edition;
    config::touch();
}

bool seen() {
    auto& root = config::root();
    return root.contains("menu") && config::read(root["menu"], "tour", 0) >= edition;
}

void begin() {
    build();
    current = 0;
    move = 0;
    running = true;
    ending = false;
    busy = true;
    holeSet = cardSet = false;
    holeOpen = cardIn = contentIn = 0.f;
    theme::clearSearch();
    theme::showPage(theme::Page::none);
    logger::info("tour started");
}

void stop() {
    if (ending) return;
    logger::info("tour closed at step {} of {}", current, steps.size() - 1);
    remember();
    if (steps[size_t(current)].kind == Kind::window) theme::showPage(theme::Page::none);
    ending = true;
    busy = false;
}

void go(int to) {
    if (to >= int(steps.size())) {
        stop();
        return;
    }
    current = std::max(0, to);
    contentIn = 0.f;
    theme::clearSearch();
    if (steps[size_t(current)].kind == Kind::window) theme::show(firstModule());
    else theme::showPage(theme::Page::none);
}

// the spotlight's target, with some air around it; false for the cards in the middle
bool target(ImVec2& a, ImVec2& b) {
    const char* panel = steps[size_t(current)].panel;
    if (!panel || !theme::panelRect(panel, a, b)) return false;
    float air = std::round(6.f * sc());
    a -= ImVec2{air, air};
    b += ImVec2{air, air};
    return true;
}

void ease(ImVec2& v, ImVec2 to, float k) { v += (to - v) * k; }

void spotlight() {
    ImVec2 a, b;
    bool found = target(a, b);
    bool centred = steps[size_t(current)].panel == nullptr;
    float k = follow(16.f);
    aimed = found;
    if (found) {
        aimA = a;
        aimB = b;
        if (!holeSet) {
            holeA = a;
            holeB = b;
            holeSet = true;
        }
        ease(holeA, a, k);
        ease(holeB, b, k);
    }
    // a panel that is not drawn yet (the window in its first frame) keeps the last hole
    float want = ending ? 0.f : found ? 1.f : centred ? 0.f : holeOpen;
    holeOpen += (want - holeOpen) * k;
    if (std::fabs(want - holeOpen) < 0.002f) holeOpen = want;
}

void drawShade(ImDrawList* d, ImVec2 view) {
    ImU32 c = theme::rgba(black, shade * cardIn);
    if (!holeSet || holeOpen <= 0.f) {
        d->AddRectFilled({0.f, 0.f}, view, c);
        return;
    }
    ImVec2 a = snap(holeA), b = snap(holeB);
    d->AddRectFilled({0.f, 0.f}, {view.x, a.y}, c);
    d->AddRectFilled({0.f, b.y}, view, c);
    d->AddRectFilled({0.f, a.y}, {a.x, b.y}, c);
    d->AddRectFilled({b.x, a.y}, {view.x, b.y}, c);
    if (holeOpen < 1.f) d->AddRectFilled(a, b, theme::rgba(black, shade * cardIn * (1.f - holeOpen)));

    // square brackets on the corners, like a block outline in the game
    float s = sc(), len = std::round(12.f * s), w = std::max(2.f, std::round(2.f * s)), alpha = holeOpen * cardIn;
    ImU32 mark = theme::accent(alpha);
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::accent(0.3f * alpha));
    auto corner = [&](ImVec2 p, float dx, float dy) {
        ImVec2 h0{dx > 0 ? p.x : p.x - len, dy > 0 ? p.y : p.y - w}, v0{dx > 0 ? p.x : p.x - w, dy > 0 ? p.y : p.y - len};
        d->AddRectFilled(h0, h0 + ImVec2{len, w}, mark);
        d->AddRectFilled(v0, v0 + ImVec2{w, len}, mark);
    };
    float o = std::round(3.f * s);
    corner({a.x - o, a.y - o}, 1.f, 1.f);
    corner({b.x + o, a.y - o}, -1.f, 1.f);
    corner({a.x - o, b.y + o}, 1.f, -1.f);
    corner({b.x + o, b.y + o}, -1.f, -1.f);
}

// the window over everything but the spotlight: it darkens the rest and keeps clicks off it, while the panel in the
// spotlight stays usable
void shadeWindow(ImVec2 view) {
    ImVec2 m = ImGui::GetIO().MousePos;
    bool overHole = holeSet && holeOpen > 0.5f && m.x >= holeA.x && m.y >= holeA.y && m.x < holeB.x && m.y < holeB.y;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                             ImGuiWindowFlags_NoScrollWithMouse;
    if (overHole || ending) flags |= ImGuiWindowFlags_NoInputs;
    ImGui::SetNextWindowPos({0.f, 0.f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize(view, ImGuiCond_Always);
    if (ImGui::Begin("##facet_tour_shade", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        drawShade(ImGui::GetWindowDrawList(), view);
    }
    ImGui::End();
}

const char* title(const Step& step) {
    switch (step.kind) {
    case Kind::intro: return i18n::tr("Quick tour?");
    case Kind::facet: return i18n::tr("Start here");
    case Kind::category: return i18n::tr(step.panel);
    case Kind::window: return i18n::tr("Every module has a window");
    case Kind::outro: return i18n::tr("You're set");
    }
    return "";
}

std::string copy(const Step& step) {
    switch (step.kind) {
    case Kind::intro: return i18n::tr("A short look at the menu and what each module does. It takes about half a minute, and Esc ends it any time.");
    case Kind::facet:
        return i18n::tr("Search finds any module by its name or what it does. Info & Key holds the language, your menu key and unloading. Look picks the accent colour, the glass and the animations.");
    case Kind::category: return i18n::tr(lead(step.panel));
    case Kind::window:
        return i18n::tr("Right click a row, or its arrow, to open it: what the module does, its switch and all of its settings. Changes apply at once and save on their own.");
    case Kind::outro:
        return i18n::fmt("Drag a panel by its header and right click a header to fold it. {} opens and closes the menu, and the tour waits under Info & Key whenever you want it again.",
                         theme::keyName(input::menuKey()));
    }
    return {};
}

// one module of the step's category: its state, name and card line; hovering it marks its row in the panel
float entry(ImDrawList* d, ImVec2 p, float w, Module* m) {
    float s = sc(), ts = 14.f * s, bs = 12.5f * s, ss = 10.f * s, indent = std::round(16.f * s);
    bool live = theme::moduleUsable(m), on = live && m->enabled();
    const char* state = i18n::tr(!live ? "n/a" : on ? "On" : "Off");
    ImVec2 st = measure(theme::mono(), ss, state);
    float h = std::round(ts * 1.3f);
    h += wrapped(nullptr, theme::regular(), bs, {}, w - indent, i18n::tr(m->blurb().c_str()), 0);
    if (!d) return h;

    ImVec2 ea = snap({p.x - 8.f * s, p.y - 4.f * s}), eb = snap({p.x + w + 8.f * s, p.y + h + 4.f * s});
    bool hot = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ea, eb, false);
    float k = hover(ImGui::GetID(m->name().c_str()), hot);
    if (k > 0.f) d->AddRectFilled(ea, eb, theme::rgba(white, 0.045f * k));
    ImVec2 ra, rb;
    if (k > 0.f && theme::rowRect(m, ra, rb)) {
        ImDrawList* top = ImGui::GetForegroundDrawList();
        top->AddRectFilled(ra, rb, theme::accent(0.12f * k));
        top->AddRect({ra.x - 1.f, ra.y - 1.f}, {rb.x + 1.f, rb.y + 1.f}, theme::accent(0.9f * k));
    }

    float dot = std::round(6.f * s), mid = p.y + std::round(ts * 1.3f) * 0.5f;
    ImVec2 da = snap({p.x, mid - dot * 0.5f});
    if (on) d->AddRectFilled(da, da + ImVec2{dot, dot}, theme::accent(1.f));
    else d->AddRect(da, da + ImVec2{dot, dot}, live ? theme::muted(0.8f) : theme::bad(0.7f));
    d->AddText(theme::bold(), ts, snap({p.x + indent, mid - ts * 0.62f}), live ? theme::text(1.f) : theme::text(0.5f), m->title().c_str());
    ImU32 sc0 = !live ? theme::bad(0.8f) : on ? theme::accent(1.f) : theme::muted(0.9f);
    d->AddText(theme::mono(), ss, snap({p.x + w - st.x, mid - st.y * 0.5f}), sc0, state);
    wrapped(d, theme::regular(), bs, {p.x + indent, p.y + std::round(ts * 1.3f)}, w - indent, i18n::tr(m->blurb().c_str()), theme::muted(1.f));
    return h;
}

// everything above the buttons; measures with a null draw list
float layout(ImDrawList* d, ImVec2 p, float w, const Step& step) {
    float s = sc(), y = p.y;
    if (step.kind == Kind::intro) {
        float lh = std::round(20.f * s), vs = 10.5f * s;
        if (d) {
            logo::draw(d, snap({p.x, y}), lh, ImGui::GetStyle().Alpha, false);
            d->AddText(theme::mono(), vs, snap({p.x + logo::width(lh) + 10.f * s, y + lh - vs * 1.15f}), theme::muted(1.f), "v" FACET_VERSION);
        }
        y += lh + std::round(16.f * s);
    } else {
        std::string label = i18n::fmt("TOUR  {}/{}", current, int(steps.size()) - 1);
        tracked(d, theme::mono(), 10.5f * s, {p.x, y + 4.f * s}, theme::accent(1.f), label, 1.2f * s);
        y += std::round(18.f * s) + std::round(10.f * s);
    }
    y += wrapped(d, theme::bold(), 18.f * s, {p.x, y}, w, title(step), theme::text(1.f)) + std::round(4.f * s);
    y += wrapped(d, theme::regular(), 13.5f * s, {p.x, y}, w, copy(step), theme::muted(1.f));

    if (step.kind == Kind::intro) {
        int all = int(modules::all().size()), groups = 0;
        for (const char* c : theme::categoryNames()) groups += countIn(c) > 0;
        y += std::round(12.f * s);
        std::string count = i18n::fmt("{} modules in {} categories", all, groups);
        if (d) d->AddText(theme::mono(), 10.5f * s, snap({p.x, y}), theme::rgba(soft, 0.7f), count.c_str());
        y += std::round(10.5f * s * 1.3f);
    }
    if (step.kind == Kind::category) {
        y += std::round(14.f * s);
        if (d) d->AddRectFilled({p.x, y}, {p.x + w, y + 1.f}, theme::line(1.f));
        y += std::round(13.f * s);
        bool first = true;
        int shown = 0, hidden = 0;
        for (auto* m : modules::all()) {
            if (m->category() != step.panel) continue;
            if (shown >= 6) {
                hidden++;
                continue;
            }
            if (!first) y += std::round(10.f * s);
            first = false;
            y += entry(d, {p.x, y}, w, m);
            shown++;
        }
        if (hidden > 0) {
            y += std::round(8.f * s);
            std::string more = i18n::fmt("+{} more in this category", hidden);
            if (d) d->AddText(theme::mono(), 11.f * s, snap({p.x + 16.f * s, y}), theme::muted(1.f), more.c_str());
            y += std::round(14.f * s);
        }
        y += std::round(16.f * s);
        float x = p.x + keyHint(d, {p.x, y}, "Left click", "toggle") + std::round(16.f * s);
        keyHint(d, {x, y}, "Right click", "settings");
        y += std::round(18.f * s);
    }
    if (step.kind == Kind::window) {
        y += std::round(14.f * s);
        keyHint(d, {p.x, y}, "Drag", "move panels");
        y += std::round(18.f * s);
    }
    return y - p.y;
}

// the accent button that moves the tour on
bool primary(const char* label) {
    float s = sc();
    const char* shown = i18n::tr(label);
    ImVec2 box = theme::buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    ImGui::SetCursorScreenPos(p);
    bool pressed = ImGui::InvisibleButton(label, box);
    bool held = ImGui::IsItemActive();
    float h = hover(ImGui::GetItemID(), ImGui::IsItemHovered());
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 q = p + box;
    d->AddRectFilled(p, q, held ? theme::accent(0.85f) : mix(theme::accent(1.f), theme::accent2(1.f), h));
    if (!held) {
        d->AddRectFilled(p, {q.x, p.y + 1.f}, theme::rgba(white, 0.22f));
        d->AddRectFilled({p.x, q.y - 2.f}, q, theme::rgba(black, 0.28f));
    }
    d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, theme::rgba(outline, 1.f));
    float size = 13.5f * s;
    ImVec2 t = measure(theme::bold(), size, shown);
    d->AddText(theme::bold(), size, snap({p.x + (box.x - t.x) * 0.5f, p.y + (box.y - t.y) * 0.5f - (held ? 0.f : 1.f)}), theme::rgba(onTint, 1.f), shown);
    return pressed;
}

// Esc and a word in the top right corner of the card
bool skipButton(ImVec2 right) {
    float s = sc(), size = 12.5f * s;
    const char* word = i18n::tr("Skip tour");
    float w = keycap(nullptr, {}, "Esc") + std::round(6.f * s) + measure(theme::regular(), size, word).x;
    ImVec2 p = snap({right.x - w, right.y});
    ImGui::SetCursorScreenPos(p);
    bool pressed = ImGui::InvisibleButton("skip", {w, std::round(18.f * s)});
    float h = hover(ImGui::GetItemID(), ImGui::IsItemHovered());
    ImDrawList* d = ImGui::GetWindowDrawList();
    float x = p.x + keycap(d, p, "Esc") + std::round(6.f * s);
    d->AddText(theme::regular(), size, snap({x, p.y + (18.f * s - size) * 0.5f - 1.f * s}), mix(theme::muted(1.f), theme::text(1.f), h), word);
    return pressed;
}

void progress(ImDrawList* d, ImVec2 p, float height) {
    float s = sc(), size = std::round(6.f * s), wide = std::round(16.f * s), gap = std::round(4.f * s), x = p.x;
    float y = std::floor(p.y + (height - size) * 0.5f);
    for (int i = 1; i < int(steps.size()); i++) {
        float w = i == current ? wide : size;
        ImU32 c = i == current ? theme::accent(1.f) : i < current ? theme::accent(0.45f) : theme::rgba(0x3A363D, 1.f);
        d->AddRectFilled({x, y}, {x + w, y + size}, c);
        x += w + gap;
    }
}

ImVec2 placeCard(ImVec2 size, ImVec2 view) {
    float s = sc(), margin = std::round(16.f * s), gap = std::round(14.f * s);
    ImVec2 a, b;
    auto inside = [&](ImVec2 p) { return p.x >= margin && p.y >= margin && p.x + size.x <= view.x - margin && p.y + size.y <= view.y - margin; };
    auto clampX = [&](float x) { return std::clamp(x, margin, std::max(margin, view.x - margin - size.x)); };
    auto clampY = [&](float y) { return std::clamp(y, margin, std::max(margin, view.y - margin - size.y)); };
    if (!holeSet || steps[size_t(current)].panel == nullptr) return snap({(view.x - size.x) * 0.5f, clampY((view.y - size.y) * 0.46f)});
    a = aimed ? aimA : holeA;
    b = aimed ? aimB : holeB;
    if (ImVec2 below{clampX(a.x), b.y + gap}; inside(below)) return snap(below);
    if (ImVec2 right{b.x + gap, clampY(a.y)}; inside(right)) return snap(right);
    if (ImVec2 left{a.x - gap - size.x, clampY(a.y)}; inside(left)) return snap(left);
    if (ImVec2 above{clampX(a.x), a.y - gap - size.y}; inside(above)) return snap(above);
    return snap({clampX(b.x + gap), clampY(a.y)});
}

void cardWindow(ImVec2 view) {
    float s = sc(), w = std::round(cardW * s), in = std::round(pad * s), inner = w - in * 2.f;
    const Step& step = steps[size_t(current)];
    float body = layout(nullptr, {}, inner, step);
    const char* back = step.kind == Kind::intro ? "Not now" : current > 1 ? "Back" : nullptr;
    const char* next = step.kind == Kind::intro ? "Start tour" : step.kind == Kind::outro ? "Done" : "Next";
    float buttonH = theme::buttonSize(i18n::tr(next)).y;
    float want = in + body + std::round(20.f * s) + buttonH + in;
    float k = follow(18.f);
    cardH = cardSet ? cardH + (want - cardH) * k : want;
    if (std::fabs(want - cardH) < 0.5f) cardH = want;
    ImVec2 size{w, std::round(cardH)};
    ImVec2 to = placeCard({w, want}, view);
    if (!cardSet) cardAt = to;
    ease(cardAt, to, k);
    cardSet = true;

    float rise = std::round((1.f - cardIn) * 8.f * s);
    ImVec2 a = snap({cardAt.x, cardAt.y + rise}), b = a + size;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar;
    if (ending) flags |= ImGuiWindowFlags_NoInputs;
    ImGui::SetNextWindowPos(a, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * cardIn);
    if (ImGui::Begin("##facet_tour_card", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        ImDrawList* d = ImGui::GetWindowDrawList();
        float sh = std::max(2.f, std::round(3.f * s));
        d->PushClipRectFullScreen();
        d->AddRectFilled({a.x + sh, a.y + sh}, {b.x + sh, b.y + sh}, theme::rgba(black, 0.4f));
        d->AddRectFilled(a, b, theme::rgba(ground, 0.98f));
        d->AddRectFilled({a.x, a.y + 2.f}, {b.x, a.y + 3.f}, theme::rgba(white, 0.06f));
        d->AddRectFilled({a.x, a.y + 2.f}, {a.x + 1.f, b.y}, theme::rgba(white, 0.04f));
        d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(outline, 1.f));
        d->AddRectFilled(a, {b.x, a.y + std::round(2.f * s)}, theme::headerShade(1.f));
        d->PopClipRect();

        d->PushClipRect(a, b, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * contentIn);
        layout(d, {a.x + in, a.y + in}, inner, step);
        ImGui::PopStyleVar();
        d->PopClipRect();

        if (step.kind != Kind::intro && step.kind != Kind::outro && skipButton({b.x - in, a.y + in})) stop();
        float fy = b.y - in - buttonH;
        if (step.kind != Kind::intro) progress(d, {a.x + in, fy}, buttonH);
        ImVec2 nextBox = theme::buttonSize(i18n::tr(next));
        float x = b.x - in - nextBox.x;
        if (back) {
            float bw = theme::buttonSize(i18n::tr(back)).x;
            ImGui::SetCursorScreenPos({x - std::round(8.f * s) - bw, fy});
            if (theme::button(back)) {
                if (step.kind == Kind::intro) stop();
                else move = -1;
            }
        }
        ImGui::SetCursorScreenPos({x, fy});
        if (primary(next)) move = 1;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void keys() {
    if (ending || ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_RightArrow, false))
        move = 1;
    else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) && current > 1)
        move = -1;
}


}

void start() { startAsked = true; }

#ifdef FACET_SHOTS
void jump(int step) {
    if (!running || ending) begin();
    go(std::min(step, int(steps.size()) - 1));
}
#endif
bool active() { return busy.load(); }
void skip() { skipAsked = true; }

void draw() {
    bool open = ui::menuOpen();
    if (startAsked.exchange(false)) begin();
#ifndef FACET_SHOTS
    if (!checked && open) {
        checked = true;
        if (!seen()) begin();
    }
#endif
    if (!running) return;
    if (!open) stop();
    if (skipAsked.exchange(false)) stop();
    if (!ending) keys();
    if (move && !ending) {
        int to = current + move;
        move = 0;
        if (steps[size_t(current)].kind == Kind::intro && to < current) stop();
        else go(to);
    }
    move = 0;

    float dt = ImGui::GetIO().DeltaTime;
    cardIn = motion() ? (ending ? std::max(0.f, cardIn - dt / 0.14f) : std::min(1.f, cardIn + dt / 0.16f)) : (ending ? 0.f : 1.f);
    contentIn = motion() ? std::min(1.f, contentIn + dt / 0.14f) : 1.f;
    if (ending && cardIn <= 0.f) {
        running = ending = false;
        return;
    }
    spotlight();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    shadeWindow(view);
    cardWindow(view);
}

}

static const i18n::Entry german[] = {
    {"Quick tour?", "Kurze Tour?"},
    {"A short look at the menu and what each module does. It takes about half a minute, and Esc ends it any time.",
     "Ein kurzer Blick aufs Menü und darauf, was jedes Modul macht. Dauert etwa eine halbe Minute, und mit Esc ist jederzeit Schluss."},
    {"{} modules in {} categories", "{} Module in {} Kategorien"},
    {"Not now", "Nicht jetzt"},
    {"Start tour", "Tour starten"},
    {"Start here", "Hier geht's los"},
    {"Search finds any module by its name or what it does. Info & Key holds the language, your menu key and unloading. Look picks the accent colour, the glass and the animations.",
     "Die Suche findet jedes Modul nach Name oder danach, was es macht. Unter Info & Taste stellst du Sprache und Menü-Taste ein oder entlädst Facet. Unter Aussehen wählst du Akzentfarbe, Glas und Animationen."},
    {"Faster crystals, and anchors you can read at a glance.", "Schnellere Crystals und Anchors, die du auf einen Blick liest."},
    {"Find your totems at a glance, keep them where they belong and tone down the pop.",
     "Totems auf einen Blick finden, am richtigen Platz halten und den Pop dezenter machen."},
    {"Camera, hitboxes, sensitivity and movement tools built for PvP.", "Kamera, Hitboxen, Empfindlichkeit und Bewegung für PvP."},
    {"How the game looks, feels and renders while you play.", "Wie das Spiel beim Spielen aussieht und rendert."},
    {"Clean on-screen displays you can drag anywhere in the HUD editor.", "Saubere Anzeigen, die du im HUD-Editor frei verschiebst."},
    {"Helpful tools and quiet background fixes.", "Nützliche Werkzeuge und leise Optimierungen im Hintergrund."},
    {"+{} more in this category", "+{} weitere in dieser Kategorie"},
    {"Every module has a window", "Jedes Modul hat ein Fenster"},
    {"Right click a row, or its arrow, to open it: what the module does, its switch and all of its settings. Changes apply at once and save on their own.",
     "Rechtsklick auf eine Zeile oder ihren Pfeil öffnet es: was das Modul macht, sein Schalter und alle Einstellungen. Änderungen wirken sofort und speichern sich von selbst."},
    {"You're set", "Fertig"},
    {"Drag a panel by its header and right click a header to fold it. {} opens and closes the menu, and the tour waits under Info & Key whenever you want it again.",
     "Zieh ein Fenster an seiner Kopfzeile und klapp es mit Rechtsklick darauf ein. {} öffnet und schließt das Menü, und die Tour findest du jederzeit wieder unter Info & Taste."},
    {"Skip tour", "Tour beenden"},
    {"Back", "Zurück"},
    {"Next", "Weiter"},
    {"Done", "Fertig"},
};
static const i18n::Table table(german);
