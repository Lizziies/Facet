#include "ModuleList.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/PerThread.hpp"
#include "ui/Logo.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>

namespace {

constexpr const char* orders[] = {"Longest first", "A to Z", "By category"};
constexpr const char* cases[] = {"Normal", "small", "LARGE"};
constexpr const char* marks[] = {"No mark", "Dot", "Line"};
constexpr const char* colors[] = {"Normal", "Accent", "Fade", "By category", "Custom"};
constexpr int colorAt[] = {0, 1, 2, 4, 3};
enum Color { White, Accent, Fade, Custom, Category };
enum Mark { NoMark, Dot, Line };
constexpr size_t sampleRows = 6, mostRows = 40;

struct Group {
    const char* name;
    unsigned rgb;
};
constexpr Group groups[] = {{"Crystal", 0xE9A6FF}, {"Combat", 0xFF9A9A}, {"Totem", 0xFFD98A}, {"HUD", 0x9CCBFF}, {"Visual", 0x9BE8C4}, {"Utility", 0xD3D0DA}};

size_t groupOf(const Module* m) {
    const auto at = std::ranges::find(groups, m->category(), &Group::name);
    return at == std::end(groups) ? std::size(groups) - 1 : size_t(at - groups);
}

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

ImU32 fadeAt(float t) {
    float h, s, v;
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(theme::accent2(1.f));
    ImGui::ColorConvertRGBtoHSV(from.x, from.y, from.z, h, s, v);
    ImVec4 to{0.f, 0.f, 0.f, 1.f};
    ImGui::ColorConvertHSVtoRGB(std::fmod(h - 0.36f * t + 1.f, 1.f), std::max(s, 0.35f), v, to.x, to.y, to.z);
    return ImGui::ColorConvertFloat4ToU32(to);
}

std::string lettered(std::string text, int how) {
    if (how) std::ranges::transform(text, text.begin(), [how](unsigned char c) { return char(how == 1 ? std::tolower(c) : std::toupper(c)); });
    return text;
}

int keyOf(const Module* m) { return m->bind() ? m->bind() : m->holdKey(); }

}

ModuleList::ModuleList()
    : Module("Module List", "Lists the modules that are on. It takes as many lines as fit above the next display and says how many are left.") {
    present("Module List", "HUD", "list", "What is on, at a glance.");
    place_.grows = true;
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, false); }, hud::Kind::Growing});
}

void ModuleList::readSettings() {
    wordmark_ = setting("wordmark", true);
    helpers_ = setting("helpers", false);
    displays_ = setting("displays", true);
    keys_ = setting("keys", false);
    order_ = std::clamp(setting("order", 0), 0, int(std::size(orders)) - 1);
    letters_ = std::clamp(setting("letters", 0), 0, int(std::size(cases)) - 1);
    color_ = std::clamp(setting("color", -1), -1, int(Category));
    own_.load(settings(), "colorCustom");
    mark_ = std::clamp(setting("mark", -1), -1, int(Line));
    join_ = std::clamp(setting("join", -1), -1, 1);
    most_ = std::clamp(setting("most", 0), 0, int(mostRows));
    hidden_ = setting("hidden", std::vector<std::string>{});
    changed_++;
    place_.load(settings());
}

int ModuleList::color(bool boxed) const { return color_ >= 0 ? color_.load() : boxed ? int(White) : int(Accent); }

int ModuleList::markOf(bool joined) const { return mark_ >= 0 ? mark_.load() : joined && place_.face().style != look::Card ? int(Dot) : int(NoMark); }

ModuleList::Sizes ModuleList::sizes(float k) const {
    const look::Look& l = place_.face();
    const float room = float(l.room) / 100.f;
    Sizes z{look::title(l, 14.5f * k * l.grown * place_.textMul()), look::words(l, 11.5f * k * l.grown * place_.textMul())};
    const float letters = z.type.base - z.type.top;
    z.boxed = l.rows && l.boxAlpha > 0;
    z.joined = z.boxed && (join_ < 0 ? l.joined : join_ == 1);
    z.rowH = std::round(letters + (z.joined ? 14.f : z.boxed ? float(l.line) * room : 12.f) * k);
    z.gap = z.joined ? 0.f : z.boxed ? std::round(float(l.gap) * (l.style > look::Soft ? 1.f : 0.7f) * k) : std::round(k);
    z.padX = z.boxed ? std::round((l.style > look::Soft ? float(l.side) : 13.f) * k * room) : 0.f;
    z.padY = z.joined ? std::round(7.f * k * room) : 0.f;
    z.mark = markOf(z.joined) == NoMark ? 0.f : std::round(z.boxed && !z.joined ? 11.f * k : 13.f * k);
    z.markH = std::round(11.f * k);
    z.markGap = std::round(9.f * k);
    return z;
}

bool ModuleList::listed(const Module* m) const {
    if (m == this || !m->loaded() || !m->listed() || (!helpers_ && m->startsEnabled()) || (!displays_ && hud::has(m))) return false;
    return std::ranges::find(hidden_, m->name()) == hidden_.end();
}

const std::vector<ModuleList::Row>& ModuleList::rows(const Sizes& z) const {
    const auto& all = modules::all();
    uint64_t now = changed_;
    auto mix = [&now](uint64_t v) { now = (now ^ v) * 1099511628211ull; };
    for (uint64_t v : {uint64_t(z.type.font->FontId), uint64_t(z.side.font->FontId), uint64_t(std::bit_cast<uint32_t>(z.type.size)), uint64_t(std::bit_cast<uint32_t>(z.padX)),
                       uint64_t(std::bit_cast<uint32_t>(z.mark)), uint64_t(i18n::current()), uint64_t(all.size())})
        mix(v);
    for (const Module* m : all) mix(uint64_t(keys_ ? keyOf(m) : 0) << 2 | uint64_t(m->loaded()) << 1 | uint64_t(m->works()));
    if (std::exchange(rowsFor_, now) == now) return rows_;
    rows_.clear();
    for (size_t i = 0; i < all.size(); i++) {
        const Module* m = all[i];
        if (!listed(m) || !m->works()) continue;
        Row r{m, i, lettered(m->title(), letters_), keys_ && keyOf(m) ? theme::keyName(keyOf(m)) : std::string{}};
        r.textW = look::width(z.type, r.text);
        const float key = r.key.empty() ? 0.f : look::width(z.side, r.key) + std::round(z.type.size * 0.5f);
        r.width = std::round(r.textW + key + z.padX * 2.f + z.mark);
        r.hue = theme::rgba(groups[groupOf(m)].rgb, 1.f);
        rows_.push_back(std::move(r));
    }
    std::ranges::stable_sort(rows_, [this](const Row& a, const Row& b) {
        if (order_ == 2 && groupOf(a.module) != groupOf(b.module)) return groupOf(a.module) < groupOf(b.module);
        return order_ == 1 ? a.module->title() < b.module->title() : a.width > b.width;
    });
    return rows_;
}

std::string ModuleList::more(size_t left) const { return i18n::fmt("+{} more", left); }

size_t ModuleList::most(const Sizes& z, float k) const {
    const size_t asked = most_ ? size_t(most_) : mostRows + size_t(20);
    if (hud::alone()) return std::min(asked, sampleRows);
    const float share = k / std::max(0.01f, place_.scale());
    const float free = hud::roomFor(place_, spot({}), 90.f * place_.scale()) * share - (wordmark_ ? z.markH + z.markGap : 0.f) - z.padY * 2.f;
    return std::clamp(size_t(std::max(0.f, (free + z.gap) / (z.rowH + z.gap))), size_t(1), asked);
}

ImVec2 ModuleList::measure(const Sizes& z, float k) const {
    const auto& list = rows(z);
    const bool any = std::ranges::any_of(list, [](const Row& r) { return r.module->active(); });
    const size_t room = most(z, k);
    size_t n = 0;
    float w = wordmark_ ? std::round(logo::width(z.markH)) : 0.f;
    for (auto& r : list) {
        if (any ? !r.module->active() : n >= sampleRows) continue;
        if (++n <= room) w = std::max(w, r.width);
    }
    const float lines = float(std::clamp(n, size_t(1), room));
    return {w, std::round((wordmark_ ? z.markH + z.markGap : 0.f) + z.padY * 2.f + z.rowH * lines + z.gap * (lines - 1.f))};
}

ImVec2 ModuleList::spot(ImVec2 size) const { return {std::floor(ImGui::GetIO().DisplaySize.x - size.x - look::margin()), look::margin()}; }

void ModuleList::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool live) const {
    const look::Look& l = place_.face();
    const Sizes z = sizes(k);
    const auto& list = rows(z);
    const ImVec2 all = measure(z, k);
    const bool placed = place_.moved() && !hud::alone();
    const bool right = placed ? place_.x >= 0.5f : at.x + all.x * 0.5f > hud::middle().x, up = placed && place_.y >= 0.5f;
    const float edge = right ? at.x + all.x : at.x;
    float y = up ? at.y + all.y : at.y;
    if (wordmark_) {
        const float w = logo::width(z.markH);
        logo::draw(d, {std::round(right ? edge - w : edge), std::round(up ? y - z.markH : y)}, z.markH, alpha, true);
        y += up ? -(z.markH + z.markGap) : z.markH + z.markGap;
    }

    struct Shown {
        const Row* row;
        float ease;
    };
    auto& shown = perThread<std::vector<Shown>, struct ShownRows>();
    shown.clear();
    const bool any = std::ranges::any_of(list, [](const Row& r) { return r.module->active(); });
    const size_t room = most(z, k);
    for (const Row& r : list) {
        if (!live && (any ? !r.module->active() : shown.size() >= sampleRows)) continue;
        const float t = live ? (r.index < shown_.size() ? shown_[r.index] : 0.f) : 1.f;
        if (t > 0.f) shown.push_back({&r, t * t * (3.f - 2.f * t)});
    }
    if (shown.empty()) return;
    Row rest{};
    if (shown.size() > room) {
        rest.text = more(shown.size() - room + 1);
        rest.textW = look::width(z.type, rest.text);
        rest.width = std::round(rest.textW + z.padX * 2.f + z.mark);
        shown.resize(room);
        shown.back() = {&rest, 1.f};
    }

    if (z.joined) {
        float w = 0.f, h = z.padY * 2.f;
        for (auto& s : shown) {
            w = std::max(w, s.row->width * s.ease);
            h += z.rowH * s.ease;
        }
        w = std::round(w);
        h = std::round(h);
        look::Box box{{right ? edge - w : edge, up ? y - h : y}, {right ? edge : edge + w, up ? y : y + h}};
        box.right = right;
        box.strip = true;
        look::box(d, l, box, k, alpha * shown.front().ease);
        y += up ? -z.padY : z.padY;
    }
    const int picked = color(z.boxed), mark = markOf(z.joined);
    int lit = 0;
    for (auto& s : shown) {
        const Row& r = *s.row;
        const float a = alpha * s.ease, slide = std::round((1.f - s.ease) * r.width * 0.5f);
        const float x0 = right ? edge - r.width + slide : edge - slide, x1 = x0 + r.width, top = std::round(up ? y - z.rowH : y);
        if (z.boxed && !z.joined) {
            look::Box box{{x0, top}, {x1, top + z.rowH}};
            box.right = right;
            box.strip = true;
            box.round = l.style > look::Soft ? 1.f : 0.85f;
            look::box(d, l, box, k, a);
        }
        const float middle = top + z.rowH * 0.5f;
        const ImU32 hue = r.module ? r.hue : look::quiet(l, z.boxed);
        if (mark == Dot) {
            const float dot = std::max(1.5f, 2.4f * k);
            d->AddCircleFilled({right ? x1 - z.padX - dot : x0 + z.padX + dot, middle}, dot, look::fade(picked == Category ? hue : theme::accent(1.f), a));
        } else if (mark == Line) {
            const float wide = std::max(2.f, std::round(2.5f * k)), x = right ? x1 - (z.boxed ? z.padX * 0.55f : 0.f) - wide : x0 + (z.boxed ? z.padX * 0.55f : 0.f);
            const float inside = z.boxed && !z.joined ? std::round(z.rowH * 0.22f) : 0.f;
            d->AddRectFilled({std::round(x), top + inside}, {std::round(x) + wide, top + z.rowH - inside + (z.boxed ? 0.f : z.gap)}, look::fade(picked == Category ? hue : theme::accent(1.f), a));
        }
        const ImU32 ink = !r.module         ? look::quiet(l, z.boxed)
                          : picked == White ? look::ink(l, z.boxed)
                                              : look::legible(l, z.boxed, picked == Accent     ? theme::accent2(1.f)
                                                                          : picked == Custom   ? theme::rgba(own_.rgb(), 1.f)
                                                                          : picked == Category ? hue
                                                                                               : fadeAt(std::min(1.f, float(lit) / 9.f)));
        const float text = right ? x1 - z.padX - z.mark - r.textW : x0 + z.padX + z.mark;
        look::put(d, l, z.type, {text, middle}, ink, r.text, k, a);
        if (!r.key.empty()) look::put(d, l, z.side, {right ? x0 + z.padX : x1 - z.padX - look::width(z.side, r.key), middle}, look::quiet(l, z.boxed), r.key, k, a * 0.85f);
        y += (up ? -1.f : 1.f) * (z.rowH + z.gap) * s.ease;
        lit++;
    }
}

uint64_t ModuleList::print(const Sizes& z, ImVec2 at, ImVec2 size, float k) const {
    Print p;
    p.add(rowsFor_, look::changes(), theme::accent(1.f), theme::accent2(1.f), ImGui::GetIO().Fonts->TexData->UniqueID, ImGui::GetIO().DisplaySize.x);
    p.add(at.x, at.y, size.x, size.y, k, place_.x.load(), place_.y.load(), place_.opacity.load(), most(z, k));
    p.add(color_.load(), own_.rgb(), mark_.load(), join_.load(), int(wordmark_.load()), z.rowH, z.gap, z.padY, z.side.size);
    for (float t : shown_) p.add(t);
    return p.value();
}

void ModuleList::onFrame(ImDrawList* draw) {
    if (!place_.visible()) return;
    const auto& all = modules::all();
    shown_.resize(all.size(), 0.f);
    const float step = client::schemeChoice().motion ? ImGui::GetIO().DeltaTime / 0.16f : 1.f;
    bool moving = false;
    for (size_t i = 0; i < all.size(); i++) {
        shown_[i] = approach(shown_[i], all[i]->active() ? 1.f : 0.f, step);
        moving |= shown_[i] > 0.f && shown_[i] < 1.f;
    }
    const float k = place_.scale();
    const Sizes z = sizes(k);
    const ImVec2 size = measure(z, k), at = place_.at(size, spot(size));
    const uint64_t key = moving ? 0 : print(z, at, size, k);
    if (key && kept_.draw(draw, key)) return;
    const int from = draw->VtxBuffer.Size;
    if (key) kept_.begin(draw);
    paint(draw, at, k, 1.f, true);
    hud::dim(draw, from, place_.opacity);
    if (key) kept_.keep(draw, key);
}

void ModuleList::drawText() {
    const look::Look& face = place_.face();
    const bool boxed = face.rows && face.boxAlpha > 0;
    number("At most", most_, "most", 0, int(mostRows), most_ ? "%d lines" : "What fits", "What does not fit is counted in the last line.", &place_);
    theme::heading("Text");
    theme::name("Color");
    int chosen = int(std::ranges::find(colorAt, color(boxed)) - colorAt);
    if (theme::ownChips("color", colors, chosen, own_)) {
        color_ = colorAt[chosen];
        settings()["color"] = color_.load();
        if (color_ == Custom) own_.store(settings(), "colorCustom");
        saved();
    }
    theme::gap();
    if (pick("Upper or lower case", "letters", cases, letters_)) changed_++;
    if (pick("Order", "order", orders, order_)) changed_++;
    if (flag("Show the key", keys_, "keys", "The key that switches the module, or that you hold to use it.")) changed_++;
}

void ModuleList::drawSettings() {
    theme::heading("What is listed");
    if (flag("Displays", displays_, "displays", "FPS, Ping, Keystrokes and the others you see on the screen anyway.")) changed_++;
    if (flag("Server Lag Fix and Settings Guard", helpers_, "helpers", "Both are on from the start and work in the background.")) changed_++;
    for (const Module* m : modules::all()) {
        if (m == this || !m->active() || (!helpers_ && m->startsEnabled()) || (!displays_ && hud::has(m))) continue;
        const auto at = std::ranges::find(hidden_, m->name());
        const bool in = at == hidden_.end();
        if (!theme::toggleRow(m->title().c_str(), in)) continue;
        if (in) hidden_.push_back(m->name());
        else hidden_.erase(at);
        settings()["hidden"] = hidden_;
        changed_++;
        saved();
        break;
    }
}

void ModuleList::drawRare() {
    const look::Look& face = place_.face();
    const bool boxed = face.rows && face.boxAlpha > 0, joined = join_ < 0 ? face.joined : join_ == 1;
    flag("Facet wordmark on top", wordmark_, "wordmark");
    theme::name("Mark beside the name");
    int mark = markOf(boxed && joined);
    if (theme::chips("mark", marks, mark)) {
        mark_ = mark;
        settings()["mark"] = mark;
        saved();
    }
    theme::gap();
    if (!boxed || !theme::toggleRow("One box around the whole list", joined)) return;
    join_ = joined ? 0 : 1;
    settings()["join"] = join_.load();
    saved();
}

static const i18n::Entry german[] = {
    {"What is on, at a glance.", "Was an ist, auf einen Blick."},
    {"Lists the modules that are on. It takes as many lines as fit above the next display and says how many are left.",
     "Zeigt, welche Module an sind. Die Liste nimmt so viele Zeilen, wie bis zur nächsten Anzeige passen, und sagt, wie viele noch fehlen."},
    {"Order", "Reihenfolge"},
    {"Longest first", "Längste zuerst"},
    {"A to Z", "A bis Z"},
    {"By category", "Nach Kategorie"},
    {"Upper or lower case", "Schreibweise"},
    {"Normal", "Normal"},
    {"small", "klein"},
    {"LARGE", "GROSS"},
    {"Show the key", "Taste zeigen"},
    {"The key that switches the module, or that you hold to use it.", "Die Taste, die das Modul umschaltet oder die du dafür hältst."},
    {"At most", "Höchstens"},
    {"%d lines", "%d Zeilen"},
    {"What fits", "Was passt"},
    {"What does not fit is counted in the last line.", "Was nicht passt, wird in der letzten Zeile gezählt."},
    {"+{} more", "+{} weitere"},
    {"Fade", "Verlauf"},
    {"Mark beside the name", "Zeichen neben dem Namen"},
    {"No mark", "Keins"},
    {"Dot", "Punkt"},
    {"Line", "Strich"},
    {"One box around the whole list", "Eine Box um die ganze Liste"},
    {"Facet wordmark on top", "Facet-Schriftzug oben"},
    {"What is listed", "Was in der Liste steht"},
    {"Displays", "Anzeigen"},
    {"FPS, Ping, Keystrokes and the others you see on the screen anyway.", "FPS, Ping, Keystrokes und die anderen, die du ohnehin auf dem Bildschirm siehst."},
    {"Server Lag Fix and Settings Guard", "Server Lag Fix und Settings Guard"},
    {"Both are on from the start and work in the background.", "Beide sind von Anfang an an und arbeiten im Hintergrund."},
};
static const i18n::Table table(german);
