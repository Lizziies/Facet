#include "DynamicLighting.hpp"
#include "core/Lang.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/Options.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

constexpr const char* fadeNames[] = {"Instant", "Fast", "Smooth", "Slow"};
constexpr float fadeRates[] = {1.0f, 0.45f, 0.22f, 0.10f};

// Returns light level (0..15) for vanilla light-emitting items, respecting user category toggles.
int lightLevelOf(std::string_view id, bool torches, bool blocks, bool dim) {
    if (id.starts_with("minecraft:")) id.remove_prefix(10);
    if (torches && (id == "torch" || id == "lantern" || id == "campfire" || id == "end_rod")) return 15;
    if (blocks && (id == "glowstone" || id == "sea_lantern" || id == "shroomlight" || id == "lava_bucket" ||
                   id == "beacon" || id == "lit_pumpkin" || id == "jack_o_lantern" || id == "ochre_froglight" ||
                   id == "verdant_froglight" || id == "pearlescent_froglight"))
        return 15;
    if (dim) {
        if (id == "soul_torch" || id == "soul_lantern" || id == "soul_campfire" || id == "blaze_rod" ||
            id == "glow_berries" || id == "crying_obsidian")
            return 10;
        if (id == "redstone_torch" || id == "magma") return 7;
    }
    return 0;
}

int stackLight(uintptr_t stack, bool torches, bool blocks, bool dim) {
    int itemAt = sigs::offset("stack.item", 8);
    if (!stack || itemAt < 0) return 0;
    uintptr_t it = mem::pointer(mem::pointer(stack + uintptr_t(itemAt)));
    if (!it) return 0;
    return lightLevelOf(equip::itemId(it), torches, blocks, dim);
}

} // namespace

DynamicLighting::DynamicLighting()
    : Module("Dynamic Lighting",
             "Smoothly raises brightness while you hold a torch, lantern, glowstone, lava bucket or another glowing "
             "item. In Standard/Fancy Bedrock graphics, block light is baked into chunks, so Facet raises scene "
             "brightness instead of rebuilding chunks — keeping 0 FPS loss and stable 1 % lows.") {
    present("Dynamic Lighting", "Visual", "dynlight", "Held glowing items smoothly lift scene brightness at 0 FPS cost.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Dynamic Lighting tick");
}

DynamicLighting::~DynamicLighting() { gameopts::setDynamicLight(false, 0.f); }

bool DynamicLighting::available() const { return gameopts::gammaAvailable() && world::blocksReadable(); }

void DynamicLighting::readSettings() {
    strength_ = std::clamp(setting("strength", 100), 0, 200);
    fadeSpeed_ = std::clamp(setting("fadeSpeed", 2), 0, int(std::size(fadeNames)) - 1);
    offhand_ = setting("offhand", true);
    srcTorches_ = setting("srcTorches", true);
    srcBlocks_ = setting("srcBlocks", true);
    srcDim_ = setting("srcDim", true);
}

void DynamicLighting::onEnable() {
    curBoost_ = 0.f;
    liveLight_.store(0, std::memory_order_relaxed);
}

void DynamicLighting::onDisable() {
    curBoost_ = 0.f;
    liveLight_.store(0, std::memory_order_relaxed);
    gameopts::setDynamicLight(false, 0.f);
}

void DynamicLighting::save() {
    auto& s = settings();
    s["strength"] = strength_.load();
    s["fadeSpeed"] = fadeSpeed_.load();
    s["offhand"] = offhand_.load();
    s["srcTorches"] = srcTorches_.load();
    s["srcBlocks"] = srcBlocks_.load();
    s["srcDim"] = srcDim_.load();
    saved();
}

void DynamicLighting::tick(uintptr_t player) {
    if (!active() || !player) {
        if (curBoost_ > 0.f) {
            curBoost_ = 0.f;
            liveLight_.store(0, std::memory_order_relaxed);
            gameopts::setDynamicLight(false, 0.f);
        }
        return;
    }
    const bool t = srcTorches_.load(std::memory_order_relaxed);
    const bool b = srcBlocks_.load(std::memory_order_relaxed);
    const bool d = srcDim_.load(std::memory_order_relaxed);
    int lvl = stackLight(world::carriedItem(player), t, b, d);
    if (offhand_.load(std::memory_order_relaxed)) {
        game::Ref me = equip::refOf(player);
        if (equip::ready(me)) lvl = std::max(lvl, stackLight(equip::offhandStack(me), t, b, d));
    }
    liveLight_.store(lvl, std::memory_order_relaxed);

    float amount = float(strength_.load(std::memory_order_relaxed)) / 100.f;
    float target = (float(lvl) / 15.f) * 0.85f * amount * amount;
    float rate = fadeRates[std::clamp(fadeSpeed_.load(std::memory_order_relaxed), 0, int(std::size(fadeRates)) - 1)];
    curBoost_ += (target - curBoost_) * rate;
    if (curBoost_ < 0.02f && target == 0.f) {
        curBoost_ = 0.f;
        gameopts::setDynamicLight(false, 0.f);
    } else {
        gameopts::setDynamicLight(true, curBoost_);
    }
}

void DynamicLighting::drawSettings() {
    theme::hint("Standard Bedrock graphics bake block light into chunks. To prevent chunk-rebuild stutters and keep 0 FPS loss, this raises scene brightness instead of casting local block light.");

    int st = strength_;
    if (theme::slider("Light intensity", &st, 0, 200, "%d %%", true)) {
        strength_ = st;
        save();
    }
    theme::tooltip("How strongly a held glowing item brightens dark areas.");

    theme::heading("Fade speed");
    int fs = fadeSpeed_;
    if (theme::chips("dlFade", fadeNames, fs)) {
        fadeSpeed_ = fs;
        save();
    }
    theme::tooltip("How quickly brightness ramps up and down when equipping or putting away a light source.");

    bool oh = offhand_;
    if (theme::toggleRow("Also light up from offhand", oh)) {
        offhand_ = !oh;
        save();
    }
    theme::tooltip("Allows torches or lanterns carried in your offhand to brighten the view too.");

    theme::heading("Light sources");
    auto flag = [&](const char* label, const char* tip, std::atomic<bool>& v) {
        bool on = v;
        if (theme::toggleRow(label, on)) {
            v = !on;
            save();
        }
        theme::tooltip(tip);
    };
    flag("Torches & lanterns", "Standard torch, lantern, campfire and end rod (level 15).", srcTorches_);
    flag("Glow blocks & lava", "Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern and beacon (level 15).", srcBlocks_);
    flag("Soul & dim items", "Soul torch/lantern, redstone torch, blaze rod, glow berries, magma and crying obsidian (level 7–10).", srcDim_);

    int lvl = liveLight_.load(std::memory_order_relaxed);
    char lbuf[32]{};
    std::snprintf(lbuf, sizeof(lbuf), "%d / 15", lvl);
    theme::stat("Held light level", lbuf, lvl > 0 ? theme::accent2(1.f) : 0);

}

static const i18n::Entry german[] = {
    {"Held glowing items smoothly lift scene brightness at 0 FPS cost.",
     "Leuchtende Items in der Hand heben die Helligkeit weich an – ohne FPS-Verlust."},
    {"Smoothly raises brightness while you hold a torch, lantern, glowstone, lava bucket or another glowing "
     "item. In Standard/Fancy Bedrock graphics, block light is baked into chunks, so Facet raises scene "
     "brightness instead of rebuilding chunks — keeping 0 FPS loss and stable 1 % lows.",
     "Hebt die Helligkeit weich an, solange du eine Fackel, Laterne, Glowstone, einen Lavaeimer oder ein anderes "
     "leuchtendes Item hältst. In normaler Bedrock-Grafik ist Blocklicht fest in Chunks gebacken – daher hebt Facet "
     "die Bildhelligkeit statt Chunks neu zu bauen, für 0 FPS-Verlust und ruhige 1-%-Lows."},
    {"Standard Bedrock graphics bake block light into chunks. To prevent chunk-rebuild stutters and keep 0 FPS loss, this raises scene brightness instead of casting local block light.",
     "Im normalen Bedrock-Grafikmodus ist Blocklicht fest in Chunks gebacken. Um Chunk-Ruckler zu vermeiden und 0 FPS-Verlust zu halten, hebt das Modul die Helligkeit an statt lokales Blocklicht zu setzen."},
    {"Light intensity", "Lichtstärke"},
    {"How strongly a held glowing item brightens dark areas.", "Wie stark ein leuchtendes Item dunkle Bereiche aufhellt."},
    {"Fade speed", "Übergangs-Tempo"},
    {"Instant", "Sofort"},
    {"Fast", "Schnell"},
    {"Smooth", "Weich"},
    {"Slow", "Langsam"},
    {"How quickly brightness ramps up and down when equipping or putting away a light source.",
     "Wie schnell die Helligkeit beim Aus- und Einrüsten einer Lichtquelle hoch- oder runterfährt."},
    {"Also light up from offhand", "Auch aus der Offhand leuchten"},
    {"Allows torches or lanterns carried in your offhand to brighten the view too.",
     "Lässt auch Fackeln oder Laternen in der Nebenhand leuchten."},
    {"Light sources", "Lichtquellen"},
    {"Torches & lanterns", "Fackeln & Laternen"},
    {"Standard torch, lantern, campfire and end rod (level 15).", "Normale Fackel, Laterne, Lagerfeuer und Endstab (Stufe 15)."},
    {"Glow blocks & lava", "Leuchtblöcke & Lava"},
    {"Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern and beacon (level 15).",
     "Glowstone, Seelaterne, Pilzlicht, Froschlichter, Lavaeimer, Kürbislaterne und Leuchtfeuer (Stufe 15)."},
    {"Soul & dim items", "Seelen- & schwache Quellen"},
    {"Soul torch/lantern, redstone torch, blaze rod, glow berries, magma and crying obsidian (level 7–10).",
     "Seelenfackel/-laterne, Redstone-Fackel, Lohenrute, Leuchtbeeren, Magma und weinender Obsidian (Stufe 7–10)."},
    {"Held light level", "Aktuelle Lichtstufe"},
};
static const i18n::Table table(german);
