#include "DurabilityWarn.hpp"
#include "ItemIcons.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <string>

namespace {

std::string prettyItemName(std::string_view id) {
    if (id.starts_with("minecraft:")) id.remove_prefix(10);
    std::string out;
    out.reserve(id.size());
    bool cap = true;
    for (char c : id) {
        if (c == '_') {
            out.push_back(' ');
            cap = true;
        } else {
            out.push_back(cap ? char(std::toupper(static_cast<unsigned char>(c))) : c);
            cap = false;
        }
    }
    return out;
}

}

DurabilityWarn::DurabilityWarn()
    : Module("Durability Warning",
             "Warns you before a helmet, chestplate, leggings, boots or held tool breaks. Shows the item's real "
             "icon and remaining durability in a crisp banner whenever durability drops below your threshold.") {
    present("Durability Warning", "HUD", "durability", "Alerts when armor or your held tool is about to break.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "Durability Warning tick");
}

bool DurabilityWarn::available() const { return world::hooked(); }

void DurabilityWarn::readSettings() {
    threshold_ = std::clamp(setting("threshold", 20), 5, 50);
    checkArmor_ = setting("armor", true);
    checkHand_ = setting("hand", true);
    sound_ = setting("sound", true);
    place_.load(settings());
}

void DurabilityWarn::tick(uintptr_t player) {
    if (!enabled() || !player) return;
    game::Ref me = equip::refOf(player);
    int itemAt = sigs::offset("stack.item", 8);
    int thresh = threshold_.load(std::memory_order_relaxed);

    Alert worst{};
    bool checked = false;
    auto inspect = [&](uintptr_t stack) {
        if (!stack) return;
        auto dur = equip::durability(stack);
        if (!dur.valid || dur.max <= 0) return;
        checked = true;
        int pct = int(std::lround(100.0 * double(dur.current) / double(dur.max)));
        if (pct > thresh) return;
        if (!worst.active || pct < worst.percent) {
            uintptr_t it = mem::pointer(mem::pointer(stack + uintptr_t(itemAt)));
            std::string id = it ? equip::itemId(it) : std::string();
            worst = {id, prettyItemName(id), dur.current, dur.max, pct, true};
        }
    };

    if (checkArmor_ && equip::ready(me)) {
        for (int i = 0; i < 4; i++) inspect(equip::armorStack(me, i));
    }
    if (checkHand_) inspect(world::carriedItem(player));

    bool triggerChime = false;
    {
        std::scoped_lock g(alertLock_);
        if (worst.active && (!alert_.active || alert_.itemId != worst.itemId)) {
            ULONGLONG now = GetTickCount64();
            if (sound_ && now - lastChimeAt_ > 4000) {
                lastChimeAt_ = now;
                triggerChime = true;
            }
        }
        alert_ = std::move(worst);
    }
    if (triggerChime) MessageBeep(MB_ICONEXCLAMATION);
    static std::atomic<bool> told{false};
    if (checked) logger::once(told, "durability warning: durability read");
}

bool DurabilityWarn::draws() const {
    if (!place_.visible()) return false;
    std::scoped_lock g(alertLock_);
    return alert_.active;
}

// the sample shows the piece that is about to break when there is one, so it always fits the box measured for it
DurabilityWarn::Alert DurabilityWarn::shown() const {
    {
        std::scoped_lock g(alertLock_);
        if (alert_.active) return alert_;
    }
    return {"minecraft:netherite_helmet", "Netherite Helmet", 42, 407, 10, true};
}

ImVec2 DurabilityWarn::measure(float k) const {
    const Alert a = shown();
    float showText = place_.textMul(), showNum = place_.numberMul();
    float titleSz = 13.f * k * showText, subSz = 11.f * k * showNum;
    std::string top = i18n::fmt("{} low!", a.label);
    std::string sub = std::to_string(a.current) + " / " + std::to_string(a.max) + " (" + std::to_string(a.percent) + "%)";
    float wTop = std::ceil(theme::bold()->CalcTextSizeA(titleSz, FLT_MAX, 0.f, top.c_str()).x);
    float wSub = std::ceil(theme::mono()->CalcTextSizeA(subSz, FLT_MAX, 0.f, sub.c_str()).x);
    float icon = std::round(24.f * k), pad = std::round(6.f * k);
    float tx = std::round(10.f * k) + icon + std::round(8.f * k);
    float w = tx + std::max(wTop, wSub) + std::round(10.f * k);
    float tsz = std::ceil(theme::bold()->CalcTextSizeA(titleSz, FLT_MAX, 0.f, top.c_str()).y);
    float ssz = std::ceil(theme::mono()->CalcTextSizeA(subSz, FLT_MAX, 0.f, sub.c_str()).y);
    float block = tsz + std::round(2.f * k) + ssz;
    float h = std::max(icon + pad * 2.f, block + pad * 2.f);
    return {std::round(w), std::round(h)};
}

ImVec2 DurabilityWarn::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor((view.x - size.x) * 0.5f), std::round(64.f * sc)};
}

void DurabilityWarn::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    if (!sample && !draws()) return;
    const Alert a = shown();
    ImVec2 size = measure(k);
    ImVec2 b{at.x + size.x, at.y + size.y};
    float pulse = 0.65f + 0.35f * std::sin(float(ImGui::GetTime()) * 6.f);
    ImU32 col = a.percent <= 10 ? theme::bad(alpha) : theme::amber(alpha);
    d->AddRectFilled(at, b, theme::panel(0.86f * alpha));
    d->AddRect(at, b, a.percent <= 10 ? theme::bad(alpha * pulse) : theme::amber(alpha * 0.85f), 0.f, 0, std::max(1.f, std::round(1.5f * k)));
    d->AddRectFilled(at, {at.x + std::max(3.f, std::round(3.f * k)), b.y}, col);

    float icon = std::round(24.f * k);
    ImVec2 ia{at.x + std::round(10.f * k), std::round(at.y + (size.y - icon) * 0.5f)};
    icons::drawById(d, a.itemId, ia, icon, alpha);

    float tx = ia.x + icon + std::round(8.f * k);
    float titleSz = 13.f * k * place_.textMul(), subSz = 11.f * k * place_.numberMul();
    std::string top = i18n::fmt("{} low!", a.label);
    std::string sub = std::to_string(a.current) + " / " + std::to_string(a.max) + " (" + std::to_string(a.percent) + "%)";
    ImVec2 tsz = theme::bold()->CalcTextSizeA(titleSz, FLT_MAX, 0.f, top.c_str());
    ImVec2 ssz = theme::mono()->CalcTextSizeA(subSz, FLT_MAX, 0.f, sub.c_str());
    float gap = std::round(2.f * k);
    float block = tsz.y + gap + ssz.y;
    float y0 = std::round(at.y + (size.y - block) * 0.5f);
    d->AddText(theme::bold(), titleSz, {tx, y0}, col, top.c_str());
    d->AddText(theme::mono(), subSz, {tx, std::round(y0 + tsz.y + gap)}, theme::text(0.9f * alpha), sub.c_str());
}

void DurabilityWarn::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void DurabilityWarn::save() {
    auto& s = settings();
    s["threshold"] = threshold_.load();
    s["armor"] = checkArmor_.load();
    s["hand"] = checkHand_.load();
    s["sound"] = sound_.load();
    saved();
}

void DurabilityWarn::drawSettings() {
    hud::settings(place_);
    theme::heading("Alert");
    int t = threshold_;
    if (theme::slider("Warn below", &t, 5, 50, "%d %%")) {
        threshold_ = t;
        save();
    }
    auto flag = [&](const char* label, std::atomic<bool>& v) {
        if (!theme::toggleRow(label, v)) return;
        v = !v;
        save();
    };
    flag("Watch worn armor", checkArmor_);
    flag("Watch held tool / weapon", checkHand_);
    flag("Play alert sound", sound_);
}

static const i18n::Entry german[] = {
    {"Alerts when armor or your held tool is about to break.", "Warnt, wenn Rüstung oder Werkzeug fast kaputt sind."},
    {"Warns you before a helmet, chestplate, leggings, boots or held tool breaks. Shows the item's real "
     "icon and remaining durability in a crisp banner whenever durability drops below your threshold.",
     "Warnt rechtzeitig, bevor Helm, Brustplatte, Hose, Schuhe oder dein Werkzeug zerbrechen. Zeigt das echte Icon "
     "und die restliche Haltbarkeit an, sobald dein Schwellenwert unterschritten wird."},
    {"Alert", "Warnung"},
    {"Warn below", "Warnen unter"},
    {"Watch worn armor", "Getragene Rüstung überwachen"},
    {"Watch held tool / weapon", "Gehaltenes Werkzeug / Waffe überwachen"},
    {"Play alert sound", "Warnton abspielen"},
    {"{} low!", "{} fast kaputt!"},
};
static const i18n::Table table(german);
