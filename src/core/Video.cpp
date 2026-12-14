#include "Video.hpp"

#include <windows.h>
#include <shlobj.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace video {

namespace {

const wchar_t* fileName = L"video.ini";
constexpr std::string_view vsyncKey = "gfx_vsync";
constexpr std::string_view responseKey = "ctrl_improvedInputResponse";

std::string readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

bool writeAll(const fs::path& p, const std::string& data) {
    fs::path temp = p;
    temp += L".facet-tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(data.data(), std::streamsize(data.size()));
        if (!out) return false;
    }
    if (MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    std::error_code ec;
    fs::remove(temp, ec);
    return false;
}

std::vector<fs::path> optionFiles() {
    std::vector<fs::path> files;
    PWSTR roaming = nullptr;
    fs::path root;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) root = fs::path(roaming) / L"Minecraft Bedrock" / L"Users";
    CoTaskMemFree(roaming);
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return files;
    for (auto& entry : fs::directory_iterator(root, ec)) {
        fs::path file = entry.path() / L"games" / L"com.mojang" / L"minecraftpe" / L"options.txt";
        if (fs::exists(file, ec)) files.push_back(file);
    }
    return files;
}

struct Lines {
    std::vector<std::string> lines;
    bool crlf = false;
    int keys = 0;
};

Lines split(const std::string& text) {
    Lines l;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
            l.crlf = true;
        }
        if (line.find(':') != std::string::npos) l.keys++;
        l.lines.push_back(std::move(line));
    }
    return l;
}

std::string* find(Lines& l, std::string_view key) {
    for (auto& line : l.lines)
        if (line.size() > key.size() && line.starts_with(key) && line[key.size()] == ':') return &line;
    return nullptr;
}

// false when the value changed
bool set(Lines& l, std::string_view key, bool on) {
    std::string want = std::string(key) + (on ? ":1" : ":0");
    std::string* line = find(l, key);
    if (line && *line == want) return true;
    if (line) *line = want;
    else l.lines.push_back(want);
    return false;
}

std::string join(const Lines& l) {
    std::string out;
    for (auto& line : l.lines) {
        out += line;
        out += l.crlf ? "\r\n" : "\n";
    }
    return out;
}

bool flag(Lines& l, std::string_view key) {
    std::string* line = find(l, key);
    return line && line->size() > key.size() + 1 && (*line)[key.size() + 1] == '1';
}

}

bool gameVsync(Choice c) { return c.vsync || c.inputResponse; }
bool presentsUnsynced(Choice c) { return !c.vsync; }

std::optional<Choice> load(const fs::path& root) {
    std::string text = readAll(root / fileName);
    if (text.empty()) return std::nullopt;
    Choice c;
    std::istringstream in(text);
    std::string line;
    bool any = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos || line.size() != eq + 2) continue;
        std::string_view key(line.data(), eq);
        bool on = line.back() == '1';
        if (key == "vsync") c.vsync = on;
        else if (key == "inputResponse") c.inputResponse = on;
        else continue;
        any = true;
    }
    if (!any) return std::nullopt;
    return c;
}

bool save(const fs::path& root, Choice c) {
    std::error_code ec;
    fs::create_directories(root, ec);
    return writeAll(root / fileName, std::string("vsync=") + (c.vsync ? "1" : "0") + "\ninputResponse=" + (c.inputResponse ? "1" : "0") + "\n");
}

std::optional<Choice> fromGame() {
    fs::path newest;
    fs::file_time_type when{};
    std::error_code ec;
    for (auto& f : optionFiles()) {
        auto t = fs::last_write_time(f, ec);
        if (ec || (!newest.empty() && t <= when)) continue;
        newest = f;
        when = t;
    }
    if (newest.empty()) return std::nullopt;
    Lines l = split(readAll(newest));
    if (l.keys < 100) return std::nullopt;
    Choice c;
    c.inputResponse = flag(l, responseKey);
    c.vsync = flag(l, vsyncKey);
    return c;
}

int apply(Choice c) {
    int changed = 0;
    for (auto& f : optionFiles()) {
        Lines l = split(readAll(f));
        // a full options.txt has about 500 lines; anything much shorter is not one to edit
        if (l.keys < 100) continue;
        bool same = set(l, vsyncKey, gameVsync(c));
        same &= set(l, responseKey, c.inputResponse);
        if (same) continue;
        if (!writeAll(f, join(l))) return -1;
        changed++;
    }
    return changed;
}

}
