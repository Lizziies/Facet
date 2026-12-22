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
             "Plays a sound of your choice when a totem pops, on top of the game's: one for your own pops and one for "
             "other players', each one of Facet's 18 or your own .wav, .mp3 or .ogg at its own volume, pitch and "
             "variation. Your own starts with the pop animation's first frame, the others' as the game hears of the "
             "pop, and the sound runs on a thread of its own, so the game never waits for it.") {
    present("Pop Sound", "Totem", "sound", "A sound of your choice when a totem pops, yours or theirs.");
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
    own_.read(settings());
    others_.read(settings());
    if (enabled()) onEnable();
}

void PopSound::own() {
    if (!enabled() || !forOwn_) return;
    own_.play();
    if (!ownOnce.exchange(true)) logger::info("pop sound: first pop played");
}

void PopSound::other(const game::Ref& who) {
    if (!enabled() || !forOthers_ || !game::isPlayer(who)) return;
    if (foughtOnly_ && !events::fought(who, unsigned(foughtWithin_) * 1000u)) return;
    ULONGLONG now = GetTickCount64();
    run_ = lastOther_ && now - lastOther_ <= runGap ? std::min(run_ + 1, runTop) : 0;
    lastOther_ = now;
    // a semitone up per pop in a run
    others_.play(rise_ ? std::exp2(float(run_) / 12.f) : 1.f);
    if (!otherOnce.exchange(true)) logger::info("pop sound: first pop of another player played");
}

void PopSound::drawSettings() {
    // nothing on screen changes with these sliders, so the menu stays solid while one moves
    theme::holdSolid();
    theme::chips("whose", tabs, tab_);
    if (tab_ == 0) {
        bool on = forOwn_;
        if (theme::toggleRow("Play for your pops", on, ownFound())) {
            forOwn_ = !on;
            settings()["own"] = !on;
            saved();
        }
        if (own_.draw(settings())) saved();
        theme::hint("It comes with the pop animation, so it plays once per pop, also with Pop Animation off. The game's "
                    "own totem sound still plays as well.");
        return;
    }
    bool on = forOthers_;
    if (theme::toggleRow("Play for other players' pops", on, othersFound())) {
        forOthers_ = !on;
        settings()["others"] = !on;
        saved();
        if (forOthers_ && enabled()) events::start();
    }
    bool fought = foughtOnly_;
    if (theme::toggleRow("Only players you fought", fought)) {
        foughtOnly_ = !fought;
        settings()["othersFought"] = !fought;
        saved();
    }
    if (foughtOnly_) {
        int within = foughtWithin_;
        if (theme::slider("Fought within", &within, 3, 30, i18n::tr("%d s"))) {
            foughtWithin_ = within;
            settings()["othersWithin"] = within;
            saved();
        }
        theme::hint("Only for players you hit within these seconds, or who stood near a crystal you hit in the last 5 "
                    "seconds.");
    } else {
        theme::hint("For every player near you whose totem pops.");
    }
    bool rise = rise_;
    if (theme::toggleRow("Higher with each pop in a row", rise)) {
        rise_ = !rise;
        settings()["othersRise"] = !rise;
        saved();
    }
    if (rise_) theme::hint("Each pop within 10 seconds of the last plays a semitone higher, up to seven, so a long fight "
                           "climbs.");
    if (others_.draw(settings())) saved();
    if (!othersFound()) theme::warning("Not available on this Minecraft version: Facet doesn't find where the game "
                                         "hears of other players' pops.");
    else theme::hint("It plays when the server tells the game, from as far as the game shows other players.");
}

static const i18n::Entry german[] = {
    {"A sound of your choice when a totem pops, yours or theirs.",
     "Ein Ton deiner Wahl, wenn ein Totem auslöst, deins oder das der anderen."},
    {"Plays a sound of your choice when a totem pops, on top of the game's: one for your own pops and one for "
     "other players', each one of Facet's 18 or your own .wav, .mp3 or .ogg at its own volume, pitch and "
     "variation. Your own starts with the pop animation's first frame, the others' as the game hears of the "
     "pop, and the sound runs on a thread of its own, so the game never waits for it.",
     "Spielt einen Ton deiner Wahl, wenn ein Totem auslöst, zusätzlich zu dem des Spiels: einen für deine eigenen "
     "Pops und einen für die der anderen, jeweils einer der 18 von Facet oder deine eigene .wav, .mp3 oder .ogg mit "
     "eigener Lautstärke, Tonhöhe und Abwechslung. Deiner startet mit dem ersten Bild der Pop-Animation, der der "
     "anderen, sobald das Spiel vom Pop erfährt, und der Ton läuft auf einem eigenen Thread, das Spiel wartet also "
     "nie darauf."},
    {"Your pops", "Deine Pops"},
    {"Other players", "Andere Spieler"},
    {"Play for your pops", "Bei deinen Pops spielen"},
    {"It comes with the pop animation, so it plays once per pop, also with Pop Animation off. The game's "
     "own totem sound still plays as well.",
     "Er kommt mit der Pop-Animation, spielt also einmal pro Pop, auch mit Pop Animation aus. Der Totem-Ton des "
     "Spiels spielt weiterhin mit."},
    {"Play for other players' pops", "Bei Pops anderer Spieler spielen"},
    {"Only players you fought", "Nur Spieler, mit denen du kämpfst"},
    {"Fought within", "Gekämpft innerhalb"},
    {"%d s", "%d s"},
    {"Only for players you hit within these seconds, or who stood near a crystal you hit in the last 5 "
     "seconds.",
     "Nur für Spieler, die du in diesen Sekunden getroffen hast oder die nah an einem Kristall standen, den du in den "
     "letzten 5 Sekunden geschlagen hast."},
    {"Higher with each pop in a row", "Höher mit jedem Pop in Folge"},
    {"Each pop within 10 seconds of the last plays a semitone higher, up to seven, so a long fight "
     "climbs.",
     "Jeder Pop innerhalb von 10 Sekunden nach dem letzten spielt einen Halbton höher, bis zu sieben, so steigt ein "
     "langer Kampf an."},
    {"For every player near you whose totem pops.", "Für jeden Spieler in deiner Nähe, dessen Totem auslöst."},
    {"Not available on this Minecraft version: Facet doesn't find where the game "
     "hears of other players' pops.",
     "Auf dieser Minecraft-Version nicht verfügbar: Facet findet nicht, wo das Spiel von den Pops anderer Spieler "
     "erfährt."},
    {"It plays when the server tells the game, from as far as the game shows other players.",
     "Er spielt, sobald der Server es dem Spiel sagt, so weit das Spiel andere Spieler zeigt."},
};
static const i18n::Table table(german);
