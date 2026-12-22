#include "Brarchive.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>

namespace brarchive {

namespace {

struct Table {
    std::unordered_map<std::string, std::pair<uint64_t, uint32_t>> files;
    bool ok = false;
};

std::map<std::filesystem::path, Table> tables;

const Table& table(const std::filesystem::path& path) {
    auto [it, fresh] = tables.try_emplace(path);
    Table& t = it->second;
    if (!fresh) return t;
    std::ifstream in(path, std::ios::binary);
    uint64_t magic = 0;
    uint32_t count = 0, version = 0;
    if (!in.read(reinterpret_cast<char*>(&magic), 8) || !in.read(reinterpret_cast<char*>(&count), 4) ||
        !in.read(reinterpret_cast<char*>(&version), 4))
        return t;
    if (magic != 0x267052A0B125277Dull || version != 1 || count > 100000) return t;
    std::vector<uint8_t> entries(size_t(count) * 256);
    if (!in.read(reinterpret_cast<char*>(entries.data()), std::streamsize(entries.size()))) return t;
    uint64_t base = 16 + uint64_t(count) * 256;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* e = &entries[size_t(i) * 256];
        size_t len = std::min<size_t>(e[0], 247);
        uint32_t offset, size;
        std::memcpy(&offset, e + 248, 4);
        std::memcpy(&size, e + 252, 4);
        t.files[std::string(reinterpret_cast<const char*>(e + 1), len)] = {base + offset, size};
    }
    t.ok = true;
    return t;
}

}

std::vector<uint8_t> file(const std::filesystem::path& archive, std::string_view name, uint32_t maxSize) {
    const Table& t = table(archive);
    if (!t.ok) return {};
    auto it = t.files.find(std::string(name));
    if (it == t.files.end() || !it->second.second || it->second.second > maxSize) return {};
    std::ifstream in(archive, std::ios::binary);
    std::vector<uint8_t> bytes(it->second.second);
    if (!in.seekg(std::streamoff(it->second.first)) || !in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        return {};
    return bytes;
}

void forget() { tables.clear(); }

}
