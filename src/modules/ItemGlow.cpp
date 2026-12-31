#include "ItemGlow.hpp"
#include "Scene.hpp"
#include "ItemIcons.hpp"
#include "TotemLock.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/ClientInstance.hpp"
#include "game/Gui.hpp"
#include "game/Memory.hpp"
#include "hook/Input.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

constexpr theme::Swatch swatches[] = {
    {"Pink", 0xF28DB2}, {"Bubblegum", 0xFF6FB5}, {"Purple", 0xB79CFF}, {"Gold", 0xFFD27A},
    {"Mint", 0x7FE8C3}, {"Sky", 0x7CC8FF},       {"Red", 0xFF5A6E},    {"White", 0xFFFFFF},
};
constexpr int swatchCount = int(std::size(swatches));

struct KindInfo {
    const char* id;
    const char* label;
    const char* key;
    bool on;
    int color;
    // the game's own texture under data/resource_packs/vanilla, without the extension
    const char* vanilla;
    // a block's top texture; the slot shows it as a cube with `vanilla` on the sides
    const char* top = nullptr;
};

constexpr KindInfo kinds[ItemGlow::IconCount] = {
    {"totem_of_undying", "Totems", "totem", true, 0, "textures/items/totem"},
    {"end_crystal", "End Crystals", "crystal", false, 2, "textures/items/end_crystal"},
    {"respawn_anchor", "Respawn Anchors", "anchor", false, 6, "textures/blocks/respawn_anchor_side0", "textures/blocks/respawn_anchor_top_off"},
    {"glowstone", "Glowstone", "glowstone", false, 3, "textures/blocks/glowstone", "textures/blocks/glowstone"},
    {"obsidian", "Obsidian", "obsidian", false, 5, "textures/blocks/obsidian", "textures/blocks/obsidian"},
    {"ender_pearl", "Ender Pearls", "pearl", false, 4, "textures/items/ender_pearl"},
    {"golden_apple", "Golden Apples", "gapple", false, 3, "textures/items/apple_golden"},
    {"enchanted_golden_apple", "Enchanted Apples", "egapple", false, 1, "textures/items/apple_golden"},
    {"experience_bottle", "XP Bottles", "xp", false, 4, "textures/items/experience_bottle"},
    {"arrow", "Arrows", "arrow", false, 7, "textures/items/arrow"},
    {"firework_rocket", "Firework Rockets", "rocket", false, 6, "textures/items/fireworks"},
    {"wind_charge", "Wind Charges", "wind", false, 5, "textures/items/wind_charge"},
    {"web", "Cobwebs", "web", false, 7, "textures/blocks/web"},
};

constexpr const char* styleNames[] = {"Glow", "Frame", "Fill"};
constexpr const char* places[] = {"Everywhere", "Hotbar while playing", "Inventories and chests"};

// InventoryItemRenderer::render(MinecraftUIRenderContext&, IClientInstance&, UIControl&, int pass, RectangleArea&),
// slot 16 of its vtable (1.26.65: +0x5756d60). Every item slot of the JSON UI is a control with its own clone of
// this renderer, and the renderer keeps the ItemStack it shows. Called once per render pass.
using RenderFn = void (*)(void*, void*, void*, void*, int, void*);
RenderFn originalRender = nullptr;
bool hooked = false;
std::atomic<ItemGlow*> owner{nullptr};

// Items are rebuilt with every world, so a cached address is checked against the first bytes of the item, which
// hold its vtable and the start of its own fields.
struct Known {
    uint64_t tag[2];
    int kind;
};
std::mutex cacheLock;
std::unordered_map<uintptr_t, Known> kindCache;

// MSVC std::string: inline buffer or heap pointer at +0, size at +0x10, capacity at +0x18
bool readString(uintptr_t at, std::string& out) {
    size_t size = mem::get<size_t>(at + 0x10, ~size_t(0)), cap = mem::get<size_t>(at + 0x18, 0);
    if (size == 0 || size > 96 || cap < size || cap > (1u << 20)) return false;
    uintptr_t text = cap >= 16 ? mem::pointer(at) : at;
    out.resize(size);
    return mem::readBytes(text, out.data(), size);
}

int kindOfName(std::string_view name) {
    if (auto colon = name.find(':'); colon != std::string_view::npos) {
        if (name.substr(0, colon) != "minecraft") return -1;
        name.remove_prefix(colon + 1);
    }
    for (int k = 0; k < ItemGlow::IconCount; k++)
        if (name == kinds[k].id) return k;
    return -1;
}

bool looksLikeId(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '.'; });
}

int offItemName = -1;
int offStack = -1;
int offStackItem = -1;
int offControlPos = -1;
int offControlSize = -1;

// The item's full name follows the HashedString hash (+0x130 on 1.26.71). The game compares
// it there when it checks a slot. If an update moves it, the first identifier-shaped string in the item is used.
int classify(uintptr_t item) {
    std::string s;
    int at = offItemName;
    if (at >= 0 && readString(item + at, s) && s.find(':') != std::string::npos && looksLikeId(s)) return kindOfName(s);
    for (int o = 0; o < 0x400; o += 8)
        if (readString(item + o, s) && s.starts_with("minecraft:") && looksLikeId(s)) return kindOfName(s);
    return -1;
}

int kindOf(uintptr_t item) {
    uint64_t tag[2]{};
    int name = offItemName;
    if (!mem::read(item, tag[0]) || (name >= 8 && !mem::read(item + name - 8, tag[1]))) return -1;
    struct FastSlot {
        uintptr_t item = 0;
        uint64_t tag0 = 0, tag1 = 0;
        int kind = -1;
    };
    static thread_local FastSlot fast[32]{};
    FastSlot& slot = fast[((item >> 4) ^ (item >> 11)) & 31];
    if (slot.item == item && slot.tag0 == tag[0] && slot.tag1 == tag[1]) return slot.kind;
    {
        std::scoped_lock g(cacheLock);
        auto it = kindCache.find(item);
        if (it != kindCache.end() && it->second.tag[0] == tag[0] && it->second.tag[1] == tag[1]) {
            slot = {item, tag[0], tag[1], it->second.kind};
            return it->second.kind;
        }
    }
    int k = classify(item);
    {
        std::scoped_lock g(cacheLock);
        if (kindCache.size() > 4096) kindCache.clear();
        kindCache[item] = {{tag[0], tag[1]}, k};
    }
    slot = {item, tag[0], tag[1], k};
    return k;
}

void collect(ItemGlow& glow, bool highlight, bool lock, unsigned preview, uintptr_t self, uintptr_t ctx, uintptr_t control) {
    if (offStack < 0 || offStackItem < 0 || offControlPos < 0 || offControlSize < 0) return;
    uintptr_t item = mem::pointer(mem::pointer(self + offStack + offStackItem));
    if (!item && !lock) return;
    int kind = item ? kindOf(item) : -1;
    const bool showGlow = highlight && glow.wants(kind);
    const bool capture = kind >= 0 && (preview & (1u << kind));
    if (!showGlow && !capture && !lock) return;
    float s = gui::scale(ctx);
    if (s <= 0.f) return;
    float x = mem::get<float>(control + offControlPos), y = mem::get<float>(control + offControlPos + 4);
    float w = mem::get<float>(control + offControlSize), h = mem::get<float>(control + offControlSize + 4);
    if (!(w > 0.f && h > 0.f && w < 200.f && h < 200.f)) return;
    if (capture) icons::seen(kind, x * s, y * s, w * s, h * s);
    if (showGlow) {
        glow.add({x * s, y * s, w * s, h * s, s, kind});
        static std::atomic<bool> told{false};
        logger::once(told, "item highlight: first slot marked");
    }
    if (lock) totemlock::seen({x * s, y * s, w * s, h * s, s}, item, kind);
}

void render(void* self, void* ctx, void* client, void* control, int pass, void* clip) {
    hook::Active active;
    if (client) gameclient::see(uintptr_t(client));
    originalRender(self, ctx, client, control, pass, clip);
    ItemGlow* glow = owner.load();
    if (!glow) return;
    const bool highlight = glow->enabled();
    const bool lock = totemlock::listening();
    const unsigned preview = icons::captureMask();
    if (!highlight && !lock && !preview) return;
    guard::call("item glow", [&] { collect(*glow, highlight, lock, preview, uintptr_t(self), uintptr_t(ctx), uintptr_t(control)); });
}

void install() {
    uintptr_t target = sigs::address("InventoryItemRenderer::render");
    if (!target) {
        logger::warn("item glow: signature InventoryItemRenderer::render missing, module stays grey");
        return;
    }
    hooked = hook::create("InventoryItemRenderer::render", reinterpret_cast<void*>(target), render, &originalRender);
    if (hooked) logger::info("item glow hook created");
}

}

int ItemGlow::iconKind(std::string_view name) { return kindOfName(name); }

ItemGlow::ItemGlow()
    : Module("Totem Highlight",
             "Totems glow in every slot, so you find the next one right away. Crystals, anchors, pearls, golden apples and "
             "more can glow too, each in its own color.") {
    present("Item Highlight", "Totem", "highlight", "Totems and crystals glow.");
    icons::Kind list[IconCount];
    for (int k = 0; k < IconCount; k++) list[k] = {kinds[k].key, kinds[k].vanilla, kinds[k].top};
    offItemName = sigs::offset("item.name");
    offStack = sigs::offset("itemRenderer.stack");
    offStackItem = sigs::offset("stack.item");
    offControlPos = sigs::offset("control.pos");
    offControlSize = sigs::offset("control.size");
    icons::install(list, IconCount);
    install();
    owner = this;
}

void ItemGlow::readSettings() {
    auto& s = settings();
    for (int k = 0; k < IconCount; k++) {
        // s[key] would insert a null for every kind that was never saved, and that null ends up in config.json
        auto it = s.find(kinds[k].key);
        bool stored = it != s.end() && it->is_object();
        if (it != s.end() && !stored) s.erase(it);
        on_[k] = stored ? config::read(*it, "on", kinds[k].on) : kinds[k].on;
        color_[k] = std::clamp(stored ? config::read(*it, "color", kinds[k].color) : kinds[k].color, 0, swatchCount);
        own_[size_t(k)] = {};
        if (stored) own_[size_t(k)].load(*it, "custom");
    }
    style_ = std::clamp(config::read(s, "style", int(Glow)), 0, 2);
    strength_ = std::clamp(config::read(s, "strength", 80), 20, 100);
    pulse_ = config::read(s, "pulse", true);
    where_ = std::clamp(config::read(s, "where", 0), 0, 2);
    speed_ = std::clamp(config::read(s, "speed", 100), 25, 300);
    width_ = std::clamp(config::read(s, "width", 100), 50, 300);
}

ItemGlow::~ItemGlow() { owner = nullptr; }

bool ItemGlow::wants(int kind) const {
    if (kind < 0 || kind >= IconCount || !on_[size_t(kind)].load(std::memory_order_relaxed)) return false;
    const int where = where_.load(std::memory_order_relaxed);
    return where == 0 || (where == 1) == input::gameMouse();
}

bool ItemGlow::available() const { return hooked; }

bool ItemGlow::slotsReadable() { return hooked && offStack >= 0 && offStackItem >= 0 && offControlPos >= 0 && offControlSize >= 0; }

bool ItemGlow::draws() const { return hasSlots_.load(std::memory_order_relaxed); }

void ItemGlow::onDisable() {
    std::scoped_lock g(lock_);
    pending_.clear();
    shown_.clear();
    emptyFrames_ = 0;
    hasSlots_.store(false, std::memory_order_relaxed);
}

void ItemGlow::add(const Slot& s) {
    std::scoped_lock g(lock_);
    if (!enabled()) return;
    for (auto& p : pending_)
        if (std::fabs(p.x - s.x) < 0.5f && std::fabs(p.y - s.y) < 0.5f) return;
    if (pending_.size() < 256) {
        pending_.push_back(s);
        hasSlots_.store(true, std::memory_order_relaxed);
    }
}

unsigned ItemGlow::colorOf(int kind) const {
    int c = color_[kind];
    return c < swatchCount ? swatches[c].rgb : own_[size_t(kind)].rgb();
}

void ItemGlow::save() {
    auto& s = settings();
    for (int k = 0; k < IconCount; k++) {
        s[kinds[k].key] = {{"on", on_[k].load()}, {"color", color_[k].load()}};
        if (color_[k] == swatchCount) own_[size_t(k)].store(s[kinds[k].key], "custom");
    }
    s["style"] = style_.load();
    s["strength"] = strength_.load();
    s["pulse"] = pulse_.load();
    saved();
}

// The game can skip a UI pass now and then; holding the last slots for two frames keeps the glow from flickering.
void ItemGlow::onFrame(ImDrawList* draw) {
    {
        std::scoped_lock g(lock_);
        if (!pending_.empty() || ++emptyFrames_ > 2) {
            shown_.swap(pending_);
            pending_.clear();
            emptyFrames_ = 0;
        }
        hasSlots_.store(!shown_.empty() || !pending_.empty(), std::memory_order_relaxed);
    }
    if (shown_.empty()) return;
    float t = float(std::fmod(ImGui::GetTime(), 1000.0));
    for (auto& s : shown_) paint(draw, s, colorOf(s.kind), t);
}

void ItemGlow::paint(ImDrawList* draw, const Slot& s, unsigned rgb, float t) const {
    float px = s.px;
    const float line = float(width_) / 100.f;
    float k = strength_ / 100.f;
    float beat = pulse_ ? 0.78f + 0.22f * std::sin(t * 3.4f * float(speed_) / 100.f + s.x * 0.01f) : 1.f;
    float pad = px;
    ImVec2 a{s.x - pad, s.y - pad}, b{s.x + s.w + pad, s.y + s.h + pad};
    float round = 3.f * px;
    int style = style_;

    if (style == Glow) {
        for (int i = 0; i < 6; i++) {
            float grow = (i + 0.5f) * 1.4f * px;
            float alpha = k * beat * 0.34f * (1.f - i / 6.f) * (1.f - i / 6.f);
            draw->AddRect({a.x - grow, a.y - grow}, {b.x + grow, b.y + grow}, theme::rgba(rgb, alpha), round + grow, 0, 1.6f * px);
        }
    }
    // The overlay lies over the game, so anything inside the slot would tint the item and make it look see-through.
    // Fill colours only the slot's border, the GUI unit between the slot edge and the item.
    if (style == Fill) {
        float band = pad + 0.5f * px;
        draw->AddRect({a.x + band * 0.5f, a.y + band * 0.5f}, {b.x - band * 0.5f, b.y - band * 0.5f}, theme::rgba(rgb, k * beat * 0.6f), round, 0, band);
    }
    draw->AddRect(a, b, theme::rgba(rgb, std::min(1.f, k * beat * (style == Frame ? 1.f : 0.85f))), round, 0, (style == Frame ? 1.6f : 1.1f) * px * line);
}

void ItemGlow::preview() {
    const scene::Canvas c = scene::canvas(0.17f);
    if (c.seen) slots(c.d, c.a, c.b, c.unit);
    if (!icons::fromPack(Totem) || !icons::fromPack(Crystal))
        theme::hint("The icons come from your texture pack once a totem and a crystal have been in a slot.");
}

// five slots of an inventory with what glows in them
void ItemGlow::slots(ImDrawList* d, ImVec2 from, ImVec2 to, float sc) {
    scene::land(d, from, to);
    d->AddRectFilled(from, to, IM_COL32(8, 6, 11, 120));
    const float slot = std::round(40.f * sc), gap = std::round(6.f * sc);
    const ImVec2 p{std::round((from.x + to.x - slot * 5.f - gap * 4.f) * 0.5f), std::round((from.y + to.y - slot) * 0.5f)};
    float t = float(std::fmod(ImGui::GetTime(), 1000.0));
    int shown[] = {Totem, -1, Crystal, -1, Totem};
    for (int i = 0; i < 5; i++) {
        ImVec2 a{p.x + i * (slot + gap), p.y}, b{a.x + slot, a.y + slot};
        d->AddRectFilled(a, b, IM_COL32(58, 52, 66, 255), theme::corner());
        d->AddRect(a, b, IM_COL32(24, 20, 28, 255), theme::corner(), 0, 2.f * sc);
        int kind = shown[i];
        if (kind < 0) continue;
        ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
        float half = slot * 0.5f - 5.f * sc;
        if (ImTextureID tex = icons::texture(kind)) theme::pixelImage(d, tex, {c.x - half, c.y - half}, {c.x + half, c.y + half});
        if (!on_[kind]) continue;
        Slot s{a.x + 4.f * sc, a.y + 4.f * sc, slot - 8.f * sc, slot - 8.f * sc, slot / 18.f, kind};
        paint(d, s, colorOf(kind), t);
    }
}

void ItemGlow::kindRow(int kind) {
    float sc = ui::scale();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(kind);
    d->AddText(theme::regular(), 14.f * sc, {p.x, p.y + 2.f * sc}, theme::text(on_[kind] ? 0.95f : 0.55f), i18n::tr(kinds[kind].label));
    ImGui::SetCursorScreenPos({p.x + width - 38.f * sc, p.y});
    if (theme::toggle("on", on_[kind], true)) {
        on_[kind] = !on_[kind];
        save();
    }
    ImGui::SetCursorScreenPos({p.x, p.y + 26.f * sc});
    int color = color_[kind];
    if (!on_[kind]) {
        ImGui::PopID();
        ImGui::Dummy({0.f, 1.f});
        return;
    }
    if (theme::ownSwatches("color", swatches, color, own_[size_t(kind)], on_[kind])) {
        color_[kind] = color;
        save();
    }
    ImGui::PopID();
    theme::gap(4.f);
}

void ItemGlow::drawSettings() {
    preview();
    theme::heading("Look");
    pick(nullptr, "style", styleNames, style_);
    number("Strength", strength_, "strength", 20, 100, "%d %%");
    pick("Where", "where", places, where_);

    theme::heading("Items");
    for (int k = 0; k < IconCount; k++) kindRow(k);

    const theme::Aside more("More");
    number("Line width", width_, "width", 50, 300, "%d %%");
    flag("Pulse", pulse_, "pulse");
    if (pulse_) number("Pulse speed", speed_, "speed", 25, 300, "%d %%");
}


static const i18n::Entry german[] = {
    {"Totems and crystals glow.", "Totems und Crystals leuchten."},
    {"Look", "Aussehen"},
    {"Items", "Items"},
    {"Totems", "Totems"},
    {"Bubblegum", "Kaugummi"},
    {"Mint", "Minze"},
    {"End Crystals", "End-Crystals"},
    {"Respawn Anchors", "Anker"},
    {"Pink", "Rosa"},
    {"The icons come from your texture pack once a totem and a crystal have been in a slot.",
     "Die Icons kommen aus deinem Texturenpaket, sobald Totem und Crystal einmal in einem Slot waren."},
    {"Purple", "Lila"},
    {"Sky", "Himmel"},
    {"Red", "Rot"},
    {"White", "Weiß"},
    {"Glow", "Leuchten"},
    {"Frame", "Rahmen"},
    {"Fill", "Fläche"},
    {"Strength", "Stärke"},
    {"Pulse", "Pulsieren"},
    {"Totems glow in every slot, so you find the next one right away. Crystals, anchors, pearls, golden apples and more can "
     "glow too, each in its own color.",
     "Totems leuchten in jedem Slot, so findest du sofort den nächsten. Crystals, Anker, Perlen, goldene Äpfel und mehr "
     "können auch leuchten, jedes in seiner Farbe."},
    {"Line width", "Linienbreite"},
    {"Pulse speed", "Tempo des Pulsierens"},
    {"Where", "Wo"},
    {"Everywhere", "Überall"},
    {"Hotbar while playing", "Hotbar beim Spielen"},
    {"Inventories and chests", "Inventar und Kisten"},
};
static const i18n::Table table(german);
