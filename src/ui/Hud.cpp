#include "Hud.hpp"
#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace hud {

namespace {

// filled while the modules are built, before the overlay draws its first frame
std::vector<Pill> pills;
std::atomic<bool> open{false};
bool wasOpen = false;
float shown = 0.f;

struct Box {
    ImVec2 at, size;
    float k;
    ImVec2 end() const { return at + size; }
};

enum class Grip { none, move, resize };

int selected = -1;
Grip grip = Grip::none;
int held = -1;
ImVec2 grab{};
// a press only moves or sizes once the mouse has gone past the drag threshold, so a click just picks a display and
// leaves one that sits at its module's spot there
bool dragging = false;
// while a corner is pulled: the opposite corner, which stays put, and which way the pulled one points
ImVec2 fixed{}, pull{};
ImVec2 startSize{};
int startPercent = 100;
// the toolbar or the card had the mouse last frame, so the displays under them leave it alone
bool uiHot = false;
float barY = -1.f;
float cardTall = 0.f;
double nudgedAt = -1.0;

struct Step {
    int pill;
    float x, y, opacity;
    int size;
};
std::vector<Step> history;
// where the held display was when it was taken, kept as a step back only if letting go left it somewhere else
Step taken{};
// a run of wheel notches, arrow presses or slider moves on one display is one step back
int runKind = 0, runPill = -1;
double runAt = 0.0;
constexpr int oneShot = 0, wheelRun = 1, nudgeRun = 2, sliderRun = 3;

bool snapOn = true, gridOn = false, prefsRead = false;

struct Line {
    bool vertical;
    float at, from, to;
};
std::vector<Line> guides;

// a slider on a module page asks for its display while it is dragged; the next frame shows it, before the modules draw
Place* asked = nullptr;
int previewed = -1;
float peek = 0.f;

ImVec2 screen() { return ImGui::GetIO().DisplaySize; }

float smooth(float t) { return t * t * (3.f - 2.f * t); }

ImVec2 keepOnScreen(ImVec2 p, ImVec2 size) {
    ImVec2 s = screen();
    return {std::floor(std::clamp(p.x, 0.f, std::max(0.f, s.x - size.x))), std::floor(std::clamp(p.y, 0.f, std::max(0.f, s.y - size.y)))};
}

bool inside(ImVec2 m, ImVec2 a, ImVec2 b) { return m.x >= a.x && m.y >= a.y && m.x <= b.x && m.y <= b.y; }

bool overlaps(ImVec2 a0, ImVec2 a1, ImVec2 b0, ImVec2 b1) { return a0.x < b1.x && b0.x < a1.x && a0.y < b1.y && b0.y < a1.y; }

// screenshot builds (FACET_SHOTS) show every display, so the editor can be checked outside the game
bool usable([[maybe_unused]] const Pill& p) {
#ifdef FACET_SHOTS
    return true;
#else
    return p.module->available() && !p.module->yields();
#endif
}

int indexOf(const Place* place) {
    for (size_t i = 0; i < pills.size(); i++)
        if (pills[i].place == place) return int(i);
    return -1;
}

Box boxOf(const Pill& p) {
    float k = p.place->scale();
    ImVec2 size = p.size(k);
    return {p.place->at(size, p.fallback(size)), size, k};
}

void centre(Place& place, ImVec2 c) {
    ImVec2 s = screen();
    place.x = std::clamp(c.x / s.x, 0.f, 1.f);
    place.y = std::clamp(c.y / s.y, 0.f, 1.f);
}

void save(const Pill& p) {
    auto& s = config::module(p.module->name())["settings"];
    if (!s.is_object()) s = nlohmann::json::object();
    p.place->store(s);
    config::touch();
}

void readPrefs() {
    if (std::exchange(prefsRead, true)) return;
    auto& root = config::root();
    auto it = root.find("hud");
    if (it == root.end()) return;
    snapOn = config::read(*it, "snap", true);
    gridOn = config::read(*it, "grid", false);
}

void savePrefs() {
    auto& h = config::root()["hud"];
    if (!h.is_object()) h = nlohmann::json::object();
    h["snap"] = snapOn;
    h["grid"] = gridOn;
    config::touch();
}

Step stepOf(int i) {
    const Place& p = *pills[size_t(i)].place;
    return {i, p.x, p.y, p.opacity, p.size};
}

bool same(const Step& a, const Step& b) { return a.x == b.x && a.y == b.y && a.opacity == b.opacity && a.size == b.size; }

void keep(const Step& before) {
    history.push_back(before);
    if (history.size() > 64) history.erase(history.begin());
}

void remember(int i, int kind = oneShot) {
    double now = ImGui::GetTime();
    bool run = kind != oneShot && kind == runKind && i == runPill && now - runAt < 0.8;
    runKind = kind;
    runPill = i;
    runAt = now;
    if (!run) keep(stepOf(i));
}

void undo() {
    if (history.empty()) return;
    Step s = history.back();
    history.pop_back();
    runKind = oneShot;
    Place& p = *pills[size_t(s.pill)].place;
    p.x = s.x;
    p.y = s.y;
    p.opacity = s.opacity;
    p.size = s.size;
    save(pills[size_t(s.pill)]);
    selected = s.pill;
}

void putBack(int i) {
    if (!pills[size_t(i)].place->moved()) return;
    remember(i);
    pills[size_t(i)].place->x = -1.f;
    pills[size_t(i)].place->y = -1.f;
    save(pills[size_t(i)]);
}

// a moved display grows around its centre; one at its module's spot follows that spot, which keeps its own corner
void resize(int i, int percent) {
    Place& place = *pills[size_t(i)].place;
    place.size = std::clamp(percent, place.minSize, place.maxSize);
}

// The grid runs out from the middle of the screen, so the centre lines are always on it.
float gridStep() { return std::round(24.f * ui::scale()); }

float onGrid(float v, float mid) {
    float step = gridStep();
    return mid + std::round((v - mid) / step) * step;
}

// What a moving display catches on: the screen's centre lines, a margin along each edge and the edges and centres of the
// other displays. `lines` says which of the moving box's lines may catch: 1 its near edge, 2 its centre, 4 its far edge.
struct Mark {
    float at, from, to;
    int lines;
};

void marksFor(int self, std::vector<Mark>& xs, std::vector<Mark>& ys) {
    ImVec2 s = screen();
    float margin = std::round(12.f * ui::scale());
    xs = {{std::floor(s.x * 0.5f), 0.f, s.y, 2}, {margin, 0.f, s.y, 1}, {s.x - margin, 0.f, s.y, 4}};
    ys = {{std::floor(s.y * 0.5f), 0.f, s.x, 2}, {margin, 0.f, s.x, 1}, {s.y - margin, 0.f, s.x, 4}};
    for (int j = 0; j < int(pills.size()); j++) {
        if (j == self || !usable(pills[size_t(j)])) continue;
        Box b = boxOf(pills[size_t(j)]);
        for (float x : {b.at.x, b.at.x + std::floor(b.size.x * 0.5f), b.at.x + b.size.x}) xs.push_back({x, b.at.y, b.at.y + b.size.y, 7});
        for (float y : {b.at.y, b.at.y + std::floor(b.size.y * 0.5f), b.at.y + b.size.y}) ys.push_back({y, b.at.x, b.at.x + b.size.x, 7});
    }
}

// moves `lo` so one of the box's lines lands on the nearest mark within reach; false when none is
bool settle(float& lo, float len, const std::vector<Mark>& marks, float reach) {
    float mine[3] = {lo, lo + std::floor(len * 0.5f), lo + len};
    float best = reach, shift = 0.f;
    for (auto& m : marks)
        for (int j = 0; j < 3; j++)
            if ((m.lines & (1 << j)) && std::fabs(m.at - mine[j]) < best) {
                best = std::fabs(m.at - mine[j]);
                shift = m.at - mine[j];
            }
    if (best >= reach) return false;
    lo += shift;
    return true;
}

// the guide lines for every mark the box now sits on, drawn through the box and what it lines up with
void lineUp(Box b, const std::vector<Mark>& xs, const std::vector<Mark>& ys) {
    auto add = [&](bool vertical, float lo, float len, float spanLo, float spanHi, const std::vector<Mark>& marks) {
        float mine[3] = {lo, lo + std::floor(len * 0.5f), lo + len};
        for (auto& m : marks)
            for (int j = 0; j < 3; j++)
                if ((m.lines & (1 << j)) && std::fabs(m.at - mine[j]) < 0.5f) guides.push_back({vertical, m.at, std::min(m.from, spanLo), std::max(m.to, spanHi)});
    };
    add(true, b.at.x, b.size.x, b.at.y, b.at.y + b.size.y, xs);
    add(false, b.at.y, b.size.y, b.at.x, b.at.x + b.size.x, ys);
}

void moveHeld(ImVec2 m, bool free) {
    Pill& p = pills[size_t(held)];
    Box b = boxOf(p);
    ImVec2 at{m.x - grab.x, m.y - grab.y};
    std::vector<Mark> xs, ys;
    marksFor(held, xs, ys);
    if (!free) {
        float reach = 6.f * ui::scale();
        ImVec2 mid{std::floor(screen().x * 0.5f), std::floor(screen().y * 0.5f)};
        if (!settle(at.x, b.size.x, xs, reach) && gridOn) at.x = onGrid(at.x, mid.x);
        if (!settle(at.y, b.size.y, ys, reach) && gridOn) at.y = onGrid(at.y, mid.y);
    }
    at = keepOnScreen(at, b.size);
    centre(*p.place, at + b.size * 0.5f);
    lineUp({at, b.size, b.k}, xs, ys);
}

// the size follows how far the pulled corner went along the box's diagonal; near 100 % or another display's size it
// catches there
void resizeHeld(ImVec2 m, bool free) {
    Pill& p = pills[size_t(held)];
    Place& place = *p.place;
    float dx = (m.x - fixed.x) * pull.x, dy = (m.y - fixed.y) * pull.y;
    float ratio = (dx * startSize.x + dy * startSize.y) / std::max(1.f, startSize.x * startSize.x + startSize.y * startSize.y);
    int percent = std::clamp(int(std::round(float(startPercent) * ratio)), place.minSize, place.maxSize);
    if (!free) {
        std::vector<int> sizes{100};
        for (int j = 0; j < int(pills.size()); j++)
            if (j != held && usable(pills[size_t(j)])) sizes.push_back(pills[size_t(j)].place->size);
        for (int s : sizes)
            if (std::abs(percent - s) <= 2 && s >= place.minSize && s <= place.maxSize) {
                percent = s;
                break;
            }
    }
    resize(held, percent);
    ImVec2 size = p.size(place.scale());
    ImVec2 at{pull.x > 0.f ? fixed.x : fixed.x - size.x, pull.y > 0.f ? fixed.y : fixed.y - size.y};
    centre(place, at + size * 0.5f);
}

void nudge(int i, ImVec2 by) {
    Pill& p = pills[size_t(i)];
    Box b = boxOf(p);
    ImVec2 at = keepOnScreen(b.at + by, b.size);
    if (at.x == b.at.x && at.y == b.at.y) return;
    remember(i, nudgeRun);
    centre(*p.place, at + b.size * 0.5f);
    save(p);
    nudgedAt = ImGui::GetTime();
}

// the frame around a display: square like the menu, with a block in each corner to pull while it is picked
struct Frame {
    ImVec2 a, b;
};

Frame frameOf(const Box& box) {
    float grow = std::round(5.f * ui::scale());
    return {{box.at.x - grow, box.at.y - grow}, {box.end().x + grow, box.end().y + grow}};
}

ImVec2 cornerAt(const Frame& f, int c) { return {c & 1 ? f.b.x : f.a.x, c & 2 ? f.b.y : f.a.y}; }

int cornerUnder(const Frame& f, ImVec2 m) {
    float reach = 7.f * ui::scale();
    for (int c = 0; c < 4; c++) {
        ImVec2 p = cornerAt(f, c);
        if (std::fabs(m.x - p.x) <= reach && std::fabs(m.y - p.y) <= reach) return c;
    }
    return -1;
}

// a light line with a dark one beside it, which shows over a bright sky and a dark cave alike
void rule(ImDrawList* d, ImVec2 a, ImVec2 b, float alpha) {
    bool vertical = b.x - a.x <= 1.f;
    ImVec2 by = vertical ? ImVec2{1.f, 0.f} : ImVec2{0.f, 1.f};
    d->AddRectFilled(a + by, b + by, IM_COL32(0, 0, 0, int(70.f * alpha)));
    d->AddRectFilled(a, b, theme::text(0.28f * alpha));
}

void drawGrid(ImDrawList* d, float alpha) {
    ImVec2 s = screen();
    float step = gridStep(), mx = std::floor(s.x * 0.5f), my = std::floor(s.y * 0.5f);
    ImU32 c = theme::text(0.1f * alpha);
    for (float x = mx - std::floor(mx / step) * step; x < s.x; x += step) d->AddRectFilled({x, 0.f}, {x + 1.f, s.y}, c);
    for (float y = my - std::floor(my / step) * step; y < s.y; y += step) d->AddRectFilled({0.f, y}, {s.x, y + 1.f}, c);
}

void drawGuides(ImDrawList* d, float alpha) {
    for (auto& g : guides) {
        if (g.vertical) d->AddRectFilled({g.at, g.from}, {g.at + 1.f, g.to}, theme::accent(alpha));
        else d->AddRectFilled({g.from, g.at}, {g.to, g.at + 1.f}, theme::accent(alpha));
    }
}

float labelSize() { return 12.5f * ui::scale(); }

struct Tag {
    ImVec2 a, b;
    bool shown = false, plate = false;
};
std::vector<Tag> tags;

std::string tagText(const Pill& p) { return p.module->enabled() ? p.module->title() : i18n::fmt("{} (off)", p.module->title()); }

std::string percentText(const Pill& p) { return std::to_string(p.place->size.load()) + " %"; }

// A display's name sits above its frame, or below it where there is no room above. A name that would cover another
// display or name stays out; the picked and the hovered display always show theirs, on a plate where it covers some.
void placeTags(const std::vector<Box>& boxes, int hot) {
    float sc = ui::scale(), size = labelSize(), gap = std::round(3.f * sc), edge = std::round(4.f * sc);
    ImVec2 s = screen();
    tags.assign(pills.size(), {});
    auto clear = [&](ImVec2 a, ImVec2 b, size_t self) {
        if (a.y < 0.f || b.y > s.y) return false;
        for (size_t j = 0; j < pills.size(); j++) {
            if (j == self || !usable(pills[j])) continue;
            Frame f = frameOf(boxes[j]);
            if (overlaps(a, b, f.a, f.b) || (tags[j].shown && overlaps(a, b, tags[j].a, tags[j].b))) return false;
        }
        return true;
    };
    auto place = [&](int i) {
        if (i < 0 || tags[size_t(i)].shown || !usable(pills[size_t(i)])) return;
        const Pill& p = pills[size_t(i)];
        ImVec2 t = theme::regular()->CalcTextSizeA(size, FLT_MAX, 0.f, tagText(p).c_str());
        if (i == selected) t.x += std::round(6.f * sc) + theme::mono()->CalcTextSizeA(size, FLT_MAX, 0.f, percentText(p).c_str()).x;
        Frame f = frameOf(boxes[size_t(i)]);
        float x = std::round(std::clamp(f.a.x, edge, std::max(edge, s.x - t.x - edge)));
        ImVec2 above{x, std::round(f.a.y - t.y - gap)}, below{x, std::round(f.b.y + gap)};
        Tag& tag = tags[size_t(i)];
        for (ImVec2 a : {above, below})
            if (clear(a, a + t, size_t(i))) {
                tag = {a, a + t, true, false};
                return;
            }
        if (i != selected && i != hot) return;
        ImVec2 a = above.y >= 0.f ? above : below;
        tag = {a, a + t, true, true};
    };
    place(selected);
    place(hot);
    for (int i = 0; i < int(pills.size()); i++) place(i);
}

void drawPill(ImDrawList* d, int i, const Box& box, float alpha, bool hot, int hotCorner) {
    Pill& p = pills[size_t(i)];
    float sc = ui::scale();
    bool on = p.module->enabled(), picked = i == selected;
    Frame f = frameOf(box);
    if (hot || picked) d->AddRectFilled(f.a, f.b, theme::accent(0.07f * alpha));
    d->AddRect({f.a.x - 1.f, f.a.y - 1.f}, {f.b.x + 1.f, f.b.y + 1.f}, IM_COL32(0, 0, 0, int(90.f * alpha)));
    ImU32 edge = picked ? theme::accent(alpha) : hot ? theme::accent(0.75f * alpha) : theme::text(0.32f * alpha);
    d->AddRect(f.a, f.b, edge, 0.f, 0, picked ? std::max(1.f, std::round(1.5f * sc)) : 1.f);
    int from = d->VtxBuffer.Size;
    p.paint(d, box.at, box.k, alpha);
    dim(d, from, (on ? 1.f : 0.45f) * p.place->opacity);

    if (picked && grip != Grip::move) {
        float half = std::round(3.5f * sc);
        for (int c = 0; c < 4; c++) {
            ImVec2 q = cornerAt(f, c);
            ImVec2 a{q.x - half, q.y - half}, b{q.x + half + 1.f, q.y + half + 1.f};
            d->AddRectFilled({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, IM_COL32(0, 0, 0, int(200.f * alpha)));
            d->AddRectFilled(a, b, c == hotCorner ? theme::text(alpha) : theme::accent(alpha));
        }
    }

    const Tag& tag = tags[size_t(i)];
    if (!tag.shown) return;
    if (tag.plate) {
        float pad = std::round(3.f * sc);
        d->AddRectFilled({tag.a.x - pad, tag.a.y - 1.f}, {tag.b.x + pad, tag.b.y + 1.f}, theme::panel(0.92f * alpha));
    }
    std::string label = tagText(p);
    float size = labelSize();
    d->AddText(theme::regular(), size, tag.a, hot || picked ? theme::text(alpha) : theme::muted(alpha), label.c_str());
    if (!picked) return;
    float x = tag.a.x + theme::regular()->CalcTextSizeA(size, FLT_MAX, 0.f, label.c_str()).x + std::round(6.f * sc);
    d->AddText(theme::mono(), size, {x, tag.a.y}, theme::accent2(alpha), percentText(p).c_str());
}

// a small plate by the mouse with the size while a corner is pulled
void sizeBadge(ImDrawList* d, ImVec2 m, int percent, float alpha) {
    float sc = ui::scale(), size = 12.5f * sc;
    std::string text = std::to_string(percent) + " %";
    ImVec2 t = theme::mono()->CalcTextSizeA(size, FLT_MAX, 0.f, text.c_str());
    ImVec2 pad{std::round(6.f * sc), std::round(3.f * sc)};
    ImVec2 a{std::round(m.x + 14.f * sc), std::round(m.y + 14.f * sc)}, b{a.x + t.x + pad.x * 2.f, a.y + t.y + pad.y * 2.f};
    d->AddRectFilled(a, b, theme::panel(0.95f * alpha));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, IM_COL32(0, 0, 0, int(255.f * alpha)));
    d->AddText(theme::mono(), size, a + pad, theme::accent2(alpha), text.c_str());
}

constexpr ImGuiWindowFlags plainFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoScrollWithMouse;

constexpr const char* hintMove = "Drag a display to move it. Pull a corner or scroll over it to change its size.";
constexpr const char* hintKeys = "Arrow keys nudge, Ctrl places freely, right-click puts it back, Ctrl+Z undoes.";

// The toolbar: what the mouse does, the snapping and grid switches, undo and the way back to the menu. It sits at the
// top of the screen, or at the bottom while a display is in its way.
bool toolbar(float alpha, const std::vector<Box>& boxes) {
    float sc = ui::scale();
    ImFont* f = theme::regular();
    float ts = 13.5f * sc, ks = 12.5f * sc, pad = std::round(14.f * sc), gap = std::round(8.f * sc);
    const char* move = i18n::tr(hintMove);
    const char* keys = i18n::tr(hintKeys);
    ImVec2 t1 = f->CalcTextSizeA(ts, FLT_MAX, 0.f, move), t2 = f->CalcTextSizeA(ks, FLT_MAX, 0.f, keys);
    const char* snap = i18n::tr("Snap");
    const char* grid = i18n::tr("Grid");
    float sw = std::round(34.f * sc), lg = std::round(8.f * sc);
    ImVec2 undoBox = theme::buttonSize(i18n::tr("Undo")), doneBox = theme::buttonSize(i18n::tr("Done"));
    float row = f->CalcTextSizeA(ts, FLT_MAX, 0.f, snap).x + lg + sw + pad + f->CalcTextSizeA(ts, FLT_MAX, 0.f, grid).x + lg + sw + pad * 2.f +
                undoBox.x + gap + doneBox.x;
    float w = std::round(std::max({t1.x, t2.x, row}) + pad * 2.f);
    float h = std::round(theme::cardHeader() + pad + t1.y + 2.f * sc + t2.y + gap * 1.5f + doneBox.y + pad);
    ImVec2 s = screen();
    float x = std::floor((s.x - w) * 0.5f), top = std::floor(24.f * sc), bottom = std::floor(s.y - h - 24.f * sc);
    bool blocked = false;
    for (auto& box : boxes) blocked |= overlaps({x - 8.f * sc, top - 8.f * sc}, {x + w + 8.f * sc, top + h + 8.f * sc}, box.at, box.end());
    float want = blocked ? bottom : top;
    barY = barY < 0.f ? want : barY + (want - barY) * std::min(1.f, ImGui::GetIO().DeltaTime * 12.f);
    ImVec2 a{x, std::round(barY)}, b{a.x + w, a.y + h};

    ImGui::SetNextWindowPos(a);
    ImGui::SetNextWindowSize({w, h});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha * (grip != Grip::none ? 0.35f : 1.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    bool done = false;
    if (ImGui::Begin("##hud", nullptr, plainFlags)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        float y = theme::card(d, a, b, i18n::tr("HUD editor")) + pad;
        d->AddText(f, ts, {a.x + pad, y}, theme::text(0.9f), move);
        y += t1.y + 2.f * sc;
        d->AddText(f, ks, {a.x + pad, y}, theme::muted(1.f), keys);
        y = std::round(y + t2.y + gap * 1.5f);
        float cx = a.x + pad, mid = y + std::floor(doneBox.y * 0.5f);
        auto toggleAt = [&](const char* id, const char* label, bool& value) {
            d->AddText(f, ts, {cx, std::round(mid - ts * 0.62f)}, theme::text(0.9f), label);
            cx += f->CalcTextSizeA(ts, FLT_MAX, 0.f, label).x + lg;
            ImGui::SetCursorScreenPos({cx, std::round(mid - 9.f * sc)});
            if (theme::toggle(id, value, true)) {
                value = !value;
                savePrefs();
            }
            cx += sw + pad;
        };
        toggleAt("snap", snap, snapOn);
        toggleAt("grid", grid, gridOn);
        ImGui::SetCursorScreenPos({b.x - pad - doneBox.x - gap - undoBox.x, y});
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (history.empty() ? 0.4f : 1.f));
        if (theme::button("Undo")) undo();
        ImGui::PopStyleVar();
        ImGui::SetCursorScreenPos({b.x - pad - doneBox.x, y});
        done = theme::button("Done");
        uiHot = ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    return done;
}

// The card under the picked display: its switch, size and opacity, and the way to its page in the menu.
// below the picked display and its name, else above or beside it, wherever it covers the least of the other displays
ImVec2 cardSpot(int i, const std::vector<Box>& boxes, ImVec2 size) {
    float gap = std::round(8.f * ui::scale());
    ImVec2 s = screen();
    Frame f = frameOf(boxes[size_t(i)]);
    const Tag& tag = tags[size_t(i)];
    float top = tag.shown ? std::min(f.a.y, tag.a.y) : f.a.y, bottom = tag.shown ? std::max(f.b.y, tag.b.y) : f.b.y;
    float x = std::clamp(f.a.x, gap, std::max(gap, s.x - size.x - gap)), y = std::clamp(f.a.y, gap, std::max(gap, s.y - size.y - gap));
    ImVec2 spots[] = {{x, bottom + gap}, {x, top - gap - size.y}, {f.b.x + gap, y}, {f.a.x - gap - size.x, y}};
    auto fits = [&](ImVec2 a) { return a.x >= gap && a.y >= gap && a.x + size.x <= s.x - gap && a.y + size.y <= s.y - gap; };
    auto covered = [&](ImVec2 a) {
        float area = 0.f;
        for (size_t j = 0; j < pills.size(); j++) {
            if (int(j) == i || !usable(pills[j])) continue;
            Frame o = frameOf(boxes[j]);
            float w = std::min(a.x + size.x, o.b.x) - std::max(a.x, o.a.x), h = std::min(a.y + size.y, o.b.y) - std::max(a.y, o.a.y);
            if (w > 0.f && h > 0.f) area += w * h;
        }
        return area;
    };
    ImVec2 best{x, y};
    float least = FLT_MAX;
    for (ImVec2 a : spots) {
        if (!fits(a)) continue;
        float area = covered(a);
        if (area < least) {
            least = area;
            best = a;
        }
    }
    return best;
}

void card(int i, const std::vector<Box>& boxes, float alpha, ImVec2& a, ImVec2& b) {
    Pill& p = pills[size_t(i)];
    float sc = ui::scale();
    float w = std::round(250.f * sc), pad = std::round(12.f * sc);
    float h = cardTall > 0.f ? cardTall : std::round(200.f * sc);
    ImVec2 at = cardSpot(i, boxes, {w, h});
    a = {std::round(at.x), std::round(at.y)};
    b = {a.x + w, a.y + h};

    ImGui::SetNextWindowPos(a);
    ImGui::SetNextWindowSize({w, h});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.f, std::round(4.f * sc)});
    if (ImGui::Begin("##hud_card", nullptr, plainFlags)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        float top = theme::card(d, a, b, p.module->title().c_str());
        ImGui::SetCursorScreenPos({a.x + pad, top + pad});
        Module* m = p.module;
        if (theme::toggleRow("On", m->enabled())) m->setEnabled(!m->enabled());
        Place& place = *p.place;
        int size = place.size;
        if (theme::slider("Size", &size, place.minSize, place.maxSize, "%d %%")) {
            remember(i, sliderRun);
            resize(i, size);
            save(p);
        }
        int percent = int(std::round(place.opacity * 100.f));
        if (theme::slider("Opacity", &percent, 20, 100, "%d %%")) {
            remember(i, sliderRun);
            place.opacity = float(percent) / 100.f;
            save(p);
        }
        ImGui::Dummy({0.f, 2.f * sc});
        ImVec2 row = ImGui::GetCursorScreenPos();
        ImVec2 open = theme::buttonSize(i18n::tr("Settings"));
        if (theme::button("Put back")) putBack(i);
        ImGui::SetCursorScreenPos({b.x - pad - open.x - 1.f, row.y});
        if (theme::button("Settings")) {
            theme::show(m);
            edit(false);
        }
        cardTall = std::round(ImGui::GetItemRectMax().y + pad - a.y);
        uiHot |= ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive();
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
}

// the display or the corner of the picked one under the mouse, the topmost first
struct Hover {
    int pill = -1, corner = -1;
};

Hover hoverAt(ImVec2 m, const std::vector<Box>& boxes) {
    Hover h;
    if (selected >= 0) h.corner = cornerUnder(frameOf(boxes[size_t(selected)]), m);
    if (h.corner >= 0) return h;
    for (int i = int(pills.size()) - 1; i >= 0; i--) {
        Frame f = frameOf(boxes[size_t(i)]);
        if (usable(pills[size_t(i)]) && inside(m, f.a, f.b)) {
            h.pill = i;
            break;
        }
    }
    return h;
}

void take(Hover h, ImVec2 m, const std::vector<Box>& boxes) {
    if (h.corner >= 0) {
        held = selected;
        Box b = boxes[size_t(held)];
        pull = {h.corner & 1 ? 1.f : -1.f, h.corner & 2 ? 1.f : -1.f};
        fixed = {pull.x > 0.f ? b.at.x : b.end().x, pull.y > 0.f ? b.at.y : b.end().y};
        startSize = b.size;
        startPercent = pills[size_t(held)].place->size;
        grip = Grip::resize;
    } else if (h.pill >= 0) {
        held = selected = h.pill;
        grab = m - boxes[size_t(held)].at;
        grip = Grip::move;
    } else {
        selected = -1;
        return;
    }
    taken = stepOf(held);
    dragging = false;
}

void letGo() {
    if (!same(taken, stepOf(held))) {
        keep(taken);
        runKind = oneShot;
    }
    save(pills[size_t(held)]);
    grip = Grip::none;
    held = -1;
}

// 5 % a notch, 1 % with Shift
void scroll(int i, float wheel, bool fine) {
    Place& place = *pills[size_t(i)].place;
    int step = fine ? 1 : 5;
    int percent = std::clamp((int(std::round(float(place.size) / float(step))) + (wheel > 0.f ? 1 : -1)) * step, place.minSize, place.maxSize);
    selected = i;
    if (percent == place.size) return;
    remember(i, wheelRun);
    resize(i, percent);
    save(pills[size_t(i)]);
}

void keys(std::vector<Box>& boxes) {
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) undo();
    if (selected < 0 || grip != Grip::none) return;
    float step = ImGui::GetIO().KeyShift ? 10.f : 1.f;
    ImVec2 by{0.f, 0.f};
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) by.x -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) by.x += step;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) by.y -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) by.y += step;
    if (by.x != 0.f || by.y != 0.f) nudge(selected, by);
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) putBack(selected);
    boxes[size_t(selected)] = boxOf(pills[size_t(selected)]);
    if (ImGui::GetTime() - nudgedAt >= 0.6) return;
    std::vector<Mark> xs, ys;
    marksFor(selected, xs, ys);
    lineUp(boxes[size_t(selected)], xs, ys);
}

void backdrop(ImDrawList* d, float alpha) {
    ImVec2 s = screen(), mid{std::floor(s.x * 0.5f), std::floor(s.y * 0.5f)};
    d->AddRectFilled({0.f, 0.f}, s, IM_COL32(0, 0, 0, int(70.f * alpha)));
    if (gridOn) drawGrid(d, alpha);
    rule(d, {mid.x, 0.f}, {mid.x + 1.f, s.y}, alpha);
    rule(d, {0.f, mid.y}, {s.x, mid.y + 1.f}, alpha);
}

void editor() {
    auto& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 0.f || io.DisplaySize.y <= 0.f) return;
    readPrefs();
    shown = std::min(1.f, shown + io.DeltaTime / 0.15f);
    float alpha = smooth(shown);
    guides.clear();
    if (selected >= int(pills.size()) || (selected >= 0 && !usable(pills[size_t(selected)]))) selected = -1;

    std::vector<Box> boxes, shownBoxes;
    for (auto& p : pills) {
        boxes.push_back(usable(p) ? boxOf(p) : Box{});
        if (usable(p)) shownBoxes.push_back(boxes.back());
    }
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    backdrop(d, alpha);
    bool done = toolbar(alpha, shownBoxes);
    ImVec2 cardA{}, cardB{}, m = io.MousePos;
    bool hasCard = selected >= 0 && grip == Grip::none;
    placeTags(boxes, -1);
    if (hasCard) card(selected, boxes, alpha, cardA, cardB);
    bool blocked = done || !open || uiHot || (hasCard && inside(m, cardA, cardB));

    Hover h = blocked || grip != Grip::none ? Hover{} : hoverAt(m, boxes);
    if (h.corner >= 0) ImGui::SetMouseCursor(h.corner == 0 || h.corner == 3 ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW);
    else if (h.pill >= 0 || grip == Grip::move) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (grip == Grip::none && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) take(h, m, boxes);
    if (grip == Grip::none && h.pill >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        selected = h.pill;
        putBack(h.pill);
    }
    if (grip == Grip::none && h.pill >= 0 && io.MouseWheel != 0.f) scroll(h.pill, io.MouseWheel, io.KeyShift);

    if (grip != Grip::none) {
        dragging = dragging || ImGui::IsMouseDragging(ImGuiMouseButton_Left);
        if (dragging) {
            if (grip == Grip::move) moveHeld(m, io.KeyCtrl || !snapOn);
            else resizeHeld(m, io.KeyCtrl || !snapOn);
            boxes[size_t(held)] = boxOf(pills[size_t(held)]);
        }
        if (grip == Grip::resize) sizeBadge(ImGui::GetForegroundDrawList(), m, pills[size_t(held)].place->size, alpha);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || done || !open) letGo();
    }
    keys(boxes);

    placeTags(boxes, h.pill);
    for (int i = 0; i < int(pills.size()); i++)
        if (usable(pills[size_t(i)]) && i != selected) drawPill(d, i, boxes[size_t(i)], alpha, i == h.pill, -1);
    if (selected >= 0) drawPill(d, selected, boxes[size_t(selected)], alpha, selected == h.pill, h.corner);
    drawGuides(d, alpha);
    if (done) open = false;
}

// The display a menu slider changes, at its real spot behind the see-through menu. A display that draws itself hands
// back at once when the slider is let go, one that shows nothing right now fades.
void preview() {
    int want = asked ? indexOf(asked) : -1;
    asked = nullptr;
    float dt = ImGui::GetIO().DeltaTime;
    if (want >= 0) {
        previewed = want;
        peek = std::min(1.f, peek + dt / 0.15f);
    } else if (previewed >= 0) {
        const Module* m = pills[size_t(previewed)].module;
        peek = m->enabled() && m->draws() ? 0.f : std::max(0.f, peek - dt / 0.15f);
    }
    if (previewed < 0 || peek <= 0.f || open || !ui::menuOpen()) {
        previewed = -1;
        peek = 0.f;
        return;
    }
    Pill& p = pills[size_t(previewed)];
    Box box = boxOf(p);
    float alpha = smooth(peek);
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    Frame f = frameOf(box);
    d->AddRect(f.a, f.b, theme::accent(0.45f * alpha));
    int from = d->VtxBuffer.Size;
    p.paint(d, box.at, box.k, alpha);
    dim(d, from, p.place->opacity);
}

}

bool Place::visible() const {
#ifdef FACET_SHOTS
    return true;
#else
    if (showInMenus.load(std::memory_order_relaxed) || ui::menuOpen()) return true;
    return !input::menuScreen(unsigned(hideDelayMs.load(std::memory_order_relaxed)));
#endif
}

float Place::scale() const { return ui::scale() * float(size.load()) / 100.f; }

void Place::load(const nlohmann::json& s) {
    float px = config::read(s, "hudX", -1.f), py = config::read(s, "hudY", -1.f);
    bool ok = px >= 0.f && px <= 1.f && py >= 0.f && py <= 1.f;
    x = ok ? px : -1.f;
    y = ok ? py : -1.f;
    opacity = std::clamp(config::read(s, "opacity", 1.f), 0.2f, 1.f);
    size = std::clamp(config::read(s, "size", 100), minSize, maxSize);
    numberScale = std::clamp(config::read(s, "numScale", 100), 60, 160);
    textScale = std::clamp(config::read(s, "textScale", 100), 60, 160);
    if (auto it = s.find("showInMenus"); it != s.end() && it->is_boolean()) showInMenus = it->get<bool>();
    else if (auto it = s.find("hideScreens"); it != s.end() && it->is_boolean()) showInMenus = !it->get<bool>();
    else showInMenus = false;
    hideDelayMs = std::clamp(config::read(s, "hideDelayMs", 0), 0, 1000);
}

void Place::store(nlohmann::json& s) const {
    s["hudX"] = x.load();
    s["hudY"] = y.load();
    s["opacity"] = opacity.load();
    s["size"] = size.load();
    if (kinds & HasNumbers) s["numScale"] = numberScale.load();
    if (kinds & HasText) s["textScale"] = textScale.load();
    s["showInMenus"] = showInMenus.load();
    s["hideDelayMs"] = hideDelayMs.load();
    s.erase("hideScreens");
}

ImVec2 Place::at(ImVec2 size, ImVec2 fallback) const {
    if (!moved()) return keepOnScreen(fallback, size);
    ImVec2 s = screen();
    return keepOnScreen({x * s.x - size.x * 0.5f, y * s.y - size.y * 0.5f}, size);
}

void add(Pill pill) { pills.push_back(std::move(pill)); }

bool has(const Module* m) {
    return std::ranges::any_of(pills, [&](const Pill& p) { return p.module == m; });
}

bool editing() { return open; }

void edit(bool on) { open = on; }

void frame() {
    bool now = open;
    if (now != wasOpen) {
        if (!now && held >= 0) save(pills[size_t(held)]);
        if (!now) selected = -1;
        history.clear();
        runKind = oneShot;
        grip = Grip::none;
        held = -1;
        barY = -1.f;
        uiHot = false;
        wasOpen = now;
    }
    preview();
    if (!now) {
        shown = 0.f;
        return;
    }
    editor();
}

const Module* previewing() { return previewed >= 0 ? pills[size_t(previewed)].module : nullptr; }

void dim(ImDrawList* d, int from, float opacity) {
    if (opacity >= 0.999f) return;
    for (int i = from; i < d->VtxBuffer.Size; i++) {
        ImU32& c = d->VtxBuffer[i].col;
        uint32_t a = (c >> IM_COL32_A_SHIFT) & 0xFF;
        c = (c & ~IM_COL32_A_MASK) | (ImU32(float(a) * std::clamp(opacity, 0.f, 1.f) + 0.5f) << IM_COL32_A_SHIFT);
    }
}

bool slider(Place& place, const char* label, int* value, int min, int max, const char* format) {
    bool changed = theme::slider(label, value, min, max, format, true);
    if (ImGui::GetActiveID() == ImGui::GetID(label)) asked = &place;
    return changed;
}

void settings(Place& place) {
    int i = indexOf(&place);
    if (i < 0) return;
    float sc = ui::scale();
    bool changed = false;
    int size = place.size;
    if (slider(place, "Size", &size, place.minSize, place.maxSize, "%d %%")) {
        place.size = size;
        changed = true;
    }
    if (place.kinds & HasNumbers) {
        int num = place.numberScale;
        if (slider(place, "Number size", &num, 60, 160, "%d %%")) {
            place.numberScale = num;
            changed = true;
        }
    }
    if (place.kinds & HasText) {
        int txt = place.textScale;
        if (slider(place, "Letter size", &txt, 60, 160, "%d %%")) {
            place.textScale = txt;
            changed = true;
        }
    }
    int percent = int(std::round(place.opacity * 100.f));
    if (slider(place, "Opacity", &percent, 20, 100, "%d %%")) {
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
    if (theme::button(move)) {
        edit(true);
        selected = i;
    }
    ImGui::Dummy({0.f, 4.f * sc});
    bool inMenus = place.showInMenus.load(std::memory_order_relaxed);
    if (theme::toggleRow("Show in Minecraft menus", inMenus)) {
        place.showInMenus.store(!inMenus, std::memory_order_relaxed);
        changed = true;
    }
    theme::tooltip("Shows this overlay on the title screen, pause menu, settings and inventory. Off by default.");
    if (!place.showInMenus.load(std::memory_order_relaxed)) {
        int delay = place.hideDelayMs.load(std::memory_order_relaxed);
        if (theme::slider("Hide delay", &delay, 0, 1000, "%d ms")) {
            place.hideDelayMs.store(delay, std::memory_order_relaxed);
            changed = true;
        }
        theme::tooltip("How long a Minecraft screen such as pause or the inventory shows before this overlay goes. At 0 ms it goes the moment you press Esc.");
    }
    if (changed) save(pills[size_t(i)]);
}

}

static const i18n::Entry german[] = {
    {"HUD editor", "HUD-Editor"},
    {"Drag a display to move it. Pull a corner or scroll over it to change its size.",
     "Zieh eine Anzeige, um sie zu verschieben. Zieh an einer Ecke oder scroll darüber, um ihre Größe zu ändern."},
    {"Arrow keys nudge, Ctrl places freely, right-click puts it back, Ctrl+Z undoes.",
     "Pfeiltasten schieben fein, Strg platziert frei, Rechtsklick setzt zurück, Strg+Z macht rückgängig."},
    {"Snap", "Einrasten"},
    {"Grid", "Raster"},
    {"Undo", "Rückgängig"},
    {"Done", "Fertig"},
    {"{} (off)", "{} (aus)"},
    {"On", "An"},
    {"Size", "Größe"},
    {"Number size", "Zahlengröße"},
    {"Letter size", "Buchstabengröße"},
    {"Opacity", "Deckkraft"},
    {"Put back", "Zurücksetzen"},
    {"Settings", "Einstellungen"},
    {"Move on screen", "Verschieben"},
    {"Reset", "Zurücksetzen"},
    {"Position", "Position"},
    {"Show in Minecraft menus", "In Minecraft-Menüs anzeigen"},
    {"Hide delay", "Ausblenden nach"},
    {"How long a Minecraft screen such as pause or the inventory shows before this overlay goes. At 0 ms it goes the moment you press Esc.",
     "Wie lange ein Minecraft-Bildschirm wie Pause oder Inventar offen ist, bevor diese Anzeige verschwindet. Bei 0 ms verschwindet sie, sobald du Esc drückst."},
    {"Shows this overlay on the title screen, pause menu, settings and inventory. Off by default.",
     "Zeigt dieses Overlay auch im Startmenü, Pausemenü, in den Einstellungen und im Inventar. Standardmäßig aus."},
};
static const i18n::Table table(german);
