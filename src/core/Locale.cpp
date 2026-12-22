#include "Locale.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace locale {

namespace {

const Info languages[] = {
    {Code::En, "en", "English", "English"},
    {Code::De, "de", "Deutsch", "German"},
    {Code::Es, "es", "Español", "Spanish"},
    {Code::Fr, "fr", "Français", "French"},
    {Code::It, "it", "Italiano", "Italian"},
    {Code::Pt, "pt", "Português", "Portuguese"},
    {Code::Nl, "nl", "Nederlands", "Dutch"},
    {Code::Pl, "pl", "Polski", "Polish"},
    {Code::Tr, "tr", "Türkçe", "Turkish"},
    {Code::Ru, "ru", "Русский", "Russian"},
    {Code::Uk, "uk", "Українська", "Ukrainian"},
};
const Info autoInfo{Code::Auto, "auto", "Auto", "Automatic"};

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n' || s[a] == '\xEF' || s[a] == '\xBB' || s[a] == '\xBF')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

const Info* findById(std::string_view tag) {
    for (const Info& i : languages)
        if (tag == i.id) return &i;
    return nullptr;
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

bool newer(const fs::path& p, fs::path& best, fs::file_time_type& when) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (ec) return false;
    if (best.empty() || t > when) {
        best = p;
        when = t;
        return true;
    }
    return false;
}

// Newest options.txt of Minecraft Bedrock: the normal roaming profiles plus the UWP package folder.
fs::path newestOptions() {
    std::vector<fs::path> files;
    PWSTR roaming = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        fs::path root = fs::path(roaming) / L"Minecraft Bedrock" / L"Users";
        CoTaskMemFree(roaming);
        std::error_code ec;
        if (fs::is_directory(root, ec)) {
            for (auto& e : fs::directory_iterator(root, ec)) {
                fs::path f = e.path() / L"games" / L"com.mojang" / L"minecraftpe" / L"options.txt";
                if (fs::exists(f, ec)) files.push_back(f);
            }
        }
    }
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        fs::path f = fs::path(local) / L"Packages" / L"Microsoft.MinecraftUWP_8wekyb3d8bbwe" / L"LocalState" / L"games" /
                     L"com.mojang" / L"minecraftpe" / L"options.txt";
        CoTaskMemFree(local);
        std::error_code ec;
        if (fs::exists(f, ec)) files.push_back(f);
    }
    fs::path best;
    fs::file_time_type when{};
    for (auto& f : files) newer(f, best, when);
    return best;
}

std::string windowsTag() {
    wchar_t buf[32]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SISO639LANGNAME, buf, 32) > 0) {
        int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, s.data(), n, nullptr, nullptr);
        return lower(trim(s));
    }
    LANGID l = GetUserDefaultUILanguage();
    wchar_t name[16]{};
    if (LCIDToLocaleName(MAKELCID(l, SORT_DEFAULT), name, 16, 0) > 0) {
        int n = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, name, -1, s.data(), n, nullptr, nullptr);
        return lower(trim(s));
    }
    return {};
}

} // namespace

const Info& info(Code c) {
    for (const Info& i : languages)
        if (i.code == c) return i;
    return autoInfo;
}

const Info& infoAt(int index) {
    if (index < 0 || index >= count) return languages[0];
    return languages[index];
}

std::string normalizeTag(std::string_view tag) {
    std::string t = lower(trim(tag));
    if (t.empty()) return "en";
    // first segment before '-' or '_' is the language; ignore script/region parts
    size_t cut = t.find_first_of("-_");
    if (cut != std::string::npos) t.resize(cut);
    if (t == "iw") t = "he";
    if (findById(t)) return t;
    return "en";
}

Code fromTag(std::string_view tag) {
    std::string t = lower(trim(tag));
    if (t.empty()) return Code::En;
    size_t cut = t.find_first_of("-_");
    if (cut != std::string::npos) t.resize(cut);
    if (const Info* i = findById(t)) return i->code;
    return Code::En;
}

Code parseSetting(std::string_view text) {
    std::string t = lower(trim(text));
    if (t.empty() || t == "auto") return Code::Auto;
    size_t cut = t.find_first_of("-_") != std::string::npos ? t.find_first_of("-_") : t.size();
    if (const Info* i = findById(std::string_view(t).substr(0, cut))) return i->code;
    return Code::Auto;
}

const char* settingText(Code c) {
    if (c == Code::Auto) return "auto";
    return info(c).id;
}

const char* id(Code c) {
    if (c == Code::Auto) return "en";
    return info(c).id;
}

std::string languageFromOptions(std::string_view optionsText) {
    constexpr std::string_view key = "game_language:";
    size_t pos = 0;
    while (pos <= optionsText.size()) {
        size_t end = optionsText.find('\n', pos);
        if (end == std::string_view::npos) end = optionsText.size();
        std::string_view line = optionsText.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.size() >= key.size() && line.substr(0, key.size()) == key) {
            std::string v = trim(line.substr(key.size()));
            if (v.empty()) return {};
            return normalizeTag(v);
        }
        if (end == optionsText.size()) break;
        pos = end + 1;
    }
    return {};
}

Code detectWindows() { return fromTag(windowsTag()); }

Code detect() {
    fs::path p = newestOptions();
    if (!p.empty()) {
        std::string text = readFile(p);
        if (!text.empty()) {
            std::string lang = languageFromOptions(text);
            if (!lang.empty()) return fromTag(lang);
        }
    }
    return detectWindows();
}

Code resolve(Code chosen) {
    if (chosen == Code::Auto) return detect();
    if (int(chosen) < int(Code::En) || int(chosen) >= int(Code::Count)) return Code::En;
    return chosen;
}

Code readSetting(const std::filesystem::path& path) {
    std::string text = readFile(path);
    if (text.empty()) return Code::Auto;
    return parseSetting(text);
}

bool writeSetting(const std::filesystem::path& path, Code c) {
    std::error_code ec;
    std::filesystem::path p(path);
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << settingText(c);
    return bool(out);
}

} // namespace locale
