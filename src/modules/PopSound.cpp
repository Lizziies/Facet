#include "PopSound.hpp"
#include "TotemPop.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Events.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {

PopSound* owner = nullptr;
std::atomic<bool> ownOnce{false}, otherOnce{false};

constexpr const char* tabs[] = {"Your pops", "Other players"};
// other players' pops closer together than this are one run for the rising pitch, which tops out at a fifth
constexpr ULONGLONG runGap = 10000;
constexpr int runTop = 7;

// once per pop of the player's own totem, on the thread that draws it
// screenshot builds show the page outside the game
bool ownFound() {
#ifdef FACET_SHOTS
    return true;
#endif
    return totempop::hooked();
}

bool othersFound() {
#ifdef FACET_SHOTS
    return true;
#endif
    return events::found();
}

void popped() {
    if (owner) owner->own();
}

void event(const game::Ref& who, int id) {
    if (owner && id == events::Totem) owner->other(who);
}

}

PopSound::PopSound()
    : Module("Pop Sound",
             "Plays a sound of your choice when a totem pops, one for yours and one for other players. Pick one of Facet's or "
             "a file of your own.") {
    present("Pop Sound", "Totem", "sound", "Your own sound for a totem pop.");
    owner = this;
    totempop::onPop(popped);
    events::onPlayer(event);
}

PopSound::~PopSound() { owner = nullptr; }

bool PopSound::available() const { return ownFound() || othersFound(); }

void PopSound::onEnable() {
    if (forOwn_) own_.prepare();
    if (forOthers_) {
        others_.prepare();
        events::start();
    }
}

void PopSound::readSettings() {
    forOwn_ = setting("own", true);
    forOthers_ = setting("others", true);
    foughtOnly_ = setting("othersFought", false);
    foughtWithin_ = std::clamp(setting("othersWithin", 15), 3, 30);
    rise_ = setting("othersRise", false);
    ownRise_ = setting("rise", false);
    own_.read(settings());
    others_.read(settings());
    if (enabled()) onEnable();
}

void PopSound::own() {
    if (!enabled() || !forOwn_) return;
    own_.play();
    if (!ownOnce.exchange(true)) logger::info("pop sound: first pop played");
}

float PopSound::Run::next(bool rise) {
    const ULONGLONG now = GetTickCount64();
    step = last && now - last <= runGap ? std::min(step + 1, runTop) : 0;
    last = now;
    return rise ? std::exp2(float(step) / 12.f) : 1.f;
}

void PopSound::other(const game::Ref& who) {
    if (!enabled() || !forOthers_ || !game::isPlayer(who)) return;
    if (foughtOnly_ && !events::fought(who, unsigned(foughtWithin_) * 1000u)) return;
    others_.play(theirs_.next(rise_));
    if (!otherOnce.exchange(true)) logger::info("pop sound: first pop of another player played");
}

void PopSound::drawSettings() {
    static constexpr const char* higher = "Each pop within 10 seconds of the last plays a semitone higher, up to seven.";
    theme::holdSolid();
    theme::chips("whose", tabs, tab_);
    theme::gap();
    if (tab_ == 0) {
        flag("Play for your pops", forOwn_, "own", "Minecraft's own totem sound still plays as well.", settable(ownFound()));
        if (!forOwn_) return;
        if (own_.draw(settings())) saved();
        const theme::Aside more("More");
        flag("Higher with each pop in a row", ownRise_, "rise", higher);
        return;
    }
    const bool found = settable(othersFound());
    if (flag("Play for other players' pops", forOthers_, "others", "From as far as the game shows other players.", found) && forOthers_ && enabled())
        events::start();
    if (!found) theme::warning("Not available on this Minecraft version.");
    if (!forOthers_) return;
    flag("Only players you fought", foughtOnly_, "othersFought", "Players you hit, or who stood near a crystal you hit.");
    if (others_.draw(settings())) saved();
    const theme::Aside more("More");
    if (foughtOnly_) number("Fought within", foughtWithin_, "othersWithin", 3, 30, "%d s");
    flag("Higher with each pop in a row", rise_, "othersRise", higher);
}

static const i18n::Entry german[] = {
    {"Your own sound for a totem pop.", "Dein eigener Ton beim Totem-Pop."},
    {"Your pops", "Deine Pops"},
    {"Other players", "Andere Spieler"},
    {"Play for your pops", "Bei deinen Pops spielen"},
    {"Play for other players' pops", "Bei Pops anderer Spieler spielen"},
    {"Only players you fought", "Nur Spieler, mit denen du kämpfst"},
    {"Fought within", "Gekämpft innerhalb"},
    {"%d s", "%d s"},
    {"Higher with each pop in a row", "Höher mit jedem Pop in Folge"},
    {"Plays a sound of your choice when a totem pops, one for yours and one for other players. Pick one of Facet's or a file "
     "of your own.",
     "Spielt einen Ton deiner Wahl, wenn ein Totem auslöst, einen für deine und einen für die anderer Spieler. Nimm einen von "
     "Facet oder eine eigene Datei."},
    {"Minecraft's own totem sound still plays as well.", "Der Totem-Ton von Minecraft spielt weiterhin mit."},
    {"From as far as the game shows other players.", "So weit, wie das Spiel andere Spieler zeigt."},
    {"Players you hit, or who stood near a crystal you hit.",
     "Spieler, die du getroffen hast oder die nah an einem Crystal standen, den du geschlagen hast."},
    {"Each pop within 10 seconds of the last plays a semitone higher, up to seven.",
     "Jeder Pop innerhalb von 10 Sekunden nach dem letzten spielt einen Halbton höher, bis zu sieben."},
};
static const i18n::Table table(german);
