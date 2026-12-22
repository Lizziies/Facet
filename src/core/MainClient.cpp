#include "MainClient.hpp"

#include <windows.h>
#include <shlobj.h>

#include <fstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace mainclient {

namespace {

const wchar_t* fileName = L"client.ini";
constexpr Kind kinds[] = {Kind::none, Kind::oderso, Kind::flarial};

fs::path known(const KNOWNFOLDERID& id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

bool folder(const fs::path& p) {
    std::error_code ec;
    return !p.empty() && fs::is_directory(p, ec);
}

}

const char* name(Kind k) {
    switch (k) {
    case Kind::oderso: return "OderSo";
    case Kind::flarial: return "Flarial";
    case Kind::none: break;
    }
    return "";
}

const char* key(Kind k) {
    switch (k) {
    case Kind::oderso: return "oderso";
    case Kind::flarial: return "flarial";
    case Kind::none: break;
    }
    return "none";
}

bool facetFeel(Choice c) { return c.main == Kind::none || c.own; }

// OderSo's launcher has VSync buttons on its Game tab; Flarial's V-SYNC Disabler sends frames without sync and with
// tearing allowed, and with it off Flarial turns the game's VSync option on at start
const char* vsyncNote(Kind k) {
    switch (k) {
    case Kind::oderso: return "Leave OderSo's VSync buttons alone, Facet handles VSync.";
    case Kind::flarial: return "Turn off Flarial's V-SYNC Disabler, Facet handles VSync.";
    case Kind::none: break;
    }
    return "";
}

std::optional<Choice> load(const fs::path& root) {
    std::ifstream in(root / fileName);
    if (!in) return std::nullopt;
    Choice c;
    bool any = false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string_view k(line.data(), eq), v(line.data() + eq + 1, line.size() - eq - 1);
        if (k == "own" && v.size() == 1) {
            c.own = v == "1";
            continue;
        }
        if (k != "main") continue;
        for (Kind kind : kinds)
            if (v == key(kind)) {
                c.main = kind;
                any = true;
            }
    }
    if (!any) return std::nullopt;
    return c;
}

bool save(const fs::path& root, Choice c) {
    std::error_code ec;
    fs::create_directories(root, ec);
    fs::path file = root / fileName, temp = file;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << "main=" << key(c.main) << "\nown=" << (c.own ? 1 : 0) << "\n";
        if (!out) return false;
    }
    if (MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    fs::remove(temp, ec);
    return false;
}

// OderSo's launcher lives in %LOCALAPPDATA%\OderSo, Flarial's in %LOCALAPPDATA%\Flarial and its client data in a Flarial
// folder under FOLDERID_RoamingAppData
Choice guess() {
    fs::path local = known(FOLDERID_LocalAppData), roaming = known(FOLDERID_RoamingAppData);
    if (!local.empty() && folder(local / L"OderSo")) return {Kind::oderso};
    if ((!local.empty() && folder(local / L"Flarial")) || (!roaming.empty() && folder(roaming / L"Flarial"))) return {Kind::flarial};
    return {};
}

}
