#include "Lang.hpp"

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <fstream>
#include <string_view>
#include <unordered_map>

namespace lang {

namespace {

bool de = false;

const std::unordered_map<std::string_view, const char*>& table() {
    static const std::unordered_map<std::string_view, const char*> table = {
        {"waiting for ", "warte auf "},
        {"another client", "anderen client"},
        {"minecraft ", "minecraft "},
        {"not started", "nicht gestartet"},
        {"starting", "startet"},
        {"running", "läuft"},
        {"other clients: ", "andere clients: "},
        {"none", "keine"},
        {"found: ", "erkannt: "},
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
        {"Facet.dll version does not match the loader.", "Die Version von Facet.dll passt nicht zum Loader."},
        {"Download failed.", "Download fehlgeschlagen."},
        {"Checksum mismatch.", "Prüfsumme stimmt nicht."},
        {"Release is incomplete.", "Release ist unvollständig."},
        {"Could not write update files.", "Update-Dateien konnten nicht geschrieben werden."},
        {"Could not replace files.", "Dateien konnten nicht ersetzt werden."},
        {"Could not restart loader.", "Loader konnte nicht neu gestartet werden."},
        {"Update version mismatch.", "Update-Version stimmt nicht."},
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
    std::string code;
    if (auto f = file(); !f.empty()) std::ifstream(f) >> code;
    de = code == "de";
}

bool german() { return de; }

void setGerman(bool on) {
    de = on;
    auto f = file();
    if (f.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(f.parent_path(), ec);
    std::ofstream(f) << (on ? "de" : "en");
}

const char* tr(const char* english) {
    if (!de) return english;
    auto& t = table();
    auto it = t.find(english);
    return it == t.end() ? english : it->second;
}

std::wstring wide(const char* english) {
    const char* s = tr(english);
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

}
