#include "CleanChat.hpp"
#include "ChatWords.hpp"
#include "SoundChoice.hpp"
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
    bool marked = false, hidden = false;
};

constexpr unsigned plainText = 0xEDEAEE;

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
    default: return plainText;
    }
}

std::vector<Span> parseSpans(std::string_view raw) {
    std::vector<Span> out;
    unsigned cur = plainText;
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
            if (code == 'r' || code == 'R') cur = plainText;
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
std::deque<Entry> said;
std::atomic<int> historyLimit{100};
uint64_t historyRevision = 1;

void limitHistory(int requested) {
    int limit = std::clamp(requested, 20, 200);
    std::scoped_lock g(chatLock);
    historyLimit.store(limit);
    while (said.size() > size_t(limit)) said.pop_front();
    ++historyRevision;
}

bool containsCI(std::string_view hay, std::string_view needle) { return chatwords::find(hay, needle) != std::string_view::npos; }

std::vector<std::string> markWords, hideWords;
std::atomic<ULONGLONG> shownAt{0}, chimedAt{0};
std::atomic<bool> gChime{false};
SoundChoice chime{"mention", "pop", 60, 100};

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
        for (auto it = said.rbegin(); it != said.rend() && now - it->at <= win; ++it)
            if (it->plain == plain) return !hide && !it->hidden;
    }
    ++historyRevision;
    const bool hidden = chatwords::holdsAny(plain, hideWords), marked = !hidden && chatwords::holdsAny(plain, markWords);
    if (!hidden) shownAt = now;
    if (marked && gChime && !catchUp && now - chimedAt > 1500) {
        chimedAt = now;
        chime.play();
    }
    if (doStack && !said.empty() && said.back().plain == plain) {
        said.back().count++;
        said.back().at = now;
        stampNow(said.back().timeHm, said.back().timeHms);
    } else {
        Entry e;
        e.raw = text;
        e.plain = std::move(plain);
        stampNow(e.timeHm, e.timeHms);
        e.spans = parseSpans(text);
        e.at = now;
        e.count = 1;
        e.marked = marked;
        e.hidden = hidden;
        said.push_back(std::move(e));
        while (said.size() > size_t(historyLimit.load())) said.pop_front();
    }
    return !hide && !hidden;
}

} // namespace

CleanChat::CleanChat()
    : Module("Chat",
             "Minecraft's chat in Facet's look. Repeated messages share a line, words you pick stand out or stay away, and "
             "everything said can be searched and copied.") {
    present("Chat", "HUD", "chat", "Timestamps, search and copy.");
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
    maxLines_ = std::clamp(setting("maxLines", 10), 4, 20);
    fadeSec_ = std::clamp(setting("fadeSec", 12), 3, 60);
    newestFirst_ = setting("newestFirst", false);
    markSound_ = setting("markSound", false);
    markColor_ = std::clamp(setting("markColor", 0), 0, theme::paletteOwn);
    markOwn_.load(settings(), "markColorCustom");
    chime.read(settings());
    if (markSound_) chime.prepare();
    widthPx_ = std::clamp(setting("width", 380), 260, 620);
    textSize_ = std::clamp(setting("textSize", 14), 10, 20);
    lineGap_ = std::clamp(setting("lineGap", 2), 0, 8);
    std::snprintf(markBuf_, sizeof(markBuf_), "%s", setting("highlight", std::string{}).c_str());
    std::snprintf(hideBuf_, sizeof(hideBuf_), "%s", setting("hideWords", std::string{}).c_str());
    words();
    if (!settings().contains("look")) {
        nlohmann::json look = nlohmann::json::object();
        if (const int seen = setting("bgOpacity", 72); seen != 72) look["boxAlpha"] = std::clamp(seen, 0, 100);
        if (const int round = setting("rounding", 0); round > 0) look.update({{"corner", int(look::Round)}, {"cornerSize", std::clamp(round * 9, 0, 100)}});
        if (!setting("showBorder", true)) look["frame"] = int(look::NoFrame);
        if (!setting("textShadow", true)) look["textShadow"] = int(look::NoShadow);
        if (!look.empty()) settings()["look"] = std::move(look);
    }
    for (const char* old : {"bgOpacity", "rounding", "showBorder", "showAccentBar", "textShadow"}) settings().erase(old);
    place_.load(settings());
    applied();
}

void CleanChat::applied() {
    gHideVanilla.store(hideVanilla_.load(), std::memory_order_relaxed);
    gStack.store(stack_.load(), std::memory_order_relaxed);
    gChime.store(markSound_.load(), std::memory_order_relaxed);
}

void CleanChat::words() {
    std::scoped_lock g(chatLock);
    markWords = chatwords::split(markBuf_);
    hideWords = chatwords::split(hideBuf_);
    for (auto& e : said) {
        e.hidden = chatwords::holdsAny(e.plain, hideWords);
        e.marked = !e.hidden && chatwords::holdsAny(e.plain, markWords);
    }
    ++historyRevision;
}

void CleanChat::onEnable() {
    applied();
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
    const ULONGLONG at = shownAt;
    return at && now - at <= ULONGLONG(fadeSec_.load(std::memory_order_relaxed) + 2) * 1000ull;
}

CleanChat::Sizes CleanChat::sizes(float k) const {
    const look::Look& l = place_.face();
    const float base = float(textSize_.load(std::memory_order_relaxed)) * k, room = l.boxAlpha > 0 ? float(l.room) / 100.f : 0.f;
    Sizes z{look::words(l, base * place_.textMul()), look::figures(l, std::max(9.f * k, base * 0.84f) * place_.numberMul())};
    float letters = (z.text.base - z.text.top) * 1.44f;
    if (timestamps_.load(std::memory_order_relaxed)) letters = std::max(letters, (z.time.base - z.time.top) * 1.44f);
    z.line = std::round(letters + float(lineGap_.load(std::memory_order_relaxed) + 4) * k);
    z.padX = std::round(12.f * k * room);
    z.padY = std::round(8.f * k * room);
    return z;
}

ImVec2 CleanChat::measure(float k) const {
    const Sizes z = sizes(k);
    return {std::round(float(widthPx_.load(std::memory_order_relaxed)) * k), std::round(z.padY * 2.f + z.line * 5.f)};
}

ImVec2 CleanChat::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::round(12.f * sc), std::max(12.f * sc, std::floor(view.y - size.y - 96.f * sc))};
}

void CleanChat::compose(Paper& paper, const Sizes& z, float k, bool sample) const {
    const float w = std::round(float(widthPx_.load(std::memory_order_relaxed)) * k);
    const int limit = maxLines_;
    const bool stamps = timestamps_, seconds = showSeconds_;
    const std::array<float, 6> sizes{w, z.padX, z.text.size, z.time.size, z.text.top + z.text.base, k};
    std::vector<Entry> list;
    if (sample) {
        const ULONGLONG now = GetTickCount64();
        auto add = [&](const char* raw, const char* hm, const char* hms, int count) { list.push_back({raw, cleanchat::stripFormat(raw), hm, hms, parseSpans(raw), now, count}); };
        add("\xC2\xA7" "aPlayer\xC2\xA7" "f: a long message like this one goes on in the next line", "20:41", "20:41:12", 1);
        add("\xC2\xA7" "bPlayer\xC2\xA7" "f: gg", "20:42", "20:42:03", 3);
        list.back().marked = markBuf_[0] != 0;
    } else {
        std::scoped_lock g(chatLock);
        if (paper.revision == historyRevision && paper.sizes == sizes && paper.text == z.text.font && paper.time == z.time.font && paper.limit == limit && paper.stamps == stamps &&
            paper.seconds == seconds)
            return;
        paper.revision = historyRevision;
        for (auto it = said.rbegin(); it != said.rend() && int(list.size()) < limit; ++it)
            if (!it->hidden) list.push_back(*it);
        std::ranges::reverse(list);
    }
    paper.sizes = sizes;
    paper.text = z.text.font;
    paper.time = z.time.font;
    paper.limit = limit;
    paper.stamps = stamps;
    paper.seconds = seconds;
    paper.notes.clear();
    paper.lines.clear();
    ImFont* font = z.text.font;
    const float size = z.text.size;
    for (const Entry& e : list) {
        Note note{stamps ? (seconds ? e.timeHms : e.timeHm) : "", e.count > 1 ? "x" + std::to_string(e.count) : "", e.at};
        note.marked = e.marked;
        note.indent = z.padX + (stamps ? look::width(z.time, note.time) + std::round(4.f * k) : 0.f);
        note.badgeWide = note.badge.empty() ? 0.f : look::width(z.time, note.badge) + std::round(10.f * k);
        const float room = std::max(w - note.indent - z.padX - (note.badgeWide > 0.f ? note.badgeWide + std::round(4.f * k) : 0.f), size);
        std::string text;
        for (const auto& s : e.spans) text += s.text;
        const char *begin = text.data(), *end = begin + text.size();
        const size_t from = paper.lines.size();
        for (const char* at = begin; at < end;) {
            while (at < end && (*at == ' ' || *at == '\n')) at++;
            if (at == end) break;
            const char* stop = std::max(font->CalcWordWrapPosition(size, at, end, room), at + 1);
            while (stop < end && (uint8_t(*stop) & 0xC0) == 0x80) stop++;
            stop = std::min(stop, std::find(at, end, '\n'));
            Line line{{}, paper.notes.size(), paper.lines.size() == from};
            const char* piece = begin;
            float x = note.indent;
            for (const auto& s : e.spans) {
                const char *a = std::max(piece, at), *b = std::min(piece + s.text.size(), stop);
                if (a < b) {
                    line.pieces.push_back({std::string(a, b), s.rgb, x});
                    x += font->CalcTextSizeA(size, FLT_MAX, 0.f, a, b).x;
                }
                piece += s.text.size();
            }
            paper.lines.push_back(std::move(line));
            at = stop;
        }
        paper.notes.push_back(std::move(note));
    }
}

void CleanChat::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) {
    const look::Look& face = place_.face();
    const Sizes z = sizes(k);
    Paper example;
    Paper& paper = sample ? example : paper_;
    compose(paper, z, k, sample);

    const ULONGLONG now = GetTickCount64(), hold = ULONGLONG(fadeSec_.load(std::memory_order_relaxed)) * 1000ull;
    const bool keep = sample || ui::menuOpen(), flipped = newestFirst_;
    auto left = [&](const Note& n) {
        const ULONGLONG age = now > n.at ? now - n.at : 0;
        return keep || age <= hold ? 1.f : std::clamp(1.f - float(age - hold) / 1500.f, 0.f, 1.f);
    };
    const size_t limit = size_t(maxLines_.load(std::memory_order_relaxed)), count = paper.lines.size();
    size_t first = 0;
    while (first < count && left(paper.notes[paper.lines[first].entry]) <= 0.f) first++;
    if (first == count) return;
    first = std::max(first, count > limit ? count - limit : 0);

    const float w = std::round(float(widthPx_.load(std::memory_order_relaxed)) * k), boxH = std::round(z.padY * 2.f + float(count - first) * z.line);
    const float bottom = at.y + measure(k).y;
    ImVec2 a{at.x, flipped ? std::max(0.f, std::min(at.y, ImGui::GetIO().DisplaySize.y - boxH)) : std::max(0.f, bottom - boxH)}, b{a.x + w, a.y + boxH};
    const bool boxed = face.boxAlpha > 0;
    const ImU32 ink = look::ink(face, boxed), quiet = look::fade(look::quiet(face, boxed), 0.85f);
    if (boxed) look::box(d, face, {a, b}, k, alpha * left(paper.notes.back()));

    const bool colorsOn = keepColors_;
    const float mark = (boxed ? 3.f : -4.f) * k;
    float y = a.y + z.padY;
    auto draw = [&](const Line& l) {
        const Note& n = paper.notes[l.entry];
        const float fade = alpha * left(n), mid = y + z.line * 0.5f;
        if (n.marked) d->AddRectFilled({a.x + mark, y}, {b.x - mark, y + z.line}, theme::hue(markColor_, markOwn_, 0.24f * fade));
        if (l.first && !n.time.empty()) look::put(d, face, z.time, {a.x + z.padX, mid}, quiet, n.time, k, fade);
        for (const Piece& p : l.pieces) look::put(d, face, z.text, {a.x + p.x, mid}, colorsOn && p.rgb != plainText ? look::legible(face, boxed, theme::rgba(p.rgb, 1.f)) : ink, p.text, k, fade);
        if (l.first && !n.badge.empty()) {
            const float edge = b.x - z.padX;
            look::shape(d, face, {edge - n.badgeWide, std::round(y + 2.f * k)}, {edge, std::round(y + z.line - 2.f * k)}, theme::accent(0.24f * fade), k, 0.45f);
            look::put(d, face, z.time, {edge - (n.badgeWide + look::width(z.time, n.badge)) * 0.5f, mid}, look::legible(face, boxed, theme::accent2(1.f)), n.badge, k, fade);
        }
        y += z.line;
    };
    if (!flipped) {
        for (size_t i = first; i < count; i++) draw(paper.lines[i]);
        return;
    }
    for (size_t end = count; end > first;) {
        size_t start = end;
        while (start > first && paper.lines[start - 1].entry == paper.lines[end - 1].entry) start--;
        for (size_t i = start; i < end; i++) draw(paper.lines[i]);
        end = start;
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

void CleanChat::drawText() {
    number("Width", widthPx_, "width", 260, 620, "%d px", nullptr, &place_);
    number("Visible lines", maxLines_, "maxLines", 4, 20, "%d", "A long message takes several.");
    number("Text size", textSize_, "textSize", 10, 20, "%d px", nullptr, &place_);
}

void CleanChat::drawRare() {
    flag("Stack repeated messages (x2, x3…)", stack_, "stack");
    flag("Keep Minecraft colors (§)", keepColors_, "keepColors");
    if (timestamps_) flag("With seconds", showSeconds_, "showSeconds");
    number("Line spacing", lineGap_, "lineGap", 0, 8, "%d px", nullptr, &place_);
}

void CleanChat::drawSettings() {
    theme::heading("Messages");
    flag("Hide vanilla Minecraft chat", hideVanilla_, "hideVanilla", "Otherwise every message shows twice.");
    flag("Show timestamps", timestamps_, "timestamps");
    flag("Newest on top", newestFirst_, "newestFirst");
    number("Fade after", fadeSec_, "fadeSec", 3, 60, "%d s");

    theme::heading("Words");
    const float wide = ImGui::GetContentRegionAvail().x;
    auto field = [&](const char* label, const char* id, char (&text)[96], const char* hint, const char* key) {
        theme::name(label);
        if (theme::field(id, text, sizeof(text), hint, wide).changed) {
            settings()[key] = std::string(text);
            saved();
            words();
        }
        theme::gap();
    };
    field("Highlight messages with", "chatMark", markBuf_, "Your name, another word", "highlight");
    if (markBuf_[0]) {
        tint(nullptr, "markColor", theme::palette, markColor_, markOwn_);
        flag("Play a sound", markSound_, "markSound");
        if (markSound_ && chime.draw(settings())) saved();
    }
    field("Hide messages with", "chatHide", hideBuf_, "Advertising, another word", "hideWords");
    theme::hint("Put a comma between words. Only whole words count, and hidden messages stay in the history below.");

    theme::heading("Search & copy history");
    history();
}

void CleanChat::history() {
    const float wide = ImGui::GetContentRegionAvail().x, sc = ui::scale(), rowH = std::round(22.f * sc);
    theme::field("chatSearch", searchBuf, sizeof(searchBuf), "Filter messages …", wide);
    theme::gap();
    struct Row {
        std::string plain, shown;
    };
    static std::vector<Row> snap;
    static uint64_t revision = 0;
    {
        std::scoped_lock g(chatLock);
        if (historyRevision != revision) {
            snap.clear();
            snap.reserve(said.size());
            for (const auto& e : said) snap.push_back({e.plain, e.timeHm + "  " + e.plain + (e.count > 1 ? "  x" + std::to_string(e.count) : "")});
            revision = historyRevision;
        }
    }
    if (snap.empty()) theme::hint("Nothing was said yet this session. Click a message here to copy it.");
    else if (ImGui::BeginChild("##chat_hist", {wide, std::round(132.f * sc)}, 0, ImGuiWindowFlags_NoBackground)) {
        int id = 0;
        for (auto it = snap.rbegin(); it != snap.rend(); ++it) {
            if (searchBuf[0] && !containsCI(it->plain, searchBuf)) continue;
            ImGui::PushID(id++);
            const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + ImGui::GetContentRegionAvail().x, a.y + rowH};
            const bool clicked = ImGui::InvisibleButton("msg", {b.x - a.x, rowH}), hot = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (hot) dl->AddRectFilled(a, b, theme::accent(0.14f));
            theme::write(dl, theme::regular(), 12.5f * sc, {a.x + 4.f * sc, a.y + (rowH - 12.5f * sc) * 0.5f}, hot ? theme::text(1.f) : theme::muted(0.95f), it->shown, b.x - a.x - 8.f * sc);
            if (hot) theme::tip(i18n::tr("Click to copy message"));
            if (clicked) {
                clip::put(it->plain);
                copyNotice = i18n::tr("Message copied to clipboard.");
                copyNoticeAt = ImGui::GetTime();
            }
            ImGui::PopID();
        }
    }
    if (!snap.empty()) ImGui::EndChild();
    if (!copyNotice.empty() && ImGui::GetTime() - copyNoticeAt < 3.0) theme::lines(copyNotice, theme::accent2(1.f));
    int keep = historyLimit.load();
    if (theme::slider("Session history limit", &keep, 20, 200, "%d")) {
        limitHistory(keep);
        settings()["historyLimit"] = keep;
        saved();
    }
    if (!theme::buttonRow("Session chat history", "Clear")) return;
    std::scoped_lock g(chatLock);
    said.clear();
    snap.clear();
    shownAt = 0;
    ++historyRevision;
}

static const i18n::Entry german[] = {
    {"Timestamps, search and copy.", "Zeitstempel, Suche und Kopieren."},
    {"Hide vanilla Minecraft chat", "Normalen Minecraft-Chat ausblenden"},
    {"Show timestamps", "Zeitstempel anzeigen"},
    {"Stack repeated messages (x2, x3…)", "Gleiche Nachrichten stapeln (x2, x3…)"},
    {"Keep Minecraft colors (§)", "Minecraft-Farben (§) behalten"},
    {"Text size", "Schriftgröße"},
    {"Line spacing", "Zeilenabstand"},
    {"Visible lines", "Sichtbare Zeilen"},
    {"Fade after", "Nachrichten verblassen nach"},
    {"Width", "Breite"},
    {"Session history limit", "Verlaufsgrenze pro Sitzung"},
    {"Search & copy history", "Verlauf durchsuchen & kopieren"},
    {"Filter messages …", "Nachrichten filtern …"},
    {"Click to copy message", "Klicken zum Kopieren"},
    {"Message copied to clipboard.", "Nachricht in die Zwischenablage kopiert."},
    {"Session chat history", "Sitzungsverlauf"},
    {"Clear", "Leeren"},
    {"Minecraft's chat in Facet's look. Repeated messages share a line, words you pick stand out or stay away, and everything "
     "said can be searched and copied.",
     "Minecrafts Chat im Look von Facet. Gleiche Nachrichten teilen sich eine Zeile, Wörter deiner Wahl fallen auf oder "
     "bleiben weg, und alles lässt sich durchsuchen und kopieren."},
    {"Messages", "Nachrichten"},
    {"Otherwise every message shows twice.", "Sonst steht jede Nachricht doppelt da."},
    {"With seconds", "Mit Sekunden"},
    {"Newest on top", "Neueste oben"},
    {"A long message takes several.", "Eine lange Nachricht braucht mehrere."},
    {"Words", "Wörter"},
    {"Highlight messages with", "Nachrichten hervorheben mit"},
    {"Hide messages with", "Nachrichten ausblenden mit"},
    {"Your name, another word", "Dein Name, noch ein Wort"},
    {"Advertising, another word", "Werbung, noch ein Wort"},
    {"Put a comma between words. Only whole words count, and hidden messages stay in the history below.",
     "Trenne Wörter mit einem Komma. Es zählen nur ganze Wörter, und ausgeblendete Nachrichten bleiben unten im Verlauf."},
    {"Nothing was said yet this session. Click a message here to copy it.",
     "In dieser Sitzung hat noch niemand etwas geschrieben. Klick hier auf eine Nachricht, um sie zu kopieren."},
};
static const i18n::Table table(german);
