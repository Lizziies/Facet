#include "DynamicLighting.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
#include "game/LightColor.hpp"
#include "game/Memory.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

constexpr const char* paceNames[] = {"Smooth", "Balanced", "Saving"};
// the least time between two moves of the light; each move lights the chunks around it anew
constexpr ULONGLONG paceMs[] = {50, 150, 350};

constexpr ULONGLONG fadeMs = 80;

constexpr theme::Swatch tones[] = {
    {"Warm", 0xFFA648}, {"Pink", 0xFF8FC0}, {"Purple", 0xB48CFF}, {"Soul fire", 0x5FD8E8},
    {"Mint", 0x86F0BE}, {"Red", 0xFF5A4A}, {"White", 0xFFFFFF},
};
constexpr int toneCount = int(std::size(tones));

unsigned toneOf(int picked, const theme::Own& own) { return picked < toneCount ? tones[picked].rgb : own.rgb(); }

constexpr std::string_view typeNames[] = {
    "minecraft:air",            "minecraft:light_block_0",  "minecraft:light_block_1",  "minecraft:light_block_2",
    "minecraft:light_block_3",  "minecraft:light_block_4",  "minecraft:light_block_5",  "minecraft:light_block_6",
    "minecraft:light_block_7",  "minecraft:light_block_8",  "minecraft:light_block_9",  "minecraft:light_block_10",
    "minecraft:light_block_11", "minecraft:light_block_12", "minecraft:light_block_13", "minecraft:light_block_14",
    "minecraft:light_block_15",
};

// the light the game gives each of these blocks once placed
int lightLevelOf(std::string_view id, bool torches, bool blocks, bool dim) {
    if (id.starts_with("minecraft:")) id.remove_prefix(10);
    if (torches) {
        if (id == "lantern" || id == "campfire") return 15;
        if (id == "torch" || id == "copper_torch" || id == "end_rod") return 14;
    }
    if (blocks) {
        if (id == "glowstone" || id == "sea_lantern" || id == "shroomlight" || id == "lava_bucket" ||
            id == "beacon" || id == "conduit" || id == "lit_pumpkin" || id == "ochre_froglight" ||
            id == "verdant_froglight" || id == "pearlescent_froglight")
            return 15;
        // light block items are left out: holding one makes light blocks pickable, and the crosshair would catch
        // the one at the player's head
        if (id == "glow_berries") return 14;
    }
    if (dim) {
        if (id == "soul_torch" || id == "soul_lantern" || id == "soul_campfire" || id == "crying_obsidian" ||
            id == "blaze_rod")
            return 10;
        if (id == "redstone_torch" || id == "glow_lichen" || id == "enchanting_table" || id == "ender_chest") return 7;
        if (id == "sculk_catalyst") return 6;
        if (id == "amethyst_cluster") return 5;
        if (id == "magma") return 3;
    }
    return 0;
}

// An Item lives as long as the game, so its light is worked out once per item and choice of sources; the player
// tick then reads two pointers instead of building the item's name twice a tick.
struct Known {
    uintptr_t item = 0;
    int sources = -1, level = 0;
};

int stackLight(uintptr_t stack, int sources, Known& known) {
    int itemAt = sigs::cachedOffset<struct DynLightStackItem>("stack.item", 8);
    if (!stack || itemAt < 0) return 0;
    uintptr_t item = mem::pointer(mem::pointer(stack + uintptr_t(itemAt)));
    if (!item) return 0;
    if (item != known.item || sources != known.sources)
        known = {item, sources, lightLevelOf(equip::itemId(item), sources & 1, sources & 2, sources & 4)};
    return known.level;
}

bool usable(uintptr_t block, uintptr_t air, uintptr_t mine) {
    return block && (block == mine || world::typeOf(block) == air);
}

}

DynamicLighting::DynamicLighting()
    : Module("Dynamic Lighting",
             "A torch, lantern or another glowing item in your hand lights up the blocks around you, and the light walks with "
             "you. Only on your screen, others see nothing.") {
    present("Dynamic Lights", "Visual", "dynlight", "The torch in your hand gives light.");
    warning_ = "Can cost a little performance while you walk with a light. Costs nothing without one in your hand.";
    world::onTick([this](uintptr_t player) { tick(player); }, "Dynamic Lights tick");
}

bool DynamicLighting::available() const {
    return world::blocksReadable() && !missing_.load(std::memory_order_relaxed) &&
           sigs::offset("blockSource.setBlock") >= 0 && sigs::offset("setBlock.cause") >= 0 &&
           sigs::offset("rva.blockTypes") > 0 && sigs::offset("legacy.defaultState") > 0;
}

// The light is only ever touched on the game thread. Off, the next tick takes it back; at unload Facet waits for
// that tick a moment, and without one (a paused game, a left world) the light stays in a copy that is going away.
void DynamicLighting::onEnable() { sync(); }

void DynamicLighting::mainChanged() { sync(); }

void DynamicLighting::onDisable() {
    lightcolor::set({});
    if (!client::unloading()) return;
    lightcolor::finish(200);
    closing_.store(true, std::memory_order_release);
    for (int i = 0; i < 30 && lit_.load(std::memory_order_acquire); i++) Sleep(10);
}

void DynamicLighting::readSettings() {
    ownLevel_ = setting("ownLevel", true);
    level_ = std::clamp(setting("level", 12), 1, 15);
    pace_ = std::clamp(setting("pace", 1), 0, int(std::size(paceNames)) - 1);
    offhand_ = setting("offhand", true);
    srcTorches_ = setting("srcTorches", true);
    srcBlocks_ = setting("srcBlocks", true);
    srcDim_ = setting("srcDim", true);
    fade_ = setting("fade", true);
    toned_ = setting("toned", true);
    tone_ = std::clamp(setting("tone", 0), 0, toneCount);
    toneStrength_ = std::clamp(setting("toneStrength", 50), 10, 100);
    glow_ = std::clamp(setting("glow", 100), 50, 130);
    toneOwn_.load(settings(), settings().contains("toneCustom") ? "toneCustom" : "toneOwn");
    sync();
}

void DynamicLighting::sync() {
    if (!active()) return lightcolor::set({});
    const bool toned = toned_;
    lightcolor::set({toned || glow_ != 100, toneOf(tone_, toneOwn_), toned ? float(toneStrength_) / 100.f : 0.f, float(glow_) / 100.f});
}

int DynamicLighting::wanted(uintptr_t player) {
    static Known main, off;
    int sources = (srcTorches_.load(std::memory_order_relaxed) ? 1 : 0) |
                  (srcBlocks_.load(std::memory_order_relaxed) ? 2 : 0) | (srcDim_.load(std::memory_order_relaxed) ? 4 : 0);
    int lvl = stackLight(world::carriedItem(player), sources, main);
    if (offhand_.load(std::memory_order_relaxed)) {
        game::Ref me = equip::refOf(player);
        if (equip::ready(me)) lvl = std::max(lvl, stackLight(equip::offhandStack(me), sources, off));
    }
    if (lvl > 0 && !ownLevel_.load(std::memory_order_relaxed)) lvl = level_.load(std::memory_order_relaxed);
    return std::clamp(lvl, 0, 15);
}

// Block types are registered once when the game starts; they are looked up again in every new world anyway, so
// a world's own blocks registered later can never shift what is kept here.
bool DynamicLighting::resolve(uintptr_t level) {
    if (level == resolvedFor_) return air_ != 0;
    resolvedFor_ = level;
    uintptr_t types[std::size(typeNames)];
    int found = world::findTypes(typeNames, int(std::size(typeNames)), types);
    air_ = types[0];
    bool all = found == int(std::size(typeNames));
    for (size_t i = 0; i < lights_.size(); i++) {
        lights_[i] = world::defaultBlock(types[i + 1]);
        all = all && lights_[i];
    }
    if (!all) {
        air_ = 0;
        missing_ = true;
        logger::warn("dynamic lights: found {} of {} block types, the module stays grey", found, std::size(typeNames));
        return false;
    }
    static bool reported = false;
    if (!reported) {
        reported = true;
        logger::info("dynamic lights: air and 16 light blocks found");
    }
    return true;
}

// The light goes back only while it is still there: a block the server put in its place stays.
void DynamicLighting::takeBack(uintptr_t player) {
    if (placed_.on && world::blockAt(player, placed_.pos) == placed_.light)
        world::setBlock(player, placed_.pos, placed_.before);
    placed_.on = false;
    lit_.store(false, std::memory_order_release);
}

void DynamicLighting::tick(uintptr_t player) {
    bool on = active() && !closing_.load(std::memory_order_acquire);
    if (!on && !placed_.on) {
        shown_ = 0;
        liveLight_.store(0, std::memory_order_relaxed);
        return;
    }
    uintptr_t dimension = world::dimensionOf(player), level = world::levelOf(player);
    // another world or dimension: its copy of the blocks is gone, nothing is left to take back there
    if (placed_.on && (placed_.dimension != dimension || placed_.level != level)) {
        placed_.on = false;
        lit_.store(false, std::memory_order_release);
    }
    const int target = on && player ? wanted(player) : 0;
    liveLight_.store(target, std::memory_order_relaxed);
    const ULONGLONG now = GetTickCount64();
    if (!on || !fade_.load(std::memory_order_relaxed)) {
        shown_ = target;
    } else if (shown_ != target && now - faded_ >= fadeMs) {
        shown_ = lighttint::faded(shown_, target);
        faded_ = now;
    }
    const int lvl = shown_;
    if (lvl <= 0 || !resolve(level)) {
        if (placed_.on) takeBack(player);
        return;
    }

    game::Ref me = equip::refOf(player);
    float box[6];
    if (!game::box(me, box)) {
        if (placed_.on) takeBack(player);
        return;
    }
    // eyes sit 1.62 above the feet standing, 1.27 sneaking: 0.2 under the top of the box is the head's block
    world::BlockPos head{int(std::floor((box[0] + box[3]) * 0.5f)), int(std::floor(box[4] - 0.2f)),
                         int(std::floor((box[2] + box[5]) * 0.5f))};
    world::BlockPos feet{head.x, head.y - 1, head.z};
    uintptr_t light = lights_[size_t(lvl)];
    if (placed_.on && placed_.pos == head && placed_.light == light) return;

    const ULONGLONG gap = placed_.light != light ? 0 : paceMs[std::clamp(pace_.load(std::memory_order_relaxed), 0, int(std::size(paceMs)) - 1)];
    if (now < failedUntil_ || (placed_.on && now - moved_ < gap)) return;

    // only air takes the light, and the light itself where it already is
    uintptr_t mine = placed_.on ? placed_.light : 0;
    world::BlockPos spot = head;
    uintptr_t current = world::blockAt(player, head);
    if (!usable(current, air_, mine)) {
        spot = feet;
        current = world::blockAt(player, feet);
    }
    if (!usable(current, air_, mine)) {
        if (placed_.on) takeBack(player);
        return;
    }
    if (placed_.on && placed_.pos == spot && placed_.light == light) return;

    bool same = placed_.on && placed_.pos == spot;
    uintptr_t before = same ? placed_.before : current;
    world::setBlock(player, spot, light);
    if (world::blockAt(player, spot) != light) {
        // an unloaded chunk or a game that refused it: try again a little later, never every tick
        failedUntil_ = now + 2000;
        static bool reported = false;
        if (!reported) {
            reported = true;
            logger::warn("dynamic lights: the game did not take the light block");
        }
        if (placed_.on && !same) takeBack(player);
        return;
    }
    if (placed_.on && !same) takeBack(player);
    placed_ = {true, spot, light, before, dimension, level};
    moved_ = now;
    lit_.store(true, std::memory_order_release);
    static bool reported = false;
    if (!reported) {
        reported = true;
        logger::info("dynamic lights: first light placed, level {}", lvl);
    }
}

void DynamicLighting::preview() {
    scene::Shot s;
    s.night = true;
    s.hand = scene::Hand::torch;
    scene::Look mine;
    if (srcTorches_) mine.torch = ownLevel_ ? 14.f : float(level_);
    if (settable(lightcolor::available())) {
        const ImVec4 own = scene::color(toneOf(tone_, toneOwn_)), plain = mine.flame;
        const float most = std::max({own.x, own.y, own.z, 0.01f}), part = toned_ ? float(toneStrength_) / 100.f : 0.f;
        mine.flame = {plain.x + (own.x / most - plain.x) * part, plain.y + (own.y / most - plain.y) * part,
                      plain.z + (own.z / most - plain.z) * part, float(glow_) / 100.f};
    }
    scene::pair(s, mine);
}

void DynamicLighting::drawSettings() {
    preview();
    theme::heading("Light in your hand");
    flag("Each item as bright as when placed", ownLevel_, "ownLevel", "A torch gives 14, a lantern 15, a soul torch 10 and a redstone torch 7.");
    if (!ownLevel_) number("Light level", level_, "level", 1, 15, "%d", "The same for every light you hold. 15 is as bright as glowstone.");
    flag("Also from the offhand", offhand_, "offhand");

    colorSettings();

    theme::heading("Which items");
    flag("Torches and lanterns", srcTorches_, "srcTorches", "Torch, copper torch, lantern, campfire and end rod.");
    flag("Glowing blocks and lava", srcBlocks_, "srcBlocks",
         "Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern, beacon, conduit and glow berries.");
    flag("Soul lights and dim items", srcDim_, "srcDim",
         "Soul torch, soul lantern, soul campfire, crying obsidian, blaze rod, redstone torch, glow lichen, enchanting table, ender chest, "
         "sculk catalyst, amethyst cluster and magma.");

    const theme::Aside more("More");
    pick("How often it follows you", "pace", paceNames, pace_);
    theme::tooltip("Every step into a new block lights the chunks around you anew. Saving costs the least.");
    flag("Fade in and out", fade_, "fade", "The light grows and goes in short steps when you change items.");
    const int held = liveLight_.load(std::memory_order_relaxed);
    char text[32]{};
    std::snprintf(text, sizeof(text), "%d / 15", held);
    theme::live("Held light level", text, held > 0 ? theme::accent2(1.f) : 0);
}

void DynamicLighting::colorSettings() {
    theme::heading("Color of all lights");
    if (!settable(lightcolor::available())) return theme::hint("Not available on this Minecraft version.");
    theme::hint("For all torches, lamps and lava in the world. Daylight stays as it is. Not in Vibrant Visuals.");
    flag("Light in your own color", toned_, "toned");
    if (toned_) {
        tint(nullptr, "tone", tones, tone_, toneOwn_);
        number("Strength", toneStrength_, "toneStrength", 10, 100, "%d %%");
    }
    number("Brightness", glow_, "glow", 50, 130, "%d %%");
}

static const i18n::Entry german[] = {
    {"Fade in and out", "Ein- und ausblenden"},
    {"Warm", "Warm"},
    {"Soul fire", "Seelenfeuer"},
    {"The torch in your hand gives light.", "Die Fackel in der Hand macht Licht."},
    {"Light level", "Lichtstufe"},
    {"Smooth", "Weich"},
    {"Balanced", "Ausgewogen"},
    {"Saving", "Sparsam"},
    {"Also from the offhand", "Auch aus der Offhand"},
    {"Torch, copper torch, lantern, campfire and end rod.", "Fackel, Kupferfackel, Laterne, Lagerfeuer und Endstab."},
    {"Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern, beacon, "
     "conduit and glow berries.",
     "Glowstone, Seelaterne, Pilzlicht, Froschlichter, Lavaeimer, Kürbislaterne, Leuchtfeuer, Aquisitor und "
     "Leuchtbeeren."},
    {"Soul torch, soul lantern, soul campfire, crying obsidian, blaze rod, redstone torch, "
     "glow lichen, enchanting table, ender chest, sculk catalyst, amethyst cluster and magma.",
     "Seelenfackel, Seelenlaterne, Seelenlagerfeuer, weinender Obsidian, Lohenrute, Redstone-Fackel, "
     "Leuchtflechte, Zaubertisch, Endertruhe, Sculk-Katalysator, Amethysthaufen und Magma."},
    {"Held light level", "Aktuelle Lichtstufe"},
    {"A torch, lantern or another glowing item in your hand lights up the blocks around you, and the light walks with you. "
     "Only on your screen, others see nothing.",
     "Eine Fackel, Laterne oder ein anderes leuchtendes Item in deiner Hand erhellt die Blöcke um dich, und das Licht läuft "
     "mit. Nur auf deinem Bildschirm, andere sehen nichts."},
    {"Can cost a little performance while you walk with a light. Costs nothing without one in your hand.",
     "Kann beim Laufen mit einem Licht etwas Leistung kosten. Ohne Licht in der Hand kostet es nichts."},
    {"Light in your hand", "Licht in der Hand"},
    {"Each item as bright as when placed", "Jedes Item so hell wie hingestellt"},
    {"A torch gives 14, a lantern 15, a soul torch 10 and a redstone torch 7.",
     "Eine Fackel gibt 14, eine Laterne 15, eine Seelenfackel 10 und eine Redstone-Fackel 7."},
    {"The same for every light you hold. 15 is as bright as glowstone.",
     "Gilt für jedes Licht, das du hältst. 15 ist so hell wie Glowstone."},
    {"The light grows and goes in short steps when you change items.",
     "Das Licht wird in kurzen Schritten heller und dunkler, wenn du das Item wechselst."},
    {"How often it follows you", "Wie oft es dir folgt"},
    {"Every step into a new block lights the chunks around you anew. Saving costs the least.",
     "Jeder Schritt in einen neuen Block beleuchtet die Chunks um dich neu. Sparsam kostet am wenigsten."},
    {"Color of all lights", "Farbe aller Lichter"},
    {"For all torches, lamps and lava in the world. Daylight stays as it is. Not in Vibrant Visuals.",
     "Für alle Fackeln, Lampen und Lava in der Welt. Tageslicht bleibt, wie es ist. Nicht in Vibrant Visuals."},
    {"Light in your own color", "Licht in eigener Farbe"},
    {"Brightness", "Helligkeit"},
    {"Which items", "Welche Items"},
    {"Torches and lanterns", "Fackeln und Laternen"},
    {"Glowing blocks and lava", "Leuchtblöcke und Lava"},
    {"Soul lights and dim items", "Seelenlichter und schwache Quellen"},
};
static const i18n::Table table(german);
