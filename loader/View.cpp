#include "View.hpp"
#include "Lang.hpp"
#include "Update.hpp"
#include "Worker.hpp"
#include "../src/ui/Logo.hpp"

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

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace view {

namespace {

using lang::tr;

constexpr float width = 320.f, height = 392.f;
constexpr float pi = 3.14159265f;

ImFont* body = nullptr;
ImFont* strong = nullptr;
ImFont* mono = nullptr;
ImTextureID picture = 0;
float pictureAspect = 2.f;
float sc = 1.f;
float now = 0.f;
bool settingsOpen = false;
ULONGLONG closeAt = 0;
int seenInjections = 0;

constexpr unsigned bg = 0x141215, raised = 0x1F1C21, edge = 0x2A272D, ink = 0xEDEAEE, muted = 0x8F8992;
constexpr unsigned pink = 0xF28DB2, good = 0x7FCFA2, amber = 0xE3B873, bad = 0xEE7F8C;

ImU32 rgba(unsigned hex, float a = 1.f) {
    return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, int(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f));
}

unsigned blend(unsigned a, unsigned b, float t) {
    auto ch = [&](int s) { return unsigned(float((a >> s) & 0xFF) + (float((b >> s) & 0xFF) - float((a >> s) & 0xFF)) * t + 0.5f) << s; };
    return ch(16) | ch(8) | ch(0);
}

ImVec2 at(float x, float y) { return {x * sc, y * sc}; }

ImVec2 measure(ImFont* f, float size, std::string_view t) { return f->CalcTextSizeA(size * sc, FLT_MAX, 0.f, t.data(), t.data() + t.size()); }

void text(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t) {
    d->AddText(f, size * sc, p, c, t.data(), t.data() + t.size());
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
        ImU32 col = rgba(blend(muted, isClose ? 0xFFFFFF : ink, t));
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

// the crystals fade out towards the wordmark; the picture is dimmed so it never competes with the text
void backdrop(ImDrawList* d) {
    if (!picture) return;
    ImVec2 a = at(0, 0), b = at(width, 190);
    float boxAspect = (b.x - a.x) / (b.y - a.y);
    float u0 = 0.25f, u1 = 1.f;
    float h = (u1 - u0) * pictureAspect / boxAspect;
    float drift = 0.01f * std::sin(now * 0.15f);
    d->AddImage(picture, a, b, {u0 + drift, 0.06f}, {u1 + drift, 0.06f + h}, rgba(0xFFFFFF, 0.8f));
    d->AddRectFilledMultiColor(at(0, 70), b, rgba(bg, 0.f), rgba(bg, 0.f), rgba(bg), rgba(bg));
    d->AddRectFilledMultiColor(a, at(width, 40), rgba(bg, 0.55f), rgba(bg, 0.55f), rgba(bg, 0.f), rgba(bg, 0.f));
}

void topRim(ImDrawList* d) {
    ImU32 clear = rgba(pink, 0.f);
    ImU32 pearl = rgba(0xFFF0F7, 0.11f);
    ImU32 rose = rgba(pink, 0.27f);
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
    else lines[0] = {"✓", good, tr("minecraft "), st.version.empty() ? tr("running") : st.version};
    if (!st.waitFor.empty()) lines[1] = {"·", amber, tr("waiting for "), st.waitFor == "client" ? tr("another client") : lowered(st.waitFor)};
    else if (others.empty()) lines[1] = {"·", muted, tr("other clients: "), st.game ? tr("none") : "–"};
    else lines[1] = {"✓", good, tr("found: "), others};
    if (st.facet) lines[2] = {"◆", pink, tr("facet loaded · "), tr("right shift")};
    else if (st.phase == Phase::injecting) lines[2] = {"◆", amber, "facet ", tr("loading …")};
    else if (st.waitLeft) lines[2] = {"·", amber, tr("facet loads at the latest in "), std::format("{} s", st.waitLeft)};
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
        while (bright.size() > 1 && measure(mono, 12.f, bright).x > room) {
            while (!bright.empty() && (bright.back() & 0xC0) == 0x80) bright.pop_back();
            if (!bright.empty()) bright.pop_back();
        }
        text(d, mono, 12.f, {x, p.y}, rgba(i == 2 && st.phase == Phase::failed ? bad : ink, 0.92f), bright);
        if (i == 2 && st.phase == Phase::failed) {
            hit("why", p, {x + measure(mono, 12.f, bright).x, p.y + 16.f * sc});
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s%s", tr(st.error.c_str()), st.aclFailed ? tr(" The file permissions could not be set.") : "");
            }
            if (ImGui::IsItemClicked()) openLogs();
        }
    }
}

bool updateCardVisible(const update::Status& u) {
    using update::State;
    return !settingsOpen && (u.state == State::available || u.state == State::downloading || u.state == State::applying ||
                             u.state == State::failed);
}

void updateCard(ImDrawList* d, const update::Status& u) {
    using update::State;
    if (!updateCardVisible(u)) return;

    ImVec2 a = at(18, 36), b = at(width - 18, 98);
    float r = 8.f * sc;
    unsigned border = u.state == State::failed ? bad : pink;
    d->AddRectFilled(a, b, rgba(raised, 0.94f), r);
    d->AddRect(a, b, rgba(border, 0.45f), r, 0, 1.f * sc);

    auto pillButton = [&](const char* id, ImVec2 pa, ImVec2 pb, const char* label, bool primary) {
        bool clicked = hit(id, pa, pb);
        bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        float h = ease(id, hovered ? 1.f : 0.f, 22.f);
        float br = 6.f * sc;
        if (primary) {
            d->AddRectFilled(pa, pb, rgba(blend(pink, 0xF7A9C6, h)), br);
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
        text(d, mono, 11.5f, {a.x + 12.f * sc, a.y + 10.f * sc}, rgba(pink), "◆");
        text(d, strong, 11.5f, {a.x + 26.f * sc, a.y + 10.f * sc}, rgba(ink, 0.95f), title);
        float mid = (a.x + b.x) * 0.5f;
        if (pillButton("upd-go", {a.x + 12.f * sc, a.y + 31.f * sc}, {mid - 4.f * sc, b.y - 9.f * sc}, tr("Update"), true)) {
            closeAt = 0;
            update::begin();
        }
        if (pillButton("upd-later", {mid + 4.f * sc, a.y + 31.f * sc}, {b.x - 12.f * sc, b.y - 9.f * sc}, tr("Later"), false))
            update::dismiss();
    } else if (u.state == State::downloading) {
        std::string title = std::string(tr("Downloading ")) + u.tag + " …";
        text(d, mono, 11.5f, {a.x + 12.f * sc, a.y + 12.f * sc}, rgba(pink), "◆");
        text(d, body, 11.5f, {a.x + 26.f * sc, a.y + 12.f * sc}, rgba(ink, 0.95f), title);
        ImVec2 ta{a.x + 12.f * sc, a.y + 39.f * sc}, tb{b.x - 12.f * sc, a.y + 45.f * sc};
        d->AddRectFilled(ta, tb, rgba(edge), 3.f * sc);
        float w = tb.x - ta.x;
        if (u.progress > 0.01f) {
            d->AddRectFilled(ta, {ta.x + w * std::clamp(u.progress, 0.f, 1.f), tb.y}, rgba(pink), 3.f * sc);
        } else {
            float pos = std::fmod(now * 0.7f, 1.f);
            float seg = w * 0.28f;
            float sx = ta.x + (w - seg) * pos;
            d->AddRectFilled({sx, ta.y}, {sx + seg, tb.y}, rgba(pink, 0.85f), 3.f * sc);
        }
    } else if (u.state == State::applying) {
        const char* msg = tr("Installing update …");
        ImVec2 m = measure(body, 12.f, msg);
        float cy = (a.y + b.y) * 0.5f;
        text(d, mono, 12.f, {a.x + 14.f * sc, cy - m.y * 0.5f}, rgba(pink), "◆");
        text(d, body, 12.f, {a.x + 30.f * sc, cy - m.y * 0.5f}, rgba(ink, 0.95f), msg);
    } else if (u.state == State::failed) {
        const char* title = tr("Update failed · see log");
        ImVec2 tp{a.x + 12.f * sc, a.y + 9.f * sc};
        text(d, mono, 11.5f, tp, rgba(bad), "×");
        text(d, body, 11.5f, {tp.x + 14.f * sc, tp.y}, rgba(bad), title);
        hit("upd-log", tp, {b.x - 12.f * sc, tp.y + 16.f * sc});
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (!u.error.empty()) ImGui::SetTooltip("%s", tr(u.error.c_str()));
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

void mainButton(ImDrawList* d, const worker::Status& st) {
    using worker::Phase;
    ImVec2 a = at(24, 286), b = at(width - 24, 328);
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
    d->AddRectFilled(pa, pb, rgba(blend(bg, blend(pink, 0xF7A9C6, hot), solid)), r);
    if (solid > 0.01f) {
        ImVec2 inset{sc, sc};
        d->AddRect(pa + inset, pb - inset, rgba(0xFFF0F7, solid * 0.14f), r - sc, 0, sc);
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
        d->PathStroke(rgba(pink), 0, 1.6f * sc);
    } else if (st.facet) {
        float t = ease("go-check", 1.f, 8.f);
        ImVec2 p0{ix - 5.f * sc, cy}, p1{ix - 1.5f * sc, cy + 3.5f * sc}, p2{ix + 5.f * sc, cy - 3.5f * sc};
        float k0 = std::min(1.f, t * 2.f), k1 = std::clamp(t * 2.f - 1.f, 0.f, 1.f);
        d->AddLine(p0, {p0.x + (p1.x - p0.x) * k0, p0.y + (p1.y - p0.y) * k0}, rgba(good), 1.8f * sc);
        if (k1 > 0.f) d->AddLine(p1, {p1.x + (p2.x - p1.x) * k1, p1.y + (p2.y - p1.y) * k1}, rgba(good), 1.8f * sc);
    }
    if (!st.facet) *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("go-check"), 0.f) = 0.f;
}

void footer(ImDrawList* d, const worker::Status& st) {
    ImVec2 c = at(36, height - 16);
    bool clicked = hit("gear", {c.x - 12.f * sc, c.y - 11.f * sc}, {c.x + 12.f * sc, c.y + 11.f * sc});
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float t = ease("gear", hovered ? 1.f : 0.f, 22.f);
    if (t > 0.01f) d->AddRectFilled({c.x - 12.f * sc, c.y - 11.f * sc}, {c.x + 12.f * sc, c.y + 11.f * sc}, rgba(raised, t), 6.f * sc);
    gear(d, c, rgba(settingsOpen ? pink : blend(muted, ink, t)));
    if (clicked) settingsOpen = !settingsOpen;
    std::string_view right = st.facet ? tr("Right Shift opens the menu") : FACET_VERSION;
    ImVec2 m = measure(body, 11.f, right);
    text(d, body, 11.f, {(width - 26.f) * sc - m.x, c.y - m.y * 0.5f}, rgba(muted), right);
}

void switchRow(ImDrawList* d, const char* id, const char* label, bool& on, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    bool clicked = hit(id, a, b);
    bool hovered = ImGui::IsItemHovered();
    if (clicked) on = !on;
    float h = ease((std::string(id) + "-h").c_str(), hovered ? 1.f : 0.f, 22.f);
    if (h > 0.01f) d->AddRectFilled(a, b, rgba(raised, h * 0.8f), 7.f * sc);
    float mid = (a.y + b.y) * 0.5f;
    ImVec2 m = measure(body, 12.5f, label);
    text(d, body, 12.5f, {a.x + 10.f * sc, mid - m.y * 0.5f}, rgba(ink, 0.9f), label);
    float t = ease(id, on ? 1.f : 0.f);
    ImVec2 ta{b.x - 40.f * sc, mid - 8.f * sc}, tb{b.x - 10.f * sc, mid + 8.f * sc};
    d->AddRectFilled(ta, tb, rgba(blend(hovered ? 0x353139 : edge, pink, t)), 8.f * sc);
    d->AddCircleFilled({ta.x + 8.f * sc + t * 14.f * sc, mid}, 5.5f * sc, rgba(blend(0x8A838D, bg, t)));
}

void languageRow(ImDrawList* d, float y) {
    ImVec2 a = at(12, y), b = at(width - 12, y + 30);
    float mid = (a.y + b.y) * 0.5f;
    ImVec2 m = measure(body, 12.5f, tr("Language"));
    text(d, body, 12.5f, {a.x + 10.f * sc, mid - m.y * 0.5f}, rgba(ink, 0.9f), tr("Language"));
    ImVec2 sa{b.x - 74.f * sc, mid - 11.f * sc}, sb{b.x - 10.f * sc, mid + 11.f * sc};
    d->AddRectFilled(sa, sb, rgba(edge), 7.f * sc);
    float t = ease("lang", lang::german() ? 0.f : 1.f);
    float half = (sb.x - sa.x) * 0.5f;
    d->AddRectFilled({sa.x + 2.f * sc + t * half, sa.y + 2.f * sc}, {sa.x + half - 2.f * sc + t * half, sb.y - 2.f * sc}, rgba(pink), 5.f * sc);
    const char* codes[] = {"DE", "EN"};
    for (int i = 0; i < 2; i++) {
        ImGui::PushID(i);
        ImVec2 ca{sa.x + half * float(i), sa.y}, cb{ca.x + half, sb.y};
        if (hit("code", ca, cb)) lang::setGerman(i == 0);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        bool on = (i == 0) == lang::german();
        ImVec2 cm = measure(strong, 11.f, codes[i]);
        text(d, strong, 11.f, {(ca.x + cb.x - cm.x) * 0.5f, mid - cm.y * 0.5f}, rgba(on ? bg : muted), codes[i]);
        ImGui::PopID();
    }
}

const char* videoHint(const Settings& s, const worker::Status& st) {
    // Facet in the game reads video.ini every 2 s and switches both live
    if (st.videoPending && st.facet) return "Applies in the running game now";
    if (st.videoPending) return "Applies when Minecraft restarts";
    if (!s.vsync && s.inputResponse) return "VSync off through Facet, improved input response stays on";
    return nullptr;
}

// the settings take the place of the status lines and the button; resizing the window instead flickered on some PCs
void settingsPanel(ImDrawList* d, Settings& settings, const worker::Status& st) {
    bool wasAuto = settings.autoInject;
    switchRow(d, "auto", tr("Inject automatically"), settings.autoInject, 164);
    if (settings.autoInject != wasAuto) worker::setAuto(settings.autoInject);
    switchRow(d, "close", tr("Close after loading"), settings.closeAfter, 195);
    languageRow(d, 226);
    switchRow(d, "vsync", tr("VSync"), settings.vsync, 257);
    switchRow(d, "response", tr("Improved input response"), settings.inputResponse, 288);
    if (const char* hint = videoHint(settings, st)) text(d, body, 11.f, at(22, 324), rgba(muted), tr(hint));
    ImVec2 lm = measure(body, 11.f, tr("Log folder"));
    ImVec2 la = at(22, 345), lb{la.x + lm.x, la.y + lm.y};
    if (hit("logs", la, lb)) openLogs();
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    text(d, body, 11.f, la, rgba(hovered ? ink : muted), tr("Log folder"));
    std::string_view right = tr("Ctrl+End unloads Facet");
    ImVec2 rm = measure(body, 11.f, right);
    text(d, body, 11.f, {(width - 22.f) * sc - rm.x, la.y}, rgba(muted), right);
}

}

void loadFonts() {
    auto& io = ImGui::GetIO();
    auto embedded = [&](int id) -> ImFont* {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        void* data = g ? LockResource(g) : nullptr;
        if (!data) return nullptr;
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        return io.Fonts->AddFontFromMemoryTTF(data, int(SizeofResource(nullptr, r)), 16.f, &cfg);
    };
    body = embedded(2);
    strong = embedded(3);
    mono = embedded(6);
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
    int count = worker::status().injections;
    if (count <= seenInjections) return;
    seenInjections = count;
    if (settings.closeAfter) closeAt = GetTickCount64() + 1500;
}

bool frame(HWND window, Settings& settings) {
    now += ImGui::GetIO().DeltaTime;
    if (settingsOpen && ImGui::IsKeyPressed(ImGuiKey_Escape)) settingsOpen = false;
    float shown = ease("settings", settingsOpen ? 1.f : 0.f, 18.f);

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
    backdrop(d);
    topRim(d);
    centeredWordmark(d, 118.f, 36.f);
    topIcons(d, window, close);
    updateCard(d, upd);
    // one side fades out before the other fades in, so the two never overlap
    float out = std::clamp(1.f - shown * 2.f, 0.f, 1.f), in = std::clamp(shown * 2.f - 1.f, 0.f, 1.f);
    int from = d->VtxBuffer.Size;
    if (out > 0.f) {
        ImGui::BeginDisabled(settingsOpen);
        logLines(d, st);
        mainButton(d, st);
        ImGui::EndDisabled();
        fade(d, from, out, -6.f * sc * (1.f - out));
    }
    from = d->VtxBuffer.Size;
    if (in > 0.f) {
        ImGui::BeginDisabled(!settingsOpen);
        settingsPanel(d, settings, st);
        ImGui::EndDisabled();
        fade(d, from, in, 6.f * sc * (1.f - in));
    }
    footer(d, st);
    tick(settings);

    ImGui::End();
    ImGui::PopStyleVar();
    return !close && !closeDue();
}

}
