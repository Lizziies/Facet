#include "CleanChat.hpp"
#include "core/Clipboard.hpp"
#include "core/Lang.hpp"
#include "game/Chat.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace cleanchat {

std::string stripFormat(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); i++) {
        // UTF-8 '§' is 0xC2 0xA7
        if (uint8_t(text[i]) == 0xC2 && i + 1 < text.size() && uint8_t(text[i + 1]) == 0xA7) {
            i += 2; // skip 0xC2 0xA7 and the following code byte
            continue;
        }
        if (uint8_t(text[i]) == 0xA7 && i + 1 < text.size()) {
            i += 1;
            continue;
        }
        out.push_back(text[i]);
    }
    return out;
}

} // namespace cleanchat

namespace {

constexpr const char* tsFormats[] = {"HH:MM", "HH:MM:SS"};

struct Span {
    std::string text;
    unsigned rgb;
};

struct Entry {
    std::string raw;
    std::string plain;
    std::string timeHm;
    std::string timeHms;
    std::vector<Span> spans;
    ULONGLONG at = 0;
    int count = 1;
};

unsigned mcColor(char code) {
    switch (std::tolower(static_cast<unsigned char>(code))) {
    case '0': return 0x202024;
    case '1': return 0x3B5BDB;
    case '2': return 0x40C057;
    case '3': return 0x22B8CF;
    case '4': return 0xE03131;
    case '5': return 0xAE3EC9;
    case '6': return 0xFAB005;
    case '7': return 0xADB5BD;
    case '8': return 0x6C757D;
    case '9': return 0x748FFC;
    case 'a': return 0x69DB7C;
    case 'b': return 0x66D9E8;
    case 'c': return 0xFF6B6B;
    case 'd': return 0xF783AC;
    case 'e': return 0xFFE066;
    case 'f':
    default: return 0xEDEAEE;
    }
}

std::vector<Span> parseSpans(std::string_view raw) {
    std::vector<Span> out;
    unsigned cur = 0xEDEAEE;
    std::string buf;
    auto flush = [&] {
        if (!buf.empty()) {
            out.push_back({std::move(buf), cur});
            buf.clear();
        }
    };
    for (size_t i = 0; i < raw.size(); i++) {
        if (uint8_t(raw[i]) == 0xC2 && i + 2 < raw.size() && uint8_t(raw[i + 1]) == 0xA7) {
            char code = raw[i + 2];
            flush();
            if (code == 'r' || code == 'R') cur = 0xEDEAEE;
            else if (std::isxdigit(static_cast<unsigned char>(code))) cur = mcColor(code);
            i += 2;
            continue;
        }
        if (raw[i] == '\r') continue;
        buf.push_back(raw[i]);
    }
    flush();
    return out;
}

struct Line {
    std::vector<Span> pieces;
    size_t entry;
    bool first;
};

// One message broken into lines of at most `width`; every line keeps the colours its words had.
void wrap(const std::vector<Span>& spans, size_t entry, ImFont* font, float size, float width, std::vector<Line>& out) {
    std::string text;
    for (const auto& s : spans) text += s.text;
    const char* begin = text.data();
    const char* end = begin + text.size();
    size_t from = out.size();
    for (const char* at = begin; at < end;) {
        while (at < end && (*at == ' ' || *at == '\n')) at++;
        if (at == end) break;
        const char* stop = std::max(font->CalcWordWrapPosition(size, at, end, width), at + 1);
        while (stop < end && (uint8_t(*stop) & 0xC0) == 0x80) stop++;
        stop = std::min(stop, std::find(at, end, '\n'));
        Line line{{}, entry, out.size() == from};
        const char* piece = begin;
        for (const auto& s : spans) {
            const char* a = std::max(piece, at);
            const char* b = std::min(piece + s.text.size(), stop);
            if (a < b) line.pieces.push_back({std::string(a, b), s.rgb});
            piece += s.text.size();
        }
        out.push_back(std::move(line));
        at = stop;
    }
}

void stampNow(std::string& hm, std::string& hms) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char b1[16], b2[16];
    std::snprintf(b1, sizeof(b1), "%02u:%02u", st.wHour, st.wMinute);
    std::snprintf(b2, sizeof(b2), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    hm = b1;
    hms = b2;
}

std::atomic<CleanChat*> owner{nullptr};
std::atomic<bool> gEnabled{false};
std::atomic<bool> gHideVanilla{true};
std::atomic<bool> gStack{true};

std::mutex chatLock;
std::deque<Entry> history;
std::atomic<int> historyLimit{100};
uint64_t historyRevision = 1;

void limitHistory(int requested) {
    int limit = std::clamp(requested, 20, 200);
    std::scoped_lock g(chatLock);
    historyLimit.store(limit);
    while (history.size() > size_t(limit)) history.pop_front();
    ++historyRevision;
}

char searchBuf[96]{};
std::string copyNotice;
double copyNoticeAt = -10.0;

bool onGameChat(const std::string& text, float, bool catchUp) {
    if (!gEnabled.load(std::memory_order_acquire)) return true;
    const bool hide = gHideVanilla.load(std::memory_order_relaxed);
    std::string plain = cleanchat::stripFormat(text);
    if (plain.empty()) return !hide;
    ULONGLONG now = GetTickCount64();
    bool doStack = gStack.load(std::memory_order_relaxed);
    std::scoped_lock g(chatLock);
    if (catchUp) {
        const ULONGLONG win = gamechat::guiHooked() ? 2500 : 1500;
        for (auto it = history.rbegin(); it != history.rend() && now - it->at <= win; ++it)
            if (it->plain == plain) return !hide;
    }
    ++historyRevision;
    if (doStack && !history.empty() && history.back().plain == plain) {
        history.back().count++;
        history.back().at = now;
        stampNow(history.back().timeHm, history.back().timeHms);
    } else {
        Entry e;
        e.raw = text;
        e.plain = std::move(plain);
        stampNow(e.timeHm, e.timeHms);
        e.spans = parseSpans(text);
        e.at = now;
        e.count = 1;
        history.push_back(std::move(e));
        while (history.size() > size_t(historyLimit.load())) history.pop_front();
    }
    return !hide;
}

bool containsCI(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    auto low = [](char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                       [&](char a, char b) { return low(a) == low(b); }) != hay.end();
}

} // namespace

CleanChat::CleanChat()
    : Module("Chat",
             "Clean Facet-styled chat tab with custom text size, spacing, background opacity, optional borders and "
             "timestamps, repeated-message stacking (x2, x3…), keyword highlight, live search and 1-click copy.") {
    present("Chat", "HUD", "chat", "Customisable Facet chat with timestamps, stacking, search and copy.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    owner.store(this, std::memory_order_release);
}

CleanChat::~CleanChat() {
    gEnabled.store(false, std::memory_order_release);
    gamechat::setListener(nullptr);
    owner.store(nullptr, std::memory_order_release);
}

bool CleanChat::available() const { return gamechat::hooked(); }

void CleanChat::readSettings() {
    limitHistory(setting("historyLimit", 100));
    hideVanilla_ = setting("hideVanilla", true);
    timestamps_ = setting("timestamps", true);
    showSeconds_ = setting("showSeconds", false);
    stack_ = setting("stack", true);
    keepColors_ = setting("keepColors", true);
    showAccentBar_ = setting("showAccentBar", true);
    showBorder_ = setting("showBorder", true);
    textShadow_ = setting("textShadow", true);
    maxLines_ = std::clamp(setting("maxLines", 10), 4, 20);
    fadeSec_ = std::clamp(setting("fadeSec", 12), 3, 30);
    widthPx_ = std::clamp(setting("width", 380), 260, 620);
    textSize_ = std::clamp(setting("textSize", 14), 10, 20);
    lineGap_ = std::clamp(setting("lineGap", 2), 0, 8);
    bgOpacity_ = std::clamp(setting("bgOpacity", 72), 0, 100);
    rounding_ = std::clamp(setting("rounding", 0), 0, 10);
    std::string hl = setting("highlight", std::string{});
    std::snprintf(highlightBuf_, sizeof(highlightBuf_), "%s", hl.c_str());
    place_.load(settings());
    gHideVanilla.store(hideVanilla_.load(), std::memory_order_relaxed);
    gStack.store(stack_.load(), std::memory_order_relaxed);
}

void CleanChat::onEnable() {
    gHideVanilla.store(hideVanilla_.load(), std::memory_order_relaxed);
    gStack.store(stack_.load(), std::memory_order_relaxed);
    gEnabled.store(true, std::memory_order_release);
    gamechat::setListener(onGameChat);
}

void CleanChat::onDisable() {
    gEnabled.store(false, std::memory_order_release);
    gamechat::setListener(nullptr);
}

bool CleanChat::draws() const {
    if (!place_.visible()) return false;
    if (ui::menuOpen()) return true;
    ULONGLONG now = GetTickCount64();
    ULONGLONG ttl = ULONGLONG(fadeSec_.load(std::memory_order_relaxed) + 2) * 1000ull;
    std::scoped_lock g(chatLock);
    return !history.empty() && now - history.back().at <= ttl;
}

ImVec2 CleanChat::measure(float k) const {
    float w = std::round(float(widthPx_.load(std::memory_order_relaxed)) * k);
    float base = float(textSize_.load(std::memory_order_relaxed)) * k;
    float fontSz = base * place_.textMul();
    float timeSz = std::max(9.f * k, base * 0.80f) * place_.numberMul();
    float textH = timestamps_.load(std::memory_order_relaxed) ? std::max(fontSz, timeSz) : fontSz;
    float lineH = std::round(textH + float(lineGap_.load(std::memory_order_relaxed) + 4) * k);
    float pad = std::round(8.f * k);
    return {w, std::round(pad * 2.f + lineH * 5.f)};
}

ImVec2 CleanChat::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::round(12.f * sc), std::max(12.f * sc, std::floor(view.y - size.y - 96.f * sc))};
}

void CleanChat::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) {
    float w = std::round(float(widthPx_.load(std::memory_order_relaxed)) * k);
    float base = float(textSize_.load(std::memory_order_relaxed)) * k;
    float fontSz = base * place_.textMul();
    float timeSz = std::max(9.f * k, base * 0.80f) * place_.numberMul();
    const bool showTs = timestamps_.load(std::memory_order_relaxed);
    float textH = showTs ? std::max(fontSz, timeSz) : fontSz;
    float lineH = std::round(textH + float(lineGap_.load(std::memory_order_relaxed) + 4) * k);
    float padX = std::round(9.f * k), padY = std::round(6.f * k);
    bool barOn = showAccentBar_.load(std::memory_order_relaxed);
    bool borderOn = showBorder_.load(std::memory_order_relaxed);
    bool shadowOn = textShadow_.load(std::memory_order_relaxed);
    bool colorsOn = keepColors_.load(std::memory_order_relaxed);
    bool secsOn = showSeconds_.load(std::memory_order_relaxed);
    float barW = barOn ? std::max(2.f, std::round(2.f * k)) : 0.f;
    float bgFactor = float(bgOpacity_.load(std::memory_order_relaxed)) / 100.f;
    float roundPx = std::round(float(rounding_.load(std::memory_order_relaxed)) * k);
    int limit = maxLines_.load(std::memory_order_relaxed);
    ULONGLONG now = GetTickCount64();
    ULONGLONG holdMs = ULONGLONG(fadeSec_.load(std::memory_order_relaxed)) * 1000ull;

    std::vector<Entry> visible;
    std::vector<float> alphas;
    if (sample) {
        Entry e1{"\xC2\xA7" "d[Facet] \xC2\xA7" "fClean chat ready", "[Facet] Clean chat ready", "20:41", "20:41:08",
                 parseSpans("\xC2\xA7" "d[Facet] \xC2\xA7" "fClean chat ready"), now, 1};
        constexpr const char* longer = "\xC2\xA7" "aPlayer\xC2\xA7" "f: a long message like this one goes on in the next line";
        Entry e2{longer, cleanchat::stripFormat(longer), "20:41", "20:41:12", parseSpans(longer), now, 1};
        Entry e3{"\xC2\xA7" "eGG!", "GG!", "20:42", "20:42:03", parseSpans("\xC2\xA7" "eGG!"), now, 3};
        visible = {e1, e2, e3};
        alphas = {1.f, 1.f, 1.f};
    } else {
        std::scoped_lock g(chatLock);
        for (auto it = history.rbegin(); it != history.rend() && int(visible.size()) < limit; ++it) {
            ULONGLONG age = now >= it->at ? now - it->at : 0;
            float la = 1.f;
            if (!ui::menuOpen()) {
                if (age > holdMs + 1500) continue;
                if (age > holdMs) la = 1.f - float(age - holdMs) / 1500.f;
            }
            visible.push_back(*it);
            alphas.push_back(std::clamp(la, 0.f, 1.f));
        }
        std::reverse(visible.begin(), visible.end());
        std::reverse(alphas.begin(), alphas.end());
    }
    if (visible.empty()) return;

    auto tsOf = [&](const Entry& e) { return "[" + (secsOn ? e.timeHms : e.timeHm) + "] "; };
    auto badgeOf = [](const Entry& e) { return "x" + std::to_string(e.count); };
    auto monoW = [&](const std::string& s) { return theme::mono()->CalcTextSizeA(timeSz, FLT_MAX, 0.f, s.c_str()).x; };
    std::vector<Line> lines;
    std::vector<float> indents, badges;
    for (size_t i = 0; i < visible.size(); i++) {
        const auto& e = visible[i];
        indents.push_back(barW + padX + (showTs ? monoW(tsOf(e)) : 0.f));
        badges.push_back(e.count > 1 ? monoW(badgeOf(e)) + std::round(10.f * k) : 0.f);
        float room = w - indents[i] - padX - (e.count > 1 ? badges[i] + std::round(4.f * k) : 0.f);
        wrap(e.spans, i, theme::regular(), fontSz, std::max(room, fontSz), lines);
    }
    // like the game's own chat, the oldest lines go first
    if (int(lines.size()) > limit) lines.erase(lines.begin(), lines.end() - limit);
    if (lines.empty()) return;

    float boxH = std::round(padY * 2.f + float(lines.size()) * lineH);
    // it grows upwards from the bottom of its box; at the top of the screen the lines that don't fit go below it
    ImVec2 boxMin{at.x, std::max(0.f, at.y + measure(k).y - boxH)};
    ImVec2 boxMax{boxMin.x + w, boxMin.y + boxH};

    float maxLineA = 0.f;
    for (const auto& l : lines) maxLineA = std::max(maxLineA, alphas[l.entry]);
    float bgA = alpha * maxLineA;

    if (bgFactor > 0.005f) d->AddRectFilled(boxMin, boxMax, theme::panel(bgFactor * bgA), roundPx);
    if (barOn) d->AddRectFilled(boxMin, {boxMin.x + barW, boxMax.y}, theme::accent(0.9f * bgA), roundPx, ImDrawFlags_RoundCornersLeft);
    if (borderOn) d->AddRect(boxMin, boxMax, theme::line(0.6f * bgA), roundPx);

    const std::string_view hlWord(highlightBuf_);
    float y = boxMin.y + padY;
    for (const auto& l : lines) {
        const auto& e = visible[l.entry];
        float a = alpha * alphas[l.entry];
        if (!hlWord.empty() && containsCI(e.plain, hlWord)) {
            d->AddRectFilled({boxMin.x + barW + 2.f * k, y}, {boxMax.x - 2.f * k, y + lineH}, theme::accent(0.18f * a));
        }
        if (showTs && l.first)
            d->AddText(theme::mono(), timeSz, {std::round(boxMin.x + barW + padX), std::round(y + (lineH - timeSz) * 0.5f)},
                       theme::muted(0.85f * a), tsOf(e).c_str());
        float cx = boxMin.x + indents[l.entry], ty = std::round(y + (lineH - fontSz) * 0.5f);
        for (const auto& p : l.pieces) {
            if (shadowOn)
                d->AddText(theme::regular(), fontSz, {std::round(cx + 1.f), ty + 1.f}, IM_COL32(0, 0, 0, int(150 * a)),
                           p.text.c_str());
            d->AddText(theme::regular(), fontSz, {std::round(cx), ty}, colorsOn ? theme::rgba(p.rgb, a) : theme::text(a),
                       p.text.c_str());
            cx += theme::regular()->CalcTextSizeA(fontSz, FLT_MAX, 0.f, p.text.c_str()).x;
        }
        if (e.count > 1 && l.first) {
            float badgeW = badges[l.entry];
            ImVec2 ba{boxMax.x - padX - badgeW, std::round(y + 2.f * k)};
            ImVec2 bb{boxMax.x - padX, std::round(y + lineH - 2.f * k)};
            d->AddRectFilled(ba, bb, theme::accent(0.24f * a));
            std::string badge = badgeOf(e);
            ImVec2 bsz = theme::mono()->CalcTextSizeA(timeSz, FLT_MAX, 0.f, badge.c_str());
            d->AddText(theme::mono(), timeSz,
                       {std::round(ba.x + (badgeW - bsz.x) * 0.5f), std::round(ba.y + (bb.y - ba.y - bsz.y) * 0.5f)},
                       theme::accent2(a), badge.c_str());
        }
        y += lineH;
    }
}

void CleanChat::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void CleanChat::save() {
    auto& s = settings();
    s["historyLimit"] = historyLimit.load();
    s["hideVanilla"] = hideVanilla_.load();
    s["timestamps"] = timestamps_.load();
    s["showSeconds"] = showSeconds_.load();
    s["stack"] = stack_.load();
    s["keepColors"] = keepColors_.load();
    s["showAccentBar"] = showAccentBar_.load();
    s["showBorder"] = showBorder_.load();
    s["textShadow"] = textShadow_.load();
    s["maxLines"] = maxLines_.load();
    s["fadeSec"] = fadeSec_.load();
    s["width"] = widthPx_.load();
    s["textSize"] = textSize_.load();
    s["lineGap"] = lineGap_.load();
    s["bgOpacity"] = bgOpacity_.load();
    s["rounding"] = rounding_.load();
    s["highlight"] = std::string(highlightBuf_);
    saved();
    gHideVanilla.store(hideVanilla_.load(), std::memory_order_relaxed);
    gStack.store(stack_.load(), std::memory_order_relaxed);
}

void CleanChat::drawSettings() {
    hud::settings(place_);

    theme::heading("Behavior");
    auto flag = [&](const char* label, const char* tip, std::atomic<bool>& v) {
        bool on = v;
        if (theme::toggleRow(label, on)) {
            v = !on;
            save();
        }
        theme::tooltip(tip);
    };
    flag("Hide vanilla Minecraft chat", "Prevents messages from showing twice by hiding Minecraft's default chat.", hideVanilla_);
    flag("Show timestamps", "Prefixes each message with the local arrival time.", timestamps_);
    if (timestamps_) {
        int tf = showSeconds_ ? 1 : 0;
        if (theme::chips("chatTsFmt", tsFormats, tf)) {
            showSeconds_ = (tf == 1);
            save();
        }
        theme::tooltip("Choose between compact hours:minutes or full seconds.");
    }
    flag("Stack repeated messages (x2, x3…)", "Combines identical consecutive messages into one line with a counter badge.", stack_);
    flag("Keep Minecraft colors (§)", "Uses the server's §-colour codes; turn off for a uniform clean monochrome look.", keepColors_);

    theme::heading("Appearance");
    int ts = textSize_, lg = lineGap_, bg = bgOpacity_, rd = rounding_;
    int ml = maxLines_, fs = fadeSec_, wd = widthPx_;
    bool changed = false;
    if (theme::slider("Text size", &ts, 10, 20, "%d px", true)) changed = true;
    theme::tooltip("Font size of chat lines.");
    if (theme::slider("Line spacing", &lg, 0, 8, "%d px", true)) changed = true;
    theme::tooltip("Extra vertical padding between consecutive chat lines.");
    if (theme::slider("Background opacity", &bg, 0, 100, "%d %%", true)) changed = true;
    theme::tooltip("Opacity of the chat box backdrop (0 % = fully transparent floating text).");
    if (theme::slider("Corner rounding", &rd, 0, 10, "%d px", true)) changed = true;
    theme::tooltip("Rounds the outer corners of the chat backdrop.");
    if (theme::slider("Visible lines", &ml, 4, 20, "%d")) changed = true;
    theme::tooltip("Maximum number of chat lines on the HUD; a long message takes several.");
    if (theme::slider("Fade after", &fs, 3, 30, "%d s")) changed = true;
    theme::tooltip("Seconds before an incoming message gently fades out.");
    if (theme::slider("Width", &wd, 260, 620, "%d px", true)) changed = true;
    theme::tooltip("Maximum horizontal width of the chat box.");
    if (changed) {
        textSize_ = ts;
        lineGap_ = lg;
        bgOpacity_ = bg;
        rounding_ = rd;
        maxLines_ = ml;
        fadeSec_ = fs;
        widthPx_ = wd;
        save();
    }

    flag("Accent bar", "Shows the thin coloured bar on the left edge of the chat panel.", showAccentBar_);
    flag("Box border", "Shows the subtle outline around the chat panel.", showBorder_);
    flag("Text shadow", "Draws a crisp 1 px drop shadow behind chat text for readability on bright skies.", textShadow_);

    theme::heading("Highlight keyword");
    float avail = ImGui::GetContentRegionAvail().x;
    if (theme::field("chatHl", highlightBuf_, sizeof(highlightBuf_), "Highlight word (e.g. your name) …", avail).changed)
        save();
    theme::tooltip("Any message containing this word gets a subtle accent highlight in the chat HUD.");

    int keep = historyLimit.load();
    if (theme::slider("Session history limit", &keep, 20, 200, "%d")) {
        limitHistory(keep);
        save();
    }
    theme::tooltip("Caps how many messages stay in RAM for searching and copying.");

    if (theme::buttonRow("Chat look", "Reset")) {
        timestamps_ = true;
        showSeconds_ = false;
        stack_ = true;
        keepColors_ = true;
        showAccentBar_ = true;
        showBorder_ = true;
        textShadow_ = true;
        maxLines_ = 10;
        fadeSec_ = 12;
        widthPx_ = 380;
        textSize_ = 14;
        lineGap_ = 2;
        bgOpacity_ = 72;
        rounding_ = 0;
        save();
    }

    theme::heading("Search & copy history");
    theme::field("chatSearch", searchBuf, sizeof(searchBuf), "Filter messages …", avail);
    ImGui::Dummy({0.f, 4.f * ui::scale()});

    // Keep only searchable fields. Rebuild when history changes, never for a hover.
    struct Row { std::string plain, timeStr; int count; };
    static std::vector<Row> snap;
    static uint64_t revision = 0;
    {
        std::scoped_lock g(chatLock);
        if (historyRevision != revision) {
            snap.clear();
            snap.reserve(history.size());
            for (const auto& entry : history) snap.push_back({entry.plain, entry.timeHm, int(entry.count)});
            revision = historyRevision;
        }
    }
    if (snap.empty()) {
        theme::hint("No chat messages captured yet this session. Click any message here once chat arrives to copy it.");
    } else {
        float sc = ui::scale(), rowH = std::round(22.f * sc);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
        if (ImGui::BeginChild("##chat_hist", {avail, std::round(132.f * sc)}, 0, ImGuiWindowFlags_NoBackground)) {
            int id = 0;
            for (auto it = snap.rbegin(); it != snap.rend(); ++it) {
                if (searchBuf[0] && !containsCI(it->plain, searchBuf)) continue;
                ImGui::PushID(id++);
                ImVec2 a = ImGui::GetCursorScreenPos();
                ImVec2 b{a.x + ImGui::GetContentRegionAvail().x, a.y + rowH};
                bool clicked = ImGui::InvisibleButton("msg", {b.x - a.x, rowH});
                bool hot = ImGui::IsItemHovered();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                if (hot) dl->AddRectFilled(a, b, theme::accent(0.14f));
                std::string line = "[" + it->timeStr + "] " + it->plain + (it->count > 1 ? (" (x" + std::to_string(it->count) + ")") : "");
                theme::write(dl, theme::regular(), 12.5f * sc, {a.x + 4.f * sc, a.y + (rowH - 12.5f * sc) * 0.5f},
                             hot ? theme::text(1.f) : theme::muted(0.95f), line, b.x - a.x - 8.f * sc);
                if (hot) theme::tip(i18n::tr("Click to copy message"));
                if (clicked) {
                    clip::put(it->plain);
                    copyNotice = i18n::tr("Message copied to clipboard.");
                    copyNoticeAt = ImGui::GetTime();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        if (!copyNotice.empty() && ImGui::GetTime() - copyNoticeAt < 3.0)
            theme::lines(copyNotice, theme::accent2(1.f));
        if (theme::buttonRow("Session chat history", "Clear")) {
            std::scoped_lock g(chatLock);
            history.clear();
            snap.clear();
            ++historyRevision;
        }
    }
}

static const i18n::Entry german[] = {
    {"Customisable Facet chat with timestamps, stacking, search and copy.",
     "Anpassbarer Facet-Chat mit Zeitstempeln, Stapeln, Suche und Kopieren."},
    {"Clean Facet-styled chat tab with custom text size, spacing, background opacity, optional borders and "
     "timestamps, repeated-message stacking (x2, x3…), keyword highlight, live search and 1-click copy.",
     "Aufgeräumter Chat-Tab im Facet-Look mit Schriftgröße, Zeilenabstand, Hintergrund-Deckkraft, optionalem Rahmen "
     "und Zeitstempeln, Stapeln gleicher Nachrichten (x2, x3…), Hervorhebung, Live-Suche und 1-Klick-Kopieren."},
    {"Behavior", "Verhalten"},
    {"Hide vanilla Minecraft chat", "Normalen Minecraft-Chat ausblenden"},
    {"Prevents messages from showing twice by hiding Minecraft's default chat.",
     "Verhindert doppelte Nachrichten, indem der Standard-Chat ausgeblendet wird."},
    {"Show timestamps", "Zeitstempel anzeigen"},
    {"Prefixes each message with the local arrival time.", "Setzt vor jede Nachricht die lokale Uhrzeit."},
    {"Choose between compact hours:minutes or full seconds.", "Wählt zwischen kompakt (HH:MM) oder mit Sekunden (HH:MM:SS)."},
    {"Stack repeated messages (x2, x3…)", "Gleiche Nachrichten stapeln (x2, x3…)"},
    {"Combines identical consecutive messages into one line with a counter badge.",
     "Fasst identische Nachrichten direkt hintereinander mit Zähler zusammen."},
    {"Keep Minecraft colors (§)", "Minecraft-Farben (§) behalten"},
    {"Uses the server's §-colour codes; turn off for a uniform clean monochrome look.",
     "Nutzt die §-Farbcodes vom Server; aus für ein ruhiges, einheitliches Schriftbild."},
    {"Appearance", "Aussehen"},
    {"Text size", "Schriftgröße"},
    {"Font size of chat lines.", "Schriftgröße der Chat-Zeilen."},
    {"Line spacing", "Zeilenabstand"},
    {"Extra vertical padding between consecutive chat lines.", "Zusätzlicher Abstand zwischen den Chat-Zeilen."},
    {"Background opacity", "Hintergrund-Deckkraft"},
    {"Opacity of the chat box backdrop (0 % = fully transparent floating text).",
     "Deckkraft des Chat-Hintergrunds (0 % = komplett transparent)."},
    {"Corner rounding", "Ecken-Rundung"},
    {"Rounds the outer corners of the chat backdrop.", "Rundet die äußeren Ecken des Chat-Feldes ab."},
    {"Visible lines", "Sichtbare Zeilen"},
    {"Maximum number of chat lines on the HUD; a long message takes several.", "Höchstzahl der Chat-Zeilen im HUD; eine lange Nachricht braucht mehrere."},
    {"Fade after", "Ausblenden nach"},
    {"Seconds before an incoming message gently fades out.", "Sekunden, bis eine Nachricht weich ausgeblendet wird."},
    {"Width", "Breite"},
    {"Maximum horizontal width of the chat box.", "Maximale Breite des Chat-Feldes."},
    {"Accent bar", "Akzent-Balken"},
    {"Shows the thin coloured bar on the left edge of the chat panel.", "Zeigt den dünnen farbigen Balken am linken Rand."},
    {"Box border", "Rahmen anzeigen"},
    {"Shows the subtle outline around the chat panel.", "Zeigt den feinen Rahmen um das Chat-Feld."},
    {"Text shadow", "Textschatten"},
    {"Draws a crisp 1 px drop shadow behind chat text for readability on bright skies.",
     "Zeichnet einen feinen Schatten hinter den Text für bessere Lesbarkeit vor hellem Himmel."},
    {"Highlight keyword", "Stichwort hervorheben"},
    {"Highlight word (e.g. your name) …", "Stichwort (z. B. Name) …"},
    {"Any message containing this word gets a subtle accent highlight in the chat HUD.",
     "Nachrichten mit diesem Wort werden im Chat-HUD dezent farblich hervorgehoben."},
    {"Session history limit", "Verlaufsgrenze pro Sitzung"},
    {"Caps how many messages stay in RAM for searching and copying.",
     "Begrenzt, wie viele Nachrichten zum Suchen und Kopieren im Speicher bleiben."},
    {"Chat look", "Chat-Aussehen"},
    {"Reset", "Zurücksetzen"},
    {"Search & copy history", "Verlauf durchsuchen & kopieren"},
    {"Filter messages …", "Nachrichten filtern …"},
    {"No chat messages captured yet this session. Click any message here once chat arrives to copy it.",
     "In dieser Sitzung wurden noch keine Nachrichten erfasst. Klicke hier auf eine Nachricht zum Kopieren."},
    {"Click to copy message", "Klicken zum Kopieren"},
    {"Message copied to clipboard.", "Nachricht in die Zwischenablage kopiert."},
    {"Session chat history", "Sitzungsverlauf"},
    {"Clear", "Leeren"},
};
static const i18n::Table table(german);
