#include "View.hpp"
#include "Lang.hpp"
#include "Update.hpp"
#include "Versions.hpp"
#include "Worker.hpp"
#include "../src/ui/Logo.hpp"
#include "../src/ui/Sparks.hpp"

#include <imgui.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace view {

namespace {

using lang::tr;

constexpr float width = 320.f, height = 424.f;
constexpr float pi = 3.14159265f;
// the wordmark glides up while the settings are open, and they start right below it
constexpr float wordmarkTop = 118.f, wordmarkRaised = 66.f, settingsTop = 116.f;
constexpr float buttonTop = 318.f, buttonBottom = 360.f;

ImFont* body = nullptr;
ImFont* strong = nullptr;
ImFont* mono = nullptr;
ImTextureID picture = 0;
float pictureAspect = 2.f;
float sc = 1.f;
float now = 0.f;
// the settings and the Minecraft versions take the place of the status lines and the button
enum class Page { main, settings, versions };
Page page = Page::main;
// the panel that stays drawn while it fades out
Page panel = Page::settings;
int seenStarts = 0;
std::string removing;
ULONGLONG removeUntil = 0;
ULONGLONG closeAt = 0;
int seenInjections = 0;
ULONGLONG landedAt = 0;

constexpr unsigned bg = 0x141215, raised = 0x1F1C21, edge = 0x2A272D, ink = 0xEDEAEE, muted = 0x8F8992, white = 0xFFFFFF;
constexpr unsigned good = 0x7FCFA2, amber = 0xE3B873, bad = 0xEE7F8C;

// the accent for this frame from look.ini, which the Look page of the menu in the game shares
unsigned accent = scheme::accents[0].tint;
bool motion = true;
sparks::Pool flying;

ImU32 rgba(unsigned hex, float a = 1.f) {
    return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, int(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f));
}

unsigned blend(unsigned a, unsigned b, float t) {
    auto ch = [&](int s) { return unsigned(float((a >> s) & 0xFF) + (float((b >> s) & 0xFF) - float((a >> s) & 0xFF)) * t + 0.5f) << s; };
    return ch(16) | ch(8) | ch(0);
}

unsigned accentHot() { return blend(accent, white, 0.25f); }
unsigned accentPale() { return blend(accent, white, 0.88f); }

ImVec2 at(float x, float y) { return {x * sc, y * sc}; }

void burst(ImVec2 a, ImVec2 b) {
    if (motion) flying.burst(a, b, sc);
}

ImVec2 measure(ImFont* f, float size, std::string_view t) { return f->CalcTextSizeA(size * sc, FLT_MAX, 0.f, t.data(), t.data() + t.size()); }

void text(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t) {
    d->AddText(f, size * sc, p, c, t.data(), t.data() + t.size());
}

// the translation with the client's name in place of {}
std::string named(const char* english, std::string_view name) {
    std::string s = tr(english);
    if (auto at = s.find("{}"); at != std::string::npos) s.replace(at, 2, name);
    return s;
}

// a small card in the loader's own colours beside the mouse, in place of ImGui's plain tooltip window
void tip(std::string_view t) {
    if (t.empty()) return;
    float size = 11.5f * sc, lineH = std::round(size * 1.35f), wrap = 220.f * sc, padX = 9.f * sc, padY = 5.f * sc;
    const char* end = t.data() + t.size();
    std::vector<std::pair<const char*, const char*>> lines;
    float w = 0.f;
    for (const char* p = t.data(); p < end;) {
        const char* cut = body->CalcWordWrapPosition(size, p, end, wrap);
        if (cut == p) cut = p + 1;
        const char* stop = cut;
        while (stop > p && stop[-1] == ' ') --stop;
        lines.emplace_back(p, stop);
        w = std::max(w, body->CalcTextSizeA(size, FLT_MAX, 0.f, p, stop).x);
        while (cut < end && (*cut == ' ' || *cut == '\n')) ++cut;
        p = cut;
    }
    ImVec2 box{std::ceil(w) + padX * 2.f, float(lines.size()) * lineH + padY * 2.f};
    ImVec2 m = ImGui::GetMousePos(), view = ImGui::GetIO().DisplaySize, a{m.x + 12.f * sc, m.y + 16.f * sc};
    if (a.x + box.x > view.x - 4.f * sc) a.x = std::max(4.f * sc, view.x - 4.f * sc - box.x);
    if (a.y + box.y > view.y - 4.f * sc) a.y = m.y - 8.f * sc - box.y;
    a = {std::floor(a.x), std::floor(a.y)};
    ImVec2 b{a.x + box.x, a.y + box.y};
    ImDrawList* d = ImGui::GetForegroundDrawList();
    d->AddRectFilled(a, b, rgba(raised, 0.98f), 6.f * sc);
    d->AddRect(a, b, rgba(blend(edge, accent, 0.35f)), 6.f * sc, 0, sc);
    float y = a.y + padY;
    for (auto [from, to] : lines) {
        d->AddText(body, size, {a.x + padX, std::round(y + (lineH - size) * 0.5f)}, rgba(ink, 0.95f), from, to);
        y += lineH;
    }
}

bool hit(const char* id, ImVec2 a, ImVec2 b) {
    ImGui::SetCursorScreenPos(a);
    return ImGui::InvisibleButton(id, {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)});
}

// scales the alpha of and shifts everything drawn since vertex `from`, so a whole section can cross-fade
void fade(ImDrawList* d, int from, float alpha, float dy) {
    for (int i = from; i < d->VtxBuffer.Size; i++) {
        ImDrawVert& v = d->VtxBuffer[i];
        v.pos.y += dy;
        float a = float((v.col >> IM_COL32_A_SHIFT) & 0xFF) * alpha;
        v.col = (v.col & ~IM_COL32_A_MASK) | (ImU32(a + 0.5f) << IM_COL32_A_SHIFT);
    }
}

float ease(const char* id, float target, float speed = 18.f) {
    float& v = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(id), target);
    v += (target - v) * std::min(1.f, ImGui::GetIO().DeltaTime * speed);
    return v;
}

void centeredWordmark(ImDrawList* d, float y, float height) {
    float h = height * sc;
    logo::draw(d, {(width * sc - logo::width(h)) * 0.5f, y * sc}, h, 1.f, true);
}

void openLogs() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return;
    auto dir = std::filesystem::path(local) / L"Facet";
    CoTaskMemFree(local);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void gear(ImDrawList* d, ImVec2 c, ImU32 col) {
    float u = sc;
    for (int i = 0; i < 8; i++) {
        float a = float(i) * pi / 4.f;
        ImVec2 dir{std::cos(a), std::sin(a)}, n{-dir.y, dir.x};
        ImVec2 o{c.x + dir.x * 4.6f * u, c.y + dir.y * 4.6f * u};
        float h = 1.f * u, l = 1.9f * u;
        d->AddQuadFilled({o.x + n.x * h, o.y + n.y * h}, {o.x + n.x * h + dir.x * l, o.y + n.y * h + dir.y * l},
                         {o.x - n.x * h + dir.x * l, o.y - n.y * h + dir.y * l}, {o.x - n.x * h, o.y - n.y * h}, col);
    }
    d->AddCircle(c, 3.8f * u, col, 16, 1.4f * u);
}

void topIcons(ImDrawList* d, HWND window, bool& close) {
    struct {
        const char* id;
        float x;
    } icons[] = {{"min", width - 64}, {"winclose", width - 36}};
    for (auto& ic : icons) {
        ImVec2 a = at(ic.x, 8), b = at(ic.x + 24, 30);
        bool clicked = hit(ic.id, a, b);
        bool hovered = ImGui::IsItemHovered();
        bool isClose = ic.id[0] == 'w';
        float t = ease(ic.id, hovered ? 1.f : 0.f, 22.f);
        if (t > 0.01f) d->AddRectFilled(a, b, isClose ? rgba(bad, 0.9f * t) : rgba(raised, t), 6.f * sc);
        ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
        ImU32 col = rgba(blend(muted, isClose ? white : ink, t));
        float s = 3.6f * sc;
        if (isClose) {
            d->AddLine({c.x - s, c.y - s}, {c.x + s, c.y + s}, col, 1.2f * sc);
            d->AddLine({c.x - s, c.y + s}, {c.x + s, c.y - s}, col, 1.2f * sc);
        } else {
            d->AddLine({c.x - s, c.y}, {c.x + s, c.y}, col, 1.2f * sc);
        }
        if (!clicked) continue;
        if (isClose) close = true;
        else ShowWindow(window, SW_MINIMIZE);
    }
}

// the crystals fade out towards the wordmark; the picture is dimmed so it never competes with the text, more so behind
// the settings
void backdrop(ImDrawList* d, float shown) {
    if (!picture) return;
    ImVec2 a = at(0, 0), b = at(width, 190);
    float boxAspect = (b.x - a.x) / (b.y - a.y);
    float u0 = 0.25f, u1 = 1.f;
    float h = (u1 - u0) * pictureAspect / boxAspect;
    float drift = motion ? 0.01f * std::sin(now * 0.15f) : 0.f;
    d->AddImage(picture, a, b, {u0 + drift, 0.06f}, {u1 + drift, 0.06f + h}, rgba(white, 0.8f - 0.35f * shown));
    d->AddRectFilledMultiColor(at(0, 70), b, rgba(bg, 0.f), rgba(bg, 0.f), rgba(bg), rgba(bg));
    d->AddRectFilledMultiColor(a, at(width, 40), rgba(bg, 0.55f), rgba(bg, 0.55f), rgba(bg, 0.f), rgba(bg, 0.f));
}

void topRim(ImDrawList* d) {
    ImU32 clear = rgba(accent, 0.f);
    ImU32 pearl = rgba(accentPale(), 0.11f);
    ImU32 rose = rgba(accent, 0.27f);
    d->AddRectFilledMultiColor(at(17, 1), at(width * 0.36f, 2), clear, pearl, pearl, clear);
    d->AddRectFilledMultiColor(at(width * 0.36f, 1), at(width * 0.76f, 2), pearl, rose, rose, pearl);
    d->AddRectFilledMultiColor(at(width * 0.76f, 1), at(width - 17, 2), rose, clear, clear, rose);
}

struct LogLine {
    const char* mark;
    unsigned markColor;
    std::string plain, bright;
};

std::string lowered(std::string s) {
    for (auto& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

// opens the Minecraft versions from the end of the first status line; returns how wide it is
float versionsLink(ImDrawList* d, float y) {
    const char* label = tr("versions ›");
    ImVec2 m = measure(mono, 11.f, label);
    ImVec2 p{(width - 34.f) * sc - m.x, (y + 1.f) * sc};
    bool clicked = hit("versions", {p.x - 4.f * sc, p.y - 3.f * sc}, {p.x + m.x + 4.f * sc, p.y + m.y + 3.f * sc});
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float t = ease("versions-h", hovered ? 1.f : 0.f, 22.f);
    text(d, mono, 11.f, p, rgba(blend(muted, accent, t)), label);
    if (clicked) {
        page = Page::versions;
        versions::refresh();
    }
    return m.x;
}

void logLines(ImDrawList* d, const worker::Status& st) {
    ImVec2 a = at(24, 189), b = at(width - 24, 263);
    d->AddRectFilled(a, b, rgba(0x1B171F, 0.85f), 9.f * sc);
    d->AddRect(a, b, rgba(0x302B34, 0.78f), 9.f * sc, 0, sc);

    using worker::Phase;
    std::string others;
    for (auto& c : st.clients) others += (others.empty() ? "" : ", ") + lowered(c);
    LogLine lines[3];
    if (!st.game) lines[0] = st.phase == Phase::armed ? LogLine{"·", amber, tr("waiting for "), "minecraft"} : LogLine{"·", muted, tr("minecraft "), tr("not started")};
    else if (!st.window) lines[0] = {"·", amber, tr("minecraft "), tr("starting")};
    else if (st.loading) lines[0] = {"·", amber, tr("minecraft "), tr("loading")};
    else lines[0] = {"✓", good, tr("minecraft "), st.version.empty() ? tr("running") : st.version};
    if (!st.main.empty() && st.mainIn) lines[1] = {"✓", good, tr("main client: "), lowered(st.main)};
    else if (!st.main.empty() && st.game) lines[1] = {"·", amber, tr("waiting for "), lowered(st.main)};
    else if (!st.main.empty()) lines[1] = {"·", muted, tr("main client: "), lowered(st.main)};
    else if (!st.waitFor.empty()) lines[1] = {"·", amber, tr("waiting for "), lowered(st.waitFor)};
    else if (others.empty()) lines[1] = {"·", muted, tr("other clients: "), st.game ? tr("none") : "–"};
    else lines[1] = {"✓", good, tr("found: "), others};
    if (st.facet) lines[2] = {"◆", accent, tr("facet loaded · "), tr("right shift")};
    else if (st.phase == Phase::injecting) lines[2] = {"◆", amber, "facet ", tr("loading …")};
    else if (st.loading && st.phase != Phase::failed) lines[2] = {"·", amber, tr("facet waits for the "), tr("main menu")};
    else if (st.waitLeft) lines[2] = {"·", amber, tr("facet loads at the latest in "), std::format("{} s", st.waitLeft)};
    else if (!st.waitFor.empty()) lines[2] = {"·", amber, tr("facet loads after "), lowered(st.waitFor)};
    else if (st.phase == Phase::armed) lines[2] = {"·", amber, "facet ", st.game && st.window ? tr("soon") : tr("waiting")};
    else if (st.phase == Phase::failed) lines[2] = {"×", bad, tr("error · "), tr("see log")};
    else lines[2] = {"·", muted, "facet ", tr("ready")};

    float y = 198.f;
    for (int i = 0; i < 3; i++, y += 21.f) {
        auto& l = lines[i];
        ImVec2 p = at(34, y);
        float appear = ease((std::string("log") + char('0' + i) + l.mark).c_str(), 1.f, 10.f);
        text(d, mono, 12.f, {p.x, p.y}, rgba(l.markColor, appear), l.mark);
        float x = p.x + 18.f * sc;
        text(d, mono, 12.f, {x, p.y}, rgba(muted), l.plain);
        x += measure(mono, 12.f, l.plain).x;
        std::string bright = l.bright;
        float room = (width - 34.f) * sc - x;
        if (i == 0) room -= versionsLink(d, y) + 8.f * sc;
        while (bright.size() > 1 && measure(mono, 12.f, bright).x > room) {
            while (!bright.empty() && (bright.back() & 0xC0) == 0x80) bright.pop_back();
            if (!bright.empty()) bright.pop_back();
        }
        text(d, mono, 12.f, {x, p.y}, rgba(i == 2 && st.phase == Phase::failed ? bad : ink, 0.92f), bright);
        if (i == 2 && st.phase == Phase::failed) {
            hit("why", p, {x + measure(mono, 12.f, bright).x, p.y + 16.f * sc});
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                tip(std::string(tr(st.error.c_str())) + (st.aclFailed ? tr(" The file permissions could not be set.") : ""));
            }
            if (ImGui::IsItemClicked()) openLogs();
        }
    }
}

bool updateCardVisible(const update::Status& u) {
    using update::State;
    return page == Page::main && (u.state == State::available || u.state == State::offer || u.state == State::downloading ||
                                  u.state == State::applying || u.state == State::failed);
}

constexpr const char* betaNote = "Betas get new modules first and may still have bugs. You can turn beta updates off in the settings.";
constexpr const char* countNote = "Once a day, after Facet has loaded into the game, the launcher sends a random number made on this PC and its version, to show how many people play Facet. No name, no IP address, nothing about Windows. Turning it off deletes the number.";

void updateCard(ImDrawList* d, const update::Status& u, Settings& s) {
    using update::State;
    if (!updateCardVisible(u)) return;

    ImVec2 a = at(18, 36), b = at(width - 18, 98);
    float r = 8.f * sc;
    unsigned border = u.state == State::failed ? bad : accent;
    d->AddRectFilled(a, b, rgba(raised, 0.94f), r);
    d->AddRect(a, b, rgba(border, 0.45f), r, 0, 1.f * sc);

    auto pillButton = [&](const char* id, ImVec2 pa, ImVec2 pb, const char* label, bool primary) {
        bool clicked = hit(id, pa, pb);
        bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        float h = ease(id, hovered ? 1.f : 0.f, 22.f);
        float br = 6.f * sc;
        if (primary) {
            d->AddRectFilled(pa, pb, rgba(blend(accent, accentHot(), h)), br);
        } else {
            d->AddRectFilled(pa, pb, rgba(blend(bg, raised, h), 0.7f), br);
            d->AddRect(pa, pb, rgba(blend(edge, 0x3A353D, h)), br, 0, 1.f * sc);
        }
        ImVec2 m = measure(primary ? strong : body, 11.5f, label);
        float tx = (pa.x + pb.x - m.x) * 0.5f;
        float ty = (pa.y + pb.y - m.y) * 0.5f;
        text(d, primary ? strong : body, 11.5f, {tx, ty}, primary ? rgba(bg) : rgba(blend(muted, ink, 0.6f + 0.4f * h)), label);
        return clicked;
    };

    if (u.state == State::available) {
        std::string title = std::string(tr("Update ")) + u.tag + tr(" available");
        text(d, mono, 11.5f, {a.x + 12.f * sc, a.y + 10.f * sc}, rgba(accent), "◆");
        text(d, strong, 11.5f, {a.x + 26.f * sc, a.y + 10.f * sc}, rgba(ink, 0.95f), title);
        float mid = (a.x + b.x) * 0.5f;
        if (pillButton("upd-go", {a.x + 12.f * sc, a.y + 31.f * sc}, {mid - 4.f * sc, b.y - 9.f * sc}, tr("Update"), true)) {
            closeAt = 0;
            update::begin();
        }
        if (pillButton("upd-later", {mid + 4.f * sc, a.y + 31.f * sc}, {b.x - 12.f * sc, b.y - 9.f * sc}, tr("Later"), false))
            update::dismiss();
    } else if (u.state == State::offer) {
        std::string title = std::string(tr("Facet beta ")) + u.tag + tr(" is out");
        ImVec2 tp{a.x + 26.f * sc, a.y + 10.f * sc};
        text(d, mono, 11.5f, {a.x + 12.f * sc, tp.y}, rgba(accent), "◆");
        text(d, strong, 11.5f, tp, rgba(ink, 0.95f), title);
        hit("beta-why", tp, {tp.x + measure(strong, 11.5f, title).x, tp.y + 16.f * sc});
        if (ImGui::IsItemHovered()) tip(tr(betaNote));
        float mid = (a.x + b.x) * 0.5f;
        if (pillButton("beta-go", {a.x + 12.f * sc, a.y + 31.f * sc}, {mid - 4.f * sc, b.y - 9.f * sc}, tr("Try beta"), true)) {
            closeAt = 0;
            s.beta = true;
            update::acceptBeta();
        }
        if (pillButton("beta-later", {mid + 4.f * sc, a.y + 31.f * sc}, {b.x - 12.f * sc, b.y - 9.f * sc}, tr("Not now"), false)) {
            s.betaDeclined = u.version;
            update::dismiss();
        }
    } else if (u.state == State::downloading) {
        std::string title = std::string(tr("Downloading ")) + u.tag + " …";
        text(d, mono, 11.5f, {a.x + 12.f * sc, a.y + 12.f * sc}, rgba(accent), "◆");
        text(d, body, 11.5f, {a.x + 26.f * sc, a.y + 12.f * sc}, rgba(ink, 0.95f), title);
        ImVec2 ta{a.x + 12.f * sc, a.y + 39.f * sc}, tb{b.x - 12.f * sc, a.y + 45.f * sc};
        d->AddRectFilled(ta, tb, rgba(edge), 3.f * sc);
        float w = tb.x - ta.x;
        if (u.progress > 0.01f) {
            d->AddRectFilled(ta, {ta.x + w * std::clamp(u.progress, 0.f, 1.f), tb.y}, rgba(accent), 3.f * sc);
        } else {
            float pos = std::fmod(now * 0.7f, 1.f);
            float seg = w * 0.28f;
            float sx = ta.x + (w - seg) * pos;
            d->AddRectFilled({sx, ta.y}, {sx + seg, tb.y}, rgba(accent, 0.85f), 3.f * sc);
        }
    } else if (u.state == State::applying) {
        const char* msg = tr("Installing update …");
        ImVec2 m = measure(body, 12.f, msg);
        float cy = (a.y + b.y) * 0.5f;
        text(d, mono, 12.f, {a.x + 14.f * sc, cy - m.y * 0.5f}, rgba(accent), "◆");
        text(d, body, 12.f, {a.x + 30.f * sc, cy - m.y * 0.5f}, rgba(ink, 0.95f), msg);
    } else if (u.state == State::failed) {
        const char* title = tr("Update failed · see log");
        ImVec2 tp{a.x + 12.f * sc, a.y + 9.f * sc};
        text(d, mono, 11.5f, tp, rgba(bad), "×");
        text(d, body, 11.5f, {tp.x + 14.f * sc, tp.y}, rgba(bad), title);
        hit("upd-log", tp, {b.x - 12.f * sc, tp.y + 16.f * sc});
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (!u.error.empty()) tip(tr(u.error.c_str()));
        }
        if (ImGui::IsItemClicked()) openLogs();
        float mid = (a.x + b.x) * 0.5f;
        if (pillButton("upd-retry", {a.x + 12.f * sc, a.y + 31.f * sc}, {mid - 4.f * sc, b.y - 9.f * sc}, tr("Retry"), false)) {
            closeAt = 0;
            update::begin();
        }
        if (pillButton("upd-dismiss", {mid + 4.f * sc, a.y + 31.f * sc}, {b.x - 12.f * sc, b.y - 9.f * sc}, tr("Later"), false))
            update::dismiss();
    }
}

// now and then a glint runs over the solid button, like light over glass; kept off the rounded ends
void glint(ImDrawList* d, ImVec2 a, ImVec2 b, float r, float alpha) {
    float t = std::fmod(now, 5.f) / 0.9f;
    if (!motion || alpha <= 0.f || t >= 1.f) return;
    float band = 18.f * sc, lean = (b.y - a.y) * 0.5f;
    float x = a.x - band - lean + (b.x - a.x + 2.f * (band + lean)) * t;
    d->PushClipRect({a.x + r, a.y}, {b.x - r, b.y}, true);
    d->AddQuadFilled({x + lean, a.y}, {x + lean + band, a.y}, {x + band, b.y}, {x, b.y}, rgba(white, 0.2f * alpha * std::sin(pi * t)));
    d->PopClipRect();
}

void mainButton(ImDrawList* d, const worker::Status& st) {
    using worker::Phase;
    ImVec2 a = at(24, buttonTop), b = at(width - 24, buttonBottom);
    bool clicked = hit("go", a, b);
    bool armed = st.phase == Phase::armed, busy = st.phase == Phase::injecting;
    bool paused = st.updatePending;
    bool live = !st.facet && !busy && !paused;
    bool hovered = ImGui::IsItemHovered() && live;
    bool held = ImGui::IsItemActive() && live;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (clicked && live) {
        if (armed) worker::cancel();
        else worker::request();
    }
    float hot = ease("go-hover", hovered ? 1.f : 0.f);
    float solid = ease("go-solid", !st.facet && !armed && !busy && !paused ? 1.f : 0.f, 12.f);
    float lift = (hot * 1.f - (held ? 1.5f : 0.f)) * sc;
    ImVec2 pa{a.x, a.y - lift}, pb{b.x, b.y - lift};
    float r = 8.f * sc;
    if (solid > 0.01f)
        for (int i = 1; i <= 3; i++) {
            float g = float(i) * 1.6f * sc;
            d->AddRectFilled({pa.x, pa.y + g}, {pb.x, pb.y + g}, rgba(0x000000, 0.08f * solid * (1.f + hot)), r + g * 0.5f);
        }
    d->AddRectFilled(pa, pb, rgba(blend(bg, blend(accent, accentHot(), hot), solid)), r);
    glint(d, pa, pb, r, solid);
    if (solid > 0.01f) {
        ImVec2 inset{sc, sc};
        d->AddRect(pa + inset, pb - inset, rgba(accentPale(), solid * 0.14f), r - sc, 0, sc);
    }
    if (solid < 0.99f) d->AddRect(pa, pb, rgba(blend(edge, 0x3A353D, hot), 1.f - solid), r, 0, 1.f * sc);

    std::string label =
        tr(st.facet ? "Loaded" : busy ? "Loading" : paused ? "Update pending" : armed ? "Cancel" : st.phase == Phase::failed ? "Retry" : "Inject");
    ImVec2 m = measure(strong, 14.f, label);
    float icon = st.facet || busy || armed ? 18.f * sc : 0.f;
    float x = (pa.x + pb.x - m.x - icon) * 0.5f, cy = (pa.y + pb.y) * 0.5f;
    ImU32 col = solid > 0.5f ? rgba(bg) : st.facet ? rgba(good) : paused ? rgba(muted) : rgba(ink);
    text(d, strong, 14.f, {x, cy - m.y * 0.5f}, col, label);
    float ix = x + m.x + 11.f * sc;
    if (busy || armed) {
        float ang = now * 5.f;
        d->PathArcTo({ix, cy}, 5.f * sc, ang, ang + pi * 1.4f, 14);
        d->PathStroke(rgba(accent), 0, 1.6f * sc);
    } else if (st.facet) {
        float t = ease("go-check", 1.f, 8.f);
        ImVec2 p0{ix - 5.f * sc, cy}, p1{ix - 1.5f * sc, cy + 3.5f * sc}, p2{ix + 5.f * sc, cy - 3.5f * sc};
        float k0 = std::min(1.f, t * 2.f), k1 = std::clamp(t * 2.f - 1.f, 0.f, 1.f);
        d->AddLine(p0, {p0.x + (p1.x - p0.x) * k0, p0.y + (p1.y - p0.y) * k0}, rgba(good), 1.8f * sc);
        if (k1 > 0.f) d->AddLine(p1, {p1.x + (p2.x - p1.x) * k1, p1.y + (p2.y - p1.y) * k1}, rgba(good), 1.8f * sc);
    }
    if (!st.facet) *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("go-check"), 0.f) = 0.f;
}

// the log folder, next to the gear while the settings show
void logsIcon(ImDrawList* d, ImVec2 c) {
    ImVec2 a{c.x - 12.f * sc, c.y - 11.f * sc}, b{c.x + 12.f * sc, c.y + 11.f * sc};
    if (hit("logs", a, b)) openLogs();
    bool hovered = ImGui::IsItemHovered();
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        tip(tr("Log folder"));
    }
    float t = ease("logs-h", hovered ? 1.f : 0.f, 22.f);
    if (t > 0.01f) d->AddRectFilled(a, b, rgba(raised, t), 6.f * sc);
    ImU32 col = rgba(blend(muted, ink, t));
    float u = sc, w = 1.3f * sc;
    d->AddRect({c.x - 6.f * u, c.y - 3.f * u}, {c.x + 6.f * u, c.y + 5.f * u}, col, 1.5f * u, 0, w);
    d->AddLine({c.x - 6.f * u, c.y - 3.f * u}, {c.x - 6.f * u, c.y - 5.f * u}, col, w);
    d->AddLine({c.x - 6.f * u, c.y - 5.f * u}, {c.x - 1.5f * u, c.y - 5.f * u}, col, w);
    d->AddLine({c.x - 1.5f * u, c.y - 5.f * u}, {c.x + 0.5f * u, c.y - 3.f * u}, col, w);
}

void footer(ImDrawList* d, const worker::Status& st) {
    ImVec2 c = at(36, height - 16);
    bool clicked = hit("gear", {c.x - 12.f * sc, c.y - 11.f * sc}, {c.x + 12.f * sc, c.y + 11.f * sc});
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float t = ease("gear", hovered ? 1.f : 0.f, 22.f);
    if (t > 0.01f) d->AddRectFilled({c.x - 12.f * sc, c.y - 11.f * sc}, {c.x + 12.f * sc, c.y + 11.f * sc}, rgba(raised, t), 6.f * sc);
    gear(d, c, rgba(page == Page::settings ? accent : blend(muted, ink, t)));
    if (clicked) page = page == Page::settings ? Page::main : Page::settings;
    if (page == Page::settings) logsIcon(d, at(62, height - 16));
    std::string_view right = !st.facet ? FACET_VERSION : tr(page == Page::settings ? "Ctrl+End unloads Facet" : "Right Shift opens the menu");
    ImVec2 m = measure(body, 11.f, right);
    text(d, body, 11.f, {(width - 26.f) * sc - m.x, c.y - m.y * 0.5f}, rgba(muted), right);
}

void switchRow(ImDrawList* d, const char* id, const char* label, bool& on, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    bool clicked = hit(id, a, b);
    bool hovered = ImGui::IsItemHovered();
    float h = ease((std::string(id) + "-h").c_str(), hovered ? 1.f : 0.f, 22.f);
    if (h > 0.01f) d->AddRectFilled(a, b, rgba(raised, h * 0.8f), 7.f * sc);
    float mid = (a.y + b.y) * 0.5f;
    ImVec2 m = measure(body, 12.5f, label);
    text(d, body, 12.5f, {a.x + 10.f * sc, mid - m.y * 0.5f}, rgba(ink, 0.9f), label);
    ImVec2 ta{b.x - 40.f * sc, mid - 8.f * sc}, tb{b.x - 10.f * sc, mid + 8.f * sc};
    if (clicked) {
        on = !on;
        if (on) burst(ta, tb);
    }
    float t = ease(id, on ? 1.f : 0.f);
    d->AddRectFilled(ta, tb, rgba(blend(hovered ? 0x353139 : edge, accent, t)), 8.f * sc);
    d->AddCircleFilled({ta.x + 8.f * sc + t * 14.f * sc, mid}, 5.5f * sc, rgba(blend(0x8A838D, bg, t)));
}

// chips side by side with an accent pill sliding under the picked one; returns the chip clicked, -1 for none
int segments(ImDrawList* d, const char* id, const char* const* labels, int count, int picked, ImVec2 a, ImVec2 b) {
    float mid = (a.y + b.y) * 0.5f;
    float part = (b.x - a.x) / float(count);
    ImGui::PushID(id);
    d->AddRectFilled(a, b, rgba(edge), 7.f * sc);
    float t = ease("pill", float(picked));
    d->AddRectFilled({a.x + 2.f * sc + t * part, a.y + 2.f * sc}, {a.x + part - 2.f * sc + t * part, b.y - 2.f * sc}, rgba(accent), 5.f * sc);
    int clicked = -1;
    for (int i = 0; i < count; i++) {
        ImGui::PushID(i);
        ImVec2 ca{a.x + part * float(i), a.y}, cb{ca.x + part, b.y};
        if (hit("chip", ca, cb)) clicked = i;
        bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImVec2 m = measure(strong, 11.f, labels[i]);
        ImU32 col = i == picked ? rgba(bg) : rgba(hovered ? ink : muted);
        text(d, strong, 11.f, {(ca.x + cb.x - m.x) * 0.5f, mid - m.y * 0.5f}, col, labels[i]);
        ImGui::PopID();
    }
    ImGui::PopID();
    return clicked;
}

void settingLabel(ImDrawList* d, const char* label, float x, float mid) {
    ImVec2 m = measure(body, 12.5f, label);
    text(d, body, 12.5f, {x, mid - m.y * 0.5f}, rgba(ink, 0.9f), label);
}

void languageRow(ImDrawList* d, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    float mid = (a.y + b.y) * 0.5f;
    settingLabel(d, tr("Language"), a.x + 10.f * sc, mid);
    // one compact pill: a click walks through Auto and the eleven languages, like the client's language row
    const locale::Code picked = lang::chosen();
    const std::string label = picked == locale::Code::Auto
                                  ? std::string(tr("Automatic")) + " (" + locale::info(lang::current()).nativeName + ")"
                                  : std::string(locale::info(picked).nativeName);
    float pw = std::clamp(measure(strong, 11.f, label).x + 24.f * sc, 70.f * sc, 190.f * sc);
    ImVec2 pa{b.x - pw - 10.f * sc, mid - 11.f * sc}, pb{b.x - 10.f * sc, mid + 11.f * sc};
    bool clicked = hit("lang", pa, pb);
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    d->AddRectFilled(pa, pb, rgba(hovered ? 0x353139 : edge), 7.f * sc);
    ImVec2 m = measure(strong, 11.f, label);
    text(d, strong, 11.f, {(pa.x + pb.x - m.x) * 0.5f, mid - m.y * 0.5f}, rgba(hovered ? ink : muted), label);
    if (clicked) {
        const int next = (int(picked) + 1) % int(locale::Code::Count);
        lang::setLanguage(locale::Code(next));
    }
}

// the rainbow's swatch: a colour wheel that turns along while the rainbow runs. The slices are filled without
// antialiasing, which would leave a light seam between each two; a smooth disc under them keeps the rim round.
void wheel(ImDrawList* d, ImVec2 c, float r, float turn) {
    constexpr int slices = 12;
    d->AddCircleFilled(c, r, rgba(0xC9BFD3), 24);
    ImDrawListFlags flags = d->Flags;
    d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int k = 0; k < slices; k++) {
        float a0 = (float(k) / float(slices) + turn) * 2.f * pi, a1 = a0 + 2.f * pi / float(slices);
        d->PathLineTo(c);
        d->PathArcTo(c, r - 0.5f * sc, a0, a1, 3);
        d->PathFillConvex(rgba(scheme::rainbowTint(float(k) / float(slices))));
    }
    d->Flags = flags;
}

// the eight accents, the own colour picked in the menu and the rainbow; the menu in the game follows a pick here, and
// the other way round
void accentRow(ImDrawList* d, Settings& s, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    float mid = (a.y + b.y) * 0.5f;
    settingLabel(d, tr("Accent"), a.x + 10.f * sc, mid);
    constexpr float dot = 15.f, gap = 6.f;
    float x = b.x - 10.f * sc - (dot * float(scheme::count + 2) + gap * float(scheme::count + 1)) * sc;
    ImGui::PushID("accent");
    for (int i = 0; i <= scheme::count + 1; i++) {
        bool own = i == scheme::count, rainbow = i == scheme::count + 1;
        ImVec2 c{x + (float(i) * (dot + gap) + dot * 0.5f) * sc, mid};
        float r = dot * 0.5f * sc;
        ImGui::PushID(i);
        bool clicked = hit("dot", {c.x - r, c.y - r}, {c.x + r, c.y + r});
        bool hovered = ImGui::IsItemHovered();
        float h = ease("hover", hovered ? 1.f : 0.f, 22.f);
        ImGui::PopID();
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            tip(tr(rainbow ? "Rainbow" : own ? "Custom color" : scheme::accents[i].name));
        }
        bool picked = rainbow ? s.look.rainbow : !s.look.rainbow && s.look.accent == i;
        if (clicked && !picked) {
            if (rainbow) s.look.rainbow = true;
            else s.look = {i, false, s.look.motion, s.look.own};
            burst({c.x - r, c.y - r}, {c.x + r, c.y + r});
        }
        float grow = h * sc;
        if (rainbow) wheel(d, c, r + grow, s.look.rainbow && motion ? scheme::rainbowHue(now) : 0.f);
        else d->AddCircleFilled(c, r + grow, rgba(own ? scheme::tintOf({.accent = scheme::count, .own = s.look.own}) : scheme::accents[i].tint), 20);
        if (picked) d->AddCircle(c, r + 3.f * sc, rgba(ink, 0.9f), 24, 1.4f * sc);
    }
    ImGui::PopID();
}

// with a main client: its camera and input settings, the default, or Facet's own as without one
void sourceRow(ImDrawList* d, Settings& s, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    float mid = (a.y + b.y) * 0.5f;
    settingLabel(d, tr("Camera & input"), a.x + 10.f * sc, mid);
    const char* labels[] = {mainclient::name(s.client.main), "Facet"};
    int clicked = segments(d, "source", labels, 2, s.client.own ? 1 : 0, {b.x - 124.f * sc, mid - 11.f * sc}, {b.x - 10.f * sc, mid + 11.f * sc});
    if (clicked >= 0) s.client.own = clicked == 1;
}

// with or without a main client, and which: Facet loads after it, takes none of its keys and leaves it the camera
void clientRow(ImDrawList* d, Settings& s) {
    using mainclient::Kind;
    static constexpr Kind kinds[] = {Kind::none, Kind::oderso, Kind::flarial};
    ImVec2 a = at(24, 274), b = at(width - 24, 300);
    float mid = (a.y + b.y) * 0.5f;
    const char* label = tr("main client");
    ImVec2 m = measure(mono, 12.f, label);
    text(d, mono, 12.f, {a.x + 2.f * sc, mid - m.y * 0.5f}, rgba(muted), label);
    const char* labels[] = {tr("None"), mainclient::name(Kind::oderso), mainclient::name(Kind::flarial)};
    int picked = int(std::ranges::find(kinds, s.client.main) - std::begin(kinds));
    int clicked = segments(d, "client", labels, 3, picked, {b.x - 174.f * sc, a.y}, b);
    if (clicked >= 0) s.client.main = kinds[clicked];
}

std::string videoHint(const Settings& s, const worker::Status& st) {
    const char* main = mainclient::name(s.client.main);
    if (!mainclient::facetFeel(s.client)) return named("Facet leaves VSync, input response and field of view to {}.", main);
    // Facet in the game reads video.ini every 2 s and switches both live
    if (st.videoPending && st.facet) return tr("Applies in the running game now");
    if (st.videoPending) return tr("Applies when Minecraft restarts");
    if (*main) return tr(mainclient::vsyncNote(s.client.main));
    if (!s.vsync && s.inputResponse) return tr("VSync off through Facet, improved input response stays on");
    return {};
}

// a small switch on the bottom line, because with a main client and Facet's own camera the rows above fill the page;
// the beta switch sits at the right end, the count switch at the left
void lineSwitch(ImDrawList* d, const char* id, const char* label, const char* note, bool& on, bool right, float y, float lineHeight) {
    ImVec2 m = measure(body, 11.f, label);
    float mid = y + lineHeight * 0.5f, edge0 = 22.f * sc, edge1 = (width - 22.f) * sc;
    float textX = right ? edge1 - 32.f * sc - m.x : edge0;
    float switchX = right ? edge1 - 24.f * sc : edge0 + m.x + 8.f * sc;
    ImVec2 ta{switchX, mid - 6.f * sc}, tb{switchX + 24.f * sc, mid + 6.f * sc};
    ImVec2 ha{std::min(textX, ta.x), y - 3.f * sc}, hb{std::max(textX + m.x, tb.x), y + lineHeight + 3.f * sc};
    bool clicked = hit(id, ha, hb);
    bool hovered = ImGui::IsItemHovered();
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        tip(tr(note));
    }
    if (clicked) {
        on = !on;
        if (on) burst(ta, tb);
    }
    text(d, body, 11.f, {textX, mid - m.y * 0.5f}, rgba(hovered ? ink : muted), label);
    float t = ease(id, on ? 1.f : 0.f);
    d->AddRectFilled(ta, tb, rgba(blend(hovered ? 0x353139 : edge, accent, t)), 6.f * sc);
    d->AddCircleFilled({ta.x + 6.f * sc + t * 12.f * sc, mid}, 4.f * sc, rgba(blend(0x8A838D, bg, t)));
}

// the settings take the place of the status lines and the button; resizing the window instead flickered on some PCs
void settingsPanel(ImDrawList* d, Settings& settings, const worker::Status& st) {
    constexpr float row = 31.f;
    float y = settingsTop;
    bool wasAuto = settings.autoInject;
    switchRow(d, "auto", tr("Inject automatically"), settings.autoInject, y);
    if (settings.autoInject != wasAuto) worker::setAuto(settings.autoInject);
    switchRow(d, "close", tr("Close after loading"), settings.closeAfter, y += row);
    languageRow(d, y += row);
    accentRow(d, settings, y += row);
    if (settings.client.main != mainclient::Kind::none) sourceRow(d, settings, y += row);
    if (mainclient::facetFeel(settings.client)) {
        switchRow(d, "vsync", tr("VSync"), settings.vsync, y += row);
        switchRow(d, "response", tr("Improved input response"), settings.inputResponse, y += row);
    }
    if (std::string hint = videoHint(settings, st); !hint.empty()) {
        float wrap = (width - 44.f) * sc;
        d->AddText(body, 11.f * sc, at(22, y + row + 5.f), rgba(muted), hint.c_str(), nullptr, wrap);
    }
    float lineY = at(0, height - 47.f).y, lineHeight = measure(body, 11.f, "Ag").y;
    lineSwitch(d, "count", tr("Anonymous count"), countNote, settings.count, false, lineY, lineHeight);
    lineSwitch(d, "beta", tr("Beta updates"), betaNote, settings.beta, true, lineY, lineHeight);
}

// the running game's version is major.minor.build, a copy's the whole file version
bool sameGame(const std::string& running, const std::string& build) { return !running.empty() && build.starts_with(running + "."); }

std::string gigabytes(uint64_t bytes) {
    std::string s = std::format("{:.1f} GB", double(bytes) / double(1ull << 30));
    if (lang::current() != locale::Code::En) std::ranges::replace(s, '.', ',');
    return s;
}

std::string stepLine(const versions::Status& vs) {
    using versions::Step;
    switch (vs.step) {
    case Step::keeping: return tr("Copying it before Windows replaces it");
    case Step::downloading:
        if (!vs.total) return tr("Downloading from Microsoft …");
        return std::format("{} {} / {} MB", tr("Downloading"), vs.done >> 20, vs.total >> 20);
    case Step::installing: return tr("Windows installs it, this takes a while …");
    case Step::copying: return tr("Copying into Facet's folder");
    case Step::backing: return tr("Backing up your worlds first");
    case Step::starting: return tr("Starting …");
    default: return "…";
    }
}

// a square-ish pill like the update card's; returns true on a click while live
bool pill(ImDrawList* d, const char* id, ImVec2 a, ImVec2 b, const char* label, bool solid, bool live) {
    bool clicked = hit(id, a, b) && live;
    bool hovered = ImGui::IsItemHovered() && live;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float h = ease(id, hovered ? 1.f : 0.f, 22.f);
    float r = 6.f * sc, alpha = live ? 1.f : 0.4f;
    if (solid) {
        d->AddRectFilled(a, b, rgba(blend(accent, accentHot(), h), alpha), r);
    } else {
        d->AddRectFilled(a, b, rgba(blend(bg, raised, h), 0.7f * alpha), r);
        d->AddRect(a, b, rgba(blend(edge, 0x3A353D, h), alpha), r, 0, sc);
    }
    ImVec2 m = measure(strong, 11.5f, label);
    ImU32 col = solid ? rgba(bg, alpha) : rgba(blend(muted, ink, 0.6f + 0.4f * h), alpha);
    text(d, strong, 11.5f, {(a.x + b.x - m.x) * 0.5f, (a.y + b.y - m.y) * 0.5f}, col, label);
    return clicked;
}

void progressBar(ImDrawList* d, ImVec2 a, ImVec2 b, const versions::Status& vs) {
    d->AddRectFilled(a, b, rgba(edge), 3.f * sc);
    float w = b.x - a.x;
    bool counted = vs.total && (vs.step == versions::Step::downloading || vs.step == versions::Step::copying ||
                                vs.step == versions::Step::keeping || vs.step == versions::Step::backing);
    if (counted) {
        float k = std::clamp(float(double(vs.done) / double(vs.total)), 0.f, 1.f);
        d->AddRectFilled(a, {a.x + w * k, b.y}, rgba(accent), 3.f * sc);
        return;
    }
    float pos = std::fmod(now * 0.7f, 1.f), seg = w * 0.3f;
    float x = a.x + (w - seg) * pos;
    d->AddRectFilled({x, a.y}, {x + seg, b.y}, rgba(accent, 0.85f), 3.f * sc);
}

void versionRow(ImDrawList* d, const versions::Build& v, const versions::Status& vs, const worker::Status& st, float y) {
    using versions::Step;
    ImGui::PushID(v.build.c_str());
    ImVec2 a = at(12, y), b = at(width - 12, y + 42);
    float mid = (a.y + b.y) * 0.5f;
    bool running = st.game && sameGame(st.version, v.build);
    bool busy = vs.step != Step::idle && vs.busy == v.build;
    bool idle = vs.step == Step::idle;
    bool failed = !vs.error.empty() && vs.failed == v.build;
    bool confirming = removing == v.build && GetTickCount64() < removeUntil;

    float h = ease("row-h", page == Page::versions && ImGui::IsMouseHoveringRect(a, b) ? 1.f : 0.f, 22.f);
    if (h > 0.01f) d->AddRectFilled(a, b, rgba(raised, h * 0.8f), 7.f * sc);
    if (running) d->AddRectFilled({a.x, a.y + 9.f * sc}, {a.x + 2.f * sc, b.y - 9.f * sc}, rgba(good), sc);

    float x = a.x + 10.f * sc;
    text(d, strong, 14.f, {x, a.y + 5.f * sc}, rgba(ink, v.supported ? 0.95f : 0.6f), v.name);
    float nx = x + measure(strong, 14.f, v.name).x + 7.f * sc;
    text(d, mono, 10.5f, {nx, a.y + 8.f * sc}, rgba(muted, 0.8f), v.build);

    std::string line;
    unsigned color = muted;
    if (confirming) line = tr("Click × again to remove this copy"), color = bad;
    else if (busy) line = stepLine(vs), color = ink;
    else if (failed) line = tr(vs.error.c_str()), color = bad;
    else if (running) line = tr("Running now"), color = good;
    else if (v.ready) line = std::string(tr("In Facet's folder")) + " · " + gigabytes(v.bytes);
    else if (v.store) line = tr("Installed by Windows, no download needed");
    else if (!v.supported) line = tr("Facet no longer supports it");
    else line = tr("Download from Microsoft");
    float room = b.x - 104.f * sc - x;
    if (measure(body, 11.f, line).x > room) {
        while (line.size() > 1 && measure(body, 11.f, line + "…").x > room) {
            while (!line.empty() && (line.back() & 0xC0) == 0x80) line.pop_back();
            if (!line.empty()) line.pop_back();
        }
        line += "…";
    }
    ImVec2 lp{x, a.y + 23.f * sc};
    text(d, body, 11.f, lp, rgba(color, 0.95f), line);
    if (failed && ImGui::IsMouseHoveringRect(lp, {lp.x + room, lp.y + 14.f * sc})) tip(tr(vs.error.c_str()));

    ImVec2 pa{b.x - 82.f * sc, mid - 12.f * sc}, pb{b.x - 10.f * sc, mid + 12.f * sc};
    if (busy) {
        progressBar(d, {pa.x, mid - 2.5f * sc}, {pb.x, mid + 2.5f * sc}, vs);
        if (vs.step == Step::downloading && pill(d, "stop", {pa.x - 26.f * sc, mid - 10.f * sc}, {pa.x - 6.f * sc, mid + 10.f * sc}, "×", false, true))
            versions::cancel();
    } else if (v.ready) {
        if (pill(d, "play", pa, pb, tr("Play"), true, idle && !st.game)) {
            removing.clear();
            versions::play(v.build);
        }
        ImVec2 ra{pa.x - 26.f * sc, mid - 10.f * sc}, rb{pa.x - 6.f * sc, mid + 10.f * sc};
        bool live = idle && !running;
        bool clicked = hit("remove", ra, rb) && live;
        bool hovered = ImGui::IsItemHovered() && live;
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            tip(tr("Remove this copy"));
        }
        if (clicked && confirming) {
            removing.clear();
            versions::remove(v.build);
        } else if (clicked) {
            removing = v.build;
            removeUntil = GetTickCount64() + 3000;
        }
        ImVec2 c{(ra.x + rb.x) * 0.5f, mid};
        float s = 3.4f * sc;
        ImU32 col = rgba(confirming ? bad : blend(muted, ink, hovered ? 1.f : 0.f), live ? 0.9f : 0.3f);
        d->AddLine({c.x - s, c.y - s}, {c.x + s, c.y + s}, col, 1.2f * sc);
        d->AddLine({c.x - s, c.y + s}, {c.x + s, c.y - s}, col, 1.2f * sc);
    } else if (v.supported) {
        if (pill(d, "get", pa, pb, tr("Get"), false, idle)) versions::fetch(v.build);
    }
    ImGui::PopID();
}

void openFolder(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// every Minecraft version Facet has signatures for: a copy of each in Facet's folder starts with one click
void versionsPanel(ImDrawList* d, const Settings& settings, const worker::Status& st) {
    auto vs = versions::status();
    float y = settingsTop;
    ImVec2 ba = at(12, y), bb = at(38, y + 26);
    if (hit("back", ba, bb)) page = Page::main;
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float t = ease("back-h", hovered ? 1.f : 0.f, 22.f);
    if (t > 0.01f) d->AddRectFilled(ba, bb, rgba(raised, t), 6.f * sc);
    ImVec2 c{(ba.x + bb.x) * 0.5f + sc, (ba.y + bb.y) * 0.5f};
    ImU32 col = rgba(blend(muted, ink, t));
    d->AddLine({c.x + 2.f * sc, c.y - 4.5f * sc}, {c.x - 2.5f * sc, c.y}, col, 1.4f * sc);
    d->AddLine({c.x - 2.5f * sc, c.y}, {c.x + 2.f * sc, c.y + 4.5f * sc}, col, 1.4f * sc);
    const char* title = tr("Minecraft version");
    ImVec2 m = measure(strong, 13.5f, title);
    text(d, strong, 13.5f, {at(44, 0).x, (ba.y + bb.y - m.y) * 0.5f}, rgba(ink, 0.95f), title);

    y += 32.f;
    constexpr size_t shownRows = 4;
    size_t rows = std::min(vs.builds.size(), shownRows);
    for (size_t i = 0; i < rows; i++, y += 44.f) versionRow(d, vs.builds[i], vs, st, y);
    if (vs.builds.empty()) {
        text(d, body, 12.f, at(22, y + 6.f), rgba(muted), tr("Looking for versions …"));
        y += 30.f;
    }

    std::string hint;
    unsigned hintColor = muted;
    if (!vs.note.empty()) hint = tr(vs.note.c_str()), hintColor = amber;
    else if (settings.client.main != mainclient::Kind::none)
        hint = named("Versions started here run without {}, unless its own launcher joins them.", mainclient::name(settings.client.main));
    else hint = tr("Facet keeps its own copy of each version. Missing ones come from Microsoft through Windows, so your account must own Minecraft. Your worlds are backed up before an older version starts.");
    d->AddText(body, 11.f * sc, at(22, y + 6.f), rgba(hintColor), hint.c_str(), nullptr, (width - 44.f) * sc);

    ImVec2 lm = measure(body, 11.f, tr("Open folder"));
    ImVec2 la = at(22, height - 47.f), lb{la.x + lm.x, la.y + lm.y};
    if (hit("vfolder", la, lb)) openFolder(versions::folder());
    bool linkHovered = ImGui::IsItemHovered();
    if (linkHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    text(d, body, 11.f, la, rgba(linkHovered ? ink : muted), tr("Open folder"));
}

}

void loadFonts() {
    auto& io = ImGui::GetIO();
    auto mergeFirst = [](std::initializer_list<const wchar_t*> names) {
        wchar_t windows[MAX_PATH]{};
        if (!GetWindowsDirectoryW(windows, MAX_PATH)) return;
        for (auto* name : names) {
            auto path = std::filesystem::path(windows) / L"Fonts" / name;
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) continue;
            ImFontConfig cfg;
            cfg.MergeMode = true;
            ImGui::GetIO().Fonts->AddFontFromFileTTF(path.string().c_str(), 16.f, &cfg);
            return;
        }
    };
    auto embedded = [&](int id) -> ImFont* {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        void* data = g ? LockResource(g) : nullptr;
        if (!data) return nullptr;
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        return io.Fonts->AddFontFromMemoryTTF(data, int(SizeofResource(nullptr, r)), 16.f, &cfg);
    };
    // Segoe UI as a merged fallback covers Polish, Turkish and Cyrillic where the display font has no glyph
    body = embedded(2);
    if (body) mergeFirst({L"segoeui.ttf", L"arial.ttf"});
    strong = embedded(3);
    if (strong) mergeFirst({L"seguisb.ttf", L"segoeuib.ttf", L"segoeui.ttf"});
    mono = embedded(6);
    if (mono) mergeFirst({L"consola.ttf", L"segoeui.ttf"});
    if (!body) body = io.Fonts->AddFontDefault();
    if (!strong) strong = body;
    if (!mono) mono = body;
}

void setScale(float scale) { sc = scale; }
void setPicture(void* view, int w, int h) {
    picture = ImTextureID(view);
    pictureAspect = h ? float(w) / float(h) : 2.f;
}
float titleHeight() { return 160.f * sc; }
float closeZone() { return 76.f * sc; }
bool hitsControl(float x, float y) {
    // the settings reach up into the area that drags the window
    if (page != Page::main && y >= at(0, settingsTop).y) return true;
    if (!updateCardVisible(update::status())) return false;
    ImVec2 a = at(18, 36), b = at(width - 18, 98);
    return x >= a.x && x <= b.x && y >= a.y && y <= b.y;
}
int baseWidth() { return int(width); }
int baseHeight() { return int(height); }
bool closeDue() {
    auto state = update::status().state;
    return closeAt && !update::pending() && state != update::State::failed && GetTickCount64() >= closeAt;
}

void tick(const Settings& settings) {
    auto st = worker::status();
    if (st.game && !st.version.empty()) versions::seen(st.version);
    // a game started from the versions page gets Facet like a click on Inject
    if (int starts = versions::status().starts; starts > seenStarts) {
        seenStarts = starts;
        page = Page::main;
        worker::request();
    }
    int count = st.injections;
    if (count <= seenInjections) return;
    seenInjections = count;
    landedAt = GetTickCount64();
    if (settings.closeAfter) closeAt = GetTickCount64() + 1500;
}

bool frame(HWND window, Settings& settings) {
    now += ImGui::GetIO().DeltaTime;
    motion = settings.look.motion;
    accent = settings.look.rainbow ? scheme::rainbowTint(scheme::rainbowHue(now)) : scheme::tintOf(settings.look);
    if (page != Page::main && ImGui::IsKeyPressed(ImGuiKey_Escape)) page = Page::main;
    if (page != Page::main) panel = page;
    float shown = ease("settings", page != Page::main ? 1.f : 0.f, 18.f);

    ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::Begin("facet", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* d = ImGui::GetWindowDrawList();

    auto st = worker::status();
    auto upd = update::status();
    bool close = false;
    d->AddRectFilled({0, 0}, size, rgba(bg));
    backdrop(d, shown);
    topRim(d);
    centeredWordmark(d, wordmarkTop + (wordmarkRaised - wordmarkTop) * shown, 36.f);
    topIcons(d, window, close);
    updateCard(d, upd, settings);
    // one side fades out before the other fades in, so the two never overlap
    float out = std::clamp(1.f - shown * 2.f, 0.f, 1.f), in = std::clamp(shown * 2.f - 1.f, 0.f, 1.f);
    int from = d->VtxBuffer.Size;
    if (out > 0.f) {
        ImGui::BeginDisabled(page != Page::main);
        logLines(d, st);
        clientRow(d, settings);
        mainButton(d, st);
        ImGui::EndDisabled();
        fade(d, from, out, -6.f * sc * (1.f - out));
    }
    from = d->VtxBuffer.Size;
    if (in > 0.f) {
        ImGui::BeginDisabled(page == Page::main);
        if (panel == Page::versions) versionsPanel(d, settings, st);
        else settingsPanel(d, settings, st);
        ImGui::EndDisabled();
        fade(d, from, in, 6.f * sc * (1.f - in));
    }
    footer(d, st);
    // Facet just got in: a few accent pixels fly off the button, unless the window was down at the time
    if (landedAt && GetTickCount64() - landedAt < 400 && page == Page::main) burst(at(24, buttonTop), at(width - 24, buttonBottom));
    landedAt = 0;
    flying.draw(d, blend(accent, white, 0.4f), sc);
    tick(settings);

    ImGui::End();
    ImGui::PopStyleVar();
    return !close && !closeDue();
}

}
