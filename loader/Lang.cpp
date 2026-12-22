#include "Lang.hpp"

#include <json.hpp>

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <fstream>
#include <string_view>
#include <unordered_map>

// Embedded by CMake from lang/translations.json (facetBundledLangs in BundledLangs.cpp).
extern const char* facetBundledLangs;

namespace lang {

namespace {

locale::Code chosenCode = locale::Code::Auto;
locale::Code activeCode = locale::Code::En;
nlohmann::json doc;
bool docLoaded = false;
std::unordered_map<std::string_view, const char*> translated;

void loadDoc() {
    if (docLoaded) return;
    docLoaded = true;
    try {
        doc = nlohmann::json::parse(facetBundledLangs ? facetBundledLangs : "{}");
    } catch (...) {
        doc = nlohmann::json::object();
    }
}

void apply(locale::Code c) {
    activeCode = c;
    translated.clear();
    if (c == locale::Code::En || c == locale::Code::De) return;
    loadDoc();
    auto it = doc.find(locale::id(c));
    if (it == doc.end() || !it->is_object()) return;
    for (auto& [key, val] : it->items()) {
        if (!val.is_string()) continue;
        translated.emplace(std::string_view(key), val.get_ref<const std::string&>().c_str());
    }
}

const std::unordered_map<std::string_view, const char*>& table() {
    static const std::unordered_map<std::string_view, const char*> table = {
        {"waiting for ", "warte auf "},
        {"minecraft ", "minecraft "},
        {"not started", "nicht gestartet"},
        {"starting", "startet"},
        {"running", "läuft"},
        {"loading", "lädt"},
        {"facet waits for the ", "facet wartet aufs "},
        {"main menu", "hauptmenü"},
        {"other clients: ", "andere clients: "},
        {"none", "keine"},
        {"found: ", "erkannt: "},
        {"main client: ", "main-client: "},
        {"main client", "main-client"},
        {"None", "Ohne"},
        {"facet loads after ", "facet lädt nach "},
        {"Camera & input", "Kamera & Eingabe"},
        {"Facet leaves VSync, input response and field of view to {}.", "Facet überlässt VSync, Eingabereaktion und Sichtfeld {}."},
        {"Leave OderSo's VSync buttons alone, Facet handles VSync.", "Lass OderSos VSync-Knöpfe in Ruhe, Facet regelt VSync."},
        {"Turn off Flarial's V-SYNC Disabler, Facet handles VSync.", "Schalte Flarials V-SYNC Disabler aus, Facet regelt VSync."},
        {"facet loaded · ", "facet geladen · "},
        {"right shift", "rechts-shift"},
        {"loading …", "lädt …"},
        {"facet loads at the latest in ", "facet lädt spätestens in "},
        {"soon", "gleich"},
        {"waiting", "wartet"},
        {"error · ", "fehler · "},
        {"see log", "log ansehen"},
        {"ready", "bereit"},
        {"Loaded", "Geladen"},
        {"Loading", "Lädt"},
        {"Cancel", "Abbrechen"},
        {"Retry", "Nochmal"},
        {"Inject", "Injecten"},
        {"Right Shift opens the menu", "Rechts-Shift öffnet das Menü"},
        {"Inject automatically", "Automatisch injecten"},
        {"Close after loading", "Nach dem Laden schließen"},
        {"Language", "Sprache"},
        {"Automatic", "Automatisch"},
        {"Accent", "Akzentfarbe"},
        {"Pink", "Rosa"},
        {"Violet", "Violett"},
        {"Blue", "Blau"},
        {"Mint", "Minze"},
        {"Coral", "Koralle"},
        {"Silver", "Silber"},
        {"Rainbow", "Regenbogen"},
        {"Custom color", "Eigene Farbe"},
        {"Log folder", "Log-Ordner"},
        {"Ctrl+End unloads Facet", "Strg+Ende entlädt Facet"},
        {"VSync", "VSync"},
        {"Improved input response", "Verbesserte Eingabereaktion"},
        {"Applies when Minecraft restarts", "Gilt nach dem nächsten Minecraft-Start"},
        {"Applies in the running game now", "Gilt jetzt sofort im laufenden Spiel"},
        {"VSync off through Facet, improved input response stays on", "VSync aus über Facet, Eingabereaktion bleibt an"},
        {"Facet is loaded.", "Facet ist geladen."},
        {"Facet.dll is missing. Restart the loader.", "Facet.dll fehlt. Starte den Loader neu."},
        {"Minecraft can't be opened. Start the loader as administrator.", "Minecraft lässt sich nicht öffnen. Starte den Loader als Administrator."},
        {"Minecraft gave no memory to Facet.", "Minecraft hat keinen Speicher für Facet hergegeben."},
        {"Writing into Minecraft failed.", "Schreiben in Minecraft hat nicht geklappt."},
        {"Minecraft blocked the loading thread. Antivirus?", "Minecraft hat den Lade-Thread blockiert. Antivirus?"},
        {"Minecraft didn't answer for 10 seconds.", "Minecraft hat 10 Sekunden nicht geantwortet."},
        {"Minecraft refused Facet.dll. Check the log.", "Minecraft hat Facet.dll abgelehnt. Schau ins Log."},
        {" The file permissions could not be set.", " Die Datei-Rechte ließen sich nicht setzen."},
        {"Facet.dll could not be unpacked. Your antivirus may have blocked it.", "Facet.dll konnte nicht entpackt werden. Vielleicht hat dein Virenschutz sie blockiert."},
        {"DirectX 11 could not be started.", "DirectX 11 ließ sich nicht starten."},
        {"Update ", "Update "},
        {" available", " verfügbar"},
        {"Update", "Update"},
        {"Later", "Später"},
        {"Downloading ", "Lade "},
        {"Installing update …", "Installiere Update …"},
        {"Update failed · see log", "Update fehlgeschlagen · Log ansehen"},
        {"Update pending", "Update wartet"},
        {"Facet beta ", "Facet-Beta "},
        {" is out", " ist da"},
        {"Try beta", "Beta testen"},
        {"Not now", "Nicht jetzt"},
        {"Beta updates", "Beta-Updates"},
        {"Anonymous count", "Anonym mitzählen"},
        {"Once a day, after Facet has loaded into the game, the launcher sends a random number made on this PC and its version, to show how many people play Facet. No name, no IP address, nothing about Windows. Turning it off deletes the number.",
         "Einmal am Tag, nachdem Facet ins Spiel geladen ist, schickt der Launcher eine Zufallszahl, die auf diesem PC erzeugt wurde, und seine Version, damit man sieht, wie viele Leute Facet spielen. Kein Name, keine IP-Adresse, nichts über Windows. Ausschalten löscht die Zahl."},
        {"Betas get new modules first and may still have bugs. You can turn beta updates off in the settings.",
         "Betas bekommen neue Module zuerst und können noch Fehler haben. Beta-Updates kannst du in den Einstellungen ausschalten."},
        {"Facet.dll version does not match the loader.", "Die Version von Facet.dll passt nicht zum Loader."},
        {"Download failed.", "Download fehlgeschlagen."},
        {"Checksum mismatch.", "Prüfsumme stimmt nicht."},
        {"Release is incomplete.", "Release ist unvollständig."},
        {"Could not write update files.", "Update-Dateien konnten nicht geschrieben werden."},
        {"Could not replace files.", "Dateien konnten nicht ersetzt werden."},
        {"Could not restart loader.", "Loader konnte nicht neu gestartet werden."},
        {"Update version mismatch.", "Update-Version stimmt nicht."},
        {"versions ›", "versionen ›"},
        {"Minecraft version", "Minecraft-Version"},
        {"Looking for versions …", "Suche Versionen …"},
        {"Play", "Spielen"},
        {"Get", "Holen"},
        {"Remove this copy", "Diese Kopie entfernen"},
        {"Click × again to remove this copy", "Nochmal auf × klicken zum Entfernen"},
        {"Running now", "Läuft gerade"},
        {"In Facet's folder", "In Facets Ordner"},
        {"Installed by Windows, no download needed", "Von Windows installiert, kein Download nötig"},
        {"Facet no longer supports it", "Facet unterstützt sie nicht mehr"},
        {"Download from Microsoft", "Download von Microsoft"},
        {"Copying it before Windows replaces it", "Wird kopiert, bevor Windows sie ersetzt"},
        {"Downloading from Microsoft …", "Lädt von Microsoft …"},
        {"Downloading", "Lädt"},
        {"Windows installs it, this takes a while …", "Windows installiert sie, das dauert etwas …"},
        {"Copying into Facet's folder", "Wird in Facets Ordner kopiert"},
        {"Backing up your worlds first", "Sichert zuerst deine Welten"},
        {"Starting …", "Startet …"},
        {"Open folder", "Ordner öffnen"},
        {"Versions started here run without {}, unless its own launcher joins them.",
         "Hier gestartete Versionen laufen ohne {}, außer sein eigener Launcher klinkt sich ein."},
        {"Facet keeps its own copy of each version. Missing ones come from Microsoft through Windows, so your account must own Minecraft. Your worlds are backed up before an older version starts.",
         "Facet hält eine eigene Kopie jeder Version. Fehlende kommen über Windows von Microsoft, dein Konto muss Minecraft besitzen. Vor dem Start einer älteren Version werden deine Welten gesichert."},
        {"No download known for this version", "Für diese Version ist kein Download bekannt"},
        {"Close Minecraft first", "Schließ zuerst Minecraft"},
        {"This version is not in Facet's folder yet", "Diese Version ist noch nicht in Facets Ordner"},
        {"Minecraft is already running", "Minecraft läuft schon"},
        {"Minecraft could not be started", "Minecraft konnte nicht gestartet werden"},
        {"Could not remove this version", "Diese Version konnte nicht entfernt werden"},
        {"Could not read the installed game", "Das installierte Spiel konnte nicht gelesen werden"},
        {"Not enough free disk space", "Nicht genug freier Speicherplatz"},
        {"Could not copy the game", "Das Spiel konnte nicht kopiert werden"},
        {"Could not copy the game's program file", "Die Programmdatei des Spiels konnte nicht kopiert werden"},
        {"Windows could not install this version", "Windows konnte diese Version nicht installieren"},
        {"Windows refused this version next to the installed one", "Windows hat diese Version neben der installierten abgelehnt"},
        {"Windows found no Minecraft licence on this Microsoft account", "Windows hat auf diesem Microsoft-Konto keine Minecraft-Lizenz gefunden"},
        {"Worlds over 4 GB are not backed up, copy them yourself before opening one",
         "Welten über 4 GB werden nicht gesichert, kopier sie selbst, bevor du eine öffnest"},
        {"Your worlds were backed up before the older version starts", "Deine Welten wurden vor dem Start der älteren Version gesichert"},
        {"Your worlds could not be backed up, so the older version did not start. Free some disk space and try again",
         "Deine Welten konnten nicht gesichert werden, deshalb startet die ältere Version nicht. Mach etwas Speicher frei und versuch es noch einmal"},
        {"Windows' own Minecraft is this version now, until the Store updates it",
         "Das Minecraft von Windows ist jetzt diese Version, bis der Store es aktualisiert"},
        {"Download failed", "Download fehlgeschlagen"},
        {"No connection to Microsoft's download server", "Keine Verbindung zu Microsofts Download-Server"},
        {"Microsoft's download server refused the file", "Microsofts Download-Server hat die Datei verweigert"},
        {"Could not write the download", "Der Download konnte nicht gespeichert werden"},
        {"The download broke off", "Der Download ist abgebrochen"},
    };
    return table;
}

std::filesystem::path file() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    std::filesystem::path p = std::filesystem::path(local) / L"Facet" / L"lang.txt";
    CoTaskMemFree(local);
    return p;
}

}

void load() {
    auto f = file();
    if (f.empty()) {
        chosenCode = locale::Code::Auto;
    } else {
        chosenCode = locale::readSetting(f);
    }
    apply(locale::resolve(chosenCode));
}

bool german() { return activeCode == locale::Code::De; }

locale::Code chosen() { return chosenCode; }
locale::Code current() { return activeCode; }

void setLanguage(locale::Code picked) {
    chosenCode = picked;
    if (auto f = file(); !f.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(f.parent_path(), ec);
        locale::writeSetting(f, picked);
    }
    apply(locale::resolve(chosenCode));
}

void setGerman(bool on) { setLanguage(on ? locale::Code::De : locale::Code::En); }

const char* tr(const char* english) {
    if (!english) return "";
    if (activeCode == locale::Code::En) return english;
    if (activeCode == locale::Code::De) {
        auto& t = table();
        auto it = t.find(english);
        return it == t.end() ? english : it->second;
    }
    auto it = translated.find(english);
    return it == translated.end() ? english : it->second;
}

std::wstring wide(const char* english) {
    const char* s = tr(english);
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

}
