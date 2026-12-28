#include "ViewModel.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <array>
#include <cmath>

using Cfg = renderhooks::ViewModelCfg;

namespace {

struct Value {
    float hands::Hold::* at;
    float low, high, step, middle;
    const char* label;
    const char* format;
};

constexpr std::array<Value, 7> values{{
    {&hands::Hold::x, -1.f, 1.f, 0.01f, 0.f, "Left or right", "%+.2f"},
    {&hands::Hold::y, -1.f, 1.f, 0.01f, 0.f, "Down or up", "%+.2f"},
    {&hands::Hold::z, -1.f, 1.f, 0.01f, 0.f, "Farther or closer", "%+.2f"},
    {&hands::Hold::scale, 0.35f, 1.6f, 0.05f, 1.f, "Size", "%.2f×"},
    {&hands::Hold::pitch, -90.f, 90.f, 2.f, 0.f, "Tip forward or back", "%+.0f°"},
    {&hands::Hold::yaw, -90.f, 90.f, 2.f, 0.f, "Turn", "%+.0f°"},
    {&hands::Hold::roll, -90.f, 90.f, 2.f, 0.f, "Tilt sideways", "%+.0f°"},
}};
constexpr size_t moves = 4;

using Keys = std::array<const char*, values.size()>;
constexpr Keys itemKeys{"x", "y", "z", "scale", "rotX", "rotY", "rotZ"};
constexpr Keys bareKeys{"bareX", "bareY", "bareZ", "bareScale", "barePitch", "bareYaw", "bareRoll"};
constexpr Keys offhandKeys{"offX", "offY", "offZ", "offScale", "offPitch", "offYaw", "offRoll"};
constexpr Keys thirdKeys{"thirdX", "thirdY", "thirdZ", "thirdScale", "thirdPitch", "thirdYaw", "thirdRoll"};

constexpr hands::Hold usual{0.f, -0.04f, -0.03f, 0.90f};
constexpr const char* presetNames[] = {"As in Minecraft", "Lower", "Smaller", "To the side", "Out of the way"};
constexpr hands::Hold presets[] = {{}, {0.f, -0.12f, -0.03f, 0.90f}, {0.f, -0.06f, -0.05f, 0.65f}, {0.14f, -0.04f, -0.03f, 0.90f}, {0.16f, -0.14f, -0.08f, 0.70f}};

bool same(const hands::Hold& a, const hands::Hold& b) {
    return std::all_of(values.begin(), values.end(), [&](const Value& v) { return std::fabs(a.*v.at - b.*v.at) < 1e-3f; });
}

scene::Pose pose(const hands::Hold& h) { return {h.x, h.y, h.z, h.scale, h.pitch, h.yaw, h.roll}; }

bool sliders(hands::Hold& h, size_t from, size_t to) {
    bool changed = false;
    for (size_t i = from; i < to; i++) {
        const Value& v = values[i];
        changed |= theme::sliderf(v.label, &(h.*v.at), v.low, v.high, v.step, v.middle, v.format);
    }
    return changed;
}

}

ViewModel::ViewModel()
    : Module("View Model",
             "Moves, turns and resizes what you hold: the item, the empty hand and the offhand, each on its own. Only your "
             "own picture changes.") {
    present("View Model", "Visual", "hand", "Move your hand and item.");
}

bool ViewModel::available() const { return renderhooks::viewModelAvailable(); }

hands::Hold& ViewModel::holdOf(Part part) {
    return part == Bare ? cfg_.bare : part == Offhand ? cfg_.offhand : part == Third ? cfg_.thirdItem : cfg_.item;
}

void ViewModel::sync() {
    cfg_.enabled = active();
    renderhooks::setViewModel(cfg_);
    camera::setItemFov(active() && itemFov_ != 70, float(itemFov_));
}

void ViewModel::readSettings() {
    auto read = [&](const Keys& keys, const hands::Hold& fallback) {
        hands::Hold h;
        for (size_t i = 0; i < values.size(); i++)
            h.*values[i].at = std::clamp(setting(keys[i], fallback.*values[i].at), values[i].low, values[i].high);
        return h;
    };
    const auto& s = settings();
    const bool alongItem = !s.contains("axes") && (s.contains("x") || s.contains("y") || s.contains("z"));
    cfg_.item = alongItem ? hands::alongView(read(itemKeys, {0.f, -0.08f, -0.10f, 0.90f})) : read(itemKeys, usual);
    cfg_.bare = read(bareKeys, {});
    cfg_.offhand = read(offhandKeys, {});
    cfg_.thirdItem = read(thirdKeys, {});
    cfg_.bareOn = setting("bare", false);
    cfg_.off = Cfg::Off(std::clamp(setting("off", 0), 0, 2));
    cfg_.third = Cfg::Third(std::clamp(setting("thirdLike", setting("third", false) ? 2 : 1), 0, 2));
    itemFov_ = std::clamp(setting("itemFov", 70), 45, 120);
    sync();
}

void ViewModel::onEnable() { sync(); }
void ViewModel::onDisable() {
    renderhooks::setViewModel({});
    camera::setItemFov(false, 70.f);
}

void ViewModel::save() {
    auto& s = settings();
    auto write = [&](const Keys& keys, const hands::Hold& h) {
        for (size_t i = 0; i < values.size(); i++) s[keys[i]] = h.*values[i].at;
    };
    write(itemKeys, cfg_.item);
    write(bareKeys, cfg_.bare);
    write(offhandKeys, cfg_.offhand);
    write(thirdKeys, cfg_.thirdItem);
    s["axes"] = 1;
    s["bare"] = cfg_.bareOn;
    s["off"] = int(cfg_.off);
    s["thirdLike"] = int(cfg_.third);
    s["itemFov"] = itemFov_;
    saved();
    sync();
}

void ViewModel::preview() {
    scene::Shot s;
    s.hand = page_ == Bare ? scene::Hand::arm : scene::Hand::sword;
    if (page_ != Bare) s.totem = true;
    scene::Look mine;
    mine.item = pose(cfg_.item);
    if (cfg_.bareOn) mine.bare = pose(cfg_.bare);
    if (cfg_.off == Cfg::Off::mirrored) mine.offhand = mine.item;
    if (cfg_.off == Cfg::Off::own) mine.offhand = pose(hands::otherHand(cfg_.offhand));
    mine.itemFov = float(itemFov_);
    scene::pair(s, mine);
}

bool ViewModel::settingsOf(Part part) {
    hands::Hold& h = holdOf(part);
    ImGui::PushID(part);
    int preset = -1;
    for (int i = 0; i < int(std::size(presets)); i++)
        if (same(h, presets[i]) && (part != Item || i || itemFov_ == 70)) preset = i;
    bool changed = theme::chips("preset", presetNames, preset);
    if (changed) h = presets[preset];
    if (changed && !preset && part == Item) itemFov_ = 70;
    theme::heading("Position & Size");
    changed |= sliders(h, 0, moves);
    if (part == Item) changed |= theme::slider("Item FOV", &itemFov_, 45, 120, "%d°");
    theme::heading("Rotation");
    changed |= sliders(h, moves, values.size());
    ImGui::PopID();
    return changed;
}

bool ViewModel::bareSettings() {
    theme::hint("Your arm when you hold nothing.");
    const bool turned = theme::toggleRow("Move the empty hand", cfg_.bareOn);
    if (turned) cfg_.bareOn = !cfg_.bareOn;
    return (cfg_.bareOn && settingsOf(Bare)) || turned;
}

bool ViewModel::offhandSettings() {
    static constexpr const char* ways[] = {"As in Minecraft", "Like the item", "Own values"};
    theme::hint("Your totem, shield or map on the left. While you hold nothing or a bow, a shield moves with that hand.");
    int way = int(cfg_.off);
    const bool picked = theme::chips("offhandWay", ways, way);
    if (picked && way == int(Cfg::Off::own) && cfg_.off == Cfg::Off::mirrored && cfg_.offhand.plain()) cfg_.offhand = cfg_.item;
    if (picked) cfg_.off = Cfg::Off(way);
    theme::gap();
    return (cfg_.off == Cfg::Off::own && settingsOf(Offhand)) || picked;
}

bool ViewModel::thirdSettings() {
    static constexpr const char* ways[] = {"As in Minecraft", "As in first person", "Own values"};
    theme::hint("The item in your hand when you look at yourself with F5. Only you see it.");
    int way = int(cfg_.third);
    const bool picked = theme::chips("thirdWay", ways, way);
    if (picked && way == int(Cfg::Third::own) && cfg_.third == Cfg::Third(1) && cfg_.thirdItem.plain()) cfg_.thirdItem = cfg_.item;
    if (picked) cfg_.third = Cfg::Third(way);
    theme::gap();
    return (cfg_.third == Cfg::Third::own && settingsOf(Third)) || picked;
}

void ViewModel::drawSettings() {
    static constexpr const char* parts[] = {"Item", "Empty hand", "Offhand", "Third person"};
    theme::chips("itemView", parts, page_);
    theme::gap();
    if (page_ != Third) preview();
    if ((page_ == Bare || page_ == Offhand) && !settable(renderhooks::handsAvailable())) {
        theme::hint("Not available on this Minecraft version.");
        return;
    }
    if (page_ == Item ? settingsOf(Item) : page_ == Bare ? bareSettings() : page_ == Offhand ? offhandSettings() : thirdSettings()) save();
}

static const i18n::Entry german[] = {
    {"Move your hand and item.", "Hand und Item verschieben."},
    {"Item", "Item"},
    {"Empty hand", "Leere Hand"},
    {"Third person", "Dritte Person"},
    {"Position & Size", "Position & Größe"},
    {"Left or right", "Links oder rechts"},
    {"Down or up", "Tiefer oder höher"},
    {"Farther or closer", "Weiter weg oder näher"},
    {"Item FOV", "Item-FOV"},
    {"Rotation", "Drehung"},
    {"Tip forward or back", "Nach vorn oder hinten kippen"},
    {"Turn", "Drehen"},
    {"Tilt sideways", "Zur Seite neigen"},
    {"Your arm when you hold nothing.", "Dein Arm, wenn du nichts hältst."},
    {"Move the empty hand", "Leere Hand verschieben"},
    {"Your totem, shield or map on the left. While you hold nothing or a bow, a shield moves with that hand.",
     "Dein Totem, Schild oder deine Karte links. Hältst du nichts oder einen Bogen, bewegt sich ein Schild mit dieser Hand."},
    {"As in Minecraft", "Wie in Minecraft"},
    {"Like the item", "Wie das Item"},
    {"Own values", "Eigene Werte"},
    {"The item in your hand when you look at yourself with F5. Only you see it.",
     "Das Item in deiner Hand, wenn du dich mit F5 von außen siehst. Nur du siehst es."},
    {"As in first person", "Wie in Ego-Ansicht"},
    {"Moves, turns and resizes what you hold: the item, the empty hand and the offhand, each on its own. Only your own "
     "picture changes.",
     "Verschiebt, dreht und verkleinert, was du hältst: das Item, die leere Hand und die Offhand, jedes für sich. Nur dein "
     "eigenes Bild ändert sich."},
    {"Lower", "Tiefer"},
    {"Smaller", "Kleiner"},
    {"To the side", "Zur Seite"},
    {"Out of the way", "Aus dem Weg"},
};
static const i18n::Table table(german);
