#include "About.hpp"
#include "Theme.hpp"
#include "Toast.hpp"
#include "Ui.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"

#include <imgui.h>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cfloat>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace about {

namespace {

// CHANGELOG.md, embedded by Facet.rc
constexpr int changelogResource = 6;
constexpr const wchar_t* websiteUrl = L"https://facet-client.pages.dev/";
constexpr const wchar_t* issuesUrl = L"https://github.com/" FACET_REPO_OWNER "/" FACET_REPO_NAME "/issues/new/choose";

// a test build like 0.4.0-test1 or a beta like 0.4.0-beta.1 shows the notes of 0.4.0
std::string core() {
    std::string v = FACET_VERSION;
    return v.substr(0, v.find_first_of("-+"));
}

// true when `a` is a later version than `b`; anything that isn't a version counts as older
bool newer(std::string_view a, std::string_view b) {
    auto parts = [](std::string_view v) {
        std::vector<int> out;
        while (!v.empty()) {
            int n = 0;
            auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
            if (ec != std::errc()) return std::vector<int>{};
            out.push_back(n);
            v.remove_prefix(size_t(end - v.data()));
            if (!v.empty() && v.front() != '.') return std::vector<int>{};
            if (!v.empty()) v.remove_prefix(1);
        }
        return out;
    };
    return parts(a) > parts(b);
}

std::string plain(std::string_view line) {
    std::string out;
    for (size_t i = 0; i < line.size(); i++) {
        if (line.substr(i, 2) == "**") {
            i++;
            continue;
        }
        out += line[i];
    }
    return out;
}

// the bullet lines under "## <version>"
std::vector<std::string> section(std::string_view text, std::string_view version) {
    std::vector<std::string> out;
    bool inside = false;
    while (!text.empty()) {
        size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.starts_with("## ")) {
            if (inside) break;
            std::string_view head = line.substr(3);
            inside = head.substr(0, head.find(' ')) == version;
        } else if (inside && line.starts_with("- ")) {
            out.push_back(plain(line.substr(2)));
        }
    }
    return out;
}

const std::vector<std::string>& notes() {
    static const std::vector<std::string> lines = [] {
        HMODULE self = client::module();
        HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(changelogResource), RT_RCDATA);
        HGLOBAL g = r ? LoadResource(self, r) : nullptr;
        auto* data = g ? static_cast<const char*>(LockResource(g)) : nullptr;
        if (!data) return std::vector<std::string>{};
        return section({data, SizeofResource(self, r)}, core());
    }();
    return lines;
}

// the browser can take a moment to start, so it opens on a thread of its own that keeps Facet loaded meanwhile
DWORD WINAPI openThread(void* url) {
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        ShellExecuteW(nullptr, L"open", static_cast<const wchar_t*>(url), nullptr, nullptr, SW_SHOWNORMAL);
        CoUninitialize();
    }
    FreeLibraryAndExitThread(client::module(), 0);
}

void open(const wchar_t* url) {
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&openThread), &held)) return;
    HANDLE t = CreateThread(nullptr, 0, openThread, const_cast<wchar_t*>(url), 0, nullptr);
    if (t) CloseHandle(t);
    else FreeLibrary(held);
}

void bullet(const char* line) {
    float sc = ui::scale(), size = 13.5f * sc, indent = std::round(16.f * sc);
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x, wrap = std::max(size, width - indent);
    ImVec2 t = theme::regular()->CalcTextSizeA(size, FLT_MAX, wrap, line);
    float mark = std::round(4.f * sc), y = std::round(p.y + size * 0.62f - mark * 0.5f);
    d->AddRectFilled({std::round(p.x + 3.f * sc), y}, {std::round(p.x + 3.f * sc) + mark, y + mark}, theme::accent(1.f));
    d->AddText(theme::regular(), size, {std::round(p.x + indent), std::round(p.y)}, theme::text(0.82f), line, nullptr, wrap);
    ImGui::Dummy({width, t.y + 3.f * sc});
}

}

void rows() {
    float sc = ui::scale();
    theme::heading("Notices");
    bool on = toast::notices();
    if (theme::toggleRow("Card when a key switches a module", on)) toast::setNotices(!on);

    if (!notes().empty()) {
        theme::heading(i18n::fmt("What's new in {}", core()).c_str());
        for (auto& line : notes()) bullet(i18n::tr(line.c_str()));
    }

    theme::heading("Facet");
    const char* site = "Website";
    const char* report = "Report a problem";
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 sb = theme::buttonSize(i18n::tr(site)), rb = theme::buttonSize(i18n::tr(report));
    theme::rowLabel("Help and news", sb.y);
    float x = p.x + width - rb.x;
    ImGui::SetCursorScreenPos({x - sb.x - std::round(6.f * sc), p.y});
    if (theme::button(site)) open(websiteUrl);
    ImGui::SetCursorScreenPos({x, p.y});
    if (theme::button(report)) open(issuesUrl);
    theme::hint("Facet is free and open source under GPL-3.0, made for crystal PvP. It changes what you see and holds back "
                "misclicks, and never sends anything a normal Minecraft client wouldn't.");
}

void greet() {
    static bool done = false;
    if (std::exchange(done, true)) return;
    auto& root = config::root();
    std::string seen = config::read<std::string>(root, "seenVersion", "");
    std::string now = core();
    if (seen == now || !newer(now, seen)) return;
    root["seenVersion"] = now;
    config::touch();
    // a first start has the welcome card, and a version without notes has nothing to tell
    if (!config::existed() || notes().empty()) return;
    // after the welcome card
    toast::say(i18n::fmt("Updated to Facet {}", now), i18n::tr("What's new is on the Info page of the menu."), 6.f);
}

}

static const i18n::Entry german[] = {
    {"Notices", "Hinweise"},
    {"Card when a key switches a module", "Karte, wenn eine Taste ein Modul umschaltet"},
    {"What's new in {}", "Neu in {}"},
    {"Facet", "Facet"},
    {"Website", "Website"},
    {"Report a problem", "Problem melden"},
    {"Help and news", "Hilfe und Neuigkeiten"},
    {"Facet is free and open source under GPL-3.0, made for crystal PvP. It changes what you see and holds back "
     "misclicks, and never sends anything a normal Minecraft client wouldn't.",
     "Facet ist kostenlos und Open Source unter GPL-3.0, gemacht für Crystal PvP. Es ändert, was du siehst, hält Fehlklicks "
     "zurück und sendet nie etwas, das ein normaler Minecraft-Client nicht senden würde."},
    {"Updated to Facet {}", "Facet ist jetzt auf {}"},
    {"What's new is on the Info page of the menu.", "Was neu ist, steht im Menü auf der Info-Seite."},
    {"Every module can have its own key. Pick it at the top of the module's settings, then press it while you play to "
     "turn the module on or off. A small card in the corner shows which way it went.",
     "Jedes Modul kann eine eigene Taste bekommen. Du wählst sie oben in den Einstellungen des Moduls und drückst sie beim "
     "Spielen, um das Modul an- oder auszuschalten. Eine kleine Karte in der Ecke zeigt, was passiert ist."},
    {"New Module List: shows which Facet modules are on, in a corner of your choice, with the Facet wordmark on top.",
     "Neu ist die Module List: Sie zeigt, welche Facet-Module an sind, in einer Ecke deiner Wahl, mit dem Facet-Schriftzug "
     "oben."},
    {"The first time you open the menu, a short tour shows you around and says what every module does. Info & "
     "Key starts it again.",
     "Beim ersten Öffnen zeigt dir eine kurze Tour das Menü und sagt, was jedes Modul macht. Unter Info & Taste "
     "startest du sie nochmal."},
    {"Profiles: keep your setup under names of your own and switch between them in one click, keys included. "
     "Copy code turns your setup into a short code a friend can paste; before it loads you see what it changes, "
     "and Undo takes it back.",
     "Profile: Speichere dein Setup unter eigenen Namen und wechsle mit einem Klick zwischen ihnen, Tasten "
     "inklusive. Code kopieren macht aus deinem Setup einen kurzen Code, den ein Freund einfügen kann; bevor er "
     "lädt, siehst du, was er ändert, und Rückgängig nimmt es zurück."},
    {"New Item Counter: how many crystals, anchors, glowstone, obsidian, pearls, apples and XP bottles you still carry, "
     "with a warning when one runs low.",
     "Neu ist der Item Counter: wie viele Crystals, Anker, Glowstone, Obsidian, Perlen, Äpfel und XP-Flaschen du noch "
     "dabei hast, mit einer Warnung, wenn etwas knapp wird."},
    {"New FPS display: frames per second, and if you like the frame time, your 1 % lows and a graph in which every "
     "stutter stands out.",
     "Neue FPS-Anzeige: Bilder pro Sekunde und auf Wunsch die Frametime, deine 1 % Lows und eine Kurve, in der jeder "
     "Ruckler heraussticht."},
    {"New CPS display: clicks per second, left and right, with your best this session.",
     "Neue CPS-Anzeige: Klicks pro Sekunde, links und rechts, mit deinem Bestwert dieser Sitzung."},
    {"New Ping display: your round trip to the server, with jitter, packet loss and a graph if you like, read "
     "from the game's own traffic, so it sends nothing.",
     "Neue Ping-Anzeige: deine Antwortzeit zum Server, auf Wunsch mit Jitter, Paketverlust und Kurve, gelesen "
     "aus dem Verkehr des Spiels selbst, sie schickt also nichts."},
    {"New Fight Stats: a card after every fight with its length, your hits, crystal hits, your pops and your "
     "opponents', top CPS and ping, and the items it took. Your bests and the last 20 fights stay after the "
     "game closes.",
     "Neue Fight Stats: eine Karte nach jedem Kampf mit seiner Dauer, deinen Treffern, Crystal-Treffern, deinen "
     "Pops und denen der Gegner, Top-CPS und Ping und den Items, die er gekostet hat. Deine Bestwerte und die "
     "letzten 20 Kämpfe bleiben, auch wenn das Spiel schließt."},
    {"New Pop Sound: a sound of your choice when a totem pops, one for yours and one for other players', each one of "
     "Facet's 18 or your own .wav, .mp3 or .ogg with its own volume, pitch and variation.",
     "Neuer Pop Sound: ein Ton deiner Wahl, wenn ein Totem auslöst, einer für deins und einer für das der anderen, jeweils "
     "einer der 18 von Facet oder deine eigene .wav, .mp3 oder .ogg mit eigener Lautstärke, Tonhöhe und Abwechslung."},
    {"New Dynamic Lights: a torch, lantern or another light in your hand lights up the blocks around you like a "
     "placed one, and the light walks with you. Only on your screen; it can cost a little performance and starts off.",
     "Neues Dynamic Lights: Eine Fackel, Laterne oder ein anderes Licht in deiner Hand erhellt die Blöcke um dich "
     "wie hingestellt, und das Licht läuft mit dir mit. Nur auf deinem Bildschirm; es kann die Performance leicht "
     "beeinflussen und startet aus."},
    {"New Minimal View Bobbing: the world stays still while you walk, your hand still bobs.",
     "Neues Minimal View Bobbing: Die Welt bleibt beim Laufen ruhig, deine Hand wippt weiter."},
    {"Minimal View Bobbing can also keep the camera level when you take a hit and hold the field of view "
     "steady while sprinting or drawing a bow.",
     "Minimal View Bobbing kann die Kamera jetzt auch bei Treffern gerade halten und das Sichtfeld beim "
     "Sprinten und Bogenspannen ruhig lassen."},
    {"Facet now also speaks Spanish, French, Italian, Portuguese, Dutch, Polish, Turkish, Russian and "
     "Ukrainian, and on Automatic it picks the language of your Minecraft, or else of Windows.",
     "Facet spricht jetzt auch Spanisch, Französisch, Italienisch, Portugiesisch, Niederländisch, "
     "Polnisch, Türkisch, Russisch und Ukrainisch und nimmt auf Automatisch die Sprache deines Minecraft, "
     "sonst die von Windows."},
    {"New Kill Effects: when a player you fought dies, a marker on your crosshair, a flash along the edges, crystal "
     "shards, rings or hearts, your streak and a sound of your choice that climbs with the streak.",
     "Neue Kill Effects: Stirbt ein Spieler, mit dem du gekämpft hast, gibt es einen Marker am Fadenkreuz, ein Aufblitzen "
     "an den Rändern, Kristallsplitter, Ringe oder Herzen, deine Serie und einen Ton deiner Wahl, der mit der Serie "
     "steigt."},
    {"Custom Crosshair: 23 shapes, new ones like star, sparkle, flower, crystal, moon, bow, scope and brackets, all "
     "drawn sharp and exactly in the middle. Outline, glow, a centre dot, outer lines, colours of your own and "
     "ready-made styles.",
     "Custom Crosshair: 23 Formen, neu etwa Stern, Funkeln, Blume, Kristall, Mond, Schleife, Zielfernrohr und "
     "Klammern, alle scharf und genau in der Mitte. Rand, Leuchten, Mittelpunkt, äußere Linien, eigene Farben und "
     "fertige Stile."},
    {"FPS, CPS and Ping: put the number left, in the middle or right of its box and the name before, after, above or "
     "below it, like a cell in a spreadsheet.",
     "FPS, CPS und Ping: Setz die Zahl links, mittig oder rechts in ihre Box und den Namen davor, dahinter, darüber oder "
     "darunter, wie eine Zelle in Excel."},
    {"Every colour row has a colour of your own, the menu's accent included: pick it in a colour field with a hue bar or "
     "type its hex code.",
     "Jede Farbreihe hat eine eigene Farbe, auch die Akzentfarbe des Menüs: im Farbfeld mit Farbton-Leiste wählen oder "
     "den Hex-Code eintippen."},
    {"Facet now also works as a full client on its own: with no other client in the game, C zooms and every "
     "module is yours. Next to OderSo or Flarial it notices them and leaves their keys and modules alone.",
     "Facet läuft jetzt auch allein als vollständiger Client: Ohne anderen Client im Spiel zoomt C und jedes "
     "Modul gehört dir. Neben OderSo oder Flarial erkennt Facet sie und lässt ihre Tasten und Module in Ruhe."},
    {"New in Combat: Hitbox, Hurt Color, Bow Sensitivity, Block Hit and Null Movement, which starts off because "
     "some servers count it as an advantage.",
     "Neu unter Kampf: Hitbox, Hurt Color, Bow Sensitivity, Block Hit und Null Movement, das aus startet, weil "
     "manche Server es als Vorteil werten."},
    {"New in Visual: FOV Changer, Zoom, Fullbright, Fire Height, View Model, Block Outline, Glint Color "
     "and Nametag, plus Motion Blur and Saturation, which cost a little performance and start "
     "off.",
     "Neu unter Optik: FOV Changer, Zoom, Fullbright, Fire Height, View Model, Block Outline, Glint Color "
     "und Nametag, dazu Motion Blur und Saturation, die etwas Leistung kosten und aus starten."},
    {"New in HUD: Keystrokes, a Chat with timestamps, stacked repeats, search and copy, ArmorHUD, Durability "
     "Warning and Inventory HUD.",
     "Neu unter HUD: Keystrokes, ein Chat mit Uhrzeit, gestapelten Wiederholungen, Suche und Kopieren, "
     "ArmorHUD, Durability Warning und Inventory HUD."},
    {"New in Utility: MC GUI Scale, Display Changer and Faster Inventory. Clutch Lock is now Inventory Lock and "
     "can also hold back Q and the number keys in open inventories.",
     "Neu unter Extras: MC GUI Scale, Display Changer und Faster Inventory. Clutch Lock heißt jetzt Inventory "
     "Lock und kann auch Q und die Zahlentasten in offenen Inventaren sperren."},
    {"New HUD editor: drag every display where you want it, pull a corner or scroll to resize it, and let it line up "
     "with the middle of the screen, the edges and the other displays. Arrow keys, a grid and undo are there too. A size "
     "slider in the menu shows the display at its real spot while you drag it.",
     "Neuer HUD-Editor: Zieh jede Anzeige dahin, wo du sie willst, zieh an einer Ecke oder scroll, um die Größe zu ändern, "
     "und lass sie an der Bildschirmmitte, den Rändern und den anderen Anzeigen einrasten. Pfeiltasten, ein Raster und "
     "Rückgängig gibt es auch. Ein Größen-Regler im Menü zeigt die Anzeige an ihrem echten Platz, während du ziehst."},
    {"Fixed: when Minecraft ran in a window smaller than 1920x1080, a maximized one included, the menu had no mouse "
     "cursor. Now it has one in every window size.",
     "Behoben: Lief Minecraft in einem Fenster kleiner als 1920x1080, auch maximiert, hatte das Menü keinen "
     "Mauszeiger. Jetzt ist er in jeder Fenstergröße da."},
    {"Fixed: the Ping display stayed empty on servers. Since Minecraft 26.60 the game reaches them over a new kind of "
     "connection that Facet did not read. Ping now times the checks the game makes there itself, and still sends "
     "nothing.",
     "Behoben: Die Ping-Anzeige blieb auf Servern leer. Seit Minecraft 26.60 erreicht das Spiel sie über eine neue Art "
     "von Verbindung, die Facet nicht gelesen hat. Ping stoppt jetzt die Prüfungen, die das Spiel dort selbst macht, und "
     "schickt weiterhin nichts."},
    {"Ping's graph now shows the last two minutes. The choice of how it is measured is gone, because the new connection "
     "has only one way.",
     "Die Ping-Kurve zeigt jetzt die letzten zwei Minuten. Die Auswahl, wie gemessen wird, ist weg, weil die neue "
     "Verbindung nur einen Weg kennt."},
    {"Fixed since the beta: FreeLook turns the camera with your mouse, and MC GUI Scale works at once in the "
     "running game.",
     "Seit der Beta behoben: FreeLook dreht die Kamera mit deiner Maus, und MC GUI Scale wirkt sofort im laufenden "
     "Spiel."},
    {"Fixed since the beta: dropped items with Item Physics lie inside their hitbox, and Hitbox's look line points "
     "where a mob really looks.",
     "Seit der Beta behoben: Mit Item Physics liegen Items in ihrer Hitbox, und die Blicklinie von Hitbox zeigt "
     "dahin, wo ein Tier oder Monster wirklich hinschaut."},
    {"Fixed since the beta: the FPS number is right straight after the inventory or a pause, and Kill Effects no "
     "longer plays a kill late.",
     "Seit der Beta behoben: Die FPS-Zahl stimmt direkt nach dem Inventar oder einer Pause, und Kill Effects "
     "spielt keinen Kill mehr verspätet ab."},
    {"Fixed since the beta: Zoom, FreeLook and Snaplook notice when OderSo or Flarial joins while you play, and "
     "every key picker refuses a key that is already taken.",
     "Seit der Beta behoben: Zoom, FreeLook und Snaplook merken, wenn OderSo oder Flarial im laufenden Spiel "
     "dazukommt, und jede Tastenauswahl lehnt eine schon belegte Taste ab."},
    {"Fixed since the beta: long chat messages wrap, displays at the edge stay on the screen, and a module that "
     "fails no longer takes others down with it.",
     "Seit der Beta behoben: Lange Chat-Nachrichten brechen um, Anzeigen am Rand bleiben im Bild, und ein Modul "
     "mit einem Fehler reißt die anderen nicht mehr mit."},
    {"After an update, Facet tells you what's new on the Info page, which now also links to the website and the bug "
     "report form.",
     "Nach einem Update zeigt Facet auf der Info-Seite, was neu ist. Dort gibt es jetzt auch Links zur Website und zum "
     "Fehlerformular."},
    {"The log stays free of warnings when Facet runs next to another client.",
     "Das Log bleibt ohne Warnungen, wenn Facet neben einem anderen Client läuft."},
    {"New menu: every category has its own panel. Under Look you pick the accent colour, how see-through the panels "
     "are and the animations, and the launcher follows them. Over a bright world the panels let less of the game "
     "through, so the text stays readable.",
     "Neues Menü: Jede Kategorie hat ihr eigenes Panel. Unter Aussehen wählst du die Akzentfarbe, wie durchsichtig die "
     "Panels sind und die Animationen, und der Launcher übernimmt das. Über einer hellen Welt lassen die Panels weniger "
     "vom Spiel durch, damit der Text lesbar bleibt."},
    {"The card after loading and the cards in the corner now look like the menu.",
     "Die Karte nach dem Laden und die Karten in der Ecke sehen jetzt aus wie das Menü."},
    {"The launcher asks for your main client (OderSo, Flarial or none) and waits for it before it loads Facet. Camera "
     "and input stay with the main client unless you give them to Facet.",
     "Der Launcher fragt nach deinem Main-Client (OderSo, Flarial oder keiner) und wartet auf ihn, bevor er Facet lädt. "
     "Kamera und Eingabe bleiben beim Main-Client, außer du gibst sie Facet."},
    {"The launcher loads Facet only once Minecraft has reached its main menu and every other client in it has finished "
     "loading, so a client that takes long no longer crashes the game.",
     "Der Launcher lädt Facet erst, wenn Minecraft im Hauptmenü angekommen ist und jeder andere Client darin fertig "
     "geladen hat, damit ein Client, der lange braucht, das Spiel nicht mehr abstürzen lässt."},
    {"The launcher can switch between every Minecraft version Facet supports. It gets the official package from "
     "Microsoft, and before an older version starts it backs up your worlds.",
     "Der Launcher wechselt zwischen allen Minecraft-Versionen, die Facet unterstützt. Er holt das offizielle Paket von "
     "Microsoft und sichert deine Welten, bevor eine ältere Version startet."},
    {"Works on Minecraft 26.65, 26.70 and 26.71, Server Lag Fix, Smooth FOV, the VSync and input response switches "
     "and the new modules included. On 26.65 FreeLook, Hurt Color and Glint Color are not available.",
     "Läuft auf Minecraft 26.65, 26.70 und 26.71, auch Server Lag Fix, Smooth FOV, die Schalter für VSync und Input "
     "Response und die neuen Module. Auf 26.65 gibt es FreeLook, Hurt Color und Glint Color nicht."},
    {"While you play, the launcher draws only one frame a second.",
     "Während du spielst, zeichnet der Launcher nur ein Bild pro Sekunde."},
    {"New in Visual: FreeLook (hold F to look around while your player keeps facing ahead), Snaplook (hold V to see "
     "yourself from the front) and Item Physics, which lays dropped items flat on the ground.",
     "Neu unter Optik: FreeLook (F halten und dich umsehen, während deine Spielfigur nach vorn schaut), Snaplook (V "
     "halten und dich von vorn sehen) und Item Physics, das fallengelassene Items flach auf den Boden legt."},
    {"Every module has Reset all at the top of its settings, which puts them back to their defaults. Undo "
     "brings them back.",
     "Jedes Modul hat oben in seinen Einstellungen „Alles zurücksetzen“, das sie auf Standard setzt. "
     "„Rückgängig“ holt sie zurück."},
    {"Displays such as FPS or Keystrokes now go away the moment you press Esc or open the inventory, and come back the "
     "moment you play on. Hide delay lets each of them wait up to a second instead.",
     "Anzeigen wie FPS oder Keystrokes verschwinden jetzt sofort, wenn du Esc drückst oder das Inventar öffnest, und "
     "sind sofort wieder da, wenn du weiterspielst. Mit „Ausblenden nach“ kann jede bis zu einer Sekunde warten."},
    {"The menu closes when you switch to another window, and it always opens with its panels alone, without the module "
     "page you left open.",
     "Das Menü schließt sich, wenn du in ein anderes Fenster wechselst, und öffnet sich immer nur mit seinen Panels, "
     "ohne die Modulseite, die noch offen war."},
    {"Loading Facet into the game pauses it only once, for a moment, and Instant Switch and Hitbox cost far "
     "less per frame.",
     "Beim Laden ins Spiel hält Facet es nur noch einmal kurz an, und Instant Switch und Hitbox kosten pro Bild "
     "deutlich weniger."},
    {"Beta updates: the launcher now takes new betas on its own (Beta updates, on by default in its settings). Turned "
     "off, you stay on the regular releases and each new beta is offered once.",
     "Beta-Updates: Der Launcher holt neue Betas jetzt selbst (Beta-Updates, standardmäßig an in seinen "
     "Einstellungen). Ausgeschaltet bleibst du bei den normalen Releases, und jede neue Beta wird dir einmal "
     "angeboten."},
    {"Anonymous count: once a day, after Facet has loaded into the game, the launcher sends a random number made on "
     "your PC and its version, to show how many people play Facet. Nothing else: no name, no IP address, "
     "nothing about Windows. Turning it off at the bottom of the launcher's settings deletes the number.",
     "Anonym mitzählen: Einmal am Tag, nachdem Facet ins Spiel geladen ist, schickt der Launcher eine Zufallszahl, "
     "die auf deinem PC erzeugt wurde, und seine Version, damit man sieht, wie viele Leute Facet spielen. Sonst "
     "nichts: kein Name, keine IP-Adresse, nichts über Windows. Ausschalten unten in den Einstellungen des Launchers "
     "löscht die Zahl."},
};
static const i18n::Table table(german);
