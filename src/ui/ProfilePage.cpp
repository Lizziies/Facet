#include "ProfilePage.hpp"
#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Clipboard.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Scheme.hpp"
#include "modules/Profiles.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace profilepage {

namespace {

using json = nlohmann::json;

// a name of 24 characters in up to four bytes each, and room for a whole video description with a code in it
char newName[100];
char renameTo[100];
char pasteText[8192];

int opened = -1, renaming = -1, removing = -1;
double removeAsked = -10.0;

// whether the active profile still matches the running setup, checked a few times a second
double checkedAt = -10.0;
bool edited = false;

std::string copied;

std::string readFrom;
profiles::Pasted pasted;
profiles::Change change;
unsigned take = 0;
double comparedAt = -10.0;
unsigned clipSeen = 0;

std::string said;
double saidAt = -10.0;

constexpr unsigned outline = 0x050406;

float sc() { return ui::scale(); }

ImVec2 snap(ImVec2 v) { return {std::floor(v.x), std::floor(v.y)}; }

void space(float px) { ImGui::Dummy({0.f, std::round(px * sc())}); }

void say(std::string line) {
    said = std::move(line);
    saidAt = ImGui::GetTime();
}

int find(std::string_view name) {
    auto& list = profiles::saved();
    for (size_t i = 0; i < list.size(); i++)
        if (list[i].name == name) return int(i);
    return -1;
}

// the first `chars` characters of a UTF-8 text
std::string cut(std::string_view t, size_t chars) {
    size_t at = 0, n = 0;
    while (at < t.size()) {
        if ((static_cast<unsigned char>(t[at]) & 0xC0) != 0x80 && n++ == chars) break;
        at++;
    }
    return std::string(t.substr(0, at));
}

// a name no profile has yet: "Ranked", then "Ranked 2"
std::string freeName(std::string_view wanted) {
    std::string base = profiles::tidyName(wanted);
    if (base.empty()) base = i18n::tr("Shared setup");
    if (find(base) < 0) return base;
    for (int n = 2; n < 100; n++) {
        std::string tail = " " + std::to_string(n);
        std::string name = profiles::tidyName(cut(base, size_t(profiles::nameChars) - tail.size()) + tail);
        if (find(name) < 0) return name;
    }
    return base;
}

void copyBuf(char* buf, size_t size, std::string_view t) {
    size_t n = std::min(t.size(), size - 1);
    // never end inside a character
    while (n > 0 && n < t.size() && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) n--;
    std::memcpy(buf, t.data(), n);
    buf[n] = 0;
}

// running text that breaks where the room ends, inside a word if it has to (a code has no spaces); returns its height
float wrapped(ImDrawList* d, ImFont* f, float size, ImVec2 p, float width, std::string_view t, ImU32 c) {
    float lineH = std::round(size * 1.3f), y = p.y;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* stop = f->CalcWordWrapPosition(size, at, end, std::max(width, size));
        if (stop == at) stop = at + 1;
        if (d) theme::write(d, f, size, snap({p.x, y + (lineH - size) * 0.5f}), c, {at, size_t(stop - at)});
        y += lineH;
        while (stop < end && *stop == ' ') stop++;
        at = stop;
    }
    return y - p.y;
}

void swatch(ImDrawList* d, ImVec2 a, float size, const json& setup) {
    bool rainbow = false;
    auto tint = profiles::accentOf(setup, rainbow);
    ImVec2 b{a.x + size, a.y + size};
    if (rainbow) {
        float hue = scheme::rainbowHue(ImGui::GetTime());
        for (int k = 0; k < 4; k++)
            d->AddRectFilled({a.x + std::floor(size * float(k) / 4.f), a.y}, {a.x + std::floor(size * float(k + 1) / 4.f), b.y},
                             theme::rgba(scheme::rainbowTint(hue + 0.25f * float(k)), 1.f));
    } else if (tint) {
        d->AddRectFilled(a, b, theme::rgba(*tint, 1.f));
        d->AddRectFilled(a, {b.x, a.y + std::max(1.f, std::round(size * 0.2f))}, theme::rgba(0xFFFFFF, 0.3f));
    } else {
        d->AddRectFilled(a, b, theme::raised(1.f));
    }
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(outline, 1.f));
}

float fade(ImGuiID id, bool on) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, on ? 1.f : 0.f);
    float step = ImGui::GetIO().DeltaTime / 0.12f;
    *t = on ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    return *t * *t * (3.f - 2.f * *t);
}

void chevron(ImDrawList* d, ImVec2 c, float r, ImU32 col, bool down) {
    float w = std::round(1.5f * sc());
    if (down) {
        d->AddLine({c.x - r, c.y - r * 0.5f}, {c.x, c.y + r * 0.5f}, col, w);
        d->AddLine({c.x, c.y + r * 0.5f}, {c.x + r, c.y - r * 0.5f}, col, w);
    } else {
        d->AddLine({c.x - r * 0.5f, c.y - r}, {c.x + r * 0.5f, c.y}, col, w);
        d->AddLine({c.x + r * 0.5f, c.y}, {c.x - r * 0.5f, c.y + r}, col, w);
    }
}

// buttons side by side that wrap onto the next line once the row is full
struct Flow {
    float right = 0.f;
    bool first = true;
};

Flow flow() { return {ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x}; }

bool flowButton(Flow& f, const char* label, bool can = true) {
    float gap = std::round(6.f * sc());
    ImVec2 box = theme::buttonSize(i18n::tr(label));
    if (!f.first && ImGui::GetItemRectMax().x + 1.f + gap + box.x <= f.right) ImGui::SameLine(0.f, gap + 1.f);
    f.first = false;
    ImGui::BeginDisabled(!can);
    bool pressed = theme::button(label);
    ImGui::EndDisabled();
    return pressed && can;
}

// a text field with a button on its right
struct FieldRow {
    bool changed = false, go = false;
};

FieldRow fieldRow(const char* id, char* buf, size_t size, const char* hint, const char* action, bool can) {
    float s = sc(), width = ImGui::GetContentRegionAvail().x, gap = std::round(6.f * s), fh = std::round(26.f * s);
    ImVec2 box = theme::buttonSize(i18n::tr(action));
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    float h = std::max(box.y, fh);
    ImGui::SetCursorScreenPos({p.x, p.y + std::floor((h - fh) * 0.5f)});
    auto typed = theme::field(id, buf, size, hint, width - box.x - gap - 1.f);
    ImGui::SetCursorScreenPos({p.x + width - box.x - 1.f, p.y + std::floor((h - box.y) * 0.5f)});
    ImGui::BeginDisabled(!can);
    bool pressed = theme::button(action);
    ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({width, h});
    return {typed.changed, can && (pressed || typed.entered)};
}

void copyCode(const json& setup) {
    std::string code = profiles::code(profiles::only(setup, profiles::shareParts()));
    if (code.empty()) {
        say(i18n::tr("The code could not be made."));
        return;
    }
    copied = code;
    clip::put(code);
    say(i18n::fmt("Copied, {} characters.", code.size()));
}

void loadProfile(int i, ImVec2 a, ImVec2 b) {
    auto& p = profiles::saved()[size_t(i)];
    profiles::load(p.setup, profiles::partsOf(p.setup));
    profiles::active() = p.name;
    profiles::store();
    edited = false;
    checkedAt = ImGui::GetTime();
    theme::flyOff(a, b);
}

void actions(int i) {
    auto& list = profiles::saved();
    auto& p = list[size_t(i)];
    space(6.f);
    if (renaming == i) {
        std::string name = profiles::tidyName(renameTo);
        int other = find(name);
        auto row = fieldRow("rename", renameTo, sizeof(renameTo), "New name", "Rename", !name.empty() && (other < 0 || other == i));
        if (!name.empty() && other >= 0 && other != i) theme::lines(i18n::tr("Another profile has that name."), theme::amber(1.f));
        if (row.go) {
            if (profiles::active() == p.name) profiles::active() = name;
            p.name = name;
            renaming = -1;
            profiles::store();
        }
        return;
    }
    Flow f = flow();
    if (flowButton(f, "Save current setup here")) {
        p.setup = profiles::capture(profiles::All);
        profiles::active() = p.name;
        profiles::store();
        edited = false;
        theme::flyOff(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        say(i18n::fmt("{} now holds your current setup.", p.name));
    }
    if (flowButton(f, "Copy code")) {
        json setup = p.setup;
        setup["name"] = p.name;
        copyCode(setup);
    }
    if (flowButton(f, "Rename")) {
        renaming = i;
        copyBuf(renameTo, sizeof(renameTo), p.name);
    }
    bool sure = removing == i && ImGui::GetTime() - removeAsked < 4.0;
    if (flowButton(f, sure ? "Really remove?" : "Remove")) {
        if (!sure) {
            removing = i;
            removeAsked = ImGui::GetTime();
            return;
        }
        if (profiles::active() == p.name) profiles::active().clear();
        list.erase(list.begin() + i);
        opened = renaming = removing = -1;
        profiles::store();
    }
}

void row(int i, float width) {
    auto& list = profiles::saved();
    auto& p = list[size_t(i)];
    float s = sc(), h = std::round(34.f * s), more = std::round(26.f * s);
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool active = profiles::active() == p.name, shown = opened == i;
    ImVec2 a = snap(ImGui::GetCursorScreenPos()), b{a.x + width, a.y + h};
    ImGui::PushID(i);
    bool pressed = ImGui::InvisibleButton("row", {width - more, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool rightClick = pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    bool hot = ImGui::IsItemHovered();
    ImGui::SetCursorScreenPos({b.x - more, a.y});
    bool chev = ImGui::InvisibleButton("more", {more, h});
    bool chevHot = ImGui::IsItemHovered();
    float lit = fade(ImGui::GetID("hot"), hot || chevHot);
    float on = fade(ImGui::GetID("on"), active);

    d->AddRectFilled(a, b, theme::rgba(0x000000, 0.26f));
    if (on > 0.f) d->AddRectFilled(a, {a.x + width * on, b.y}, theme::accent(0.14f));
    if (lit > 0.f) d->AddRectFilled(a, b, theme::rgba(0xFFFFFF, 0.05f * lit));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, on > 0.f ? theme::accent(0.5f * on) : theme::rgba(outline, 1.f));
    if (on > 0.f) d->AddRectFilled({a.x, b.y - h * on}, {a.x + std::round(2.f * s), b.y}, theme::accent(1.f));

    float mid = std::round((a.y + b.y) * 0.5f), sw = std::round(10.f * s);
    swatch(d, snap({a.x + 12.f * s, mid - sw * 0.5f}), sw, p.setup);
    char count[32];
    std::string onText = i18n::fmt("{} on", profiles::modulesOn(p.setup));
    std::snprintf(count, sizeof(count), "%s", onText.c_str());
    float ms = 11.f * s;
    ImVec2 ct = theme::mono()->CalcTextSizeA(ms, FLT_MAX, 0.f, count);
    float right = b.x - more - ct.x;
    theme::write(d, theme::mono(), ms, snap({right, mid - ct.y * 0.5f}), theme::muted(1.f), count);
    if (active && edited) {
        const char* tag = i18n::tr("edited");
        ImVec2 et = theme::mono()->CalcTextSizeA(ms, FLT_MAX, 0.f, tag);
        right -= et.x + 10.f * s;
        theme::write(d, theme::mono(), ms, snap({right, mid - et.y * 0.5f}), theme::amber(1.f), tag);
    }
    float ns = 14.5f * s, nx = a.x + 12.f * s + sw + 10.f * s;
    theme::write(d, on > 0.5f ? theme::bold() : theme::regular(), ns, snap({nx, mid - ns * 0.62f}), theme::text(0.82f + 0.18f * std::max(on, lit)),
                 p.name, right - nx - 10.f * s);
    if (shown || lit > 0.f) chevron(d, snap({b.x - more * 0.5f, mid}), std::round(3.5f * s), shown ? theme::accent(1.f) : theme::muted(0.6f + 0.4f * lit), shown);

    if (pressed && !rightClick) {
        if (!active || edited) loadProfile(i, a, b);
    }
    if (rightClick || chev) {
        opened = shown ? -1 : i;
        renaming = removing = -1;
    }
    ImGui::SetCursorScreenPos({a.x, b.y});
    ImGui::Dummy({width, 0.f});
    if (opened == i) actions(i);
    space(6.f);
    ImGui::PopID();
}

void savedList() {
    auto& list = profiles::saved();
    float width = ImGui::GetContentRegionAvail().x;
    if (opened >= int(list.size())) opened = -1;
    int act = find(profiles::active());
    double now = ImGui::GetTime();
    if (act >= 0 && now - checkedAt > 0.3) {
        auto& p = list[size_t(act)];
        edited = !profiles::same(profiles::capture(profiles::All), p.setup, profiles::partsOf(p.setup));
        checkedAt = now;
    }
    theme::heading("Your profiles");
    if (list.empty()) {
        theme::hint("No profiles yet. Give your current setup a name below and save it. A click on a profile switches to it, a right click shows what else it can do.");
        space(8.f);
    }
    for (int i = 0; i < int(list.size()); i++) {
        const size_t before = list.size();
        row(i, width);
        // a removed profile pulls the next one up to this index
        if (list.size() < before) i--;
    }

    bool full = int(list.size()) >= profiles::mostSaved;
    std::string name = profiles::tidyName(newName);
    int existing = find(name);
    auto saveRow = fieldRow("name", newName, sizeof(newName), "Name, like Ranked or Practice", existing >= 0 ? "Update" : "Save",
                            !name.empty() && (existing >= 0 || !full));
    if (saveRow.go) {
        json setup = profiles::capture(profiles::All);
        if (existing >= 0) list[size_t(existing)].setup = std::move(setup);
        else list.push_back({name, std::move(setup)});
        profiles::active() = name;
        profiles::store();
        edited = false;
        newName[0] = 0;
        theme::flyOff(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        say(i18n::fmt(existing >= 0 ? "{} now holds your current setup." : "Saved as {}.", name));
    }
    if (full && existing < 0) theme::hint("24 profiles is the most. Remove one to save another.");
    if (profiles::canUndo()) {
        space(6.f);
        if (theme::buttonRow("Back to the setup before the last load", "Undo")) {
            profiles::undo();
            edited = false;
            say(i18n::tr("Your setup is back as it was."));
        }
    }
    if (!said.empty() && now - saidAt < 5.0) {
        space(4.f);
        theme::lines(said, theme::accent2(float(std::min(1.0, (5.0 - (now - saidAt)) * 2.0))));
    }
}

void shareSection() {
    theme::heading("Share");
    theme::hint("A code is one short line of text: a typical setup takes about 70 characters, so it fits in a TikTok comment. Whoever pastes it sees what it changes before anything does.");
    space(4.f);
    static constexpr struct {
        profiles::Part part;
        const char* label;
    } parts[] = {{profiles::Modules, "Modules and their settings"}, {profiles::Crosshair, "Crosshair"}, {profiles::Look, "Menu look"},
                 {profiles::Hud, "HUD positions"}};
    unsigned& share = profiles::shareParts();
    for (auto& p : parts)
        if (theme::toggleRow(p.label, share & p.part)) {
            unsigned next = share ^ p.part;
            if (next) {
                share = next;
                profiles::store();
            }
        }
    space(6.f);
    if (theme::buttonRow("Your setup as it is now", "Copy code")) {
        json setup = profiles::capture(profiles::All);
        if (!profiles::active().empty() && !edited) setup["name"] = profiles::active();
        copyCode(setup);
        theme::flyOff(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    if (copied.empty()) return;
    space(8.f);
    float s = sc(), width = ImGui::GetContentRegionAvail().x, pad = std::round(10.f * s), size = 12.5f * s;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 a = snap(ImGui::GetCursorScreenPos());
    float textH = wrapped(nullptr, theme::mono(), size, {}, width - pad * 2.f, copied, 0);
    ImVec2 b = snap({a.x + width, a.y + textH + pad * 2.f});
    d->AddRectFilled(a, b, theme::rgba(0x000000, 0.34f));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(outline, 1.f));
    d->AddRectFilled(a, {a.x + std::round(2.f * s), b.y}, theme::accent(1.f));
    wrapped(d, theme::mono(), size, {a.x + pad, a.y + pad}, width - pad * 2.f, copied, theme::accent2(1.f));
    ImGui::Dummy({width, b.y - a.y + 2.f});
}

void readPasted() {
    if (readFrom == pasteText && ImGui::GetTime() - comparedAt < 0.5) return;
    if (readFrom != pasteText) {
        readFrom = pasteText;
        pasted = profiles::read(readFrom);
        take = pasted.status == sharecode::Read::ok ? profiles::partsOf(pasted.setup) : 0;
    }
    if (pasted.status == sharecode::Read::ok) change = profiles::compare(pasted.setup, take);
    comparedAt = ImGui::GetTime();
}

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (auto& n : names) {
        if (!out.empty()) out += ", ";
        out += n;
    }
    return out;
}

std::string lookLine(const json& setup) {
    bool rainbow = false;
    auto tint = profiles::accentOf(setup, rainbow);
    if (rainbow) return i18n::tr("Rainbow");
    std::string name = config::read(setup["look"], "accent", std::string("pink"));
    if (name == "own") return i18n::tr("Custom color");
    for (auto& accent : scheme::accents)
        if (tint && accent.tint == *tint) return i18n::tr(accent.name);
    return name;
}

// what the pasted code would change, before anything does
void preview() {
    float s = sc(), width = ImGui::GetContentRegionAvail().x, pad = std::round(12.f * s), size = 13.5f * s;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const json& setup = pasted.setup;
    struct Line {
        const char* label;
        std::string value;
        ImU32 color;
    };
    std::vector<Line> rows;
    if (!change.on.empty()) rows.push_back({"Turns on", joined(change.on), theme::good(1.f)});
    if (!change.off.empty()) rows.push_back({"Turns off", joined(change.off), theme::text(0.75f)});
    if (!change.tuned.empty()) rows.push_back({"Changes", joined(change.tuned), theme::text(0.92f)});
    if (change.look) rows.push_back({"Look", lookLine(setup), theme::text(0.92f)});
    if (change.hud) rows.push_back({"HUD", i18n::tr("other spots on screen"), theme::text(0.92f)});
    bool nothing = rows.empty();
    float labelW = 0.f;
    for (auto& r : rows) labelW = std::max(labelW, theme::regular()->CalcTextSizeA(size, FLT_MAX, 0.f, i18n::tr(r.label)).x);
    float gap = std::round(12.f * s), valueX = pad + labelW + gap, valueW = width - valueX - pad;
    float titleH = std::round(32.f * s), y = titleH + std::round(4.f * s);
    std::vector<float> heights;
    for (auto& r : rows) {
        heights.push_back(wrapped(nullptr, theme::regular(), size, {}, valueW, r.value, 0));
        y += heights.back();
    }
    const char* calm = i18n::tr("Nothing changes, this is your setup already.");
    if (nothing) y += wrapped(nullptr, theme::regular(), size, {}, width - pad * 2.f, calm, 0);
    y += pad;

    ImVec2 a = snap(ImGui::GetCursorScreenPos()), b = snap({a.x + width, a.y + y});
    d->AddRectFilled(a, b, theme::rgba(0x000000, 0.3f));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::accent(0.45f));
    d->AddRectFilled(a, {a.x + std::round(2.f * s), b.y}, theme::accent(1.f));
    float sw = std::round(10.f * s), mid = a.y + std::round(titleH * 0.5f);
    swatch(d, snap({a.x + pad, mid - sw * 0.5f}), sw, setup);
    std::string name = config::read(setup, "name", std::string());
    if (name.empty()) name = i18n::tr("Shared setup");
    std::string count = i18n::fmt("{} on", profiles::modulesOn(setup));
    float ms = 11.f * s, ns = 15.f * s;
    ImVec2 ct = theme::mono()->CalcTextSizeA(ms, FLT_MAX, 0.f, count.c_str());
    theme::write(d, theme::mono(), ms, snap({b.x - pad - ct.x, mid - ct.y * 0.5f}), theme::muted(1.f), count);
    float nx = a.x + pad + sw + 10.f * s;
    theme::write(d, theme::bold(), ns, snap({nx, mid - ns * 0.62f}), theme::text(1.f), name, b.x - pad - ct.x - nx - 10.f * s);
    d->AddRectFilled({a.x + pad, a.y + titleH}, {b.x - pad, a.y + titleH + 1.f}, theme::line(1.f));
    float ly = a.y + titleH + std::round(4.f * s);
    for (size_t i = 0; i < rows.size(); i++) {
        theme::write(d, theme::regular(), size, snap({a.x + pad, ly + (std::round(size * 1.3f) - size) * 0.5f}), theme::muted(1.f), i18n::tr(rows[i].label));
        wrapped(d, theme::regular(), size, {a.x + valueX, ly}, valueW, rows[i].value, rows[i].color);
        ly += heights[i];
    }
    if (nothing) wrapped(d, theme::regular(), size, {a.x + pad, ly}, width - pad * 2.f, calm, theme::muted(1.f));
    ImGui::Dummy({width, b.y - a.y + 2.f});

    for (auto& w : change.warnings) {
        space(4.f);
        theme::warning(w.c_str());
    }
    unsigned has = profiles::partsOf(setup);
    static constexpr struct {
        profiles::Part part;
        const char* label;
    } parts[] = {{profiles::Modules, "Take the modules"}, {profiles::Crosshair, "Take the crosshair"}, {profiles::Look, "Take the menu look"},
                 {profiles::Hud, "Take the HUD positions"}};
    if (std::popcount(has) > 1) {
        space(6.f);
        for (auto& p : parts) {
            if (!(has & p.part)) continue;
            if (theme::toggleRow(p.label, take & p.part)) {
                take ^= p.part;
                comparedAt = -10.0;
            }
        }
    }
    space(8.f);
    bool full = int(profiles::saved().size()) >= profiles::mostSaved;
    Flow f = flow();
    if (flowButton(f, "Load", take != 0)) {
        profiles::load(setup, take);
        profiles::active().clear();
        profiles::store();
        theme::flyOff(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        say(i18n::tr("Loaded. Undo brings back what you had."));
        pasteText[0] = 0;
    }
    if (flowButton(f, "Save as profile", take != 0 && !full)) {
        std::string saveName = freeName(config::read(setup, "name", std::string()));
        profiles::saved().push_back({saveName, profiles::only(setup, take)});
        profiles::saved().back().setup.erase("name");
        profiles::store();
        say(i18n::fmt("Saved as {}. A click on it loads it.", saveName));
        pasteText[0] = 0;
    }
    if (flowButton(f, "Clear")) pasteText[0] = 0;
}

void pasteSection() {
    theme::heading("Load a code");
    // a code copied from a comment shows up here once the menu opens; Facet's own code does not
    if (unsigned v = clip::version(); v != clipSeen) {
        clipSeen = v;
        std::string t = clip::text();
        if (!pasteText[0] && t != copied && t.find("FACET") != std::string::npos && t.size() < sizeof(pasteText)) copyBuf(pasteText, sizeof(pasteText), t);
    }
    auto row = fieldRow("paste", pasteText, sizeof(pasteText), "Paste a code here …", "Paste", true);
    if (row.go) {
        std::string t = clip::text();
        if (t.empty()) say(i18n::tr("There is no text on the clipboard."));
        else copyBuf(pasteText, sizeof(pasteText), t);
    }
    if (!pasteText[0]) {
        readFrom.clear();
        return;
    }
    readPasted();
    space(8.f);
    using sharecode::Read;
    switch (pasted.status) {
    case Read::none: theme::lines(i18n::tr("There is no Facet code in this text."), theme::amber(1.f)); return;
    case Read::newer: theme::lines(i18n::tr("This code comes from a newer Facet. Update Facet, then paste it again."), theme::amber(1.f)); return;
    case Read::broken: theme::lines(i18n::tr("This code is cut off or broken. Copy it again in full."), theme::bad(1.f)); return;
    case Read::ok: break;
    }
    if (!profiles::partsOf(pasted.setup)) {
        theme::lines(i18n::tr("This code holds nothing Facet can use."), theme::amber(1.f));
        return;
    }
    preview();
}

}

void draw() {
    savedList();
    shareSection();
    pasteSection();
}

#ifdef FACET_SHOTS
void demo() {
    auto& list = profiles::saved();
    if (list.empty()) {
        json ranked = profiles::capture(profiles::All);
        ranked["look"]["accent"] = "violet";
        for (auto* m : {"Crystal Optimizer", "Anchor Charge", "Custom Crosshair", "Totem Lock"}) ranked["mods"][m]["on"] = true;
        json practice = ranked;
        practice["look"]["rainbow"] = true;
        practice["mods"]["Smooth FOV"]["on"] = true;
        json chill = profiles::capture(profiles::All);
        chill["look"]["accent"] = "mint";
        list.push_back({"Ranked", ranked});
        list.push_back({"Practice", practice});
        list.push_back({"Chill", chill});
        profiles::active() = "Ranked";
        opened = 1;
    }
    json shared = profiles::capture(profiles::All);
    shared["name"] = "Lila Setup";
    shared["look"]["accent"] = "aqua";
    shared["mods"]["Crystal Optimizer"]["on"] = true;
    shared["mods"]["Smooth FOV"]["on"] = true;
    shared["mods"]["Custom Crosshair"]["on"] = true;
    shared["mods"]["Custom Crosshair"]["set"]["shape"] = 2;
    copied = profiles::code(profiles::only(profiles::capture(profiles::All), profiles::All));
    std::string code = "my setup: " + profiles::code(shared) + " <3";
    copyBuf(pasteText, sizeof(pasteText), code);
}
#endif

}

static const i18n::Entry german[] = {
    {"Shared setup", "Geteiltes Setup"},
    {"The code could not be made.", "Der Code ließ sich nicht erstellen."},
    {"Copied, {} characters.", "Kopiert, {} Zeichen."},
    {"New name", "Neuer Name"},
    {"Rename", "Umbenennen"},
    {"Another profile has that name.", "Ein anderes Profil heißt schon so."},
    {"Save current setup here", "Aktuelles Setup hier speichern"},
    {"{} now holds your current setup.", "{} hat jetzt dein aktuelles Setup."},
    {"Really remove?", "Wirklich löschen?"},
    {"Remove", "Löschen"},
    {"{} on", "{} an"},
    {"edited", "geändert"},
    {"Your profiles", "Deine Profile"},
    {"No profiles yet. Give your current setup a name below and save it. A click on a profile switches to it, a right click shows what else it can do.",
     "Noch keine Profile. Gib deinem aktuellen Setup unten einen Namen und speichere es. Ein Klick auf ein Profil wechselt dorthin, ein Rechtsklick zeigt, was es noch kann."},
    {"Name, like Ranked or Practice", "Name, z. B. Ranked oder Training"},
    {"Update", "Aktualisieren"},
    {"Save", "Speichern"},
    {"Saved as {}.", "Gespeichert als {}."},
    {"24 profiles is the most. Remove one to save another.", "Mehr als 24 Profile gehen nicht. Lösch eins, um ein neues zu speichern."},
    {"Back to the setup before the last load", "Zurück zum Setup vor dem letzten Laden"},
    {"Undo", "Rückgängig"},
    {"Your setup is back as it was.", "Dein Setup ist wieder wie vorher."},
    {"Share", "Teilen"},
    {"A code is one short line of text: a typical setup takes about 70 characters, so it fits in a TikTok comment. Whoever pastes it sees what it changes before anything does.",
     "Ein Code ist eine kurze Textzeile: Ein typisches Setup braucht etwa 70 Zeichen und passt so in einen TikTok-Kommentar. Wer ihn einfügt, sieht erst, was er ändert, bevor sich etwas ändert."},
    {"Modules and their settings", "Module und ihre Einstellungen"},
    {"Crosshair", "Fadenkreuz"},
    {"Menu look", "Aussehen des Menüs"},
    {"HUD positions", "HUD-Positionen"},
    {"Your setup as it is now", "Dein Setup, wie es gerade ist"},
    {"Rainbow", "Regenbogen"},
    {"Turns on", "Schaltet an"},
    {"Turns off", "Schaltet aus"},
    {"Changes", "Ändert"},
    {"Look", "Aussehen"},
    {"other spots on screen", "andere Stellen auf dem Bildschirm"},
    {"Nothing changes, this is your setup already.", "Nichts ändert sich, das ist schon dein Setup."},
    {"Take the modules", "Module übernehmen"},
    {"Take the crosshair", "Fadenkreuz übernehmen"},
    {"Take the menu look", "Aussehen übernehmen"},
    {"Take the HUD positions", "HUD-Positionen übernehmen"},
    {"Load", "Laden"},
    {"Loaded. Undo brings back what you had.", "Geladen. Rückgängig holt dein altes Setup zurück."},
    {"Save as profile", "Als Profil speichern"},
    {"Saved as {}. A click on it loads it.", "Gespeichert als {}. Ein Klick darauf lädt es."},
    {"Load a code", "Code laden"},
    {"Paste a code here …", "Code hier einfügen …"},
    {"Paste", "Einfügen"},
    {"There is no text on the clipboard.", "In der Zwischenablage ist kein Text."},
    {"There is no Facet code in this text.", "In diesem Text ist kein Facet-Code."},
    {"This code comes from a newer Facet. Update Facet, then paste it again.", "Dieser Code kommt aus einem neueren Facet. Aktualisiere Facet und füge ihn dann noch mal ein."},
    {"This code is cut off or broken. Copy it again in full.", "Dieser Code ist abgeschnitten oder kaputt. Kopier ihn noch mal ganz."},
    {"This code holds nothing Facet can use.", "In diesem Code steht nichts, was Facet nutzen kann."},
};
static const i18n::Table table(german);
