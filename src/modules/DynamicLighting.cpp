#include "DynamicLighting.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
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
    int itemAt = sigs::offset("stack.item", 8);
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
             "A torch, lantern or another glowing item in your hand lights up the blocks around you the way it would "
             "once placed, and the light walks with you. Only on your screen: Facet sets an invisible light block "
             "at your head in your own copy of the world, the server and other players see nothing.") {
    present("Dynamic Lights", "Visual", "dynlight", "A torch in your hand lights up the world around you.");
    warning_ = "Every step with a light lights the chunks around you anew, which can cost a little performance. "
               "Costs nothing while you hold no light.";
    world::onTick([this](uintptr_t player) { tick(player); }, "Dynamic Lights tick");
}

bool DynamicLighting::available() const {
    return world::blocksReadable() && !missing_.load(std::memory_order_relaxed) &&
           sigs::offset("blockSource.setBlock") >= 0 && sigs::offset("setBlock.cause") >= 0 &&
           sigs::offset("rva.blockTypes") > 0 && sigs::offset("legacy.defaultState") > 0;
}

// The light is only ever touched on the game thread. Off, the next tick takes it back; at unload Facet waits for
// that tick a moment, and without one (a paused game, a left world) the light stays in a copy that is going away.
void DynamicLighting::onDisable() {
    if (!client::unloading()) return;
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
}

void DynamicLighting::save() {
    auto& s = settings();
    s["ownLevel"] = ownLevel_.load();
    s["level"] = level_.load();
    s["pace"] = pace_.load();
    s["offhand"] = offhand_.load();
    s["srcTorches"] = srcTorches_.load();
    s["srcBlocks"] = srcBlocks_.load();
    s["srcDim"] = srcDim_.load();
    saved();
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
        liveLight_.store(0, std::memory_order_relaxed);
        return;
    }
    uintptr_t dimension = world::dimensionOf(player), level = world::levelOf(player);
    // another world or dimension: its copy of the blocks is gone, nothing is left to take back there
    if (placed_.on && (placed_.dimension != dimension || placed_.level != level)) {
        placed_.on = false;
        lit_.store(false, std::memory_order_release);
    }
    int lvl = on && player ? wanted(player) : 0;
    liveLight_.store(lvl, std::memory_order_relaxed);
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

    ULONGLONG now = GetTickCount64();
    ULONGLONG gap = paceMs[std::clamp(pace_.load(std::memory_order_relaxed), 0, int(std::size(paceMs)) - 1)];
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

void DynamicLighting::drawSettings() {
    theme::hint("Under water and inside blocks the light stays off.");

    bool own = ownLevel_;
    if (theme::toggleRow("Each item's own brightness", own)) {
        ownLevel_ = !own;
        save();
    }
    theme::tooltip("A torch gives 14, a lantern 15, a soul torch 10 and a redstone torch 7, like the blocks once placed.");
    if (!ownLevel_) {
        int lvl = level_;
        if (theme::slider("Light level", &lvl, 1, 15, "%d")) {
            level_ = lvl;
            save();
        }
        theme::tooltip("One light level for every light you hold. 15 is the brightest, like glowstone.");
    }

    theme::heading("Updates");
    int pace = pace_;
    if (theme::chips("dlPace", paceNames, pace)) {
        pace_ = pace;
        save();
    }
    theme::tooltip("Each step into a new block lights the chunks around you anew. Smooth follows every step, Saving "
                   "waits longest between them and costs the least.");

    bool oh = offhand_;
    if (theme::toggleRow("Also from the offhand", oh)) {
        offhand_ = !oh;
        save();
    }
    theme::tooltip("A torch or lantern in your offhand gives light too.");

    theme::heading("Light sources");
    auto flag = [&](const char* label, const char* tip, std::atomic<bool>& v) {
        bool on = v;
        if (theme::toggleRow(label, on)) {
            v = !on;
            save();
        }
        theme::tooltip(tip);
    };
    flag("Torches & lanterns", "Torch, copper torch, lantern, campfire and end rod.", srcTorches_);
    flag("Glow blocks & lava", "Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern, beacon, "
                               "conduit and glow berries.", srcBlocks_);
    flag("Soul & dim items", "Soul torch, soul lantern, soul campfire, crying obsidian, blaze rod, redstone torch, "
                             "glow lichen, enchanting table, ender chest, sculk catalyst, amethyst cluster and magma.",
         srcDim_);

    int lvl = liveLight_.load(std::memory_order_relaxed);
    char text[32]{};
    std::snprintf(text, sizeof(text), "%d / 15", lvl);
    theme::stat("Held light level", text, lvl > 0 ? theme::accent2(1.f) : 0);
}

static const i18n::Entry german[] = {
    {"A torch in your hand lights up the world around you.", "Eine Fackel in deiner Hand erhellt die Welt um dich."},
    {"A torch, lantern or another glowing item in your hand lights up the blocks around you the way it would "
     "once placed, and the light walks with you. Only on your screen: Facet sets an invisible light block "
     "at your head in your own copy of the world, the server and other players see nothing.",
     "Eine Fackel, Laterne oder ein anderes leuchtendes Item in deiner Hand erhellt die Blöcke um dich wie "
     "hingestellt, und das Licht läuft mit dir mit. Nur auf deinem Bildschirm: Facet setzt einen unsichtbaren "
     "Lichtblock an deinen Kopf in deiner eigenen Kopie der Welt, der Server und andere Spieler sehen nichts."},
    {"Every step with a light lights the chunks around you anew, which can cost a little performance. "
     "Costs nothing while you hold no light.",
     "Jeder Schritt mit einem Licht beleuchtet die Chunks um dich neu, das kann die Performance leicht "
     "beeinflussen. Ohne Licht in der Hand kostet es nichts."},
    {"Under water and inside blocks the light stays off.", "Unter Wasser und in Blöcken bleibt das Licht aus."},
    {"Each item's own brightness", "Eigene Helligkeit jedes Items"},
    {"A torch gives 14, a lantern 15, a soul torch 10 and a redstone torch 7, like the blocks once placed.",
     "Eine Fackel gibt 14, eine Laterne 15, eine Seelenfackel 10 und eine Redstone-Fackel 7, wie die "
     "hingestellten Blöcke."},
    {"Light level", "Lichtstufe"},
    {"One light level for every light you hold. 15 is the brightest, like glowstone.",
     "Eine Lichtstufe für jedes Licht, das du hältst. 15 ist am hellsten, wie Glowstone."},
    {"Updates", "Aktualisierung"},
    {"Smooth", "Weich"},
    {"Balanced", "Ausgewogen"},
    {"Saving", "Sparsam"},
    {"Each step into a new block lights the chunks around you anew. Smooth follows every step, Saving "
     "waits longest between them and costs the least.",
     "Jeder Schritt in einen neuen Block beleuchtet die Chunks um dich neu. Weich folgt jedem Schritt, Sparsam "
     "wartet am längsten dazwischen und kostet am wenigsten."},
    {"Also from the offhand", "Auch aus der Offhand"},
    {"A torch or lantern in your offhand gives light too.", "Auch eine Fackel oder Laterne in der Offhand leuchtet."},
    {"Light sources", "Lichtquellen"},
    {"Torches & lanterns", "Fackeln & Laternen"},
    {"Torch, copper torch, lantern, campfire and end rod.", "Fackel, Kupferfackel, Laterne, Lagerfeuer und Endstab."},
    {"Glow blocks & lava", "Leuchtblöcke & Lava"},
    {"Glowstone, sea lantern, shroomlight, froglights, lava bucket, jack o'lantern, beacon, "
     "conduit and glow berries.",
     "Glowstone, Seelaterne, Pilzlicht, Froschlichter, Lavaeimer, Kürbislaterne, Leuchtfeuer, Aquisitor und "
     "Leuchtbeeren."},
    {"Soul & dim items", "Seelen- & schwache Quellen"},
    {"Soul torch, soul lantern, soul campfire, crying obsidian, blaze rod, redstone torch, "
     "glow lichen, enchanting table, ender chest, sculk catalyst, amethyst cluster and magma.",
     "Seelenfackel, Seelenlaterne, Seelenlagerfeuer, weinender Obsidian, Lohenrute, Redstone-Fackel, "
     "Leuchtflechte, Zaubertisch, Endertruhe, Sculk-Katalysator, Amethysthaufen und Magma."},
    {"Held light level", "Aktuelle Lichtstufe"},
};
static const i18n::Table table(german);
